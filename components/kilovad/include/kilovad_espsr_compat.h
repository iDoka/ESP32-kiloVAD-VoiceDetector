/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_espsr_compat.h -- declarations with the names and shapes of the esp-sr VAD interface, for builds without
 * the esp-sr component.
 *
 * kilovad_vadn.h includes this file only when esp-sr is not part of the build; with esp-sr present its own headers
 * (esp_vad.h, esp_vadn_iface.h) are used and this file is not seen.  The type, enumerator and member names, their
 * order and the function signatures follow include/esp32s3/esp_vad.h and esp_vadn_iface.h of esp-sr v3.0.0
 * (https://github.com/espressif/esp-sr, Copyright Espressif Systems (Shanghai), Apache License 2.0 as stated in
 * esp_vad.h), so that source code written against esp_vadn_iface_t compiles unchanged.  No esp-sr code is included.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A higher mode is more restrictive in reporting speech (esp_vad.h), and kiloVAD follows that.  The VADNet of
   esp-sr 3.0.0 was measured to do the opposite: see the note in kilovad_vadn.h. */
typedef enum {
    VAD_MODE_0 = 0,
    VAD_MODE_1,
    VAD_MODE_2,
    VAD_MODE_3,
    VAD_MODE_4
} vad_mode_t;

typedef enum {
    VAD_SILENCE = 0,
    VAD_SPEECH = 1,
} vad_state_t;

typedef struct model_iface_data_t model_iface_data_t;

/* esp-sr passes MFCC queues of its own DL library through two members of the interface; kiloVAD has no use for
 * them, the type is only needed to give those members their place in the structure. */
typedef struct kilovad_unused_queue dl_convq_queue_t;

typedef model_iface_data_t *(*esp_vadn_iface_op_create_t)(const void *model_name, vad_mode_t mode, int channel_num,
                                                          int min_speech_ms, int min_noise_ms);
typedef int (*esp_vadn_iface_op_get_samp_chunksize_t)(model_iface_data_t *model);
typedef int (*esp_vadn_iface_op_get_channel_num_t)(model_iface_data_t *model);
typedef int (*esp_vadn_iface_op_get_samp_rate_t)(model_iface_data_t *model);
typedef int (*esp_vadn_iface_op_set_det_threshold_t)(model_iface_data_t *model, float det_threshold);
typedef float (*esp_vadn_iface_op_get_det_threshold_t)(model_iface_data_t *model);
typedef int (*esp_vadn_iface_op_set_energy_threshold_t)(model_iface_data_t *model, float energy_threshold);
typedef float (*esp_vadn_iface_op_get_energy_threshold_t)(model_iface_data_t *model);
typedef float (*esp_vadn_iface_op_get_energy_t)(model_iface_data_t *model, int channel);
typedef vad_state_t (*esp_vadn_iface_op_detect_t)(model_iface_data_t *model, int16_t *samples);
typedef vad_state_t (*esp_vadn_iface_op_detect_mfcc_t)(model_iface_data_t *model, dl_convq_queue_t *cq);
typedef dl_convq_queue_t *(*esp_vadn_iface_op_get_mfcc_data_t)(model_iface_data_t *model);
typedef int (*esp_vadn_iface_op_get_triggered_channel_t)(model_iface_data_t *model);
typedef vad_state_t (*esp_vadn_iface_op_get_channel_state_t)(model_iface_data_t *model, int channel);
typedef void (*esp_vadn_iface_op_clean_t)(model_iface_data_t *model);
typedef void (*esp_vadn_iface_op_destroy_t)(model_iface_data_t *model);

typedef struct {
    esp_vadn_iface_op_create_t create;
    esp_vadn_iface_op_get_samp_chunksize_t get_samp_chunksize;
    esp_vadn_iface_op_get_channel_num_t get_channel_num;
    esp_vadn_iface_op_get_samp_rate_t get_samp_rate;
    esp_vadn_iface_op_set_det_threshold_t set_det_threshold;
    esp_vadn_iface_op_get_det_threshold_t get_det_threshold;
    esp_vadn_iface_op_get_triggered_channel_t get_triggered_channel;
    esp_vadn_iface_op_detect_t detect;
    esp_vadn_iface_op_detect_mfcc_t detect_mfcc;
    esp_vadn_iface_op_get_mfcc_data_t get_mfcc_data;
    esp_vadn_iface_op_clean_t clean;
    esp_vadn_iface_op_destroy_t destroy;
    esp_vadn_iface_op_get_channel_state_t get_channel_state;
    esp_vadn_iface_op_set_energy_threshold_t set_energy_threshold;
    esp_vadn_iface_op_get_energy_threshold_t get_energy_threshold;
    esp_vadn_iface_op_get_energy_t get_energy;
} esp_vadn_iface_t;

#ifdef __cplusplus
}
#endif
