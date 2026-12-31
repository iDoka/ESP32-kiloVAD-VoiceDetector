/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_priv.h -- internal declarations of the kiloVAD port.
 *
 * Number formats (they are the same in tools/kvq.py, the bit-true Python model):
 *   samples            int16
 *   pre-emphasised y   y = x[i-1] - 0.97 x[i]; Q4 for the statistics of the window (both front ends)
 *   frame samples      Q(4 + e), int32, below 2^20; e = 0..15 is the block exponent of the frame (integer front end)
 *   spectrum           2 X[k] in Q(4 + e), int32; twiddle factors Q30                  (integer front end)
 *   power              |2 X|^2 >> 10, i.e. in 2^-2e LSB^2 of the input samples, int64  (integer front end)
 *   mel power          2^-(12 + 2e) LSB^2, int64; cross term scaled by 2^e             (integer front end)
 *   spectrum to mel    float32, in LSB and LSB^2 of the input samples                  (float front end)
 *   log2               Q10, int32; in the integer front end of the mel power in 2^-12 LSB^2 (exponent taken off)
 *   feature            Q12, int16
 *   activations        int16, one power-of-two scale per tensor
 *   weights            int16, one power-of-two scale per layer
 *   score              logit difference speech - non-speech, Q16, int32
 *
 * The code relies on two properties of the compilers in use (GCC, Clang): `>>` on a negative signed integer is an
 * arithmetic shift, and int64_t arithmetic is available.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

/* Which front end is built: CONFIG_KILOVAD_FLOAT_FRONTEND in ESP-IDF, -DKILOVAD_FLOAT_FRONTEND=1 in a host build. */
#if defined(CONFIG_KILOVAD_FLOAT_FRONTEND) || defined(KILOVAD_FLOAT_FRONTEND)
#define KV_FLOAT_FE 1
#else
#define KV_FLOAT_FE 0
#endif

#define KV_FS 16000
#define KV_WIN 3200           /* samples in the 200 ms window */
#define KV_HOP 160            /* samples between frames */
#define KV_WLEN 400           /* samples in a frame */
#define KV_NFFT 512
#define KV_PADW 56            /* (KV_NFFT - KV_WLEN) / 2 */
#define KV_NBINS 257
#define KV_NMEL 64
#define KV_NFRAMES 21
#define KV_INTERIOR 17        /* frames 2..18 of a window do not touch its reflected edges */
#define KV_PRE_Q15 31785      /* 0.97 */
#define KV_FLOOR_K 687195     /* log floor = std_q4^2 * KV_FLOOR_K / 2^32 in 2^-12 LSB^2, see kvq.py */
#define KV_EXP_MAX 15         /* largest block exponent of a frame */
#define KV_NORM_EPS 5
#define KV_NORM_K 3277        /* 256 * 256 / 20 */
#define KV_ALIGN __attribute__((aligned(16)))

/* 1x1 convolution: n_out dot products over n_vec * 8 input lanes */
typedef struct {
    const int16_t *w;         /* [n_out][n_vec * 8], zero padded, 16-byte aligned */
    const int64_t *bias;      /* [n_out], input scale * weight scale, rounding constant included */
    uint8_t n_vec;
    uint8_t n_out;
    uint8_t shift;
    uint8_t relu;
    uint8_t n_in;             /* input channels: the lanes from n_in on are padding */
} kv_pw_t;

/* depthwise convolution along time */
typedef struct {
    const int16_t *w;         /* [taps][n_grp * 8], zero padded, 16-byte aligned */
    uint8_t n_grp;            /* channel lanes / 8 */
    uint8_t taps;
    uint8_t pad;
    uint8_t dil;
    uint8_t shift;
    uint8_t n_ch;             /* channels: the lanes from n_ch on are padding */
} kv_dw_t;

#include "kilovad_tables.h"

/*
 * The two kernels.  Every implementation has to give the same bits:
 *
 * pw: out[o] = clamp16((bias[o] + sum_i x[i] * w[o][i]) >> shift), then max(0, .) if relu;  i < n_vec * 8
 *     cfg = shift | relu << 8 | n_vec << 16 | n_in << 24
 * dw: out[c] = clamp16((sum_k x[k * x_step / 2 + c] * w[k * lanes + c]) >> shift);  c < lanes = n_grp * 8
 *     cfg = shift | n_grp << 8 | n_ch << 16, x_step is in bytes
 *
 * n_in and n_ch are hints: a caller that sets one of them promises that the weights of the lanes from that
 * number on are zero, and a kernel may then leave those lanes out (the C kernels do; the vector kernels take
 * whole vectors and do not look at the field).  0 means all lanes.
 *
 * The sums are exact (they fit the 40-bit accumulators of the ESP32-S3 and of the ESP32-P4 with room to spare: at
 * most 64 products below 2^30 each).  x, w and the dw output must be 16-byte aligned.
 */
typedef void (*kv_pw_fn)(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg);
typedef void (*kv_dw_fn)(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg);

void kv_pw_frame_c(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg);
void kv_dw_frame_c(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg);
void kv_pw_frame_s3(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg);
void kv_dw_frame_s3(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg);
void kv_pw_frame_p4(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg);
void kv_dw_frame_p4(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg);

typedef struct {
    kv_pw_fn pw;
    kv_dw_fn dw;
    const char *name;
} kv_kernels_t;

/* The kernels in use: the accelerated ones if they are compiled in and passed the self-test, else the C ones. */
const kv_kernels_t *kv_kernels(void);
/* 0 if the accelerated kernels give the same bits as the C ones on pseudo-random data (or are not compiled in). */
int kv_kernels_selftest(void);
/* Allow or forbid the accelerated kernels; returns 1 if they are in use afterwards. */
int kv_kernels_use_accel(int enable);

/* ---- history ------------------------------------------------------------------------------------------------ */
/*
 * The last 200 ms and two running sums over them.  The mean and the standard deviation of a window are taken over
 * its 3201 pre-emphasised samples; 3199 of those (y[1] .. y[3199], Q4) depend on a pair of neighbouring samples
 * only, not on where the window starts.  Their sum and their sum of squares are integers, so they can be carried
 * from window to window exactly.  The audio arrives in blocks of 160 samples and the window holds 20 of them: the
 * sums of every block are computed once, added when the block arrives and subtracted when it leaves.
 */
#define KV_BLOCKS (KV_WIN / KV_HOP)

typedef struct {
    int16_t hist[2 * KV_WIN];                     /* a ring that is stored twice, so the window is contiguous */
    int pos;                                      /* the window starts at hist[pos] */
    int oldest;                                   /* slot of the oldest block in the three rings below */
    int32_t in1[KV_BLOCKS];                       /* per block: sum of the 159 pairs inside it */
    uint64_t in2[KV_BLOCKS];                      /*            and of their squares */
    int32_t lead[KV_BLOCKS];                      /*            the pair that joins it to the block before */
    int32_t r1;                                   /* sum of y[1] .. y[3199] of the current window */
    uint64_t r2;                                  /* sum of their squares */
} kv_hist_t;

void kv_hist_reset(kv_hist_t *h);
/* Shift n new samples in; n is a multiple of 160, at most 3200. */
void kv_hist_push(kv_hist_t *h, const int16_t *samples, int n);
/* Sum and sum of squares of all 3201 pre-emphasised samples of the current window, Q4 and Q8. */
void kv_hist_stats(const kv_hist_t *h, int32_t *s1, uint64_t *s2);

static inline const int16_t *kv_hist_window(const kv_hist_t *h)
{
    return h->hist + h->pos;
}

/* ---- front end ---------------------------------------------------------------------------------------------- */
#if KV_FLOAT_FE

typedef struct {
    kv_hist_t h;
    int base;                                     /* row of the ring below that holds frame 2 */
    float mel[KV_INTERIOR][KV_NMEL];              /* cache: mel power of the frames 2..18 of the current window */
    float cross[KV_INTERIOR][KV_DC_BANDS];        /* cache: cross term with the spectrum of the window function */
    float emel[4][KV_NMEL];                       /* frames 0, 1, 19, 20: they depend on the window position */
    float ecross[4][KV_DC_BANDS];
    float fft[KV_NFFT] KV_ALIGN;                  /* padded frame, then its spectrum */
    float power[KV_NFFT / 2];
    float dcq[KV_DC_BINS];
    int32_t lg[KV_NFRAMES][KV_NMEL];
} kv_fe_t;

#else

typedef struct {
    kv_hist_t h;
    int base;                                     /* row of the ring below that holds frame 2 */
    int64_t mel[KV_INTERIOR][KV_NMEL];            /* cache: mel power of the frames 2..18 of the current window */
    int64_t cross[KV_INTERIOR][KV_DC_BANDS];      /* cache: cross term with the spectrum of the window function */
    int64_t emel[4][KV_NMEL];                     /* frames 0, 1, 19, 20: they depend on the window position */
    int64_t ecross[4][KV_DC_BANDS];
    uint8_t exp[KV_INTERIOR];                     /* block exponent of every cached frame: mel is scaled by 2^2e, */
    uint8_t eexp[4];                              /* the cross term by 2^e */
    int64_t power[KV_NBINS];
    int64_t dcq[KV_DC_BINS];
    int64_t quad[KV_EXP_MAX + 1][KV_DC_BANDS];    /* per decision: mean^2 term plus floor, per exponent in use */
    int32_t re[KV_NFFT / 2], im[KV_NFFT / 2];
    int32_t y[KV_WLEN];                           /* the pre-emphasised samples of a frame, Q15 */
    int32_t lg[KV_NFRAMES][KV_NMEL];
} kv_fe_t;

#endif

#if KV_FLOAT_FE
/* The transform of the float front end alone, for the tests: 256 complex points in place; point i of the result
   is left at position kv_fft_rev[i]. */
void kv_fe_fft(float *data);
#endif

/* Prepare what the front end needs outside the detector object; 0 on success. */
int kv_fe_init(void);
/* Name of the front end in use. */
const char *kv_fe_name(void);
/* Shift `n` new samples (a multiple of 160, at most 3200) into the history and bring the frame cache up to date. */
void kv_fe_push(kv_fe_t *fe, const int16_t *samples, int n);
/* Forget the audio seen so far. */
void kv_fe_reset(kv_fe_t *fe);
/* Features of the current window: feat[21][64], Q12. */
void kv_fe_features(kv_fe_t *fe, int16_t *feat);

/* ---- network ------------------------------------------------------------------------------------------------ */
typedef struct {
    int16_t a[KV_NFRAMES * 24] KV_ALIGN;
    int16_t b[KV_NFRAMES * 24] KV_ALIGN;
    int16_t keep[KV_NFRAMES * 8] KV_ALIGN;
} kv_net_t;

/* feat[21][64] Q12, 16-byte aligned -> score Q16 */
int32_t kv_net_forward(kv_net_t *net, const kv_kernels_t *k, const int16_t *feat);
