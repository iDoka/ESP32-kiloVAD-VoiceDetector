/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/* ref_fft.h -- see ref_fft.c */
#pragma once

/* d: 256 complex points, transformed in place; point i of the result is left at the position with the base-4
   digits of i reversed.  w: cos and sin of 2 pi i / 512, i = 0..511. */
void kv_ref_fft256(float *d, const float *w);
