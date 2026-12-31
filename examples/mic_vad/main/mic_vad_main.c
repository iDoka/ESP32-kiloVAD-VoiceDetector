/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * mic_vad_main.c -- voice activity from an I2S microphone, through the esp-sr shaped interface of kiloVAD.
 *
 * Reads 16 kHz mono audio from an I2S MEMS microphone (32-bit slots), feeds it to the detector in chunks of the
 * size the detector asks for, and prints a line whenever the state changes.  The same code runs on esp-sr's own
 * VADNet when `vadn` is replaced with the handle esp-sr gives (ESP_VADN_HANDLE) and the model name with one of
 * its models: the calls are the same.
 *
 * This example was compiled for the ESP32-S3; it was not run on a board.
 */
#include <inttypes.h>
#include <stdio.h>

#include "driver/i2s_std.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"

#include "kilovad_vadn.h"

#define SAMPLE_RATE 16000

static i2s_chan_handle_t mic_open(void)
{
    i2s_chan_handle_t rx = NULL;
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = CONFIG_MIC_VAD_BCLK_GPIO,
            .ws = CONFIG_MIC_VAD_WS_GPIO,
            .dout = I2S_GPIO_UNUSED,
            .din = CONFIG_MIC_VAD_DIN_GPIO,
        },
    };

    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &rx));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(rx));
    return rx;
}

void app_main(void)
{
    const esp_vadn_iface_t *vadn = &kilovad_vadn_iface;
    /* model name, mode, channels, shortest speech and shortest pause in ms; mode 1 is the kiloVAD hysteresis */
    model_iface_data_t *model = vadn->create("kilovad", VAD_MODE_1, 1, 128, 1000);
    if (model == NULL) {
        printf("cannot create the detector\n");
        return;
    }
    const int chunk = vadn->get_samp_chunksize(model);
    int32_t *raw = heap_caps_malloc((size_t)chunk * sizeof(int32_t), MALLOC_CAP_DEFAULT);
    int16_t *pcm = heap_caps_malloc((size_t)chunk * sizeof(int16_t), MALLOC_CAP_DEFAULT);
    i2s_chan_handle_t mic = mic_open();
    vad_state_t last = VAD_SILENCE;
    int64_t busy_us = 0;
    int chunks = 0;

    printf("kiloVAD: %d Hz, chunk of %d samples, threshold %.4f\n", vadn->get_samp_rate(model), chunk,
           (double)vadn->get_det_threshold(model));
    while (raw != NULL && pcm != NULL) {
        size_t got = 0;
        if (i2s_channel_read(mic, raw, (size_t)chunk * sizeof(int32_t), &got, portMAX_DELAY) != ESP_OK ||
            got != (size_t)chunk * sizeof(int32_t)) {
            continue;
        }
        for (int i = 0; i < chunk; i++) {
            const int32_t v = raw[i] >> CONFIG_MIC_VAD_SHIFT;
            pcm[i] = (int16_t)(v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v);
        }
        const int64_t t0 = esp_timer_get_time();
        const vad_state_t state = vadn->detect(model, pcm);
        busy_us += esp_timer_get_time() - t0;
        chunks++;
        if (state != last) {
            printf("%s (probability %.3f, %" PRId64 " us per chunk on average)\n",
                   state == VAD_SPEECH ? "speech" : "silence", (double)kilovad_vadn_get_prob(model, 0),
                   busy_us / chunks);
            last = state;
        }
    }
    vadn->destroy(model);
}
