# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""common.py -- access to the playground around the port: the kiloVAD checkpoint, the float reference and the data.

The port folder contains no model file and no audio.  The scripts that need them take the playground root (the
folder that holds kiloVAD/, ten-vad/, ESC-50-master/ and vad-compare/) from --playground or from the environment
variable KILOVAD_PLAYGROUND; by default it is the parent of the port folder.

The checkpoint is read only through vad-compare/scripts/safe_load.py (torch.load with weights_only=True and an
explicit allow-list), never by unpickling arbitrary objects.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)


def playground(arg=None):
    root = arg or os.environ.get("KILOVAD_PLAYGROUND") or os.path.dirname(PORT)
    scripts = os.path.join(root, "vad-compare", "scripts")
    if not os.path.isfile(os.path.join(scripts, "vadlib.py")):
        sys.exit(f"playground not found at {root}: pass --playground")
    if scripts not in sys.path:
        sys.path.insert(0, scripts)
    return root


def float_model():
    """(vadlib module, folded float weights as numpy arrays).  Call playground() first."""
    import torch
    torch.set_num_threads(2)
    import vadlib as V
    wts = V.kilo_folded()
    folded = {}
    for name, (w, b) in wts.items():
        folded[name] = (w.detach().numpy().astype("float64"), None if b is None else b.detach().numpy().astype("float64"))
    return V, wts, folded


def testset():
    """List of (name, int16 samples at 16 kHz) of the TEN VAD test set, and the label segments."""
    import numpy as np
    import evallib as E
    import run_all as R
    files = R.file_list("testset")
    audio = [R.load_audio(f, 0.0) for f in files]
    names = np.array([os.path.basename(f) for f in files])
    segs = E.load_labels({"files": names})
    return [(str(n), a) for n, a in zip(names, audio)], segs


def esc50(step=1):
    """Every step-th clip of ESC-50 as (name, category, int16 samples at 16 kHz)."""
    import csv
    import run_all as R
    import vadlib as V
    with open(os.path.join(V.ESC50, "meta", "esc50.csv")) as f:
        rows = list(csv.DictReader(f))
    out = []
    for row in rows[::step]:
        out.append((row["filename"], row["category"], R.load_audio(os.path.join(V.ESC50, "audio", row["filename"]), 0.0)))
    return out
