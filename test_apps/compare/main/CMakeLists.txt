# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

idf_component_register(SRCS "compare_main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES kilovad espressif__esp-sr esp_timer esp_partition heap esp_hw_support esp_system)
