# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

idf_component_register(SRCS "mic_vad_main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES kilovad esp_driver_i2s esp_timer)
