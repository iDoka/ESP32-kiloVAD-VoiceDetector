/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_history.c -- the last 200 ms of audio and the running sums behind the window statistics.
 */
#include <string.h>

#include "kilovad_priv.h"

/* pre-emphasised sample of the pair (p[-1], p[0]), Q4 */
static inline int32_t y_pair(const int16_t *p)
{
    return (p[-1] * 32768 - KV_PRE_Q15 * p[0] + 1024) >> 11;
}

void kv_hist_reset(kv_hist_t *h)
{
    memset(h, 0, sizeof(*h));                     /* silence: every pair gives 0, so do the sums */
}

void kv_hist_push(kv_hist_t *h, const int16_t *samples, int n)
{
    uint32_t r1 = (uint32_t)h->r1;
    uint64_t r2 = h->r2;

    for (int done = 0; done < n; done += KV_HOP) {
        const int16_t *s = samples + done;
        /* the pair that joins the new block to the newest sample so far, and the 159 pairs inside the block */
        const int32_t lead = (h->hist[h->pos + KV_WIN - 1] * 32768 - KV_PRE_Q15 * s[0] + 1024) >> 11;
        uint32_t a1 = 0;
        uint64_t a2 = 0;
        for (int i = 1; i < KV_HOP; i++) {
            const int32_t y = y_pair(s + i);
            a1 += (uint32_t)y;
            a2 += (uint64_t)((int64_t)y * y);
        }
        /* The oldest block leaves the window; so does the pair that joined it to the block after it, which is
           the oldest one from now on.  (The pair before the first sample of a window is not part of it.) */
        const int slot = h->oldest, next = (slot + 1) % KV_BLOCKS;
        const int32_t out = h->lead[next];
        r1 += a1 + (uint32_t)lead - (uint32_t)h->in1[slot] - (uint32_t)out;
        r2 += a2 + (uint64_t)((int64_t)lead * lead) - h->in2[slot] - (uint64_t)((int64_t)out * out);
        h->in1[slot] = (int32_t)a1;
        h->in2[slot] = a2;
        h->lead[slot] = lead;
        h->oldest = next;
        /* pos is a multiple of 160, so a block never wraps */
        memcpy(h->hist + h->pos, s, KV_HOP * sizeof(int16_t));
        memcpy(h->hist + h->pos + KV_WIN, s, KV_HOP * sizeof(int16_t));
        h->pos = (h->pos + KV_HOP) % KV_WIN;
    }
    h->r1 = (int32_t)r1;
    h->r2 = r2;
}

void kv_hist_stats(const kv_hist_t *h, int32_t *s1, uint64_t *s2)
{
    /* the two end samples of the pre-emphasised window: y[0] = -0.97 x[0] and y[3200] = x[3199] */
    const int16_t *x = h->hist + h->pos;
    const int32_t first = (-KV_PRE_Q15 * x[0] + 1024) >> 11;
    const int32_t last = x[KV_WIN - 1] * 16;

    /* the sum stays far below 2^31: it telescopes to 0.03 times the sum of the samples */
    *s1 = h->r1 + first + last;
    *s2 = h->r2 + (uint64_t)((int64_t)first * first) + (uint64_t)((int64_t)last * last);
}
