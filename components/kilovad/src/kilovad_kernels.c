/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_kernels.c -- portable C versions of the two network kernels, the choice between them and the vector
 * versions (ESP32-S3: kilovad_kernels_s3.S, ESP32-P4: kilovad_kernels_p4.S), and the self-test that compares the
 * two.
 */
#include <string.h>

#include "kilovad_priv.h"
#include "kilovad_port.h"

static inline int16_t clamp16(int64_t v)
{
    if (v > 32767) {
        return 32767;
    }
    if (v < -32768) {
        return -32768;
    }
    return (int16_t)v;
}

/*
 * A sum of products of 16-bit values needs more than 32 bits (64 products below 2^30), and a 64-bit accumulator
 * costs a 32-bit CPU four extra instructions per product.  The C kernels keep two 32-bit sums instead: s, the sum
 * of the products modulo 2^32, and h, the sum of their upper halves (p >> 16, at most 2^14 each).  The lower halves
 * add up to less than 2^32 for up to 65536 products, so their sum is (s - (h << 16)) modulo 2^32 exactly, and the
 * full sum is h * 2^16 plus that.  The result is the exact sum, as in the vector kernels.
 *
 * Two more things keep the C kernels short without changing a bit of the result.  The channel counts of the
 * network are not multiples of eight, and the padding lanes have zero weights: with the channel count in cfg the
 * kernels leave them out.  And a 1x1 convolution can compute its outputs in pairs (KILOVAD_PW_PAIRS below).
 */
#define KV_MAC(x_, w_)                                                  \
    do {                                                                \
        const int32_t p_ = (int32_t)(x_) * (w_);                        \
        s += (uint32_t)p_;                                              \
        h += p_ >> 16;                                                  \
    } while (0)

static inline int64_t kv_sum(uint32_t s, int32_t h)
{
    return (int64_t)h * 65536 + (uint32_t)(s - ((uint32_t)h << 16));
}

/*
 * The outputs of a 1x1 convolution in pairs: an input value is loaded once for two products.  It pays where the
 * registers suffice for two sums at once (RISC-V: 4.9 % of the network on top of leaving the padding out) and
 * costs where they do not (Xtensa: 4 % more instructions, measured), hence the default.
 */
#ifndef KILOVAD_PW_PAIRS
#ifdef __XTENSA__
#define KILOVAD_PW_PAIRS 0
#else
#define KILOVAD_PW_PAIRS 1
#endif
#endif

static inline int16_t kv_pw_out(int64_t acc, int shift, int relu)
{
    const int16_t v = clamp16(acc >> shift);

    return (relu && v < 0) ? 0 : v;
}

#define KV_MAC2(i_)                                                     \
    do {                                                                \
        const int32_t x_ = x[i_];                                       \
        const int32_t p0_ = x_ * w[i_];                                 \
        const int32_t p1_ = x_ * w1[i_];                                \
        s0 += (uint32_t)p0_;                                            \
        h0 += p0_ >> 16;                                                \
        s1 += (uint32_t)p1_;                                            \
        h1 += p1_ >> 16;                                                \
    } while (0)

void kv_pw_frame_c(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg)
{
    const int shift = cfg & 0xff;
    const int relu = (cfg >> 8) & 1;
    const int n = ((cfg >> 16) & 0xff) * 8;                 /* lanes of a weight row */
    const int n_in = (cfg >> 24) ? (int)(cfg >> 24) : n;    /* lanes that can be other than zero */

#if KILOVAD_PW_PAIRS
    for (int o = 0; o < n_out; o += 2, w += 2 * n) {
        /* the last of an odd number of outputs is computed twice, which is shorter than a loop of its own */
        const int two = n_out - o > 1;
        const int16_t *w1 = two ? w + n : w;
        uint32_t s0 = 0, s1 = 0;
        int32_t h0 = 0, h1 = 0;
        int i = 0;
        for (; i + 4 <= n_in; i += 4) {
            KV_MAC2(i);
            KV_MAC2(i + 1);
            KV_MAC2(i + 2);
            KV_MAC2(i + 3);
        }
        for (; i < n_in; i++) {
            KV_MAC2(i);
        }
        out[o] = kv_pw_out(bias[o] + kv_sum(s0, h0), shift, relu);
        if (two) {
            out[o + 1] = kv_pw_out(bias[o + 1] + kv_sum(s1, h1), shift, relu);
        }
    }
#else
    for (int o = 0; o < n_out; o++, w += n) {
        uint32_t s = 0;
        int32_t h = 0;
        int i = 0;
        for (; i + 4 <= n_in; i += 4) {
            KV_MAC(x[i], w[i]);
            KV_MAC(x[i + 1], w[i + 1]);
            KV_MAC(x[i + 2], w[i + 2]);
            KV_MAC(x[i + 3], w[i + 3]);
        }
        for (; i < n_in; i++) {
            KV_MAC(x[i], w[i]);
        }
        out[o] = kv_pw_out(bias[o] + kv_sum(s, h), shift, relu);
    }
#endif
}

void kv_dw_frame_c(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg)
{
    const int shift = cfg & 0xff;
    const int lanes = ((cfg >> 8) & 0xff) * 8;
    const int n_ch = ((cfg >> 16) & 0xff) ? (int)((cfg >> 16) & 0xff) : lanes;

    for (int c = n_ch; c < lanes; c++) {                    /* padding lanes: zero weights give zero */
        out[c] = 0;
    }
    for (int c = 0; c < n_ch; c++) {
        const int16_t *xp = x + c;
        const int16_t *wp = w + c;
        uint32_t s = 0;
        int32_t h = 0;
        for (int k = 0; k < n_taps; k++) {
            KV_MAC(*xp, *wp);
            xp = (const int16_t *)((const char *)xp + x_step);
            wp += lanes;
        }
        out[c] = clamp16(kv_sum(s, h) >> shift);
    }
}

static const kv_kernels_t s_c_kernels = { kv_pw_frame_c, kv_dw_frame_c, "C" };

#if defined(CONFIG_KILOVAD_USE_PIE) && defined(CONFIG_IDF_TARGET_ESP32S3)
#define KV_PW_ACCEL kv_pw_frame_s3
#define KV_DW_ACCEL kv_dw_frame_s3
#define KV_ACCEL_NAME "ESP32-S3 PIE"
#elif defined(CONFIG_KILOVAD_USE_PIE) && defined(CONFIG_IDF_TARGET_ESP32P4)
#define KV_PW_ACCEL kv_pw_frame_p4
#define KV_DW_ACCEL kv_dw_frame_p4
#define KV_ACCEL_NAME "ESP32-P4 PIE"
#endif

#ifdef KV_PW_ACCEL

static const kv_kernels_t s_accel_kernels = { KV_PW_ACCEL, KV_DW_ACCEL, KV_ACCEL_NAME };

static uint32_t lcg(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

int kv_kernels_selftest(void)
{
    enum { NX = 1024, NW = 18 * 64, NO = 24 };
    struct work {
        int16_t x[NX] KV_ALIGN;
        int16_t w[NW] KV_ALIGN;
        int16_t o[2 * NO] KV_ALIGN;     /* the outputs of the two implementations, one after the other */
        int64_t bias[18];
    } *m = kv_alloc(sizeof(struct work));
    uint32_t seed = 0x4b56u;
    int bad = 0;

    if (m == NULL) {
        return -1;
    }
    int16_t *x = m->x, *w = m->w, *o1 = m->o, *o2 = m->o + NO;
    int64_t *bias = m->bias;

    for (int round = 0; round < 64; round++) {
        /* the first rounds use full-scale values to reach the saturation paths */
        const int mask = round < 8 ? 0xffff : (0xffff >> (round & 7));
        for (int i = 0; i < NX; i++) {
            x[i] = (int16_t)((int)(lcg(&seed) & mask) - (mask >> 1) - 1);
        }
        for (int i = 0; i < NW; i++) {
            w[i] = (int16_t)((int)(lcg(&seed) & mask) - (mask >> 1) - 1);
        }
        if (round == 1) {                                   /* everything at the same extreme */
            for (int i = 0; i < NX; i++) {
                x[i] = -32768;
            }
            for (int i = 0; i < NW; i++) {
                w[i] = -32768;
            }
        }
        for (int i = 0; i < 18; i++) {
            const int32_t r = (int32_t)(lcg(&seed) << 8) >> 1;      /* |r| < 2^30 */
            bias[i] = (int64_t)r * (round & 3 ? 1 : 64);
        }
        const int n_vec = 1 + round % 8;
        const int n_out = 1 + round % 18;
        const int shift = round < 8 ? round * 4 : 8 + round % 12;
        const int n_grp = 1 + round % 3;                    /* 8, 16 or 24 channel lanes */
        const int taps = 1 + round % 21;
        const int step = n_grp * 16 * (1 + (round & 1));    /* with and without dilation; 21 * 96 bytes fit x */

        /* The second pass puts a channel count into cfg and zeros into the weights of the lanes from it on: the C
           kernels then leave these lanes out, the vector kernels compute them.  The outputs are preset, so a lane
           that a kernel should write and does not shows up. */
        for (int pass = 0; pass < 2; pass++) {
            uint32_t pcfg = (uint32_t)shift | (uint32_t)(round & 1) << 8 | (uint32_t)n_vec << 16;
            uint32_t dcfg = (uint32_t)shift | (uint32_t)n_grp << 8;

            if (pass) {
                const int n_in = 1 + (int)(lcg(&seed) % (uint32_t)(n_vec * 8));
                for (int i = 0; i < NW; i++) {
                    if (i % (n_vec * 8) >= n_in) {
                        w[i] = 0;
                    }
                }
                pcfg |= (uint32_t)n_in << 24;
            }
            memset(o1, 0x55, 2 * NO * sizeof(int16_t));
            kv_pw_frame_c(x, w, bias, o1, n_out, pcfg);
            KV_PW_ACCEL(x, w, bias, o2, n_out, pcfg);
            bad += memcmp(o1, o2, NO * sizeof(int16_t)) != 0;

            if (pass) {
                const int n_ch = 1 + (int)(lcg(&seed) % (uint32_t)(n_grp * 8));
                for (int i = 0; i < NW; i++) {
                    if (i % (n_grp * 8) >= n_ch) {
                        w[i] = 0;
                    }
                }
                dcfg |= (uint32_t)n_ch << 16;
            }
            memset(o1, 0x55, 2 * NO * sizeof(int16_t));
            kv_dw_frame_c(x, w, o1, taps, step, dcfg);
            KV_DW_ACCEL(x, w, o2, taps, step, dcfg);
            bad += memcmp(o1, o2, NO * sizeof(int16_t)) != 0;
        }
    }
    kv_free(m);
    return bad;
}

static int s_accel = -1;                /* -1: not decided yet, 0: C kernels, 1: accelerated kernels */

int kv_kernels_use_accel(int enable)
{
    s_accel = enable && kv_kernels_selftest() == 0;
    return s_accel;
}

const kv_kernels_t *kv_kernels(void)
{
    if (s_accel < 0) {
        /* Not locked: concurrent first calls compute the same value. */
        kv_kernels_use_accel(1);
    }
    return s_accel ? &s_accel_kernels : &s_c_kernels;
}

#else

int kv_kernels_selftest(void)
{
    return 0;
}

int kv_kernels_use_accel(int enable)
{
    (void)enable;
    return 0;
}

const kv_kernels_t *kv_kernels(void)
{
    return &s_c_kernels;
}

#endif
