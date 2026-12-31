#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""check_target.py -- the output of test_apps/pipeline (emulator or board) against the Python model.

The test application runs the detector over the recording embedded in it, once with the C kernels and once with
the accelerated ones, and prints every score.  This script parses a captured console log and compares the scores
with tools/kvq.py, and the states of the esp-sr shaped interface with the replica in check_bitexact.py.

What "compares" means depends on the front end named in the log:

  integer, or float with the C version of the FFT    every score and every state must be equal (==)
  float with an assembly FFT                         the kernel uses fused multiply-add instructions, so its
                                                     output differs from the model in the last bits.  The script
                                                     reports how many scores differ, the largest difference, the
                                                     decisions that change at a probability of 0.5 and the states
                                                     that change, and fails if the largest score difference
                                                     exceeds --tolerance (in logit units).

For the float front end the log also holds the output of the FFT kernel in use and of a plain C FFT (ref_fft.c of
the test application, compiled without fused multiply-add) on two stretches of the recording.  The plain C FFT
must equal the model's FFT bit for bit: this shows that the target, or the emulator, computes single-precision
additions and multiplications as the model does.  The kernel in use is reported by its distance from it.

The script also prints the time per decision and per stage from the log.  The unit is that of the target's clock:
real microseconds on a board, thousands of executed instructions in QEMU started with "-icount shift=0".

Usage:  python -I -B check_target.py --log CONSOLE_LOG --pcm test.pcm [--tolerance 0.01]
"""
import argparse
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kvq                                                         # noqa: E402
from check_bitexact import vadn_states                             # noqa: E402


def fft_report(model, x, words):
    """words[(frame, kind)] -> text lines, number of failures"""
    bad, lines = 0, []
    for f in sorted({k[0] for k in words}):
        v = x[16000 + 40000 * f:16000 + 40000 * f + 512].astype(np.float32)[None, :]
        re, im = model.fft256(v)
        order = model.t["rev4"]                                # the kernels leave point i at position rev4[i]
        re, im = re[:, order], im[:, order]
        ref = np.empty(512, dtype=np.float32)
        ref[0::2], ref[1::2] = re[0], im[0]
        c = np.array(words[(f, "c")], dtype=np.uint32).view(np.float32)
        a = np.array(words[(f, "a")], dtype=np.uint32).view(np.float32)
        n_c = int(np.sum(c.view(np.uint32) != ref.view(np.uint32)))
        bad += n_c
        lines.append(f"FFT, stretch {f}: plain C against the model: {n_c} of 512 words differ; kernel in use "
                     f"against plain C: {int(np.sum(a.view(np.uint32) != c.view(np.uint32)))} words differ, largest "
                     f"difference {np.abs(a - c).max() / np.abs(c).max():.2e} of the largest value")
    return lines, bad


def fields(line):
    """'KV run hop 1 accel 0 kernels <name> decisions 1133 ...' -> {'hop': '1', 'accel': '0', 'decisions': '1133', ...}
    (the numeric fields; names may hold spaces)"""
    return dict(re.findall(r"(?<!\S)(\w+) (-?\d+)(?!\S)", line))


def time_report(runs, profs):
    lines = []
    if runs:
        lines.append("time per decision (microseconds on a board; thousands of instructions under -icount shift=0)")
        lines.append("  chunk  kernels                   mean     min     max   mean as a share of the chunk period "
                     "(a CPU load on a board only)")
    for line in runs:
        r = fields(line)
        n, hop = int(r["decisions"]), int(r["hop"])
        if n == 0:
            continue
        mean = int(r["us"]) / n
        name = line.split(" kernels ")[1].split(" decisions ")[0]
        extremes = f"{int(r['min_us']):7d} {int(r['max_us']):7d}" if "min_us" in r else "      -       -"
        lines.append(f"  {hop * 10:2d} ms  {name:22s} {mean:7.0f} {extremes}   {mean / (hop * 100):.2f} %")
    if profs:
        lines.append("stages (same unit): front end per 10 ms frame of input, per-decision part of the front end, "
                     "network with C kernels, network with accelerated kernels")
    for line in profs:
        r = fields(line)
        n, hop = int(r["decisions"]), int(r["hop"])
        if n == 0 or "chunks" not in r:
            continue
        acc = r.get("net_acc_us", r.get("net_pie_us", "0"))
        lines.append(f"  {hop * 10:2d} ms  frame {int(r['push_us']) / (int(r['chunks']) * hop):6.1f}   "
                     f"decision {int(r['features_us']) / n:7.1f}   network C {int(r['net_c_us']) / n:7.1f}   "
                     f"network accelerated {int(acc) / n:7.1f}")
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", required=True)
    ap.add_argument("--pcm", required=True, help="the 16 kHz int16 little-endian recording embedded in the application")
    ap.add_argument("--tolerance", type=float, default=0.01,
                    help="largest score difference accepted with an assembly FFT, in logit units (default 0.01)")
    args = ap.parse_args()
    here = os.path.dirname(os.path.abspath(__file__))
    x = np.fromfile(args.pcm, dtype="<i2").astype(np.int64)

    scores, states, runs, info, done, frontend, words, profs = {}, {}, [], [], False, "integer", {}, []
    with open(args.log, errors="replace") as f:
        for line in f:
            t = line.split()
            if len(t) < 2 or t[0] != "KV":
                continue
            if t[1] == "s":
                vals = [int(v, 16) for v in t[4:]]
                scores.setdefault((int(t[2]), int(t[3])), []).extend(v - (1 << 32) if v >> 31 else v for v in vals)
            elif t[1] == "v":
                states[(int(t[2]), int(t[3]))] = np.array([int(c) for c in t[4]], dtype=np.uint8)
            elif t[1] == "f":
                words.setdefault((int(t[2]), t[3]), []).extend(int(v, 16) for v in t[4:])
            elif t[1] == "run":
                runs.append(line.strip())
            elif t[1] == "frontend":
                frontend = " ".join(t[2:])
                info.append(line.strip())
            elif t[1] == "prof":
                profs.append(line.strip())
            elif t[1] in ("sys", "cfg", "samples", "selftest", "fft"):
                info.append(line.strip())
            elif t[1] == "clock" and int(t[3]) > 0 and int(t[5]) > 0:
                info.append(f"clock: {int(t[3])} cycles of the CPU in {int(t[5])} us of esp_timer: "
                            f"{int(t[3]) / int(t[5]):.2f} MHz (in an emulator this is not a clock)")
            elif t[1] == "fftbench":
                info.append(f"FFT of one frame, warm, mean of {t[3]} calls: kernel in use {int(t[5]) / int(t[3]):.1f}, "
                            f"plain C {int(t[7]) / int(t[3]):.1f} (unit of the time tables)")
            elif t[1] == "done":
                done = True
    for line in info + runs + profs + time_report(runs, profs):
        print(line)
    is_float = frontend.startswith("float")
    exact = not (is_float and "assembly" in frontend)
    model = kvq.FixedModel(kvq.load_net(os.path.join(here, "kilovad_q.json")), frontend="float" if is_float else "int")
    bad = 0 if done and scores and states else 1
    if not done:
        print("the log has no 'KV done' line: the run is incomplete")
    if words:
        lines, n = fft_report(model, x, words)
        bad += n
        print("\n".join(lines))
    worst = 0.0
    for (hop, accel), got in sorted(scores.items()):
        got = np.array(got, dtype=np.int64)
        _, ref = model.scores(x, hop)
        kern = "accelerated" if accel else "C"
        if len(got) != len(ref):
            bad += max(len(got), len(ref))
            print(f"scores: chunk {hop * 10} ms, {kern} kernels: {len(got)} scores in the log, {len(ref)} from the model")
            continue
        n = int(np.sum(got != ref))
        if exact:
            bad += n
            print(f"scores: chunk {hop * 10} ms, {kern} kernels: {len(ref)} decisions, {n} differ")
        else:
            diff = np.abs(got - ref) / 65536.0
            worst = max(worst, float(diff.max()))
            print(f"scores: chunk {hop * 10} ms, {kern} kernels: {len(ref)} decisions, {n} scores differ, largest "
                  f"difference {diff.max():.5f}, rms {np.sqrt(np.mean(diff ** 2)):.6f} (logit units); "
                  f"{int(np.sum((got >= 0) != (ref >= 0)))} decisions change at probability 0.5")
    for (hop, mode), got in sorted(states.items()):
        ref = vadn_states(x, model.scores(x, hop)[1], hop, mode, 128, 1000)
        n = int(np.sum(got != ref)) if len(got) == len(ref) else max(len(got), len(ref))
        if exact or len(got) != len(ref):
            bad += n
        print(f"interface: chunk {hop * 10} ms, mode {mode}: {len(ref)} states, {n} differ")
    if exact:
        print("RESULT:", "target output equals the model" if bad == 0 else "MISMATCH")
    else:
        if worst > args.tolerance:
            bad += 1
        print("RESULT:", f"target output within {args.tolerance} of the model (largest difference {worst:.5f})"
              if bad == 0 else f"MISMATCH (largest difference {worst:.5f}, tolerance {args.tolerance})")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
