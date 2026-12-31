/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_vadn.h -- kiloVAD behind the VADNet interface of esp-sr (esp_vadn_iface_t).
 *
 * Code written for VADNet,
 *
 *     esp_vadn_iface_t *vadnet = (esp_vadn_iface_t *)esp_vadn_handle_from_name(model_name);
 *     model_iface_data_t *vad = vadnet->create(model_name, VAD_MODE_1, 1, 128, 1000);
 *     int chunk = vadnet->get_samp_chunksize(vad);
 *     ...  vad_state_t state = vadnet->detect(vad, samples);  ...
 *     vadnet->destroy(vad);
 *
 * runs on kiloVAD after replacing the first line with
 *
 *     const esp_vadn_iface_t *vadnet = &kilovad_vadn_iface;
 *
 * With esp-sr in the build its headers provide the types; without it kilovad_espsr_compat.h does.
 * The mapping of every member, and where it differs from VADNet, is described in README.md and in DESIGN.md.
 */
#pragma once

#include <stdint.h>

#if defined(KILOVAD_HAVE_ESP_SR)
#include "esp_vad.h"
#include "esp_vadn_iface.h"
#else
#include "kilovad_espsr_compat.h"
/* the interface structure has the four members added in esp-sr v3.0.0 */
#define KILOVAD_VADN_V3 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The operations.  create() accepts any model name; a string of the form "kilovad_hop<N>" (N = 1..20) selects a
 * chunk of N * 160 samples, anything else (NULL, a VADNet model name) the default chunk.
 *
 * The mode argument of create(model_name, mode, channel_num, min_speech_ms, min_noise_ms): a larger number is
 * stricter, i.e. reports less speech, as esp_vad.h states ("a more aggressive (higher mode) VAD is more
 * restrictive in reporting speech").  Thresholds on the probability of speech, on / off:
 *
 *     VAD_MODE_0   0.5    / 0.5       the decision of the network itself
 *     VAD_MODE_1   0.9029 / 0.7626    the hysteresis of the kiloVAD demo
 *     VAD_MODE_2   0.9029 / 0.9029
 *     VAD_MODE_3   0.93   / 0.93
 *     VAD_MODE_4   0.945  / 0.945
 *
 * NOTE for code that comes from VADNet: the VADNet of esp-sr 3.0.0 (vadnet1_medium) was measured to go the other
 * way, against the comment of vad_mode_t in esp_vad.h of that release (the VADNet page of the esp-sr
 * documentation does say "the larger the mode, the higher the speech trigger probability"): its modes 0..4 use
 * the thresholds 0.5, 0.4, 0.3, 0.2, 0.1, so there a larger number reports MORE speech.  Code that picked a
 * VADNet mode by its measured behaviour gets the opposite tendency with the same number here.  The kiloVAD mode
 * nearest to each VADNet mode at matched recall is given in README.md and COMPARISON.md; esp-sr may change this
 * behaviour in a later release.
 */
extern const esp_vadn_iface_t kilovad_vadn_iface;

#define KILOVAD_VADN_HANDLE (&kilovad_vadn_iface)

/* ---- additions that the esp-sr interface has no member for ---- */

/**
 * @brief Two thresholds on the probability: a frame counts as speech from the moment the probability exceeds `on`
 *        until it falls below `off` (off <= on).  set_det_threshold() sets both to the same value.
 * @return 1 on success, 0 if the values are out of range (0 < off <= on < 1)
 */
int kilovad_vadn_set_hysteresis(model_iface_data_t *model, float on, float off);

/** @brief Probability of speech of the last decision of a channel (0 before the first decision). */
float kilovad_vadn_get_prob(model_iface_data_t *model, int channel);

/** @brief Score (Q16 logit difference) of the last decision of a channel; returns 0 if there was none yet. */
int kilovad_vadn_get_score(model_iface_data_t *model, int channel, int32_t *score);

#ifdef __cplusplus
}
#endif
