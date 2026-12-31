#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""evaluate_levels.py -- both front ends against the float original at reduced input levels.

The recordings of the TEN VAD test set are attenuated (int16 samples scaled and rounded), and the float original
and the Python model with the integer and with the float front end run on the same samples.  Printed per level:
the share of decisions at a probability of 0.5 that differ from the float original, the share that differ
between the two front ends, and the AUC on the 10 ms grid at a fixed answer delay.

The Python model is used directly (check_bitexact.py shows that the C core equals it).

Usage:  python -I -B evaluate_levels.py [--playground DIR] [--hop 3] [--levels 0 20 40] [--delay-ms 90]
"""
import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))     # the interpreter runs isolated (-I)
import common                                                      # noqa: E402
import kvq                                                         # noqa: E402
import evaluate as ev                                              # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--playground")
    ap.add_argument("--hop", type=int, default=3, help="chunk in frames of 10 ms")
    ap.add_argument("--levels", type=float, nargs="+", default=[0.0, 20.0, 40.0], help="attenuation in dB")
    ap.add_argument("--delay-ms", type=int, default=90)
    args = ap.parse_args()
    common.playground(args.playground)
    import torch
    torch.set_num_threads(2)
    import evallib as E
    import vadlib as V
    from sklearn.metrics import roc_auc_score

    net = kvq.load_net(os.path.join(common.HERE, "kilovad_q.json"))
    files, segs = common.testset()
    weights = V.kilo_folded()                                      # restricted loader inside
    delay = args.delay_ms / 1000.0
    for db in args.levels:
        gain = 10.0 ** (-db / 20.0)
        audio = [np.rint(a.astype(np.float64) * gain).astype(np.int16) for _, a in files]
        ref, ref_series = [], []
        for a in audio:
            ends = ev.ends_of(len(a), args.hop)
            raw = V.run_cnn("kilo", weights, a.astype(np.float64) / 32768.0, kvq.HOP, V.FrontEnd("kilo"))[1]
            logit = np.asarray(raw, dtype=np.float64)[(ends - kvq.WIN) // kvq.HOP]
            ref.append(logit)
            ref_series.append((ends / kvq.FS, ev.sigmoid(logit)))
        ref = np.concatenate(ref)
        print(f"{-db if db else 0:g} dB, chunk {args.hop * 10} ms, {len(ref)} decisions: float original AUC "
              f"{roc_auc_score(*ev.grid(E, V, ref_series, segs, delay)):.4f} (delay {args.delay_ms} ms)", flush=True)
        got = {}
        for frontend in ("int", "float"):
            model = kvq.FixedModel(net, frontend=frontend)
            scores, series = [], []
            for a in audio:
                ends, q = model.scores(a, args.hop)
                scores.append(q / 65536.0)
                series.append((ends / kvq.FS, ev.sigmoid(q / 65536.0)))
            got[frontend] = np.concatenate(scores)
            print(f"  {'integer' if frontend == 'int' else 'float':7s} front end: "
                  f"{100 * np.mean((got[frontend] >= 0) != (ref >= 0)):6.3f} % of the decisions differ from the "
                  f"float original, AUC {roc_auc_score(*ev.grid(E, V, series, segs, delay)):.4f}, largest score "
                  f"difference {np.abs(got[frontend] - ref).max():.3f}", flush=True)
        print(f"  the two front ends differ in {100 * np.mean((got['int'] >= 0) != (got['float'] >= 0)):.3f} % of "
              f"the decisions", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
