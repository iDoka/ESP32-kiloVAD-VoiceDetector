/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad.h -- kiloVAD 2.1k voice activity detector in fixed point, core interface.
 *
 * One object handles one audio channel at 16 kHz.  It is fed chunks of hop_frames * 160 samples; from the moment
 * 200 ms of audio have been seen, every chunk gives one score for the last 200 ms.  The score is the logit
 * difference speech - non-speech of the network in Q16; the probability of speech is its sigmoid.
 *
 * For an interface shaped like the VADNet of esp-sr (thresholds, trigger with minimum speech and noise durations,
 * several channels) see kilovad_vadn.h.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KILOVAD_SAMPLE_RATE 16000
#define KILOVAD_FRAME_SAMPLES 160         /* 10 ms: the granularity of the chunk size */
#define KILOVAD_WINDOW_SAMPLES 3200       /* 200 ms seen by every decision */
#define KILOVAD_MAX_HOP_FRAMES 20
#define KILOVAD_SCORE_FRAC 16

/* thresholds of the hysteresis of the kiloVAD demo: speech starts above ON and ends below OFF */
#define KILOVAD_PROB_ON 0.9029f
#define KILOVAD_PROB_OFF 0.7626f

typedef struct kilovad kilovad_t;

/**
 * @brief Create a detector.
 * @param hop_frames  chunk size in units of 160 samples (10 ms), 1..20; 0 selects the default
 *                    (CONFIG_KILOVAD_HOP_FRAMES under ESP-IDF, 3 elsewhere)
 * @return the object, or NULL if hop_frames is out of range or there is no memory
 */
kilovad_t *kilovad_create(int hop_frames);

void kilovad_destroy(kilovad_t *vad);

/** @brief Forget the audio seen so far; the next score comes after another 200 ms. */
void kilovad_reset(kilovad_t *vad);

/** @brief Number of samples that every call of kilovad_process() consumes. */
int kilovad_chunk_samples(const kilovad_t *vad);

/**
 * @brief Feed one chunk.
 * @param samples  kilovad_chunk_samples() samples, 16-bit, 16 kHz
 * @param score    receives the score (Q16 logit difference) when one is produced
 * @return 1 if *score was written, 0 during the first 200 ms after creation or reset
 */
int kilovad_process(kilovad_t *vad, const int16_t *samples, int32_t *score);

/** @brief Probability of speech (sigmoid of the score). */
float kilovad_score_to_prob(int32_t score);

/** @brief Score that corresponds to a probability strictly between 0 and 1. */
int32_t kilovad_prob_to_score(float prob);

/** @brief "C" or the name of the accelerated kernel set in use. */
const char *kilovad_kernels_name(void);

/** @brief Name of the front end that was built in: "integer" or "float, " and the FFT kernel. */
const char *kilovad_frontend_name(void);

/**
 * @brief Compare the accelerated network kernels with the portable C ones on pseudo-random data.
 *
 * The comparison also runs once on the first kilovad_create(); if it fails the C kernels are used.
 * @return 0 if they agree bit for bit or if no accelerated kernels are compiled in
 */
int kilovad_selftest(void);

/**
 * @brief Allow (the default) or forbid the accelerated kernels for the objects created afterwards.
 * @return 1 if the accelerated kernels will be used: they are compiled in, allowed and passed the self-test
 */
int kilovad_use_accel(int enable);

#ifdef __cplusplus
}
#endif
