#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""calibrate.py -- largest absolute value of every tensor of the float model, for the choice of the number formats.

Calibration data: the first ten recordings of the TEN VAD test set (decision every 10 ms) and every fifth clip of
ESC-50 (decision every 50 ms).  The result is written to calibration.json next to this script; gen_tables.py reads
it, so the tables can be regenerated from the checkpoint alone.

Usage:  python -I -B calibrate.py [--playground DIR]
"""
import argparse
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))     # the interpreter runs isolated (-I)
import common                                                      # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--playground")
    args = ap.parse_args()
    common.playground(args.playground)
    V, wts, _ = common.float_model()
    fe = V.FrontEnd("kilo")
    taps = {}
    n = 0
    files, _ = common.testset()
    for _, a in files[:10]:
        wins, _ = V.windows_of(a.astype(np.float64) / 32768.0, V.HOP)
        for i in range(0, len(wins), 2048):
            V.forward(wts, fe.features(wins[i:i + 2048]), taps=taps)
        n += len(wins)
    for name, _, a in common.esc50(5):
        wins, _ = V.windows_of(a.astype(np.float64) / 32768.0, 5 * V.HOP)
        if len(wins):
            V.forward(wts, fe.features(wins), taps=taps)
            n += len(wins)
    out = {"windows": n, "source": "TEN VAD test set files 1-10 (10 ms step), every fifth ESC-50 clip (50 ms step)",
           "peaks": {k: float(v) for k, v in taps.items()}}
    path = os.path.join(common.HERE, "calibration.json")
    with open(path, "w") as f:
        json.dump(out, f, indent=1)
        f.write("\n")
    for k, v in taps.items():
        print(f"{k:10s} {v:10.4f}")
    print("windows", n, "->", os.path.basename(path))


if __name__ == "__main__":
    main()
