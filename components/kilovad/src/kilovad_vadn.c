/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_vadn.c -- kiloVAD behind the VADNet interface of esp-sr: thresholds, hysteresis, the trigger with
 * minimum speech and noise durations, the energy gate, several channels.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "kilovad.h"
#include "kilovad_vadn.h"

#define FULL_SCALE_SQ (32768.0f * 32768.0f)

typedef struct {
    kilovad_t *vad;
    float *energy;            /* mean square of the last energy_len chunks */
    float energy_avg;
    int32_t score;
    unsigned speech_len;
    unsigned noise_len;
    vad_state_t state;
    uint8_t have_score;
    uint8_t raw;              /* frame decision after the hysteresis */
} channel_t;

struct model_iface_data_t {
    int channel_num;
    int chunk;
    unsigned min_speech_len;  /* in chunks */
    unsigned min_noise_len;
    int32_t score_on;
    int32_t score_off;
    float prob_on;
    float energy_db;
    float energy_min;         /* the threshold as a mean square */
    int energy_len;
    int energy_pos;
    int energy_fill;
    int triggered;
    int16_t *mono;
    channel_t ch[];
};

/*
 * Probability thresholds (on, off) of the five modes; a higher mode reports less speech.  The probability of
 * this checkpoint levels off at about 0.954 on clear speech, so the strict modes sit just below that value:
 * a threshold above it never fires.
 */
static const float s_modes[5][2] = {
    { 0.5f, 0.5f },                                 /* the decision of the network itself */
    { KILOVAD_PROB_ON, KILOVAD_PROB_OFF },          /* the hysteresis of the kiloVAD demo */
    { KILOVAD_PROB_ON, KILOVAD_PROB_ON },
    { 0.93f, 0.93f },
    { 0.945f, 0.945f },
};

static void vadn_destroy(model_iface_data_t *m)
{
    if (m == NULL) {
        return;
    }
    for (int c = 0; c < m->channel_num; c++) {
        if (m->ch[c].vad != NULL) {
            kilovad_destroy(m->ch[c].vad);
        }
        free(m->ch[c].energy);
    }
    free(m->mono);
    free(m);
}

static void set_energy_db(model_iface_data_t *m, float db)
{
    m->energy_db = db;
    m->energy_min = FULL_SCALE_SQ * powf(10.0f, db / 10.0f);
}

static unsigned ms_to_chunks(int ms, int chunk)
{
    const int chunk_ms = chunk * 1000 / KILOVAD_SAMPLE_RATE;
    const int n = (ms + chunk_ms - 1) / chunk_ms;

    return n < 1 ? 1u : (unsigned)n;
}

static model_iface_data_t *vadn_create(const void *model_name, vad_mode_t mode, int channel_num, int min_speech_ms,
                                       int min_noise_ms)
{
    int hop = 0;
    const char *name = model_name;

    if (name != NULL && strncmp(name, "kilovad", 7) == 0) {
        const char *p = strstr(name, "hop");
        if (p != NULL) {
            hop = atoi(p + 3);
        }
    }
    if (channel_num < 1 || (int)mode < 0 || (int)mode > 4) {
        return NULL;
    }
    model_iface_data_t *m = calloc(1, sizeof(*m) + (size_t)channel_num * sizeof(channel_t));
    if (m == NULL) {
        return NULL;
    }
    m->channel_num = channel_num;
    for (int c = 0; c < channel_num; c++) {
        m->ch[c].vad = kilovad_create(hop);
        if (m->ch[c].vad == NULL) {
            vadn_destroy(m);
            return NULL;
        }
    }
    m->chunk = kilovad_chunk_samples(m->ch[0].vad);
    m->min_speech_len = ms_to_chunks(min_speech_ms, m->chunk);
    m->min_noise_len = ms_to_chunks(min_noise_ms, m->chunk);
    m->prob_on = s_modes[mode][0];
    m->score_on = kilovad_prob_to_score(s_modes[mode][0]);
    m->score_off = kilovad_prob_to_score(s_modes[mode][1]);
    m->energy_len = (int)m->min_speech_len;
    set_energy_db(m, -100.0f);
    for (int c = 0; c < channel_num; c++) {
        m->ch[c].energy = calloc((size_t)m->energy_len, sizeof(float));
        if (m->ch[c].energy == NULL) {
            vadn_destroy(m);
            return NULL;
        }
    }
    if (channel_num > 1) {
        m->mono = malloc((size_t)m->chunk * sizeof(int16_t));
        if (m->mono == NULL) {
            vadn_destroy(m);
            return NULL;
        }
    }
    return m;
}

static int vadn_get_samp_chunksize(model_iface_data_t *m)
{
    return m->chunk;
}

static int vadn_get_channel_num(model_iface_data_t *m)
{
    return m->channel_num;
}

static int vadn_get_samp_rate(model_iface_data_t *m)
{
    (void)m;
    return KILOVAD_SAMPLE_RATE;
}

static int vadn_set_det_threshold(model_iface_data_t *m, float det_threshold)
{
    if (!(det_threshold >= 0.5f && det_threshold <= 0.9999f)) {
        return 0;
    }
    m->prob_on = det_threshold;
    m->score_on = m->score_off = kilovad_prob_to_score(det_threshold);
    return 1;
}

static float vadn_get_det_threshold(model_iface_data_t *m)
{
    return m->prob_on;
}

static int vadn_get_triggered_channel(model_iface_data_t *m)
{
    return m->triggered;
}

static vad_state_t vadn_detect(model_iface_data_t *m, int16_t *samples)
{
    int first = -1;

    for (int c = 0; c < m->channel_num; c++) {
        channel_t *ch = &m->ch[c];
        const int16_t *in = samples;

        if (m->channel_num > 1) {                            /* interleaved input */
            for (int i = 0; i < m->chunk; i++) {
                m->mono[i] = samples[i * m->channel_num + c];
            }
            in = m->mono;
        }

        int64_t sq = 0;
        for (int i = 0; i < m->chunk; i++) {
            sq += (int32_t)in[i] * in[i];
        }
        ch->energy[m->energy_pos] = (float)sq / (float)m->chunk;
        const int filled = m->energy_fill < m->energy_len ? m->energy_fill + 1 : m->energy_len;
        float sum = 0.0f;
        for (int i = 0; i < filled; i++) {
            sum += ch->energy[i];
        }
        ch->energy_avg = sum / (float)filled;

        if (kilovad_process(ch->vad, in, &ch->score)) {
            ch->have_score = 1;
            if (ch->raw) {
                ch->raw = ch->score >= m->score_off;
            } else {
                ch->raw = ch->score > m->score_on;
            }
        }
        if (ch->raw && ch->energy_avg >= m->energy_min) {
            ch->speech_len++;
            ch->noise_len = 0;
        } else {
            ch->noise_len++;
            ch->speech_len = 0;
        }
        if (ch->state == VAD_SILENCE && ch->speech_len >= m->min_speech_len) {
            ch->state = VAD_SPEECH;
        } else if (ch->state == VAD_SPEECH && ch->noise_len >= m->min_noise_len) {
            ch->state = VAD_SILENCE;
        }
        if (ch->state == VAD_SPEECH && first < 0) {
            first = c;
        }
    }
    m->energy_pos = (m->energy_pos + 1) % m->energy_len;
    if (m->energy_fill < m->energy_len) {
        m->energy_fill++;
    }
    if (first >= 0) {
        m->triggered = first;
    }
    return first >= 0 ? VAD_SPEECH : VAD_SILENCE;
}

/* kiloVAD computes its own features from the samples; the MFCC entry points of VADNet have no counterpart. */
static vad_state_t vadn_detect_mfcc(model_iface_data_t *m, dl_convq_queue_t *cq)
{
    (void)m;
    (void)cq;
    return VAD_SILENCE;
}

static dl_convq_queue_t *vadn_get_mfcc_data(model_iface_data_t *m)
{
    (void)m;
    return NULL;
}

static void vadn_clean(model_iface_data_t *m)
{
    for (int c = 0; c < m->channel_num; c++) {
        channel_t *ch = &m->ch[c];
        kilovad_reset(ch->vad);
        memset(ch->energy, 0, (size_t)m->energy_len * sizeof(float));
        ch->energy_avg = 0.0f;
        ch->score = 0;
        ch->speech_len = ch->noise_len = 0;
        ch->state = VAD_SILENCE;
        ch->have_score = ch->raw = 0;
    }
    m->energy_pos = m->energy_fill = 0;
    m->triggered = 0;
}

#if defined(KILOVAD_VADN_V3)

static vad_state_t vadn_get_channel_state(model_iface_data_t *m, int channel)
{
    return channel >= 0 && channel < m->channel_num ? m->ch[channel].state : VAD_SILENCE;
}

static int vadn_set_energy_threshold(model_iface_data_t *m, float energy_threshold)
{
    if (!(energy_threshold >= -100.0f && energy_threshold <= 0.0f)) {
        return 0;
    }
    set_energy_db(m, energy_threshold);
    return 1;
}

static float vadn_get_energy_threshold(model_iface_data_t *m)
{
    return m->energy_db;
}

static float vadn_get_energy(model_iface_data_t *m, int channel)
{
    return channel >= 0 && channel < m->channel_num ? m->ch[channel].energy_avg : 0.0f;
}

#endif

const esp_vadn_iface_t kilovad_vadn_iface = {
    .create = vadn_create,
    .get_samp_chunksize = vadn_get_samp_chunksize,
    .get_channel_num = vadn_get_channel_num,
    .get_samp_rate = vadn_get_samp_rate,
    .set_det_threshold = vadn_set_det_threshold,
    .get_det_threshold = vadn_get_det_threshold,
    .get_triggered_channel = vadn_get_triggered_channel,
    .detect = vadn_detect,
    .detect_mfcc = vadn_detect_mfcc,
    .get_mfcc_data = vadn_get_mfcc_data,
    .clean = vadn_clean,
    .destroy = vadn_destroy,
#if defined(KILOVAD_VADN_V3)
    .get_channel_state = vadn_get_channel_state,
    .set_energy_threshold = vadn_set_energy_threshold,
    .get_energy_threshold = vadn_get_energy_threshold,
    .get_energy = vadn_get_energy,
#endif
};

int kilovad_vadn_set_hysteresis(model_iface_data_t *m, float on, float off)
{
    if (!(off > 0.0f && off <= on && on < 1.0f)) {
        return 0;
    }
    m->prob_on = on;
    m->score_on = kilovad_prob_to_score(on);
    m->score_off = kilovad_prob_to_score(off);
    return 1;
}

float kilovad_vadn_get_prob(model_iface_data_t *m, int channel)
{
    if (channel < 0 || channel >= m->channel_num || !m->ch[channel].have_score) {
        return 0.0f;
    }
    return kilovad_score_to_prob(m->ch[channel].score);
}

int kilovad_vadn_get_score(model_iface_data_t *m, int channel, int32_t *score)
{
    if (channel < 0 || channel >= m->channel_num || !m->ch[channel].have_score) {
        return 0;
    }
    *score = m->ch[channel].score;
    return 1;
}
