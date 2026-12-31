#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""check_bitexact.py -- the C core (host build) against the bit-true Python model, score by score.

Runs host/kilovad_cli on every recording of the TEN VAD test set and on a sample of ESC-50 with several chunk
sizes and compares all scores with tools/kvq.py using ==.  A third set exercises the level-dependent parts of the
front end: test recordings attenuated by 20 to 80 dB, with and without a DC offset, and synthetic signals
(silence, constants, noise of one LSB, full-scale noise and square waves, loud bursts between silence).  Also
drives the esp-sr shaped interface and compares its states with a Python replica of the hysteresis and of the
trigger.

The front end of the model (integer or float) follows the one the binary was built with (`kilovad_cli info`), so
the same script checks kilovad_cli and kilovad_cli_f.

Usage:  python -I -B check_bitexact.py --cli BUILD/kilovad_cli --work SCRATCH_DIR [--playground DIR] [--esc-step 10]
"""
import argparse
import os
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))     # the interpreter runs isolated (-I)
import common                                                      # noqa: E402
import kvq                                                         # noqa: E402

MODES = ((0.5, 0.5), (0.9029, 0.7626), (0.9029, 0.9029), (0.93, 0.93), (0.945, 0.945))


def prob_to_score(p):
    p = np.float32(p)
    return int(np.rint(np.float32(np.log(p / (np.float32(1.0) - p))) * np.float32(65536.0)))


def vadn_states(x, scores, hop, mode, min_speech_ms, min_noise_ms):
    """Replica of kilovad_vadn.c for one channel."""
    chunk = hop * kvq.HOP
    chunk_ms = chunk * 1000 // kvq.FS
    ms = max(1, (min_speech_ms + chunk_ms - 1) // chunk_ms)
    mn = max(1, (min_noise_ms + chunk_ms - 1) // chunk_ms)
    on, off = prob_to_score(MODES[mode][0]), prob_to_score(MODES[mode][1])
    n = len(x) // chunk
    energy = (x[:n * chunk].astype(np.int64).reshape(n, chunk) ** 2).sum(axis=1) / chunk
    emin = 32768.0 ** 2 * 10.0 ** (-100.0 / 10.0)
    out = np.zeros(n, dtype=np.uint8)
    first = n - len(scores)                                  # chunks before the first decision
    raw = state = False
    sp = nz = 0
    for i in range(n):
        if i >= first:
            s = int(scores[i - first])
            raw = s >= off if raw else s > on
        avg = energy[max(0, i - ms + 1):i + 1].mean()
        if raw and avg >= emin:
            sp += 1
            nz = 0
        else:
            nz += 1
            sp = 0
        if not state and sp >= ms:
            state = True
        elif state and nz >= mn:
            state = False
        out[i] = state
    return out


def level_set(files):
    """Signals that drive the block exponent of the integer front end through its whole range."""
    rng = np.random.default_rng(20260)
    out = []
    for i, (db, dc) in enumerate(((20, 0), (40, 0), (60, 0), (80, 0), (40, 3000), (60, -20000), (20, 32000), (0, -9000))):
        name, a = files[(7 * i) % len(files)]
        v = np.rint(a[:16000 * 6].astype(np.float64) * 10.0 ** (-db / 20.0)) + dc
        out.append((f"{name} -{db} dB, DC {dc}", np.clip(v, -32768, 32767).astype(np.int16)))
    n = 16000 * 2
    t = np.arange(n)
    burst = np.zeros(n)
    burst[4000:5000] = rng.integers(-32768, 32768, 1000)
    burst[20000:20400] = 32767
    burst[26000:] = rng.integers(-1, 2, n - 26000)
    synth = {
        "silence": np.zeros(n), "constant 1": np.ones(n), "constant -32768": np.full(n, -32768),
        "constant 12345": np.full(n, 12345), "noise of one LSB": rng.integers(-1, 2, n),
        "noise of three LSB on DC 700": rng.integers(-3, 4, n) + 700,
        "full-scale noise": rng.integers(-32768, 32768, n),
        "full-scale square at half the sample rate": np.where(t % 2, 32767, -32768),
        "full-scale square at 100 Hz": np.where((t // 80) % 2, 32767, -32768),
        "bursts between silence": burst,
        "sine growing from 1 LSB to full scale": np.rint(np.sin(t * 0.3) * np.exp(np.log(32767.0) * t / n)),
        "one click": np.where(t == 9000, -32768, 0),
    }
    out.extend((k, np.asarray(v).astype(np.int16)) for k, v in synth.items())
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--playground")
    ap.add_argument("--esc-step", type=int, default=10)
    args = ap.parse_args()
    common.playground(args.playground)
    os.makedirs(args.work, exist_ok=True)
    pcm, res = os.path.join(args.work, "in.pcm"), os.path.join(args.work, "out.bin")
    info = subprocess.run([args.cli, "info"], check=True, capture_output=True, text=True).stdout
    frontend = "float" if "front end: float" in info else "int"
    print(info.strip().replace("\n", "; "), flush=True)
    model = kvq.FixedModel(kvq.load_net(os.path.join(common.HERE, "kilovad_q.json")), frontend=frontend)
    files, _ = common.testset()
    sets = [("TEN VAD test set", files, (1, 2, 3, 5, 7, 17, 18, 20))]
    esc = [(n, a) for n, _, a in common.esc50(args.esc_step)]
    sets.append((f"ESC-50, every {args.esc_step}th clip", esc, (3, 5)))
    sets.append(("levels and synthetic signals", level_set(files), (1, 3, 7)))
    bad_total = 0
    for title, items, hops in sets:
        for hop in hops:
            n_dec = n_bad = n_files = 0
            for name, a in items:
                a.astype("<i2").tofile(pcm)
                subprocess.run([args.cli, "scores", str(hop), pcm, res], check=True)
                got = np.fromfile(res, dtype="<i4").astype(np.int64)
                _, ref = model.scores(a, hop)
                if len(got) != len(ref):
                    print(f"  {name}: {len(got)} scores from C, {len(ref)} from the model")
                    n_bad += max(len(got), len(ref))
                else:
                    n_bad += int(np.sum(got != ref))
                n_dec += len(ref)
                n_files += 1
            bad_total += n_bad
            print(f"{title:28s} chunk {hop * 10:3d} ms: {n_files:4d} files, {n_dec:7d} decisions, {n_bad} differ",
                  flush=True)
    # the esp-sr shaped interface, one channel
    for hop, mode, ms, mn in ((3, 0, 128, 1000), (3, 1, 128, 1000), (5, 1, 128, 1000), (1, 2, 30, 200),
                              (3, 3, 90, 300), (5, 4, 128, 1000)):
        n_chunks = n_bad = 0
        for name, a in files:
            a.astype("<i2").tofile(pcm)
            subprocess.run([args.cli, "vadn", str(hop), str(mode), str(ms), str(mn), pcm, res], check=True)
            got = np.fromfile(res, dtype=np.uint8)
            ref = vadn_states(a, model.scores(a, hop)[1], hop, mode, ms, mn)
            n_bad += int(np.sum(got != ref)) if len(got) == len(ref) else max(len(got), len(ref))
            n_chunks += len(ref)
        bad_total += n_bad
        print(f"interface: chunk {hop * 10} ms, mode {mode}, min speech {ms} ms, min noise {mn} ms: "
              f"{n_chunks} states, {n_bad} differ", flush=True)
    for f in (pcm, res):
        if os.path.exists(f):
            os.remove(f)
    print("saturated activations in the model run:", {k: v for k, v in model.sat_count.items() if v} or "none")
    print("RESULT:", "bit-exact" if bad_total == 0 else f"{bad_total} differences")
    return 1 if bad_total else 0


if __name__ == "__main__":
    sys.exit(main())
