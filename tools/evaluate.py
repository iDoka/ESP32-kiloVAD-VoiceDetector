#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""evaluate.py -- quality of the fixed-point port against the float kiloVAD, with the protocol of the playground.

Scores of the port come from host/kilovad_cli (proved equal to the Python model and to the target by the other
checks); scores of the float model are the stored ones of the playground (vad-compare/results, stride 10 ms on the
TEN VAD test set, 50 ms on ESC-50).  Reported:

  - share of decisions that differ from the float model at three thresholds, per chunk size;
  - on the common 10 ms grid with the best answer delay (evallib): AUC, recall / false positive rate at 0.5 and
    with the kiloVAD hysteresis, and the ESC-50 share of positive decisions at the threshold of 90 % recall;
  - the esp-sr shaped interface, mode by mode: recall / false positive rate, and the ESC-50 share of speech chunks;
  - with --variants: the same network at other word lengths (Python model, slow), the reason for 16 bits.

Usage:  python -I -B evaluate.py --cli BUILD/kilovad_cli --work SCRATCH_DIR [--playground DIR] [--variants]
"""
import argparse
import json
import os
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common                                                      # noqa: E402
import kvq                                                         # noqa: E402

HI, LO = 0.9029, 0.7626
DELAYS = np.round(np.arange(0.0, 0.3001, 0.01), 2)


def sigmoid(v):
    return 1.0 / (1.0 + np.exp(-np.asarray(v, dtype=np.float64)))


def hysteresis(prob):
    out, state = np.zeros(len(prob), dtype=bool), False
    for k, p in enumerate(prob):
        state = (p >= LO) if state else (p > HI)
        out[k] = state
    return out


def ends_of(n, hop):
    chunk = hop * kvq.HOP
    ends = np.arange(chunk, n + 1, chunk)
    return ends[ends >= kvq.WIN]


class Runner:
    def __init__(self, cli, work):
        self.cli = cli
        self.pcm, self.res = os.path.join(work, "in.pcm"), os.path.join(work, "out.bin")

    def scores(self, a, hop):
        a.astype("<i2").tofile(self.pcm)
        subprocess.run([self.cli, "scores", str(hop), self.pcm, self.res], check=True)
        return np.fromfile(self.res, dtype="<i4").astype(np.float64) / 65536.0

    def states(self, a, hop, mode, min_speech, min_noise):
        a.astype("<i2").tofile(self.pcm)
        subprocess.run([self.cli, "vadn", str(hop), str(mode), str(min_speech), str(min_noise), self.pcm, self.res],
                       check=True)
        return np.fromfile(self.res, dtype=np.uint8).astype(bool)

    def clean(self):
        for f in (self.pcm, self.res):
            if os.path.exists(f):
                os.remove(f)


def grid(E, V, series, segs, delay):
    lab, sc = [], []
    for (avail, val), seg in zip(series, segs):
        ticks = np.arange(E.T_START, seg[-1][1] - 1e-9, E.TICK)
        lab.append(V.label_at(ticks - delay, seg))
        sc.append(E.on_grid(avail, np.asarray(val, dtype=np.float64), ticks))
    lab, sc = np.concatenate(lab), np.concatenate(sc)
    return lab[lab >= 0], sc[lab >= 0]


def rates(lab, hard):
    return float(np.mean(hard[lab == 1])), float(np.mean(hard[lab == 0]))


def soft_report(E, V, series, segs, esc_prob):
    """series: per file (time available, probability)."""
    from sklearn.metrics import roc_auc_score, roc_curve
    best = max(((roc_auc_score(*grid(E, V, series, segs, d)), d) for d in DELAYS), key=lambda t: t[0])
    lab, sc = grid(E, V, series, segs, best[1])
    r05, f05 = rates(lab, sc >= 0.5)
    hyst = [(t, hysteresis(p)) for t, p in series]
    lab_h, hard = grid(E, V, hyst, segs, best[1])
    rh, fh = rates(lab_h, hard >= 0.5)
    fpr, tpr, thr = roc_curve(lab, sc)
    k = int(np.argmax(tpr >= 0.90))
    out = {"auc": float(best[0]), "delay_ms": int(round(1000 * best[1])), "recall_05": r05, "fpr_05": f05,
           "recall_hyst": rh, "fpr_hyst": fh, "thr_recall90": float(thr[k]), "fpr_recall90": float(fpr[k])}
    if esc_prob is not None:
        allp = np.concatenate(esc_prob)
        out["esc_at_recall90"] = float(np.mean(allp >= thr[k]))
        out["esc_05"] = float(np.mean(allp >= 0.5))
        out["esc_hyst"] = float(np.mean(np.concatenate([hysteresis(p) for p in esc_prob])))
    return out


def show(title, m):
    esc = (f" | ESC-50: {100 * m['esc_at_recall90']:5.2f} % at 90 % recall, {100 * m['esc_05']:5.2f} % at 0.5, "
           f"{100 * m['esc_hyst']:5.2f} % with hysteresis") if "esc_05" in m else ""
    print(f"{title:22s} AUC {m['auc']:.4f} (delay {m['delay_ms']:3d} ms) | 0.5: recall {100 * m['recall_05']:5.2f} "
          f"FPR {100 * m['fpr_05']:5.2f} | hysteresis: recall {100 * m['recall_hyst']:5.2f} FPR "
          f"{100 * m['fpr_hyst']:5.2f} | FPR at 90 % recall {100 * m['fpr_recall90']:5.2f}{esc}", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--playground")
    ap.add_argument("--variants", action="store_true")
    ap.add_argument("--out", help="write the numbers as JSON")
    args = ap.parse_args()
    common.playground(args.playground)
    import evallib as E
    import vadlib as V
    os.makedirs(args.work, exist_ok=True)
    run = Runner(args.cli, args.work)
    res_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(E.__file__))), "results")
    ft, fe = np.load(os.path.join(res_dir, "scores_testset.npz")), np.load(os.path.join(res_dir, "scores_esc50.npz"))
    files, segs = common.testset()
    assert [n for n, _ in files] == [str(n) for n in ft["files"]]
    st, se = int(ft["cnn_stride"]), int(fe["cnn_stride"])
    esc = common.esc50(1)
    esc_idx = {str(n): i for i, n in enumerate(fe["files"])}
    result = {}

    for hop in (1, 3, 5):
        chunk = hop * kvq.HOP
        fx, fl, changed, n_dec = [], [], np.zeros(3), 0
        for i, (_, a) in enumerate(files):
            ends = ends_of(len(a), hop)
            q = run.scores(a, hop)
            f = ft[f"kilo/{i}"][(ends - kvq.WIN) // st].astype(np.float64)
            fx.append((ends / kvq.FS, sigmoid(q)))
            fl.append((ends / kvq.FS, sigmoid(f)))
            changed += [np.sum((sigmoid(q) >= t) != (sigmoid(f) >= t)) for t in (0.5, LO, HI)]
            n_dec += len(ends)
        esc_fx, esc_fl, esc_changed, n_esc = None, None, np.zeros(3), 0
        if hop in (3, 5):
            esc_fx = [sigmoid(run.scores(a, hop)) for _, _, a in esc]
        if hop == 5 and chunk % se == 0:
            esc_fl = []
            for (name, _, a), q in zip(esc, esc_fx):
                ends = ends_of(len(a), hop)
                f = sigmoid(fe[f"kilo/{esc_idx[os.path.basename(name)]}"][(ends - kvq.WIN) // se])
                esc_fl.append(f)
                esc_changed += [np.sum((q >= t) != (f >= t)) for t in (0.5, LO, HI)]
                n_esc += len(ends)
        print(f"\nchunk {hop * 10} ms: {n_dec} decisions on the test set; differ from float at 0.5 / {LO} / {HI}: "
              + " / ".join(f"{100 * c / n_dec:.3f} %" for c in changed)
              + (f"; ESC-50, {n_esc} decisions: " + " / ".join(f"{100 * c / n_esc:.3f} %" for c in esc_changed)
                 if n_esc else ""))
        mf, mq = soft_report(E, V, fl, segs, esc_fl), soft_report(E, V, fx, segs, esc_fx)
        show("  float", mf)
        show("  fixed point", mq)
        result[f"hop{hop}"] = {"decisions": n_dec, "changed": (changed / n_dec).tolist(), "float": mf, "fixed": mq,
                               "esc_changed": (esc_changed / n_esc).tolist() if n_esc else None}
        if hop != 3:
            continue
        for min_speech, min_noise in ((128, 1000), (60, 240)):
            print(f"  esp-sr shaped interface, shortest speech {min_speech} ms, shortest pause {min_noise} ms")
            for mode in range(5):
                ser = []
                for _, a in files:
                    s = run.states(a, hop, mode, min_speech, min_noise)
                    ser.append(((np.arange(len(s)) + 1) * chunk / kvq.FS, s))
                best = None
                for d in DELAYS:
                    lab, hard = grid(E, V, ser, segs, d)
                    r, f = rates(lab, hard >= 0.5)
                    if best is None or r - f > best[0] - best[1]:
                        best = (r, f, d)
                es = [run.states(a, hop, mode, min_speech, min_noise) for _, _, a in esc]
                row = {"recall": best[0], "fpr": best[1], "delay_ms": int(round(1000 * best[2])),
                       "esc_share": float(np.mean(np.concatenate(es))),
                       "esc_clips": float(np.mean([np.any(v) for v in es]))}
                print(f"    mode {mode}: recall {100 * row['recall']:5.2f} FPR {100 * row['fpr']:5.2f} "
                      f"(delay {row['delay_ms']:3d} ms) | ESC-50: {100 * row['esc_share']:5.2f} % of chunks, "
                      f"{100 * row['esc_clips']:5.1f} % of clips", flush=True)
                result[f"hop{hop}"][f"mode{mode}_{min_speech}_{min_noise}"] = row
    run.clean()

    if args.variants:
        from sklearn.metrics import roc_auc_score
        _, _, folded = common.float_model()
        with open(os.path.join(common.HERE, "calibration.json")) as f:
            peaks = json.load(f)["peaks"]
        print("\nword lengths (Python model, chunk 10 ms, test set); differ from float at 0.5; AUC at 120 ms delay")
        result["variants"] = {}
        for act, wb, hr, dc in ((16, 16, 4.0, True), (16, 16, 4.0, False), (16, 8, 4.0, True), (8, 16, 2.0, True),
                                (8, 8, 2.0, True)):
            model = kvq.FixedModel(kvq.quantize(folded, peaks, act_bits=act, w_bits=wb, headroom=hr),
                                   dc_correction=dc)
            diff = n = 0
            ser, ref = [], []
            for i, (_, a) in enumerate(files):
                ends, q = model.scores(a, 1)
                f = ft[f"kilo/{i}"][(ends - kvq.WIN) // st].astype(np.float64)
                diff += int(np.sum((q >= 0) != (f >= 0)))
                n += len(ends)
                ser.append((ends / kvq.FS, sigmoid(q / 65536.0)))
            auc = roc_auc_score(*grid(E, V, ser, segs, 0.12))
            name = f"{act}-bit activations, {wb}-bit weights" + ("" if dc else ", no mean removal")
            print(f"  {name:48s} {100 * diff / n:6.3f} %   AUC {auc:.4f}   saturations "
                  f"{sum(model.sat_count.values())}", flush=True)
            result["variants"][name] = {"changed": diff / n, "auc": float(auc)}
    if args.out:
        with open(args.out, "w") as f:
            json.dump(result, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
