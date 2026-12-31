/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_frontend_f.c -- samples to normalised log-mel features, with a float spectrum.
 *
 * The same front end as kilovad_frontend.c (read the comment at the top of that file for the three rearrangements
 * that make it cheap for a stream), with single-precision arithmetic from the window to the mel power:
 *
 *  - Window.  The pre-emphasis and the conversion to float are folded into the multiplication by the Hann window.
 *
 *  - Transform.  The 512 real samples of the padded frame are taken as 256 complex ones and go through the radix-4
 *    FFT of esp-dsp (assembly on the ESP32-S3 and the ESP32-P4).  The step from that transform to the spectrum of
 *    the real frame is the arithmetic of dsps_cplx2real_fc32() of esp-dsp (https://github.com/espressif/esp-dsp,
 *    Copyright Espressif Systems (Shanghai), Apache License 2.0), written out here so that the power and the cross
 *    term are computed in the same pass and nothing is stored in between.  The same pass undoes the digit-reversed
 *    order of the FFT output by reading through an index table: dsps_bit_rev4r_fc32() would be a pass of its own
 *    and would link the reversal tables of every FFT size of the library (10.6 KB).  The table of the transform
 *    is a constant of this component (kv_fft_w): the values do not depend on the cosf() of the C library in use,
 *    and the table that the application may have set up in esp-dsp is left alone.
 *
 *  - Mel.  Between two neighbouring centre frequencies only two triangles are non-zero, and they add up to one:
 *    one multiplication per bin serves both bands.
 *
 *  - Statistics.  Mean and standard deviation of the window come from exact integer running sums (kv_hist_t).
 *
 *  - Logarithm.  Exponent and the top eight mantissa bits of the float are taken straight from its bits; the table
 *    is the one of the integer front end.
 *
 *  - Normalisation.  1 / (std + eps) of a band is found with a fixed number of Newton iterations (three for the
 *    reciprocal square root, three for the reciprocal): no library call, no division, the same bits everywhere.
 *
 * Apart from the FFT kernel, every operation below is one IEEE single-precision operation in a fixed order; the
 * file is compiled with floating-point contraction off, and tools/kvq.py repeats the operations one by one.  A
 * host build with the C version of the FFT kernel therefore gives the scores of the model exactly.  The assembly
 * kernels use fused multiply-add instructions; their output differs in the last bits.
 */
#include <string.h>

#include "kilovad_priv.h"

#if KV_FLOAT_FE

#include "dsps_fft4r.h"

#if defined(dsps_fft4r_fc32_aes3_enabled) && (dsps_fft4r_fc32_aes3_enabled == 1)
#define KV_FFT_KERNEL "esp-dsp radix-4, ESP32-S3 assembly"
#define KV_FFT_RUN(d, w) dsps_fft4r_fc32_aes3_((d), KV_NFFT / 2, (w), KV_NFFT)
#elif defined(dsps_fft4r_fc32_arp4_enabled) && (dsps_fft4r_fc32_arp4_enabled == 1)
#define KV_FFT_KERNEL "esp-dsp radix-4, ESP32-P4 assembly"
#define KV_FFT_RUN(d, w) dsps_fft4r_fc32_arp4_((d), KV_NFFT / 2, (w), 2)          /* last argument: table step */
#elif defined(dsps_fft4r_fc32_ae32_enabled) && (dsps_fft4r_fc32_ae32_enabled == 1)
#define KV_FFT_KERNEL "esp-dsp radix-4, ESP32 assembly"
#define KV_FFT_RUN(d, w) dsps_fft4r_fc32_ae32_((d), KV_NFFT / 2, (w), KV_NFFT)
#else
#define KV_FFT_KERNEL "esp-dsp radix-4, C"
#define KV_FFT_RUN(d, w) dsps_fft4r_fc32_ansi_((d), KV_NFFT / 2, (w), KV_NFFT)
#define KV_FFT_NEEDS_INIT 1               /* the C kernel refuses to run before dsps_fft4r_init_fc32() */
#endif

int kv_fe_init(void)
{
#ifdef KV_FFT_NEEDS_INIT
    /* Sets the "initialised" flag of the library.  If the application has done it already, this changes nothing;
       otherwise the library allocates its own table for 256 points, which this component does not use. */
    if (dsps_fft4r_init_fc32(NULL, KV_NFFT / 2) != ESP_OK) {
        return -1;
    }
#endif
    return 0;
}

const char *kv_fe_name(void)
{
    return "float, " KV_FFT_KERNEL;
}

void kv_fe_fft(float *data)
{
    KV_FFT_RUN(data, (float *)(uintptr_t)kv_fft_w);      /* the library only reads the table */
}

/* count samples of a frame from the samples p[-1], p[0], p[1], ... : v = (x[i-1] - 0.97 x[i]) h.
   Four at a time: the compilers in use do not unroll this themselves, and the pointer updates are a third of it. */
static inline void win_up(float *v, const float *h, const int16_t *p, int count)
{
    float prev = (float)p[-1];
    int j = 0;

    for (; j + 4 <= count; j += 4) {
        const float c0 = (float)p[j], c1 = (float)p[j + 1], c2 = (float)p[j + 2], c3 = (float)p[j + 3];
        v[j] = (prev - c0 * KV_PRE_F) * h[j];
        v[j + 1] = (c0 - c1 * KV_PRE_F) * h[j + 1];
        v[j + 2] = (c1 - c2 * KV_PRE_F) * h[j + 2];
        v[j + 3] = (c2 - c3 * KV_PRE_F) * h[j + 3];
        prev = c3;
    }
    for (; j < count; j++) {
        const float cur = (float)p[j];
        v[j] = (prev - cur * KV_PRE_F) * h[j];
        prev = cur;
    }
}

/* the same for a mirrored stretch: the pairs (p[-1], p[0]), (p[-2], p[-1]), ... */
static inline void win_down(float *v, const float *h, const int16_t *p, int count)
{
    float cur = (float)p[0];

    for (int j = 0; j < count; j++) {
        const float prev = (float)p[-j - 1];
        v[j] = (prev - cur * KV_PRE_F) * h[j];
        cur = prev;
    }
}

/*
 * Weighted sums of the bins p over the first n mel triangles.  kv_melf_seg[s] bins lie between the centre
 * frequencies s - 1 and s; there a bin belongs to the rising slope of band s with the weight kv_melf_up and to the
 * falling slope of band s - 1 with one minus that weight.
 */
static inline void mel_bands(const float *p, float *out, int n, float scale)
{
    const float *w = kv_melf_up;
    const float *end = p + kv_melf_seg[0];
    float lo, hi = 0.0f;

    do {                                                 /* every stretch holds at least one bin */
        hi += *p++ * *w++;
    } while (p != end);
    for (int s = 1; s <= n; s++) {
        end = p + kv_melf_seg[s];
        lo = hi;
        hi = 0.0f;
        do {
            const float v = *p++;
            const float t = v * *w++;
            hi += t;
            lo += v - t;
        } while (p != end);
        out[s - 1] = lo * scale;
    }
}

/* frame k of the window x, windowed and padded to 512 points; reflected at the window ends */
static void frame_fill(const int16_t *x, int k, float *out)
{
    const int first = k * KV_HOP - KV_WLEN / 2;          /* index of the first sample in the pre-emphasised window */
    float *v = out + KV_PADW;
    const float *h = kv_hann_f;

    memset(out, 0, KV_PADW * sizeof(float));
    memset(out + KV_PADW + KV_WLEN, 0, KV_PADW * sizeof(float));
    if (first < 1) {                                     /* frames 0 and 1: mirrored about sample 0 */
        const int m = -first;
        win_down(v, h, x + m, m);                        /* samples m .. 1 */
        v[m] = (0.0f - (float)x[0] * KV_PRE_F) * h[m];   /* sample 0 has no predecessor */
        win_up(v + m + 1, h + m + 1, x + 1, KV_WLEN - m - 1);
    } else if (first + KV_WLEN - 1 >= KV_WIN) {          /* frames 19 and 20: mirrored about sample 3200 */
        const int m = KV_WIN - first;
        win_up(v, h, x + first, m);                      /* samples first .. 3199 */
        v[m] = (float)x[KV_WIN - 1] * h[m];              /* sample 3200 has no successor */
        win_down(v + m + 1, h + m + 1, x + KV_WIN - 1, KV_WLEN - m - 1);
    } else {
        win_up(v, h, x + first, KV_WLEN);
    }
}

/* frame k of the current window -> mel power and cross term */
static void analyse(kv_fe_t *fe, int k, float *mel, float *cross)
{
    float *d = fe->fft, *p = fe->power, *q = fe->dcq;

    frame_fill(kv_hist_window(&fe->h), k, d);
    kv_fe_fft(d);

    /*
     * d holds Z[0..255], the transform of z[n] = v[2n] + j v[2n+1], with Z[i] at position kv_fft_rev[i].  The
     * spectrum of the real frame follows as in dsps_cplx2real_fc32():
     *     2 X[i]       = (Z[i] + conj(Z[256-i])) - j e^(-j 2 pi i / 512) (Z[i] - conj(Z[256-i]))
     *     2 X[256 - i] = conj of the same with the sign of the second term changed.
     * The factor 2 stays in: the mel power is divided by 4 instead, and the table kv_dcf_w holds half the spectrum
     * of the window function.  Bin 256 carries no mel weight and is not computed.
     */
#define KV_PAIR(i)                                                                              \
    const float *zp = d + 2 * kv_fft_rev[i], *zn = d + 2 * kv_fft_rev[KV_NFFT / 2 - (i)];       \
    const float pr = zp[0], pi = zp[1], nr = zn[0], ni = zn[1];                                 \
    const float f1r = pr + nr, f1i = pi - ni, f2r = pr - nr, f2i = pi + ni;                     \
    const float c = kv_fft_w[2 * (i)], s = kv_fft_w[2 * (i) + 1];                               \
    const float u = c * f2i - s * f2r, w = c * f2r + s * f2i;                                   \
    const float br = f1r - u, bi = f1i + w;                 /* bin 256 - i, conjugated */       \
    p[KV_NFFT / 2 - (i)] = br * br + bi * bi
    {
        const float x0 = 2.0f * (d[0] + d[1]);
        p[0] = x0 * x0;
        q[0] = x0 * kv_dcf_w[0][0];
    }
    for (int i = 1; i < KV_DC_BINS; i++) {
        KV_PAIR(i);
        const float ar = f1r + u, ai = f1i - w;             /* bin i */
        p[i] = ar * ar + ai * ai;
        q[i] = ar * kv_dcf_w[i][0] + ai * kv_dcf_w[i][1];
    }
    for (int i = KV_DC_BINS; i < KV_NFFT / 4; i++) {
        KV_PAIR(i);
        const float ar = f1r + u, ai = f1i - w;
        p[i] = ar * ar + ai * ai;
    }
    {
        KV_PAIR(KV_NFFT / 4);
    }
#undef KV_PAIR

    mel_bands(p, mel, KV_NMEL, 0.25f);
    mel_bands(q, cross, KV_DC_BANDS, 1.0f);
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
        analyse(fe, r + 2, fe->mel[row], fe->cross[row]);
    }
}

void kv_fe_reset(kv_fe_t *fe)
{
    kv_hist_reset(&fe->h);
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

/* the bits of a float and back; a union, because ESP-IDF builds turn memcpy() into a real call */
typedef union {
    float f;
    uint32_t u;
} kv_bits_t;

static inline uint32_t f2u(float v)
{
    const kv_bits_t b = { .f = v };

    return b.u;
}

static inline float u2f(uint32_t u)
{
    const kv_bits_t b = { .u = u };

    return b.f;
}

/* log2 of a positive normal float in Q10, plus 127: the exponent field as it is and a table over the top eight
   bits of the mantissa.  The offset is the same for every value and drops out in the normalisation. */
static inline int32_t log2_q10(float v)
{
    const uint32_t u = f2u(v);

    return (int32_t)((u >> 23) << 10) + kv_log_lut[(u >> 15) & 255];
}

void kv_fe_features(kv_fe_t *fe, int16_t *feat)
{
    static const uint8_t edges[4] = { 0, 1, 19, 20 };
    int32_t s1;
    uint64_t s2;

    for (int e = 0; e < 4; e++) {
        analyse(fe, edges[e], fe->emel[e], fe->ecross[e]);
    }

    /* mean (in LSB) and standard deviation (Q12) of the 3201 pre-emphasised samples, from the running sums */
    kv_hist_stats(&fe->h, &s1, &s2);
    const uint32_t n = KV_WIN + 1;
    const uint64_t var = (s2 - (uint64_t)((int64_t)s1 * s1) / n) / (n - 1);          /* Q8, below 2^41 */
    const float mu = (float)s1 * KV_MU_F;
    const float sd = (float)(int32_t)(isqrt64(var << 16) + KV_STD_EPS_Q12);
    const float floor_f = (sd * sd) * KV_FLOOR_F;        /* 1e-5 (std + 1e-5)^2 in LSB^2: never below 1e-6 */
    const float mu2 = mu + mu, mm = mu * mu;
    int32_t sum[KV_NMEL] = { 0 };

    for (int k = 0; k < KV_NFRAMES; k++) {
        const int row = (fe->base + k - 2 + KV_INTERIOR) % KV_INTERIOR;
        const float *mel = k < 2 ? fe->emel[k] : k > 18 ? fe->emel[k - 17] : fe->mel[row];
        const float *cross = k < 2 ? fe->ecross[k] : k > 18 ? fe->ecross[k - 17] : fe->cross[row];
        int32_t *lg = fe->lg[k];
        int b = 0;

        for (; b < KV_DC_BANDS; b++) {                   /* the bands that the mean of the window reaches */
            float v = (mel[b] - mu2 * cross[b]) + mm * kv_dcf_d[b];
            if (!(v > 0.0f)) {
                v = 0.0f;
            }
            const int32_t l = log2_q10(v + floor_f);
            lg[b] = l;
            sum[b] += l;
        }
        for (; b < KV_NMEL; b++) {
            const int32_t l = log2_q10(mel[b] + floor_f);
            lg[b] = l;
            sum[b] += l;
        }
    }

    /* every band: zero mean and unit standard deviation (n - 1 in the divisor) over the 21 frames */
    for (int b = 0; b < KV_NMEL; b++) {
        float d[KV_NFRAMES];
        float vs = 0.0f;
        for (int k = 0; k < KV_NFRAMES; k++) {
            d[k] = (float)(KV_NFRAMES * fe->lg[k][b] - sum[b]);
            vs += d[k] * d[k];
        }
        float g = 0.0f;
        if (vs != 0.0f) {
            const float qv = vs * KV_NORM_Q_F;           /* variance of 21 lg */
            const float half = 0.5f * qv;
            float y = u2f(KV_RSQRT_MAGIC - (f2u(qv) >> 1));
            for (int it = 0; it < 3; it++) {             /* y -> 1 / sqrt(qv) */
                y = y * (1.5f - (half * y) * y);
            }
            const float den = qv * y + KV_NORM_EPS_F;    /* std + eps */
            for (int it = 0; it < 3; it++) {             /* y -> 1 / den */
                y = y * (2.0f - den * y);
            }
            g = y * 4096.0f;
        }
        for (int k = 0; k < KV_NFRAMES; k++) {
            /* round half up: the offset keeps the operand of the conversion positive (|d g| stays below 2^15) */
            feat[k * KV_NMEL + b] = (int16_t)((int32_t)(d[k] * g + 32768.5f) - 32768);
        }
    }
}

#endif /* KV_FLOAT_FE */
