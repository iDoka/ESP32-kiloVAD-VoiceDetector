/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad.c -- the detector object: history, front end, network.
 */
#include <math.h>
#include <string.h>

#include "kilovad.h"
#include "kilovad_priv.h"
#include "kilovad_port.h"

#if defined(CONFIG_KILOVAD_HOP_FRAMES)
#define KV_DEFAULT_HOP CONFIG_KILOVAD_HOP_FRAMES
#else
#define KV_DEFAULT_HOP 3
#endif

struct kilovad {
    int16_t feat[KV_NFRAMES * KV_NMEL] KV_ALIGN;
    kv_net_t net;
    kv_fe_t fe;
    const kv_kernels_t *kernels;
    int chunk;                /* samples per call */
    int seen;                 /* samples since creation or reset, saturating at the window length */
};

kilovad_t *kilovad_create(int hop_frames)
{
    if (hop_frames == 0) {
        hop_frames = KV_DEFAULT_HOP;
    }
    if (hop_frames < 1 || hop_frames > KILOVAD_MAX_HOP_FRAMES) {
        return NULL;
    }
    if (kv_fe_init() != 0) {
        return NULL;
    }
    kilovad_t *vad = kv_alloc(sizeof(kilovad_t));
    if (vad == NULL) {
        return NULL;
    }
    vad->kernels = kv_kernels();
    vad->chunk = hop_frames * KV_HOP;
    return vad;
}

void kilovad_destroy(kilovad_t *vad)
{
    kv_free(vad);
}

void kilovad_reset(kilovad_t *vad)
{
    kv_fe_reset(&vad->fe);
    vad->seen = 0;
}

int kilovad_chunk_samples(const kilovad_t *vad)
{
    return vad->chunk;
}

int kilovad_process(kilovad_t *vad, const int16_t *samples, int32_t *score)
{
    kv_fe_push(&vad->fe, samples, vad->chunk);
    if (vad->seen < KV_WIN) {
        vad->seen += vad->chunk;
        if (vad->seen < KV_WIN) {
            return 0;
        }
    }
    kv_fe_features(&vad->fe, vad->feat);
    *score = kv_net_forward(&vad->net, vad->kernels, vad->feat);
    return 1;
}

float kilovad_score_to_prob(int32_t score)
{
    return 1.0f / (1.0f + expf(-(float)score / (float)(1 << KILOVAD_SCORE_FRAC)));
}

int32_t kilovad_prob_to_score(float prob)
{
    return (int32_t)lroundf(logf(prob / (1.0f - prob)) * (float)(1 << KILOVAD_SCORE_FRAC));
}

const char *kilovad_frontend_name(void)
{
    return kv_fe_name();
}

const char *kilovad_kernels_name(void)
{
    return kv_kernels()->name;
}

int kilovad_selftest(void)
{
    return kv_kernels_selftest();
}

int kilovad_use_accel(int enable)
{
    return kv_kernels_use_accel(enable);
}
