/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_net.c -- the kiloVAD 2.1k network on 16-bit activations and weights.
 *
 * Tensors are stored frame after frame, each frame a row of channel lanes padded to a multiple of 8 (one or more
 * 128-bit vectors).  The padding lanes of the weights are zero, so the padding lanes of the data never matter.
 * All the arithmetic is in the two kernels (kilovad_kernels.c, kilovad_kernels_s3.S, kilovad_kernels_p4.S); this file
 * only walks the layers.
 *
 *   features 64 -> adapter 18 (ReLU) -> depthwise 11 -> 14 (ReLU) -> 5 (ReLU) -> 3 (ReLU) = t
 *   t -> depthwise 17 -> 1 (ReLU) -> depthwise 17 -> 2 = m ;  t -> 2 = r ;  ReLU(m + r)
 *   -> depthwise 29, dilation 2 -> 4 (ReLU) -> 15 (ReLU) -> mean over the frames -> classifier -> l1 - l0
 */
#include "kilovad_priv.h"

static void pw_all(const kv_kernels_t *k, const kv_pw_t *l, const int16_t *x, int16_t *out, int out_lanes)
{
    const uint32_t cfg = (uint32_t)l->shift | (uint32_t)l->relu << 8 | (uint32_t)l->n_vec << 16
                         | (uint32_t)l->n_in << 24;

    for (int t = 0; t < KV_NFRAMES; t++) {
        k->pw(x, l->w, l->bias, out, l->n_out, cfg);
        x += l->n_vec * 8;
        out += out_lanes;
    }
}

static void dw_all(const kv_kernels_t *k, const kv_dw_t *l, const int16_t *x, int16_t *out)
{
    const int lanes = l->n_grp * 8;
    const uint32_t cfg = (uint32_t)l->shift | (uint32_t)l->n_grp << 8 | (uint32_t)l->n_ch << 16;

    for (int t = 0; t < KV_NFRAMES; t++) {
        /* taps whose input frame t + tap * dil - pad exists */
        int lo = 0, hi = l->taps - 1;
        while (t + lo * l->dil - l->pad < 0) {
            lo++;
        }
        while (t + hi * l->dil - l->pad >= KV_NFRAMES) {
            hi--;
        }
        k->dw(x + (t + lo * l->dil - l->pad) * lanes, l->w + lo * lanes, out + t * lanes, hi - lo + 1,
              l->dil * lanes * (int)sizeof(int16_t), cfg);
    }
}

int32_t kv_net_forward(kv_net_t *net, const kv_kernels_t *k, const int16_t *feat)
{
    int16_t *a = net->a, *b = net->b, *keep = net->keep;

    pw_all(k, &kv_pw_adapter, feat, a, 24);
    dw_all(k, &kv_dw_conv0_dw, a, b);
    pw_all(k, &kv_pw_conv0_pw, b, a, 16);
    pw_all(k, &kv_pw_block1, a, b, 8);
    pw_all(k, &kv_pw_block2, b, keep, 8);

    dw_all(k, &kv_dw_subA_dw, keep, a);
    pw_all(k, &kv_pw_subA_pw, a, b, 8);
    dw_all(k, &kv_dw_subC_dw, b, a);
    pw_all(k, &kv_pw_subC_pw, a, b, 8);                      /* m */
    pw_all(k, &kv_pw_skip, keep, a, 8);                      /* r */
    for (int t = 0; t < KV_NFRAMES; t++) {
        for (int c = 0; c < kv_pw_skip.n_out; c++) {
            int32_t v = (int32_t)a[t * 8 + c] + b[t * 8 + c];
            v = v > 32767 ? 32767 : v;
            keep[t * 8 + c] = (int16_t)(v < 0 ? 0 : v);
        }
    }

    dw_all(k, &kv_dw_conv4_dw, keep, a);
    pw_all(k, &kv_pw_conv4_pw, a, b, 8);
    pw_all(k, &kv_pw_conv5, b, a, 16);

    int64_t acc = KV_CLS_BIAS;
    for (int c = 0; c < KV_CLS_N; c++) {
        int32_t sum = 0;
        for (int t = 0; t < KV_NFRAMES; t++) {
            sum += a[t * 16 + c];
        }
        acc += (int64_t)sum * kv_cls_w[c];
    }
    acc >>= KV_CLS_SHIFT;
    if (acc > INT32_MAX) {
        acc = INT32_MAX;
    }
    if (acc < INT32_MIN) {
        acc = INT32_MIN;
    }
    return (int32_t)acc;
}
