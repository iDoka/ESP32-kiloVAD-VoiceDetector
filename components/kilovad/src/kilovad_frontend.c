/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_frontend.c -- samples to normalised log-mel features, in integers.
 *
 * The front end reproduces the published one: pre-emphasis in the kiloVAD edge convention (3201 samples from 3200),
 * removal of the mean and division by the standard deviation of the window, STFT with reflect padding (Hann 400
 * centred in 512, hop 160, 21 frames), power, 64 mel bands, logarithm, normalisation of every band over the 21
 * frames.  Three rearrangements keep it exact while making it cheap for a stream:
 *
 *  - Division by the standard deviation.  It scales every mel value of the window by the same factor, which the
 *    normalisation over the frames removes again; all that is left of it is the size of the constant added before
 *    the logarithm.  So nothing is divided, and the log floor becomes 1e-5 * (std + 1e-5)^2.
 *
 *  - Frames 2..18 of a window see neither the reflected samples nor the two special samples at the ends of the
 *    pre-emphasised window.  When the window moves by a multiple of 160 samples they are the frames 2..18 of other
 *    windows too, so their mel power is computed once and kept (kv_fe_t.mel).  Only the frames 0, 1, 19 and 20 are
 *    computed for every decision.
 *
 *  - Removal of the mean.  The mean belongs to the window, so it cannot be subtracted before a frame is cached.
 *    Subtracting a constant mu from a frame subtracts mu * W[k] from its spectrum, W being the spectrum of the
 *    window function, and
 *        sum_k M[k] |X[k] - mu W[k]|^2 = mel - 2 mu sum_k M[k] Re(X[k] conj W[k]) + mu^2 sum_k M[k] |W[k]|^2 .
 *    The middle sum is cached with the frame (kv_fe_t.cross), the last one is a constant (kv_dc_d).  W[k] falls
 *    off quickly, so only the lowest KV_DC_BANDS bands need it.
 *
 * Block exponent.  A frame is analysed after a left shift that brings its largest sample just below 2^20, whatever
 * the level of the input, and the shift e (0..KV_EXP_MAX) is kept with its mel power (scaled by 2^2e) and its
 * cross term (scaled by 2^e).  The per-decision part brings the terms of the window (its mean, the floor under
 * the logarithm) to the scale of each frame and takes 2 e off the logarithm.  Without it a quiet recording loses
 * its weak bands in the integer steps of the power; with it the relative precision of a frame does not depend on
 * its level.
 */
#include <string.h>

#include "kilovad_priv.h"

#if !KV_FLOAT_FE

/* pre-emphasised sample i (1 <= i <= 3199) of the window x, exact in Q15; below 2^31 in magnitude */
static inline int32_t y_mid(const int16_t *x, int i)
{
    return x[i - 1] * 32768 - KV_PRE_Q15 * x[i];
}

/* the two end samples of the pre-emphasised window */
static inline int32_t y_first(const int16_t *x)
{
    return -KV_PRE_Q15 * x[0];
}

static inline int32_t y_last(const int16_t *x)
{
    return x[KV_WIN - 1] * 32768;
}

/* magnitude of v for the search of the largest sample: -v - 1 for a negative v, which has the same top bit as -v
   except when -v is a power of two (the frame then gets one bit more, which still fits) */
static inline uint32_t mag(int32_t v)
{
    return (uint32_t)(v ^ (v >> 31));
}

/* high word of the 64-bit product: one instruction (mulsh) on the ESP32-S3 */
static inline int32_t mulsh(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 32);
}

/*
 * (br + j bi) * (c - j s) with Q30 factors.  Every product is truncated, half a unit lost on average: in the real
 * part the two losses add up and the constant 1 puts them back, in the imaginary part they cancel.  Left alone,
 * the bias piles up in the lowest bins and shows in the lowest mel bands of quiet signals.  The operands stay
 * below 2^29 (the window sums to 200, the samples are below 2^20), so the factor 4 cannot overflow.
 */
#define CMUL(tr, ti, br, bi, c, s)                                      \
    do {                                                                \
        const int32_t br4_ = (br) * 4, bi4_ = (bi) * 4;                 \
        (tr) = mulsh(br4_, (c)) + mulsh(bi4_, (s)) + 1;                 \
        (ti) = mulsh(bi4_, (c)) - mulsh(br4_, (s));                     \
    } while (0)

/* the 400 pre-emphasised samples (Q15) of frame k of the current window, reflected at the window ends; returns
   the bits that are set in any of their magnitudes */
static uint32_t frame_samples(const int16_t *x, int k, int32_t *y)
{
    const int first = k * KV_HOP - KV_WLEN / 2;          /* index of y[0] in the pre-emphasised window, 0..3200 */
    uint32_t bits = 0;
    int n = 0;

#define KV_PUT(v)                                                       \
    do {                                                                \
        const int32_t v_ = (v);                                         \
        y[n] = v_;                                                      \
        bits |= mag(v_);                                                \
    } while (0)
    if (first < 1) {                                     /* frames 0 and 1: mirrored about sample 0 */
        for (; n < -first; n++) {
            KV_PUT(y_mid(x, -(first + n)));
        }
        KV_PUT(y_first(x));
        n++;
        for (; n < KV_WLEN; n++) {
            KV_PUT(y_mid(x, first + n));
        }
    } else if (first + KV_WLEN > KV_WIN) {               /* frames 19 and 20: mirrored about sample 3200 */
        for (; n < KV_WIN - first; n++) {
            KV_PUT(y_mid(x, first + n));
        }
        KV_PUT(y_last(x));
        n++;
        for (; n < KV_WLEN; n++) {
            KV_PUT(y_mid(x, 2 * KV_WIN - first - n));
        }
    } else {
        for (; n < KV_WLEN; n++) {
            KV_PUT(y_mid(x, first + n));
        }
    }
#undef KV_PUT
    return bits;
}

static inline int msb32(uint32_t x);

/* frame k of the current window -> mel power and cross term in the scale of the frame; returns its exponent */
static int analyse(kv_fe_t *fe, int k, int64_t *mel, int64_t *cross)
{
    int32_t *re = fe->re, *im = fe->im;
    int32_t *y = fe->y;

    /* the block exponent: the largest sample gets its top bit at position 19 of the Q(4 + e) value */
    const uint32_t bits = frame_samples(kv_hist_window(&fe->h), k, y);
    int e = KV_EXP_MAX;
    if (bits) {
        e = 30 - msb32(bits);
        if (e > KV_EXP_MAX) {
            e = KV_EXP_MAX;
        }
    }
    /* Q15 -> Q(4 + e): a rounding right shift by 11 - e, or a left shift by e - 11 */
    const int rs = e < 11 ? 11 - e : 0, ls = e > 11 ? e - 11 : 0;
    const int32_t rnd = rs ? 1 << (rs - 1) : 0;
#define KV_NORM(v) (((int32_t)((uint32_t)(v) << ls) + rnd) >> rs)

    /* window, zero padding to 512, split into even and odd samples, bit-reversed order */
    memset(re, 0, sizeof(fe->re));
    memset(im, 0, sizeof(fe->im));
    for (int n = 2; n < KV_WLEN; n += 2) {                   /* the window is 0 at n = 0; KV_PADW is even */
        const int32_t h0 = kv_hann_q15[n <= KV_WLEN / 2 ? n : KV_WLEN - n];
        const int32_t h1 = kv_hann_q15[n < KV_WLEN / 2 ? n + 1 : KV_WLEN - n - 1];
        const int p = kv_bitrev[(KV_PADW + n) >> 1];
        re[p] = (int32_t)(((int64_t)KV_NORM(y[n]) * h0 + (1 << 14)) >> 15);
        im[p] = (int32_t)(((int64_t)KV_NORM(y[n + 1]) * h1 + (1 << 14)) >> 15);
    }
    im[kv_bitrev[KV_PADW >> 1]] = (int32_t)(((int64_t)KV_NORM(y[1]) * kv_hann_q15[1] + (1 << 14)) >> 15);
#undef KV_NORM

    /* complex FFT of 256 points; the first two stages have the twiddle factors 1 and -j only */
    for (int i = 0; i < 256; i += 4) {
        const int32_t ar = re[i] + re[i + 1], ai = im[i] + im[i + 1];
        const int32_t br = re[i] - re[i + 1], bi = im[i] - im[i + 1];
        const int32_t cr = re[i + 2] + re[i + 3], ci = im[i + 2] + im[i + 3];
        const int32_t dr = re[i + 2] - re[i + 3], di = im[i + 2] - im[i + 3];
        re[i] = ar + cr;
        im[i] = ai + ci;
        re[i + 2] = ar - cr;
        im[i + 2] = ai - ci;
        re[i + 1] = br + di;                                 /* (dr + j di) * -j = di - j dr */
        im[i + 1] = bi - dr;
        re[i + 3] = br - di;
        im[i + 3] = bi + dr;
    }
    for (int m = 8; m <= 256; m <<= 1) {
        const int h = m >> 1, q = m >> 2;
        const int step = KV_NFFT / m;
        for (int i = 0; i < 256; i += m) {                   /* twiddle factors 1 and -j: no products */
            int32_t tr = re[i + h], ti = im[i + h];
            re[i + h] = re[i] - tr;
            im[i + h] = im[i] - ti;
            re[i] += tr;
            im[i] += ti;
            tr = im[i + q + h];
            ti = -re[i + q + h];
            re[i + q + h] = re[i + q] - tr;
            im[i + q + h] = im[i + q] - ti;
            re[i + q] += tr;
            im[i + q] += ti;
        }
        for (int j = 1; j < h; j++) {
            if (j == q) {
                continue;
            }
            const int32_t c = kv_cs_q30[j * step][0], s = kv_cs_q30[j * step][1];
            for (int i = j; i < 256; i += m) {
                int32_t tr, ti;
                CMUL(tr, ti, re[i + h], im[i + h], c, s);
                re[i + h] = re[i] - tr;
                im[i + h] = im[i] - ti;
                re[i] += tr;
                im[i] += ti;
            }
        }
    }

    /* spectrum of the real 512-point frame from the 256-point one, kept as 2 X[k] = a - j b w; power in LSB^2 */
    for (int i = 0; i < KV_NBINS; i++) {
        const int i1 = i & 255, i2 = (256 - i) & 255;
        const int32_t ar = re[i1] + re[i2], ai = im[i1] - im[i2];
        const int32_t br = re[i1] - re[i2], bi = im[i1] + im[i2];
        int32_t tr, ti;
        if (i == 0) {                                        /* w = 1 */
            tr = br;
            ti = bi;
        } else if (i == 128) {                               /* w = -j */
            tr = bi;
            ti = -br;
        } else if (i == 256) {                               /* w = -1 */
            tr = -br;
            ti = -bi;
        } else {
            CMUL(tr, ti, br, bi, kv_cs_q30[i][0], kv_cs_q30[i][1]);
        }
        const int32_t xr = ar + ti, xi = ai - tr;
        fe->power[i] = ((int64_t)xr * xr + (int64_t)xi * xi) >> 10;
        if (i < KV_DC_BINS) {
            fe->dcq[i] = (int64_t)xr * kv_dc_w[i][0] + (int64_t)xi * kv_dc_w[i][1];
        }
    }

    const uint16_t *coef = kv_mel_coef;
    for (int b = 0; b < KV_NMEL; b++) {
        const int start = kv_mel_start[b], count = kv_mel_count[b];
        int64_t acc = 0, dc = 0;
        for (int i = 0; i < count; i++) {
            acc += fe->power[start + i] * coef[i];
        }
        mel[b] = acc;
        if (b < KV_DC_BANDS) {
            for (int i = 0; i < count; i++) {
                dc += fe->dcq[start + i] * coef[i];
            }
            cross[b] = dc;
        }
        coef += count;
    }
    return e;
}

void kv_fe_push(kv_fe_t *fe, const int16_t *samples, int n)
{
    const int hop = n / KV_HOP;
    const int fresh = hop < KV_INTERIOR ? hop : KV_INTERIOR;

    kv_hist_push(&fe->h, samples, n);
    /* the cache is a ring of 17 rows: drop the oldest `fresh` frames, compute the newest */
    fe->base = (fe->base + fresh) % KV_INTERIOR;
    for (int r = KV_INTERIOR - fresh; r < KV_INTERIOR; r++) {
        const int row = (fe->base + r) % KV_INTERIOR;
        fe->exp[row] = (uint8_t)analyse(fe, r + 2, fe->mel[row], fe->cross[row]);
    }
}

void kv_fe_reset(kv_fe_t *fe)
{
    kv_hist_reset(&fe->h);
}

int kv_fe_init(void)
{
    return 0;
}

const char *kv_fe_name(void)
{
    return "integer";
}

/* floor(sqrt(v)) */
static uint32_t isqrt64(uint64_t v)
{
    if (v == 0) {
        return 0;
    }
    uint64_t r = 0, bit = (uint64_t)1 << ((63 - __builtin_clzll(v)) & ~1);

    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/*
 * The part below runs once per decision over 21 x 64 values.  It computes what the model computes (64-bit mel
 * power, 64-bit sums), but is written for a 32-bit CPU without a floating-point unit, with the ESP32-C3 (RV32IMC)
 * in mind: every product per value is 32 x 32 -> 64 bits (two instructions), there is no 64-bit multiplication,
 * no 64-bit division and no count-leading-zeros over 64 bits per value, and a 64-bit shift by a variable amount
 * only for a frame that is far quieter than the mean of its window.
 */

/* position of the highest set bit of x != 0 */
#if defined(KILOVAD_MSB_TABLE) || (defined(__riscv) && !defined(__riscv_zbb))
/* no count-leading-zeros instruction (RV32IMC): a table over the top non-zero byte */
#define KV_R2(v) v, v
#define KV_R4(v) KV_R2(v), KV_R2(v)
#define KV_R8(v) KV_R4(v), KV_R4(v)
#define KV_R16(v) KV_R8(v), KV_R8(v)
#define KV_R32(v) KV_R16(v), KV_R16(v)
#define KV_R64(v) KV_R32(v), KV_R32(v)
static const uint8_t kv_msb8[256] = {
    0, 0, KV_R2(1), KV_R4(2), KV_R8(3), KV_R16(4), KV_R32(5), KV_R64(6), KV_R64(7), KV_R64(7),
};

static inline int msb32(uint32_t x)
{
    if (x >> 16) {
        return (x >> 24) ? 24 + kv_msb8[x >> 24] : 16 + kv_msb8[x >> 16];
    }
    return (x >> 8) ? 8 + kv_msb8[x >> 8] : kv_msb8[x];
}
#else
static inline int msb32(uint32_t x)
{
    return 31 - __builtin_clz(x);
}
#endif

/* log2 of v = hi * 2^32 + lo >= 1 in Q10: exponent and a table over the next 8 bits */
static inline uint32_t log2_q10(uint32_t hi, uint32_t lo)
{
    if (hi) {
        const int m = msb32(hi);
        const uint32_t top = m >= 8 ? hi >> (m - 8) : (hi << (8 - m)) | (lo >> (24 + m));
        return ((uint32_t)(32 + m) << 10) + kv_log_lut[top & 255];
    }
    const int m = msb32(lo);
    const uint32_t top = m >= 8 ? lo >> (m - 8) : lo << (8 - m);
    return ((uint32_t)m << 10) + kv_log_lut[top & 255];
}

/* the two words of a 64-bit value in memory, so that the compiler multiplies 32-bit words and not 64-bit values */
typedef union {
    int64_t v;
    struct {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        int32_t hi;
        uint32_t lo;
#else
        uint32_t lo;
        int32_t hi;
#endif
    } w;
} kv_w64_t;

/* high word of a (signed) times b (unsigned); written with the unsigned product, which every target has */
static inline int32_t mulhsu(int32_t a, uint32_t b)
{
    return (int32_t)((uint32_t)(((uint64_t)(uint32_t)a * b) >> 32) - (a < 0 ? b : 0));
}

/* floor(sqrt(hi * 2^32 + lo)) for hi < 2^20: digit by digit; the remainder never exceeds twice the root, so 32
   bits hold it */
static uint32_t isqrt52(uint32_t hi, uint32_t lo)
{
    uint32_t root = 0, rem = 0;

    if (hi) {
        for (int sh = msb32(hi) & ~1; sh >= 0; sh -= 2) {
            const uint32_t t = (root << 2) | 1;
            rem = (rem << 2) | ((hi >> sh) & 3);
            root <<= 1;
            if (rem >= t) {
                rem -= t;
                root |= 1;
            }
        }
    }
    for (int sh = 30; sh >= 0; sh -= 2) {
        const uint32_t t = (root << 2) | 1;
        rem = (rem << 2) | ((lo >> sh) & 3);
        root <<= 1;
        if (rem >= t) {
            rem -= t;
            root |= 1;
        }
    }
    return root;
}

/* floor(2^40 / den) for 2^9 < den < 2^24 (the result fits 31 bits), from two 32-bit divisions */
static inline int32_t recip40(uint32_t den)
{
    uint32_t q0 = 0xffffffffu / den, r0 = 0xffffffffu - q0 * den + 1;      /* 2^32 = q0 den + r0, r0 <= den */

    if (r0 == den) {
        q0 += 1;
        r0 = 0;
    }
    return (int32_t)((q0 << 8) + (r0 << 8) / den);                         /* r0 < 2^24: r0 << 8 fits */
}

void kv_fe_features(kv_fe_t *fe, int16_t *feat)
{
    static const uint8_t edges[4] = { 0, 1, 19, 20 };
    int32_t s1;
    uint64_t s2u;

    for (int e = 0; e < 4; e++) {
        fe->eexp[e] = (uint8_t)analyse(fe, edges[e], fe->emel[e], fe->ecross[e]);
    }

    /* mean and standard deviation of the 3201 pre-emphasised samples (Q4), from the running sums */
    kv_hist_stats(&fe->h, &s1, &s2u);
    const int64_t s2 = (int64_t)s2u;
    const int n = KV_WIN + 1;
    /* the mean in Q4 * 2^16, kept in a 32-bit variable: the products with it below are 32 x 32 -> 64 bits */
    const uint64_t mu_abs = (((uint64_t)(s1 < 0 ? -(int64_t)s1 : s1) << 16) + n / 2) / n;
    const uint32_t mu_mag = mu_abs > ((uint32_t)1 << 30) ? (uint32_t)1 << 30 : (uint32_t)mu_abs;
    const int32_t mu32 = s1 < 0 ? -(int32_t)mu_mag : (int32_t)mu_mag;
    const uint64_t var = (uint64_t)(s2 - (int64_t)((uint64_t)((int64_t)s1 * s1) / n)) / (n - 1);     /* below 2^40 */
    /* the floor under the logarithm, 1e-5 * (std + 1e-5)^2 in the unit of the mel power, times 2^32 */
    const uint64_t std = (uint64_t)isqrt64(var << 16) + KV_STD_EPS_Q12;                             /* Q12 */
    const uint64_t p = std * std;                                                                   /* below 2^58 */
    const uint64_t floor32 = (((p >> 32) * KV_FLOOR_K) << 16) + (((p & 0xffffffffu) * KV_FLOOR_K) >> 16);
    /* the largest exponent at which the mean still fits: |mu << e_mu| <= 2^30 */
    int e_mu = KV_EXP_MAX;
    if (mu_mag) {
        e_mu = 29 - msb32(mu_mag);
        e_mu = e_mu < 0 ? 0 : e_mu > KV_EXP_MAX ? KV_EXP_MAX : e_mu;
    }
    uint32_t have = 0;                                   /* exponents for which fe->quad is filled */

    /*
     * The model computes, per band and frame, log2(max(max(mel - lin + quad, 0) + floor, 1)) - 2 e with lin the term
     * in mu and quad the term in mu^2 of the mean removal, all in the scale 2^2e of the frame.  The clamps fold into
     * one: log2(max(mel - lin + (quad + floor), max(floor, 1))), and quad + floor depends on band and exponent only.
     */
    for (int k = 0; k < KV_NFRAMES; k++) {
        const int row = (fe->base + k - 2 + KV_INTERIOR) % KV_INTERIOR;
        const int64_t *mel = k < 2 ? fe->emel[k] : k > 18 ? fe->emel[k - 17] : fe->mel[row];
        const kv_w64_t *cross = (const kv_w64_t *)(k < 2 ? fe->ecross[k] : k > 18 ? fe->ecross[k - 17] : fe->cross[row]);
        const int e = k < 2 ? fe->eexp[k] : k > 18 ? fe->eexp[k - 17] : fe->exp[row];
        const int ed = e < e_mu ? e : e_mu;              /* exponent of the bands that the mean reaches */
        int32_t *lg = fe->lg[k];
        int b = 0;

        const int64_t floor_d = (int64_t)(floor32 >> (32 - 2 * ed));
        const int64_t low = floor_d > 1 ? floor_d : 1;
        const int32_t mu_e = mu32 * (1 << ed);
        int64_t *quad = fe->quad[ed];
        if (!((have >> ed) & 1)) {
            const int64_t mm = (int64_t)mu_e * mu_e;
            const int32_t mm_hi = (int32_t)(mm >> 32);
            const uint32_t mm_lo = (uint32_t)mm;
            for (int i = 0; i < KV_DC_BANDS; i++) {
                quad[i] = (((int64_t)mm_hi * kv_dc_d[i]) >> 8) + (int64_t)(((uint64_t)mm_lo * (uint32_t)kv_dc_d[i]) >> 40)
                          + floor_d;
            }
            have |= (uint32_t)1 << ed;
        }
        const int32_t off_d = (int32_t)(2 * ed) << 10;
        if (e == ed) {
            for (; b < KV_DC_BANDS; b++) {
                /* lin = (mu * cross) >> 32 from the signed high and the unsigned low word of cross */
                const int64_t lin = (int64_t)mu_e * cross[b].w.hi + mulhsu(mu_e, cross[b].w.lo);
                int64_t v = mel[b] - lin + quad[b];
                if (v < low) {
                    v = low;
                }
                lg[b] = (int32_t)log2_q10((uint32_t)((uint64_t)v >> 32), (uint32_t)v) - off_d;
            }
        } else {
            /* a frame far below the mean of its window: brought down to the exponent that the mean allows */
            const int sh = e - ed;
            for (; b < KV_DC_BANDS; b++) {
                kv_w64_t c;
                c.v = cross[b].v >> sh;
                const int64_t lin = (int64_t)mu_e * c.w.hi + mulhsu(mu_e, c.w.lo);
                int64_t v = (mel[b] >> (2 * sh)) - lin + quad[b];
                if (v < low) {
                    v = low;
                }
                lg[b] = (int32_t)log2_q10((uint32_t)((uint64_t)v >> 32), (uint32_t)v) - off_d;
            }
        }
        const int64_t floor_e = (int64_t)(floor32 >> (32 - 2 * e));
        const int32_t off_e = (int32_t)(2 * e) << 10;
        for (; b < KV_NMEL; b++) {
            int64_t v = mel[b] + floor_e;
            if (v < 1) {
                v = 1;
            }
            lg[b] = (int32_t)log2_q10((uint32_t)((uint64_t)v >> 32), (uint32_t)v) - off_e;
        }
    }

    /*
     * Every band: zero mean and unit standard deviation (n - 1 in the divisor) over the 21 frames.
     * With l the 21 logarithms of a band and s their sum, the model works on d = 21 l - s:
     *     feature = (d * rec + 2^23) >> 24,   rec = floor(2^40 / den),   den = isqrt((sum d^2 * KV_NORM_K) >> 8) + eps.
     * sum d^2 = 441 sum l^2 - 21 s^2 exactly, so the d need not be stored.  |l| < 2^17, so |d| < 2^22.
     */
    for (int b = 0; b < KV_NMEL; b++) {
        const int32_t *l = &fe->lg[0][b];
        int32_t s = 0;
        uint64_t q = 0;
        for (int k = 0; k < KV_NFRAMES; k++) {
            const int32_t v = l[k * KV_NMEL];
            s += v;
            q += (uint64_t)((int64_t)v * v);
        }
        const uint64_t vs = 441 * q - 21 * (uint64_t)((int64_t)s * s);
        const uint64_t x = (vs * KV_NORM_K) >> 8;        /* below 2^52 */
        const uint32_t den = isqrt52((uint32_t)(x >> 32), (uint32_t)x) + KV_NORM_EPS;
        int16_t *out = feat + b;

        if (den > 512 && den < (1u << 24)) {
            const int32_t rec = recip40(den);
            for (int k = 0; k < KV_NFRAMES; k++) {
                const int32_t d = KV_NFRAMES * l[k * KV_NMEL] - s;
                out[k * KV_NMEL] = (int16_t)(((int64_t)d * rec + (1 << 23)) >> 24);
            }
        } else {
            /* a band that hardly moves (rec needs more than 31 bits), or an enormous spread: the long way */
            const int64_t rec = (int64_t)(((uint64_t)1 << 40) / den);
            for (int k = 0; k < KV_NFRAMES; k++) {
                const int64_t d = KV_NFRAMES * l[k * KV_NMEL] - s;
                out[k * KV_NMEL] = (int16_t)((d * rec + (1 << 23)) >> 24);
            }
        }
    }
}

#endif /* !KV_FLOAT_FE */
