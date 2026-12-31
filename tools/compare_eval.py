#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""compare_eval.py -- evaluate a console log of test_apps/compare: kiloVAD and VADNet on the same recordings.

The log holds the state of VADNet per 32 ms frame for every setting that was run, the scores of kiloVAD per
decision and the states of its esp-sr shaped interface (see test_apps/compare/main/compare_main.c).  The clips
are identified through the list that tools/make_audio_image.py wrote next to the audio image.

For the TEN VAD test set the protocol is the one of evaluate.py (evallib of the playground): decisions are put on
a common 10 ms grid, shifted by the answer delay that suits the detector best, and compared with the labels;
recall is the share of speech ticks reported as speech, the false positive rate the share of pause ticks reported
as speech.  VADNet has no score: its operating curve is the set of points of the threshold sweep, and its AUC is
the area under that curve (the AUC of a score with as many levels as thresholds).

For an ESC-50 image (no speech in it) the share of frames reported as speech is printed per setting; with
--testset-json (the JSON of a test set evaluation) also at the settings that gave equal recall there.

Usage:  python -I -B compare_eval.py --log RUN.log --image AUDIO.bin.json [--json OUT.json]
                                     [--testset-json TESTSET.json] [--playground DIR]
"""
import argparse
import json
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))     # the interpreter runs isolated (-I)
import common                                                      # noqa: E402
import kvq                                                         # noqa: E402
import evaluate as ev                                              # noqa: E402

FS = kvq.FS
DELAYS = np.round(np.arange(0.0, 0.5001, 0.01), 2)      # answer delays tried for a detector that gives states


def parse(path):
    run = {"sys": {}, "mem": {}, "modes": {}, "setthr": [], "setenergy": [], "passes": {}, "kilo": {}, "times": {},
           "done": False}
    with open(path, errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line.startswith("CMP "):
                continue
            w = line.split()
            if w[1] == "sys":
                run["sys"] = dict(zip(w[2::2], w[3::2]))
            elif w[1] == "mem":
                run["mem"][w[2]] = {"internal": int(w[4]), "spiram": int(w[6])}
            elif w[1] == "mode":
                run["modes"].setdefault(w[2], {})[int(w[3])] = {"thr": float(w[5]), "energy_thr": float(w[7]),
                                                                "chunk": int(w[9])}
            elif w[1] in ("setthr", "setenergy"):
                run[w[1]].append({"engine": w[2], "ask": float(w[4]), "ret": int(w[6]), "got": float(w[8])})
            elif w[1] == "cleancheck":
                run["cleancheck"] = {"engine": w[2], "frames": int(w[4]), "differ": int(w[6])}
            elif w[1] == "pass":
                run["passes"][int(w[2])] = {"engine": w[3], "mode": int(w[5]), "thr": float(w[7]),
                                            "min_speech": int(w[9]), "min_noise": int(w[11]),
                                            "energy_thr": float(w[13]), "chunk": int(w[15]), "states": {}}
            elif w[1] == "v":
                n = int(w[4])
                bits = np.array([int(c, 16) >> (3 - k) & 1 for c in (w[5] if len(w) > 5 else "") for k in range(4)],
                                dtype=bool)[:n]
                assert len(bits) == n, line[:60]
                run["passes"][int(w[2])]["states"][int(w[3])] = bits
            elif w[1] == "kilo":
                m = re.match(r"CMP kilo (\d+) hop (\d+) frontend (.*) kernels (.*)", line)
                run["kilo"][int(m.group(1))] = {"hop": int(m.group(2)), "frontend": m.group(3), "kernels": m.group(4),
                                                "scores": {}}
            elif w[1] == "k":
                vals = np.array([int(w[5][i:i + 8], 16) for i in range(0, len(w[5]), 8)], dtype=np.uint32)
                d = run["kilo"][int(w[2])]["scores"].setdefault(int(w[3]), [])
                assert sum(len(v) for v in d) == int(w[4]), line[:60]
                d.append(vals.astype(np.int32))
            elif w[1] == "time":
                run["times"][int(w[2])] = {"calls": int(w[4]), "us": int(w[6]), "min_us": int(w[8]), "max_us": int(w[10])}
            elif w[1] == "error":
                print("the board reported:", line)
            elif w[1] == "done":
                run["done"] = True
    for k in run["kilo"].values():
        k["scores"] = {c: np.concatenate(v) for c, v in k["scores"].items()}
    return run


def state_series(p, clips):
    return [((np.arange(len(p["states"][c])) + 1) * p["chunk"] / FS, p["states"][c].astype(np.float64))
            for c in range(len(clips))]


def best_point(E, V, series, segs):
    """Recall and false positive rate of a series of states at the delay where recall - FPR is largest."""
    best = None
    for d in DELAYS:
        lab, hard = ev.grid(E, V, series, segs, d)
        r, f = ev.rates(lab, hard >= 0.5)
        if best is None or r - f > best[0] - best[1]:
            best = (r, f, float(d))
    return best


KILO_MODES = ((0.5, 0.5), (0.9029, 0.7626), (0.9029, 0.9029), (0.93, 0.93), (0.945, 0.945))    # kilovad_vadn.c


def two_thresholds(p, on, off):
    """Raw decision of a mode of the kiloVAD interface: speech from p > on until p < off."""
    out = np.zeros(len(p), dtype=np.float64)
    state = False
    for i, v in enumerate(p):
        state = v > on if not state else not v < off
        out[i] = state
    return out


def nearest_modes(title, vad, kilo):
    """For every VADNet mode the kiloVAD mode whose recall is nearest; rows are (mode, recall, fpr)."""
    print(title)
    out = []
    for m, r, f in vad:
        km, kr, kf = min(kilo, key=lambda k: abs(k[1] - r))
        out.append({"vadnet_mode": m, "vadnet_recall": r, "vadnet_fpr": f, "kilo_mode": km, "kilo_recall": kr,
                    "kilo_fpr": kf})
        print(f"  VADNet mode {m}: recall {100 * r:.2f} FPR {100 * f:.2f} -> kiloVAD mode {km}: recall {100 * kr:.2f} "
              f"FPR {100 * kf:.2f}")
    return out


def interp(x, xs, ys):
    """ys at x along a curve given by points sorted by xs (linear between points; None outside)."""
    xs, ys = np.asarray(xs), np.asarray(ys)
    if x < xs.min() or x > xs.max():
        return None
    return float(np.interp(x, xs, ys))


def testset_report(run, clips, out):
    import evallib as E
    import vadlib as V
    from sklearn.metrics import roc_auc_score, roc_curve
    files, segs = common.testset()
    files, segs = files[:len(clips)], segs[:len(clips)]              # an image made with --first holds fewer
    assert [n for n, _ in files] == [c["name"] for c in clips], "the image does not hold the test set in its order"
    assert all(len(a) == c["samples"] for (_, a), c in zip(files, clips))

    # ---- kiloVAD: scores
    for kid, k in sorted(run["kilo"].items()):
        chunk = k["hop"] * kvq.HOP
        series = []
        for c in range(len(clips)):
            s = k["scores"].get(c, np.zeros(0, dtype=np.int32)).astype(np.float64) / 65536.0
            ends = ev.ends_of(clips[c]["samples"], k["hop"])
            assert len(ends) == len(s), (c, len(ends), len(s))
            series.append((ends / FS, ev.sigmoid(s)))
        m = ev.soft_report(E, V, series, segs, None)
        lab, sc = ev.grid(E, V, series, segs, m["delay_ms"] / 1000.0)
        fpr, tpr, thr = roc_curve(lab, sc)
        m["roc"] = {"fpr": fpr.tolist(), "tpr": tpr.tolist(), "thr": np.minimum(thr, 1.0).tolist()}
        m["hop"], m["frontend"], m["kernels"] = k["hop"], k["frontend"], k["kernels"]
        t = run["times"][kid]
        m["us_per_decision"] = t["us"] / t["calls"]
        m["min_us"], m["max_us"], m["decisions"] = t["min_us"], t["max_us"], t["calls"]
        out["kilo"][str(k["hop"])] = m
        print(f"kiloVAD, chunk {k['hop'] * 10} ms ({k['frontend']}; {k['kernels']}): AUC {m['auc']:.4f} at a delay of "
              f"{m['delay_ms']} ms | 0.5: recall {100 * m['recall_05']:.2f} FPR {100 * m['fpr_05']:.2f} | hysteresis: "
              f"recall {100 * m['recall_hyst']:.2f} FPR {100 * m['fpr_hyst']:.2f} | FPR at 90 % recall "
              f"{100 * m['fpr_recall90']:.2f} | {m['us_per_decision']:.0f} us per decision "
              f"({t['min_us']}..{t['max_us']})", flush=True)

    # ---- settings with the esp-sr interface
    # per engine the harness runs the five modes as shipped first, then the two threshold sweeps of 14 settings,
    # then (since 0.3.1) four settings that take the energy gate and the trigger lengths apart
    groups, seen = {}, {}
    for pid, p in sorted(run["passes"].items()):
        seen[p["engine"]] = seen.get(p["engine"], 0) + 1
        raw = p["min_speech"] <= 64 and p["min_noise"] <= 64
        kind = "modes" if seen[p["engine"]] <= 5 else "sweep" if seen[p["engine"]] <= 5 + 2 * 14 else "gate"
        groups.setdefault((p["engine"], "raw" if raw else "trigger", kind), []).append(pid)
    for key, pids in groups.items():
        engine, trig, kind = key
        rows = []
        for pid in pids:
            p = run["passes"][pid]
            series = state_series(p, clips)
            r, f, d = best_point(E, V, series, segs)
            t = run["times"][pid]
            rows.append({"id": pid, "mode": p["mode"], "thr": p["thr"], "min_speech": p["min_speech"],
                         "min_noise": p["min_noise"], "energy_thr": p["energy_thr"], "recall": r, "fpr": f,
                         "delay_ms": int(round(1000 * d)), "us_per_frame": t["us"] / t["calls"], "min_us": t["min_us"],
                         "max_us": t["max_us"], "frames": t["calls"],
                         "speech_share": float(np.mean(np.concatenate([s for _, s in series])))})
        entry = {"rows": rows}
        if kind == "sweep":
            # one delay for the whole curve, and the AUC of the score "highest threshold that still reports speech"
            order = sorted(range(len(pids)), key=lambda i: rows[i]["thr"])
            stack = [np.concatenate([run["passes"][pids[i]]["states"][c] for c in range(len(clips))]) for i in order]
            entry["not_nested"] = int(sum(np.sum(hi & ~lo) for lo, hi in zip(stack[:-1], stack[1:])))
            level = [sum(run["passes"][pids[i]]["states"][c].astype(np.int64) for i in order) for c in range(len(clips))]
            p0 = run["passes"][pids[0]]
            sser = [((np.arange(len(v)) + 1) * p0["chunk"] / FS, v.astype(np.float64)) for v in level]
            auc, delay = max(((roc_auc_score(*ev.grid(E, V, sser, segs, d)), float(d)) for d in DELAYS),
                             key=lambda t: t[0])
            entry["auc"], entry["auc_delay_ms"] = float(auc), int(round(1000 * delay))
            curve = []
            for i in order:
                lab, hard = ev.grid(E, V, state_series(run["passes"][pids[i]], clips), segs, delay)
                r, f = ev.rates(lab, hard >= 0.5)
                curve.append({"thr": rows[i]["thr"], "recall": r, "fpr": f})
            entry["curve"] = curve
        out["iface"]["/".join(key)] = entry
        print(f"\n{engine}, {'raw decisions' if trig == 'raw' else 'with trigger lengths'}, "
              f"{dict(modes='modes as shipped', sweep='threshold sweep', gate='gate and trigger lengths apart')[kind]} "
              f"(min speech {rows[0]['min_speech']} ms, min pause {rows[0]['min_noise']} ms, energy gate "
              f"{rows[0]['energy_thr']:g} dBFS):")
        for r in rows:
            print(f"  mode {r['mode']} thr {r['thr']:.4f}: recall {100 * r['recall']:6.2f} FPR {100 * r['fpr']:6.2f} "
                  f"(delay {r['delay_ms']:3d} ms), {r['us_per_frame']:.0f} us per frame ({r['min_us']}..{r['max_us']})")
        if kind == "sweep":
            print(f"  curve at one delay ({entry['auc_delay_ms']} ms): area under it {entry['auc']:.4f}; states that "
                  f"are speech at a higher threshold and not at a lower one: {entry['not_nested']}")
            print("   ", "; ".join(f"{c['thr']:g}: {100 * c['recall']:.1f} / {100 * c['fpr']:.1f}" for c in entry["curve"]))

    # ---- the modes of the two interfaces side by side
    k3 = next((k for k in run["kilo"].values() if k["hop"] == 3), None)
    vmodes = run["modes"].get("vadnet")
    if k3 is not None and vmodes:
        chunk = 3 * kvq.HOP
        kraw = []
        for mode, (on, off) in enumerate(KILO_MODES):
            series = []
            for c in range(len(clips)):
                p = ev.sigmoid(k3["scores"].get(c, np.zeros(0)).astype(np.float64) / 65536.0)
                series.append((ev.ends_of(clips[c]["samples"], 3) / FS, two_thresholds(p, on, off)))
            r, f, d = best_point(E, V, series, segs)
            kraw.append((mode, r, f))
            print(f"kiloVAD mode {mode} ({on:g} / {off:g}), raw decisions, chunk 30 ms: recall {100 * r:.2f} FPR "
                  f"{100 * f:.2f} (delay {1000 * d:.0f} ms)")
        out["kilo_raw_modes"] = [{"mode": m, "recall": r, "fpr": f} for m, r, f in kraw]
        vsweep = {round(r["thr"], 4): r for r in out["iface"].get("vadnet/raw/sweep", {}).get("rows", [])}
        vraw_modes = [(m, vsweep[round(vmodes[m]["thr"], 4)]["recall"], vsweep[round(vmodes[m]["thr"], 4)]["fpr"])
                      for m in sorted(vmodes) if round(vmodes[m]["thr"], 4) in vsweep]
        out["nearest_raw"] = nearest_modes("\nnearest kiloVAD mode at matched recall, raw decisions:", vraw_modes, kraw)
        vt = out["iface"].get("vadnet/trigger/modes", {}).get("rows", [])
        kt = out["iface"].get("kilovad/trigger/modes", {}).get("rows", [])
        if vt and kt:
            out["nearest_trigger"] = nearest_modes(
                "nearest kiloVAD mode at matched recall, trigger lengths 128 / 1000 ms:",
                [(r["mode"], r["recall"], r["fpr"]) for r in vt], [(r["mode"], r["recall"], r["fpr"]) for r in kt])

    # ---- matched recall: kiloVAD at the recall of every VADNet point, and the other way round
    kref = out["kilo"].get("3") or next(iter(out["kilo"].values()), None)
    vraw = out["iface"].get("vadnet/raw/sweep")
    if kref and vraw:
        fpr, tpr = np.array(kref["roc"]["fpr"]), np.array(kref["roc"]["tpr"])
        print(f"\nmatched recall, kiloVAD chunk {kref['hop'] * 10} ms against VADNet raw decisions "
              f"(recall: FPR of VADNet / FPR of kiloVAD)")
        match = []
        for c in vraw["curve"]:
            kf = float(fpr[int(np.argmax(tpr >= c["recall"]))])
            match.append({"thr": c["thr"], "recall": c["recall"], "fpr_vadnet": c["fpr"], "fpr_kilo": kf})
            print(f"  VADNet thr {c['thr']:g}: recall {100 * c['recall']:.2f}: {100 * c['fpr']:.2f} / {100 * kf:.2f}")
        out["matched"] = match
        rec = [c["recall"] for c in vraw["curve"]][::-1]
        fp = [c["fpr"] for c in vraw["curve"]][::-1]
        out["vadnet_fpr_at_recall"] = {}
        for target in (0.60, 0.65, 0.70, 0.75, 0.80, 0.85, 0.90, 0.93, 0.95):
            v = interp(target, rec, fp)
            kf = float(fpr[int(np.argmax(tpr >= target))])
            out["vadnet_fpr_at_recall"][str(target)] = {"vadnet": v, "kilo": kf}
            print(f"  at {100 * target:.0f} % recall: VADNet " + (f"{100 * v:.2f}" if v is not None else "outside its "
                  "threshold range") + f", kiloVAD {100 * kf:.2f}")


def noise_report(run, clips, out, ref):
    """A set without speech: share of frames reported as speech."""
    cats = sorted({c["category"] for c in clips if c.get("category")})
    print(f"{len(clips)} clips of {len(cats)} classes, {sum(c['samples'] for c in clips) / FS:.0f} s")
    for kid, k in sorted(run["kilo"].items()):
        p = ev.sigmoid(np.concatenate([k["scores"].get(c, np.zeros(0)) for c in range(len(clips))]) / 65536.0)
        per_clip = [ev.sigmoid(k["scores"].get(c, np.zeros(0)) / 65536.0) for c in range(len(clips))]
        row = {"at_05": float(np.mean(p >= 0.5)), "hyst": float(np.mean(np.concatenate([ev.hysteresis(v) for v in per_clip]))),
               "decisions": len(p)}
        text = f"kiloVAD, chunk {k['hop'] * 10} ms: {100 * row['at_05']:.2f} % at 0.5, {100 * row['hyst']:.2f} % with hysteresis"
        if ref and str(k["hop"]) in ref["kilo"]:
            thr90 = ref["kilo"][str(k["hop"])]["thr_recall90"]
            row["at_recall90"] = float(np.mean(p >= thr90))
            text += f", {100 * row['at_recall90']:.2f} % at the threshold of 90 % recall"
            roc = ref["kilo"][str(k["hop"])]["roc"]
            row["matched"] = []
            for m in ref.get("matched", []) if k["hop"] == 3 else []:
                thr = roc["thr"][int(np.argmax(np.array(roc["tpr"]) >= m["recall"]))]
                row["matched"].append({"vadnet_thr": m["thr"], "recall": m["recall"], "kilo_thr": thr,
                                       "share": float(np.mean(p >= thr))})
        out["kilo"][str(k["hop"])] = row
        print(text, flush=True)
    for pid, p in sorted(run["passes"].items()):
        st = [p["states"][c] for c in range(len(clips))]
        row = {"engine": p["engine"], "mode": p["mode"], "thr": p["thr"], "min_speech": p["min_speech"],
               "min_noise": p["min_noise"], "energy_thr": p["energy_thr"], "share": float(np.mean(np.concatenate(st))),
               "clips": float(np.mean([np.any(v) for v in st]))}
        out["passes"].append(row)
        print(f"  {p['engine']:7s} mode {p['mode']} thr {p['thr']:.4f} min speech {p['min_speech']:4d} ms, min pause "
              f"{p['min_noise']:4d} ms, gate {p['energy_thr']:6.1f}: {100 * row['share']:6.2f} % of frames, "
              f"{100 * row['clips']:5.1f} % of clips")
    k3 = out["kilo"].get("3", {})
    if k3.get("matched"):
        print("matched recall on the test set (VADNet raw decisions / kiloVAD chunk 30 ms), share of frames reported "
              "as speech here:")
        raw = {round(r["thr"], 4): r["share"] for r in out["passes"] if r["engine"] == "vadnet" and r["min_speech"] <= 64}
        for m in k3["matched"]:
            v = raw.get(round(m["vadnet_thr"], 4))
            m["vadnet_share"] = v
            print(f"  recall {100 * m['recall']:.2f} % (VADNet thr {m['vadnet_thr']:g}, kiloVAD thr {m['kilo_thr']:.4f}): "
                  f"{100 * v:.2f} / {100 * m['share']:.2f}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", required=True)
    ap.add_argument("--image", required=True, help="the .json that make_audio_image.py wrote next to the image")
    ap.add_argument("--json")
    ap.add_argument("--testset-json")
    ap.add_argument("--playground")
    args = ap.parse_args()
    common.playground(args.playground)
    with open(args.image) as f:
        image = json.load(f)
    clips = image["clips"]
    run = parse(args.log)
    if not run["done"]:
        print("WARNING: the log has no end marker")
    print("system:", " ".join(f"{k} {v}" for k, v in run["sys"].items()))
    print("heap taken:", "; ".join(f"{k}: internal {v['internal']}, PSRAM {v['spiram']}" for k, v in run["mem"].items()))
    for eng, modes in run["modes"].items():
        print(f"{eng}: threshold of the modes 0..4: " + ", ".join(f"{modes[m]['thr']:g}" for m in sorted(modes))
              + f"; energy gate {modes[0]['energy_thr']:g} dBFS; chunk {modes[0]['chunk']} samples")
    for eng in sorted({s["engine"] for s in run["setthr"]}):
        print(f"{eng}: set_det_threshold asked -> returned, got: "
              + "; ".join(f"{s['ask']:g} -> {s['ret']}, {s['got']:g}" for s in run["setthr"] if s["engine"] == eng))
        print(f"{eng}: set_energy_threshold asked -> returned, got: "
              + "; ".join(f"{s['ask']:g} -> {s['ret']}, {s['got']:g}" for s in run["setenergy"] if s["engine"] == eng))
    if "cleancheck" in run:
        c = run["cleancheck"]
        print(f"clean() against a fresh instance ({c['engine']}): {c['frames']} frames, {c['differ']} differ")
    out = {"set": image["set"], "gain_db": image["gain_db"], "sys": run["sys"], "mem": run["mem"], "modes": run["modes"],
           "setthr": run["setthr"], "setenergy": run["setenergy"], "kilo": {}, "iface": {}, "passes": []}
    print(f"\nset: {image['set']}, level {image['gain_db']:+g} dB")
    if image["set"] == "testset":
        testset_report(run, clips, out)
    else:
        ref = None
        if args.testset_json:
            with open(args.testset_json) as f:
                ref = json.load(f)
        noise_report(run, clips, out, ref)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(out, f)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
