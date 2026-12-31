/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_kernels_s3.S -- the two network kernels with the ESP32-S3 vector extension (PIE).
 *
 * Both give the same bits as kv_pw_frame_c / kv_dw_frame_c in kilovad_kernels.c; kv_kernels_selftest() compares
 * them at run time.  Instructions used (operands as accepted by the Espressif assembler):
 *
 *   ee.vld.128.ip  qu, as, imm     qu = 16 bytes at as (as must be 16-byte aligned), as += imm
 *   ee.vld.128.xp  qu, as, ad      the same, as += ad
 *   ee.vst.128.ip  qu, as, imm     store 16 bytes
 *   ee.zero.accx                   ACCX (40 bits) = 0
 *   ee.vmulas.s16.accx qx, qy      ACCX += sum of the 8 signed 16x16 products (saturating at 40 bits)
 *   rur.accx_0 / rur.accx_1        read ACCX[31:0] / ACCX[39:32]
 *   ee.zero.qacc                   the eight 40-bit lane accumulators = 0
 *   ee.vmulas.s16.qacc qx, qy      lane i: QACC[i] += qx[i] * qy[i]
 *   ee.srcmb.s16.qacc qu, as, 0    lane i: QACC[i] >>= as (arithmetic), qu[i] = QACC[i] saturated to 16 bits
 *
 * The 40-bit accumulators never saturate here: a sum has at most 64 products below 2^30.
 *
 * The dot product kernel adds the bias, shifts and saturates with base instructions (add, src, sra, clamps) after
 * reading ACCX.  The vector extension has instructions for this, ee.ld.accx.ip to preload the bias and ee.srs.accx
 * to shift and saturate (esp-dsp uses the pair in its 16-bit FIR), and a kernel written with them is shorter by
 * about ten instructions per output.  It was not kept because it could not be checked: the Espressif QEMU release
 * used for the tests (esp_develop_9.2.2_20260417) treats a negative value loaded into ACCX as a large positive one
 * and shifts without the sign, contrary to the technical reference manual (the QEMU sources were corrected on
 * 2026-12-29, after the latest release).
 * The Q registers, ACCX and QACC belong to the coprocessor state that ESP-IDF saves per task; the kernels must not
 * be called from interrupt handlers.
 */
    .text

/*
 * void kv_pw_frame_s3(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg)
 *                     a2                a3                a4                   a5            a6         a7
 * cfg = shift | relu << 8 | n_vec << 16
 */
    .align  4
    .global kv_pw_frame_s3
    .type   kv_pw_frame_s3, @function
kv_pw_frame_s3:
    entry   a1, 16
    extui   a8, a7, 0, 8                /* shift, 0..31 */
    extui   a9, a7, 8, 1                /* relu */
    extui   a10, a7, 16, 8              /* vectors per dot product */
    movi    a12, 0
    movi    a7, -1
    srli    a7, a7, 17                  /* 32767 */
    ssr     a8
.Lpw_out:
    ee.zero.accx
    mov     a11, a2
    loopnez a10, .Lpw_dot_end
    ee.vld.128.ip q0, a11, 16
    ee.vld.128.ip q1, a3, 16
    ee.vmulas.s16.accx q0, q1
.Lpw_dot_end:
    rur.accx_0 a13                      /* ACCX[31:0] */
    rur.accx_1 a14                      /* ACCX[39:32] */
    sext    a14, a14, 7
    l32i    a15, a4, 0                  /* + bias[o], 64 bits */
    add     a13, a13, a15
    bgeu    a13, a15, .Lpw_no_carry
    addi    a14, a14, 1
.Lpw_no_carry:
    l32i    a15, a4, 4
    add     a14, a14, a15
    addi    a4, a4, 8
    src     a13, a14, a13               /* low 32 bits of the sum >> shift */
    sra     a14, a14                    /* the bits above them */
    srai    a15, a13, 31
    beq     a14, a15, .Lpw_fits         /* the shifted value is a 32-bit number */
    srai    a13, a14, 31
    xor     a13, a13, a7                /* else 32767 or -32768 by its sign */
.Lpw_fits:
    clamps  a13, a13, 15                /* to int16 */
    beqz    a9, .Lpw_store
    max     a13, a13, a12
.Lpw_store:
    s16i    a13, a5, 0
    addi    a5, a5, 2
    addi    a6, a6, -1
    bnez    a6, .Lpw_out
    retw
    .size   kv_pw_frame_s3, . - kv_pw_frame_s3

/*
 * void kv_dw_frame_s3(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg)
 *                     a2                a3                a4            a5          a6          a7
 * cfg = shift | n_grp << 8; x_step in bytes between the input rows of consecutive taps
 */
    .align  4
    .global kv_dw_frame_s3
    .type   kv_dw_frame_s3, @function
kv_dw_frame_s3:
    entry   a1, 16
    extui   a8, a7, 0, 8                /* shift */
    extui   a9, a7, 8, 8                /* groups of 8 channel lanes */
    slli    a10, a9, 4                  /* bytes per weight row */
.Ldw_group:
    ee.zero.qacc
    mov     a11, a2
    mov     a12, a3
    loopnez a5, .Ldw_tap_end
    ee.vld.128.xp q0, a11, a6
    ee.vld.128.xp q1, a12, a10
    ee.vmulas.s16.qacc q0, q1
.Ldw_tap_end:
    ee.srcmb.s16.qacc q2, a8, 0
    ee.vst.128.ip q2, a4, 16
    addi    a2, a2, 16
    addi    a3, a3, 16
    addi    a9, a9, -1
    bnez    a9, .Ldw_group
    retw
    .size   kv_dw_frame_s3, . - kv_dw_frame_s3
