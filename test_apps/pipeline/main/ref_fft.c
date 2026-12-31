/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * ref_fft.c -- a plain C radix-4 FFT for 256 complex points, the yardstick for the FFT kernel of the float front end.
 *
 * It does the arithmetic of the model (tools/kvq.py, fft256) one operation at a time and is compiled with
 * floating-point contraction off, so on a target that computes IEEE single precision its output equals the
 * model's bit for bit.  The assembly kernels of esp-dsp use fused multiply-add instructions and differ from it in
 * the last bits.  Like those kernels it leaves the output in digit-reversed order.
 *
 * The order of operations follows dsps_fft4r_fc32_ansi_() of esp-dsp (https://github.com/espressif/esp-dsp,
 * Copyright Espressif Systems (Shanghai), Apache License 2.0).
 */
#include "ref_fft.h"

void kv_ref_fft256(float *d, const float *w)
{
    int length = 256, m = 2, step = 2;

    while (length > 1) {
        length >>= 2;
        for (int j = 0; j < m; j += 2) {
            float *p0 = d + 2 * (j * (length << 1));
            float *p1 = p0 + 2 * length, *p2 = p1 + 2 * length, *p3 = p2 + 2 * length;
            for (int k = 0; k < length; k++) {
                const float ar = p0[2 * k], ai = p0[2 * k + 1], br = p1[2 * k], bi = p1[2 * k + 1];
                const float cr = p2[2 * k], ci = p2[2 * k + 1], dr = p3[2 * k], di = p3[2 * k + 1];
                const float f1r = ((ar - cr) + bi) - di, f1i = ((ai - ci) - br) + dr;
                const float f2r = ((ar + cr) - br) - dr, f2i = ((ai + ci) - bi) - di;
                const float f3r = ((ar - cr) - bi) + di, f3i = ((ai - ci) + br) - dr;
                const float *w1 = w + 2 * (k * step), *w2 = w + 2 * (2 * k * step), *w3 = w + 2 * (3 * k * step);

                p0[2 * k] = ((ar + cr) + br) + dr;
                p0[2 * k + 1] = ((ai + ci) + bi) + di;
                p1[2 * k] = f1r * w1[0] + f1i * w1[1];
                p1[2 * k + 1] = f1i * w1[0] - f1r * w1[1];
                p2[2 * k] = f2r * w2[0] + f2i * w2[1];
                p2[2 * k + 1] = f2i * w2[0] - f2r * w2[1];
                p3[2 * k] = f3r * w3[0] + f3i * w3[1];
                p3[2 * k + 1] = f3i * w3[0] - f3r * w3[1];
            }
        }
        m <<= 2;
        step <<= 2;
    }
}
