/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/* Host build: esp-dsp takes its cycle counter from <x86intrin.h> on a host; it is not used here. */
#pragma once
#if defined(__x86_64__) || defined(__i386__)
#include_next <x86intrin.h>
#else
static inline unsigned long long __rdtsc(void)
{
    return 0;
}
#endif
