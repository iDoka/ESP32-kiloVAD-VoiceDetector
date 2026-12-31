#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""make_audio_image.py -- pack recordings into the image that test_apps/compare reads from its "audio" partition.

Image: "KVAU", number of clips (uint32), samples of every clip (uint32 each), then the 16-bit little-endian
samples of all clips at 16 kHz.  A list of the clips (name and samples, in the order of the image) is written
next to it as <image>.json; tools/compare_eval.py needs it.

Sets
  testset    the 30 recordings of the TEN VAD test set (262 s)
  esc50      a sample of ESC-50: clips in the order of meta/esc50.csv; of every class the --per-class clips that
             follow its first --skip-per-class ones (two images of 50 clips: --per-class 1, then the same with
             --skip-per-class 1)

Usage:  python -I -B make_audio_image.py --set testset|esc50 --out IMAGE [--gain-db -20] [--per-class 1]
                                         [--skip-per-class 0] [--limit-mb 14.1] [--first N] [--playground DIR]
"""
import argparse
import json
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))     # the interpreter runs isolated (-I)
import common                                                      # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--set", required=True, choices=("testset", "esc50"))
    ap.add_argument("--out", required=True)
    ap.add_argument("--gain-db", type=float, default=0.0, help="level change of the samples (scaled and rounded)")
    ap.add_argument("--per-class", type=int, default=1, help="esc50: clips taken from every class")
    ap.add_argument("--skip-per-class", type=int, default=0, help="esc50: clips of every class to pass over first")
    ap.add_argument("--limit-mb", type=float, default=14.1, help="size of the audio partition")
    ap.add_argument("--first", type=int, default=0, help="keep only the first N clips (for a quick trial)")
    ap.add_argument("--playground")
    args = ap.parse_args()
    common.playground(args.playground)
    if args.set == "testset":
        clips = [(name, None, a) for name, a in common.testset()[0]]
    else:
        seen, clips = {}, []
        for name, cat, a in common.esc50():
            k = seen.get(cat, 0)
            seen[cat] = k + 1
            if args.skip_per_class <= k < args.skip_per_class + args.per_class:
                clips.append((name, cat, a))
    if args.first:
        clips = clips[:args.first]
    gain = 10.0 ** (args.gain_db / 20.0)
    data = [np.clip(np.rint(a.astype(np.float64) * gain), -32768, 32767).astype("<i2") for _, _, a in clips]
    head = b"KVAU" + struct.pack("<I", len(data)) + b"".join(struct.pack("<I", len(d)) for d in data)
    size = len(head) + sum(2 * len(d) for d in data)
    if size > args.limit_mb * 1024 * 1024:
        sys.exit(f"{size} bytes do not fit {args.limit_mb} MB: take fewer clips")
    with open(args.out, "wb") as f:
        f.write(head)
        for d in data:
            f.write(d.tobytes())
    with open(args.out + ".json", "w") as f:
        json.dump({"set": args.set, "gain_db": args.gain_db,
                   "clips": [{"name": n, "category": c, "samples": len(d)} for (n, c, _), d in zip(clips, data)]}, f)
        f.write("\n")
    total = sum(len(d) for d in data)
    print(f"{len(data)} clips, {total} samples ({total / 16000:.1f} s), {size} bytes -> {args.out}")


if __name__ == "__main__":
    main()
