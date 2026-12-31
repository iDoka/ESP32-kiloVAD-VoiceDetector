/*
 * SPDX-FileCopyrightText: 2026 Dmitry Murzinov
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * kilovad_kernels_p4.S -- the two network kernels with the vector extension of the ESP32-P4 (Xespv2p2, "PIE").
 *
 * Both give the same bits as kv_pw_frame_c / kv_dw_frame_c in kilovad_kernels.c; kv_kernels_selftest() compares
 * them at run time.  For chip revisions 3.0 and later only: the earlier revisions have another version of the
 * extension (other encodings, and another meaning of the last operand of esp.srcmb.s16.qacc), see Kconfig.
 *
 * Sources: ESP32-P4 Technical Reference Manual v1.0, chapter 4 "Processor Instruction Extensions (PIE)" for the
 * registers and the instructions, the assembler of the toolchain esp-14.4.0 for the operand forms it accepts,
 * dsps_dotprod_s16_arp4.S of esp-dsp v1.8.2 as a pattern, portable/riscv/portasm.S of the FreeRTOS port of
 * ESP-IDF v5.5 for what is saved per task.
 *
 *   esp.vld.128.ip  qu, rs1, imm    qu = 16 bytes at rs1, rs1 += imm
 *   esp.vld.128.xp  qu, rs1, rs2    the same, rs1 += rs2
 *   esp.vst.128.ip  qu, rs1, imm    store 16 bytes
 *   esp.zero.xacc                   XACC (40 bits) = 0
 *   esp.vmulas.s16.xacc qx, qy      XACC += sum of the 8 signed 16x16 products (saturating at 40 bits)
 *   esp.movx.r.xacc.l rd            rd = XACC[31:0]
 *   esp.movx.r.xacc.h rd            rd = XACC[39:32], zero-extended
 *   esp.zero.qacc                   the eight 64-bit lane accumulators (QACC_L, QACC_H) = 0
 *   esp.vmulas.s16.qacc qx, qy      lane i: QACC[i] += qx[i] * qy[i]
 *   esp.srcmb.s16.qacc qu, rs1, 1   lane i: QACC[i] >>= rs1[5:0] (arithmetic), qu[i] = QACC[i] saturated to 16 bits
 *   esp.movx.r.cfg rd / esp.movx.w.cfg rs1    the CFG register of the extension
 *
 * What is not obvious:
 *
 *   - Only x8..x15 and x24..x31 (s0, s1, a0..a5, s8..s11, t3..t6) can be operands of these instructions (manual,
 *     4.4.1.1.1); the assembler rejects the others.  Counters and temporaries live in a6, a7, t0..t2.
 *   - A 128-bit access is forced to a 16-byte boundary by clearing the low address bits unless CFG.mis_ld / mis_st
 *     are set (manual, 4.4.3): the buffers must be 16-byte aligned, as for the ESP32-S3.
 *   - The right shift of esp.srcmb.s16.qacc has a rounding mode.  The assembler has no operand for it and encodes
 *     "dynamic": the mode comes from CFG.vxrm (bits 7:4; 0 = floor, which is what the C kernel does).  CFG is not
 *     part of the context that ESP-IDF saves per task, and library code writes it (esp-dsp sets the mis_ld bit in
 *     dsps_dotprod_s16_arp4 and leaves it set), so the depthwise kernel does not rely on its reset value: it clears
 *     vxrm if it finds another mode there and puts the old value back before it returns.  Reading CFG clears its
 *     saturation flag vxsat (manual, 4.4.4); nothing here or in ESP-IDF uses that flag.
 *   - The accumulators never saturate: a sum has at most 64 products below 2^30.
 *   - The loops are ordinary branches.  The hardware loop of the chip (esp.lp.setup) would save two instructions
 *     per vector; esp-dsp has it commented out in the same place, and it was left out here as well.
 *
 * The Q registers, XACC and QACC belong to the coprocessor state that ESP-IDF saves per task on first use (the
 * first instruction of the extension in a task traps, the port then enables the extension, reserves about 220
 * bytes on the stack of the task and pins the task to its core); the kernels must not be called from interrupt
 * handlers.
 */
    .text

/*
 * void kv_pw_frame_p4(const int16_t *x, const int16_t *w, const int64_t *bias, int16_t *out, int n_out, uint32_t cfg)
 *                     a0                a1                a2                   a3            a4         a5
 * cfg = shift | relu << 8 | n_vec << 16, shift 0..31
 */
    .balign 4
    .global kv_pw_frame_p4
    .type   kv_pw_frame_p4, @function
kv_pw_frame_p4:
    blez    a4, .Lpw_ret
    andi    a6, a5, 0xff                /* shift */
    li      a7, 31
    sub     a7, a7, a6                  /* 31 - shift */
    srli    t3, a5, 16
    andi    t3, t3, 0xff                /* vectors per dot product */
    srli    a5, a5, 8
    andi    a5, a5, 1                   /* relu */
.Lpw_out:
    esp.zero.xacc
    mv      t4, a0
    mv      t0, t3
    beqz    t0, .Lpw_dot_end
.Lpw_dot:
    esp.vld.128.ip q0, t4, 16
    esp.vld.128.ip q1, a1, 16
    esp.vmulas.s16.xacc q0, q1
    addi    t0, t0, -1
    bnez    t0, .Lpw_dot
.Lpw_dot_end:
    esp.movx.r.xacc.l t4                /* XACC[31:0] */
    esp.movx.r.xacc.h t5                /* XACC[39:32] */
    slli    t5, t5, 24
    srai    t5, t5, 24
    lw      t6, 0(a2)                   /* + bias[o], 64 bits */
    add     t4, t4, t6
    sltu    t6, t4, t6
    add     t5, t5, t6
    lw      t6, 4(a2)
    add     t5, t5, t6
    addi    a2, a2, 8
    srl     t0, t4, a6                  /* low 32 bits of the sum >> shift: the low word moved down ... */
    slli    t1, t5, 1
    sll     t1, t1, a7                  /* ... and the high word moved up by 32 - shift, in two steps for shift 0 */
    or      t0, t0, t1
    sra     t1, t5, a6                  /* the bits above them */
    srai    t2, t0, 31
    bne     t1, t2, .Lpw_sat            /* the shifted value is not a 32-bit number */
    slli    t2, t0, 16
    srai    t2, t2, 16
    beq     t2, t0, .Lpw_relu           /* it is a 16-bit number */
    mv      t1, t0
.Lpw_sat:
    srai    t0, t1, 31
    li      t2, 32767
    xor     t0, t0, t2                  /* 32767 or -32768 by the sign */
.Lpw_relu:
    beqz    a5, .Lpw_store
    bgez    t0, .Lpw_store
    li      t0, 0
.Lpw_store:
    sh      t0, 0(a3)
    addi    a3, a3, 2
    addi    a4, a4, -1
    bnez    a4, .Lpw_out
.Lpw_ret:
    ret
    .size   kv_pw_frame_p4, . - kv_pw_frame_p4

/*
 * void kv_dw_frame_p4(const int16_t *x, const int16_t *w, int16_t *out, int n_taps, int x_step, uint32_t cfg)
 *                     a0                a1                a2            a3          a4          a5
 * cfg = shift | n_grp << 8; x_step in bytes between the input rows of consecutive taps
 */
    .balign 4
    .global kv_dw_frame_p4
    .type   kv_dw_frame_p4, @function
kv_dw_frame_p4:
    andi    t3, a5, 0xff                /* shift */
    srli    a6, a5, 8
    andi    a6, a6, 0xff                /* groups of 8 channel lanes */
    beqz    a6, .Ldw_ret
    slli    a5, a6, 4                   /* bytes per weight row */
    esp.movx.r.cfg t6
    mv      a7, t6                      /* CFG as found */
    andi    t0, t6, 0xf0                /* vxrm */
    beqz    t0, .Ldw_group
    xor     t6, t6, t0
    esp.movx.w.cfg t6                   /* rounding mode: floor */
.Ldw_group:
    esp.zero.qacc
    mv      t4, a0
    mv      t5, a1
    mv      t0, a3
    blez    t0, .Ldw_tap_end
.Ldw_tap:
    esp.vld.128.xp q0, t4, a4
    esp.vld.128.xp q1, t5, a5
    esp.vmulas.s16.qacc q0, q1
    addi    t0, t0, -1
    bnez    t0, .Ldw_tap
.Ldw_tap_end:
    esp.srcmb.s16.qacc q2, t3, 1
    esp.vst.128.ip q2, a2, 16
    addi    a0, a0, 16
    addi    a1, a1, 16
    addi    a6, a6, -1
    bnez    a6, .Ldw_group
    andi    t0, a7, 0xf0
    beqz    t0, .Ldw_ret
    mv      t6, a7
    esp.movx.w.cfg t6                   /* the rounding mode that was there */
.Ldw_ret:
    ret
    .size   kv_dw_frame_p4, . - kv_dw_frame_p4
