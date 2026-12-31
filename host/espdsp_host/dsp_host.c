/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/* Host build: the two helpers that esp-dsp keeps in a C++ file (modules/common/misc/dsps_pwroftwo.cpp). */
#include <stdbool.h>

bool dsp_is_power_of_two(int x);
int dsp_power_of_two(int x);

bool dsp_is_power_of_two(int x)
{
    return (x != 0) && ((x & (x - 1)) == 0);
}

int dsp_power_of_two(int x)
{
    for (int i = 0; i < 32; i++) {
        x = x >> 1;
        if (0 == x) {
            return i;
        }
    }
    return 0;
}
