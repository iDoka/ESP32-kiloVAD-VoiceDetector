# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""kvq.py -- fixed-point kiloVAD: constant tables, weight quantisation and a bit-true numpy model of the C core.

Everything here is integer arithmetic on int64 arrays and mirrors components/kilovad/src operation for operation,
so that the scores of the C core can be compared with `==`.  The model works on a whole recording at once (frames
are taken from the absolute signal, windows are processed in batches), which makes it an independent check of the
streaming logic of the C core (history buffer, frame cache).

Number formats
  samples            int16
  pre-emphasised y   y = x[i-1] - 0.97 x[i], 0.97 = 31785 / 32768: exact in Q15 (int32); Q4 for the statistics of
                     the window; Q(4 + e) in the analysis of a frame, e = 0..15 being the block exponent of the
                     frame: the left shift that brings its largest sample just below 2^20
  spectrum           2 X in Q(4 + e) (int32), power (|2X|^2 >> 10) in 2^-2e LSB^2,
                     mel power in 2^-(12 + 2e) LSB^2 (int64), cross term in 2^-e of its unit; e is kept with the frame
  log2               Q10, of the mel power in 2^-12 LSB^2 (the exponent is taken off after the logarithm)
  feature            Q12 (|feature| <= 4.36 for 21 frames, so it fits int16)
  activations        int16 with a power-of-two scale per tensor, weights int16 with a power-of-two scale per layer
  score              logit difference speech - non-speech, Q16
"""
import json

import numpy as np

FS, WIN, HOP, NFFT, WLEN, NMEL, NFRAMES, PADW = 16000, 3200, 160, 512, 400, 64, 21, 56
PRE_Q15 = 31785                 # 0.97 in Q15
Y_SHIFT = 11                    # Q15 -> Q4
POW_SHIFT = 10                  # |2X|^2 in Q8 -> LSB^2
MEL_FRAC = 12
LOG_FRAC = 10
FEAT_FRAC = 12
SCORE_FRAC = 16
N_INTERIOR = 17                 # frames 2..18 do not touch the reflected window edges
EDGES = (0, 1, 19, 20)
FLOOR_K = 687195                # 1e-5 / 256 * 2^12 * 2^32: log floor = std_q4^2 * FLOOR_K / 2^32 in 2^-12 LSB^2
EXP_MAX = 15                    # largest block exponent of a frame
NORM_EPS = 5                    # 1e-5 in natural log units, expressed in the units of the feature denominator
NORM_K = 3277                   # 256 * 256 / 20, rounded: avoids a 64-bit division per band

# (name, kind, source tensor, destination tensor, relu, padding, dilation)
TOPOLOGY = (
    ("adapter",  "pw", "x",        "adapter",  True,  0, 1),
    ("conv0_dw", "dw", "adapter",  "conv0_dw", False, 5, 1),
    ("conv0_pw", "pw", "conv0_dw", "conv0_pw", True,  0, 1),
    ("block1",   "pw", "conv0_pw", "block1",   True,  0, 1),
    ("block2",   "pw", "block1",   "block2",   True,  0, 1),
    ("subA_dw",  "dw", "block2",   "subA_dw",  False, 8, 1),
    ("subA_pw",  "pw", "subA_dw",  "subA_pw",  True,  0, 1),
    ("subC_dw",  "dw", "subA_pw",  "subC_dw",  False, 8, 1),
    ("subC_pw",  "pw", "subC_dw",  "add",      False, 0, 1),
    ("skip",     "pw", "block2",   "add",      False, 0, 1),
    ("conv4_dw", "dw", "add",      "conv4_dw", False, 28, 2),
    ("conv4_pw", "pw", "conv4_dw", "conv4_pw", True,  0, 1),
    ("conv5",    "pw", "conv4_pw", "conv5",    True,  0, 1),
)


# ------------------------------------------------------------------------------------------------ constant tables
def mel_filterbank():
    """HTK mel triangles without area normalisation, 64 bands over 0..8000 Hz on 257 bins: (257, 64) float64."""
    def hz2mel(f):
        return 2595.0 * np.log10(1.0 + f / 700.0)

    def mel2hz(m):
        return 700.0 * (10.0 ** (m / 2595.0) - 1.0)

    freqs = np.linspace(0.0, FS / 2.0, NFFT // 2 + 1)
    pts = mel2hz(np.linspace(hz2mel(0.0), hz2mel(FS / 2.0), NMEL + 2))
    diff = pts[1:] - pts[:-1]
    slopes = pts[None, :] - freqs[:, None]
    down = -slopes[:, :-2] / diff[:-1]
    up = slopes[:, 2:] / diff[1:]
    return np.maximum(0.0, np.minimum(down, up))


def frontend_tables():
    t = {}
    n = np.arange(WLEN // 2 + 1)
    t["hann"] = np.round((0.5 - 0.5 * np.cos(2.0 * np.pi * n / WLEN)) * 32768.0).astype(np.int64)      # 201, 0..32768
    k = np.arange(NFFT // 2 + 1)
    cs = np.stack([np.cos(2.0 * np.pi * k / NFFT), np.sin(2.0 * np.pi * k / NFFT)], axis=1)
    t["cs"] = np.round(cs * 2.0 ** 30).astype(np.int64)                                                  # 257 x 2, Q30
    rev = np.zeros(256, dtype=np.int64)
    for i in range(256):
        rev[i] = int(format(i, "08b")[::-1], 2)
    t["rev"] = rev
    mq = np.round(mel_filterbank() * (1 << MEL_FRAC)).astype(np.int64)                                   # 257 x 64
    t["melq"] = mq
    start, count, coef = [], [], []
    for b in range(NMEL):
        nz = np.flatnonzero(mq[:, b])
        assert len(nz) and np.all(np.diff(nz) == 1), b
        start.append(int(nz[0])); count.append(len(nz)); coef.extend(int(v) for v in mq[nz, b])
    t["mel_start"], t["mel_count"], t["mel_coef"] = np.array(start), np.array(count), np.array(coef)
    # spectrum of the window itself: a constant of 1 (Q4) in every sample of a frame gives W[k] (Q4), kept as Q8
    full = np.concatenate([t["hann"], t["hann"][-2:0:-1]])                                               # 400
    ph = np.exp(-2j * np.pi * np.outer(k, np.arange(WLEN) + PADW) / NFFT)
    w = (ph * (full / 32768.0)[None, :]).sum(axis=1) * 256.0
    wq = np.stack([np.round(w.real), np.round(w.imag)], axis=1).astype(np.int64)
    kmax = int(np.flatnonzero(np.abs(wq).sum(axis=1))[-1])
    bc = int(np.sum(t["mel_start"] <= kmax))                                                             # bands to correct
    kw = int(t["mel_start"][bc - 1] + t["mel_count"][bc - 1])
    wq = wq[:kw].copy()
    t["dcw"], t["bc"], t["kw"] = wq, bc, kw
    w2 = (wq[:, 0] ** 2 + wq[:, 1] ** 2).astype(np.float64) / 65536.0
    t["dcd"] = np.round(w2 @ mq[:kw, :bc].astype(np.float64)).astype(np.int64)
    i = np.arange(256)
    t["log_lut"] = np.round((1 << LOG_FRAC) * np.log2(1.0 + (i + 0.5) / 256.0)).astype(np.int64)
    t.update(float_tables(bc, kw))
    return t


F32 = np.float32
PRE_F = F32(0.97)               # pre-emphasis of the float front end, as in the original
STD_EPS_Q12 = 1342              # 1e-5 of full scale in LSB, Q12 (0.32768 * 4096)
FLOOR_F = F32(1e-5 / 4096.0 ** 2)            # log floor per (std in Q12)^2, in LSB^2
MU_F = F32(1.0 / ((WIN + 1) * 16.0))         # sum of the Q4 samples -> mean in LSB
NORM_Q_F = F32(1.0 / (NFRAMES - 1))
NORM_EPS_F = F32(1e-5 * NFRAMES * (1 << LOG_FRAC) / np.log(2.0))
RSQRT_MAGIC = 0x5f3759df


def float_tables(bc, kw):
    """Tables of the float front end.  Everything is computed in double precision and rounded to float32 once, so
    the C core, this model and every target use the same constants (no cosf / sinf of a C library is involved)."""
    f = {}
    n = np.arange(WLEN)
    hann = 0.5 - 0.5 * np.cos(2.0 * np.pi * n / WLEN)
    f["hann_f"] = hann.astype(F32)
    # quarter wave of the twiddle factors of esp-dsp's radix-4 FFT for 256 complex points: cos(2 pi i / 512)
    q = np.cos(2.0 * np.pi * np.arange(129) / 512.0)
    q[128] = 0.0
    f["quarter_f"] = q.astype(F32)
    i = np.arange(512)
    fold = lambda j: np.where(j <= 128, f["quarter_f"][np.minimum(j, 128)],                          # noqa: E731
                              np.where(j <= 256, -f["quarter_f"][np.clip(256 - j, 0, 128)],
                                       np.where(j <= 384, -f["quarter_f"][np.clip(j - 256, 0, 128)],
                                                f["quarter_f"][np.clip(512 - j, 0, 128)])))
    f["w4"] = np.stack([fold(i), fold((i - 128) % 512)], axis=1).astype(F32)                         # cos, sin
    assert np.abs(f["w4"][:, 0] - np.cos(2 * np.pi * i / 512)).max() < 1e-7
    assert np.abs(f["w4"][:, 1] - np.sin(2 * np.pi * i / 512)).max() < 1e-7
    # order in which esp-dsp's radix-4 FFT leaves its output: base-4 digit reversal
    f["rev4"] = np.array([int("".join(reversed([str((j >> (2 * d)) & 3) for d in range(3, -1, -1)])), 4)
                          for j in range(256)])
    # Mel weights.  Between two neighbouring centre frequencies only two triangles are non-zero, the falling slope
    # of one band and the rising slope of the next, and they add up to one.  So a bin needs one weight (the rising
    # one, melf_up) and one multiplication: t = p * up goes to the upper band, p - t to the lower one.  melf_seg[s]
    # is the number of bins in the stretch below centre frequency s (s = 0..64; some hold no bin at all).
    m = mel_filterbank()
    def hz2mel(hz):
        return 2595.0 * np.log10(1.0 + hz / 700.0)
    edges = 700.0 * (10.0 ** (np.linspace(hz2mel(0.0), hz2mel(FS / 2.0), NMEL + 2) / 2595.0) - 1.0)
    freqs = np.arange(NFFT // 2) * (FS / NFFT)                            # bin 256 carries no weight
    assert m[NFFT // 2].max() < 1e-9
    seg = np.searchsorted(edges, freqs, side="right") - 1                 # stretch of every bin, 0..64
    assert seg.min() == 0 and seg.max() == NMEL and np.bincount(seg).min() >= 1
    up = np.where(seg < NMEL, m[np.arange(NFFT // 2), np.minimum(seg, NMEL - 1)],
                  1.0 - m[np.arange(NFFT // 2), NMEL - 1])
    rebuilt = np.zeros((NFFT // 2, NMEL))
    for kbin in range(NFFT // 2):
        if seg[kbin] < NMEL:
            rebuilt[kbin, seg[kbin]] = up[kbin]
        if seg[kbin] >= 1:
            rebuilt[kbin, seg[kbin] - 1] = 1.0 - up[kbin]
    assert np.abs(rebuilt - m[:NFFT // 2]).max() < 1e-12                  # the two forms are the same filterbank
    f["melf_up"] = up.astype(F32)
    f["melf_seg"] = np.bincount(seg, minlength=NMEL + 1)
    assert int(f["melf_seg"][:bc + 1].sum()) == kw                        # bins that the corrected bands reach
    # spectrum of the window itself, for the removal of the window mean; the front end works on 2 X[k], and the
    # factor 1/2 in this table makes the cross term come out in the scale of the mel power
    k = np.arange(NFFT // 2 + 1)
    w = (np.exp(-2j * np.pi * np.outer(k, n + PADW) / NFFT) * hann[None, :]).sum(axis=1)[:kw]
    f["dcw_f"] = np.stack([w.real, w.imag], axis=1).astype(F32) * F32(0.5)
    f["dcd_f"] = ((np.abs(w) ** 2) @ m[:kw, :bc]).astype(F32)
    return f


def f32_bits(v):
    return np.ascontiguousarray(v, dtype=F32).view(np.uint32).astype(np.int64)


def bits_f32(b):
    return np.asarray(b, dtype=np.int64).astype(np.uint32).view(F32)


# ---------------------------------------------------------------------------------------------- weight quantisation
def quantize(folded, peaks, act_bits=16, w_bits=16, headroom=4.0):
    """folded: name -> (weight, bias or None) float arrays in the PyTorch layout (out, in, k) / (out, in);
    peaks: tensor name -> largest absolute value of the float model.  Returns the integer network description."""
    amax = (1 << (act_bits - 1)) - 1
    wmax = (1 << (w_bits - 1)) - 1

    def frac(peak, limit):
        return int(np.floor(np.log2(limit / peak)))

    fa = {"x": FEAT_FRAC if act_bits == 16 else act_bits - 4}
    for name, _, _, dst, _, _, _ in TOPOLOGY:
        if dst == "add":
            fa["add"] = frac(max(peaks["subC_pw"], peaks["skip"], peaks["add"]) * headroom, amax)
        else:
            fa[dst] = frac(peaks[dst] * headroom, amax)
    net = {"act_bits": act_bits, "w_bits": w_bits, "fa": fa, "layers": {}}
    for name, kind, src, dst, relu, pad, dil in TOPOLOGY:
        w, b = folded[name]
        w = np.asarray(w, dtype=np.float64)
        fw = frac(np.abs(w).max(), wmax)
        wq = np.clip(np.round(w * 2.0 ** fw), -wmax, wmax).astype(np.int64)
        shift = fa[src] + fw - fa[dst]
        assert 0 <= shift < 40, (name, shift)
        lay = {"kind": kind, "src": src, "dst": dst, "relu": relu, "pad": pad, "dil": dil, "fw": fw, "shift": shift}
        if kind == "pw":
            lay["w"] = wq[:, :, 0]                                       # (out, in)
            bq = np.round(np.asarray(b, dtype=np.float64) * 2.0 ** (fa[src] + fw)).astype(np.int64)
            lay["bias"] = bq + ((1 << (shift - 1)) if shift else 0)      # rounding constant folded into the bias
        else:
            assert b is None and wq.shape[1] == 1
            lay["w"] = wq[:, 0, :]                                       # (channels, taps)
        net["layers"][name] = lay
    # global average pooling folded into the classifier: score = sum_c wd[c] * sum_t a[t][c] + bd
    w, b = folded["classifier"]
    wd = (np.asarray(w[1], dtype=np.float64) - np.asarray(w[0], dtype=np.float64)) / NFRAMES
    fw = frac(np.abs(wd).max(), wmax)
    shift = fa["conv5"] + fw - SCORE_FRAC                              # negative only in the narrow-word studies
    assert shift < 40
    net["cls"] = {"w": np.clip(np.round(wd * 2.0 ** fw), -wmax, wmax).astype(np.int64), "fw": fw, "shift": shift,
                  "bias": int(np.round(float(b[1] - b[0]) * 2.0 ** (fa["conv5"] + fw)))
                  + ((1 << (shift - 1)) if shift > 0 else 0)}
    return net


def save_net(path, net):
    out = {"act_bits": net["act_bits"], "w_bits": net["w_bits"], "fa": net["fa"], "layers": {}, "cls": dict(net["cls"])}
    out["cls"]["w"] = net["cls"]["w"].tolist()
    for name, lay in net["layers"].items():
        d = dict(lay)
        d["w"] = lay["w"].tolist()
        if "bias" in lay:
            d["bias"] = lay["bias"].tolist()
        out["layers"][name] = d
    with open(path, "w") as f:
        json.dump(out, f)
        f.write("\n")


def load_net(path):
    with open(path) as f:
        net = json.load(f)
    net["cls"]["w"] = np.array(net["cls"]["w"], dtype=np.int64)
    for lay in net["layers"].values():
        lay["w"] = np.array(lay["w"], dtype=np.int64)
        if "bias" in lay:
            lay["bias"] = np.array(lay["bias"], dtype=np.int64)
    return net


# ------------------------------------------------------------------------------------------------- integer helpers
def isqrt(v):
    """floor(sqrt(v)) of non-negative int64 values below 2^62."""
    v = np.asarray(v, dtype=np.int64)
    r = np.floor(np.sqrt(v.astype(np.float64))).astype(np.int64)
    for _ in range(2):
        r = np.where(r * r > v, r - 1, r)
        r = np.where((r + 1) * (r + 1) <= v, r + 1, r)
    assert np.all(r * r <= v) and np.all((r + 1) * (r + 1) > v)
    return r


def ilog2(v):
    """floor(log2(v)) of positive int64 values."""
    e = np.zeros(v.shape, dtype=np.int64)
    t = v.copy()
    for sh in (32, 16, 8, 4, 2, 1):
        m = t >= (np.int64(1) << sh)
        e += sh * m
        t = np.where(m, t >> sh, t)
    return e


def cmul(br, bi, c, sn):
    """(br + j bi) * (c - j sn) with Q30 factors, as two high-word products per component (the C core does it with
    one `mulsh` instruction each).  Each product is truncated, which costs half a unit on average; in the real part
    the two losses add up and the constant 1 puts them back, in the imaginary part they cancel.  Without this the
    bias piles up in the lowest bins and shows in the lowest mel bands of quiet signals."""
    tr = (((br * 4) * c) >> 32) + (((bi * 4) * sn) >> 32) + 1
    ti = (((bi * 4) * c) >> 32) - (((br * 4) * sn) >> 32)
    return tr, ti


def sat(v, bits):
    return np.clip(v, -(1 << (bits - 1)), (1 << (bits - 1)) - 1)


# ------------------------------------------------------------------------------------------------------- the model
class FixedModel:
    def __init__(self, net, dc_correction=True, frontend="int"):
        assert frontend in ("int", "float")
        self.t = frontend_tables()
        self.net = net
        self.dc = dc_correction
        self.frontend = frontend
        self.sat_count = {}
        h = self.t["hann"]
        self.hann400 = np.concatenate([h, h[-2:0:-1]])

    # -- front end ---------------------------------------------------------------------------------------------
    def analyse(self, frames):
        """(n, 400) pre-emphasised samples, exact in Q15 -> mel power (n, 64), the cross term with the window
        spectrum (n, bc), from which the mean of the window is removed later, and the block exponent (n,) of
        every frame: mel is scaled by 2^(2 e), the cross term by 2^e."""
        t = self.t
        n = frames.shape[0]
        # the exponent: the samples are shifted so that the largest one has its top bit at position 19
        peak = np.where(frames < 0, ~frames, frames).max(axis=1)
        e = np.where(peak > 0, np.clip(30 - ilog2(np.maximum(peak, 1)), 0, EXP_MAX), EXP_MAX)
        sh = (Y_SHIFT - e)[:, None]                                      # Q15 -> Q(4 + e)
        y = np.where(sh > 0, (frames + ((1 << np.maximum(sh, 1)) >> 1)) >> np.maximum(sh, 0),
                     frames << np.maximum(-sh, 0))
        assert np.abs(y).max(initial=0) <= 1 << 20
        v = (y * self.hann400 + (1 << 14)) >> 15
        buf = np.zeros((n, NFFT), dtype=np.int64)
        buf[:, PADW:PADW + WLEN] = v
        zr = buf[:, 0::2][:, t["rev"]]
        zi = buf[:, 1::2][:, t["rev"]]
        for s in range(1, 9):
            m = 1 << s
            h = m >> 1
            idx = np.arange(h) * (NFFT // m)
            c, sn = t["cs"][idx, 0], t["cs"][idx, 1]
            zr = zr.reshape(n, -1, m)
            zi = zi.reshape(n, -1, m)
            ur, ui, br, bi = zr[:, :, :h], zi[:, :, :h], zr[:, :, h:], zi[:, :, h:]
            tr, ti = cmul(br, bi, c, sn)
            tr[:, :, 0], ti[:, :, 0] = br[:, :, 0], bi[:, :, 0]         # twiddle factor 1
            if h > 1:
                tr[:, :, h // 2], ti[:, :, h // 2] = bi[:, :, h // 2], -br[:, :, h // 2]      # twiddle factor -j
            zr = np.concatenate([ur + tr, ur - tr], axis=2).reshape(n, 256)
            zi = np.concatenate([ui + ti, ui - ti], axis=2).reshape(n, 256)
        assert np.abs(zr).max(initial=0) < 2 ** 31 and np.abs(zi).max(initial=0) < 2 ** 31
        k = np.arange(NFFT // 2 + 1)
        k1, k2 = k % 256, (256 - k) % 256
        ar, ai = zr[:, k1] + zr[:, k2], zi[:, k1] - zi[:, k2]
        br, bi = zr[:, k1] - zr[:, k2], zi[:, k1] + zi[:, k2]
        c, sn = t["cs"][:, 0], t["cs"][:, 1]
        tr, ti = cmul(br, bi, c, sn)                                     # (br + j bi) (c - j sn)
        tr[:, [0, 128, 256]] = np.stack([br[:, 0], bi[:, 128], -br[:, 256]], axis=1)
        ti[:, [0, 128, 256]] = np.stack([bi[:, 0], -br[:, 128], -bi[:, 256]], axis=1)
        xr = ar + ti                                                     # 2 X[k] = a - j (b w)
        xi = ai - tr
        assert np.abs(xr).max(initial=0) < 2 ** 31 and np.abs(xi).max(initial=0) < 2 ** 31
        power = (xr * xr + xi * xi) >> POW_SHIFT
        mel = power @ t["melq"]
        kw, bc = t["kw"], t["bc"]
        cross = (xr[:, :kw] * t["dcw"][:, 0] + xi[:, :kw] * t["dcw"][:, 1]) @ t["melq"][:kw, :bc]
        return mel, cross, e

    def features(self, mel, cross, exps, s1, s2):
        """mel (B, 21, 64), cross (B, 21, bc), block exponents (B, 21) of the frames, sum and sum of squares of the
        pre-emphasised Q4 window (B,) -> normalised features (B, 21, 64) in Q12.

        Every frame is worked on in its own scale: the terms that belong to the window (its mean and the floor
        under the logarithm) are brought to the scale of the frame, and the exponent is taken off after the
        logarithm.  Where the mean of the window is large against a frame, the frame is brought down instead (to
        the largest exponent that keeps the mean in 31 bits); this touches the lowest `bc` bands only."""
        t = self.t
        n = WIN + 1
        mag = (np.abs(s1) * 65536 + n // 2) // n
        mu = np.minimum(mag, 1 << 30) * np.sign(s1)                      # mean of the window, Q4 * 2^16
        var = (s2 - (s1 * s1) // n) // (n - 1)
        std = isqrt(var << 16) + STD_EPS_Q12                             # Q12, below 2^29
        p = std * std
        floor32 = (((p >> 32) * FLOOR_K) << 16) + (((p & 0xFFFFFFFF) * FLOOR_K) >> 16)     # the floor * 2^32
        e = exps[:, :, None]
        v = mel + (floor32[:, None, None] >> (32 - 2 * e))
        ev = np.broadcast_to(e, v.shape).copy()
        if self.dc:
            bc = t["bc"]
            amu = np.abs(mu)
            emu = np.where(amu > 0, np.clip(29 - ilog2(np.maximum(amu, 1)), 0, EXP_MAX), EXP_MAX)
            ed = np.minimum(e, emu[:, None, None])                       # exponent of the frame in these bands
            sh = e - ed
            m = mu[:, None, None] << ed
            assert np.abs(m).max(initial=0) <= 1 << 30
            mel_d, cross_d = mel[:, :, :bc] >> (2 * sh), cross >> sh
            term1 = m * (cross_d >> 32) + ((m * (cross_d & 0xFFFFFFFF)) >> 32)
            mm = m * m
            term2 = (((mm >> 32) * t["dcd"]) >> 8) + (((mm & 0xFFFFFFFF) * t["dcd"]) >> 40)
            v[:, :, :bc] = np.maximum(mel_d - term1 + term2, 0) + (floor32[:, None, None] >> (32 - 2 * ed))
            ev[:, :, :bc] = ed
        v = np.maximum(v, 1)
        le = ilog2(v)
        idx = np.where(le >= 8, v >> np.maximum(le - 8, 0), v << np.maximum(8 - le, 0)) & 255
        lg = (le << LOG_FRAC) + t["log_lut"][idx] - ((2 * ev) << LOG_FRAC)
        d = NFRAMES * lg - lg.sum(axis=1, keepdims=True)
        vsum = (d * d).sum(axis=1, keepdims=True)
        den = isqrt((vsum * NORM_K) >> 8) + NORM_EPS                     # 16 sqrt(vsum / 20) + eps
        rec = (np.int64(1) << 40) // den
        return (d * rec + (1 << 23)) >> 24

    # -- float front end: every operation is a float32 operation in the order of the C core ------------------
    def fft256(self, v):
        """(n, 512) float32, read as 256 complex points -> real and imaginary parts (n, 256) of their transform as
        esp-dsp leaves them after dsps_fft4r_fc32 and dsps_bit_rev4r_fc32.  Mirrors the C version of the library
        (dsps_fft4r_fc32_ansi_) operation by operation."""
        t = self.t
        re, im = v[:, 0::2].copy(), v[:, 1::2].copy()
        length, m, ws = 256, 2, 2
        while length > 1:
            length >>= 2
            j = np.arange(0, m, 2)
            base = (j * (length << 1))[:, None] + np.arange(length)[None, :]
            i0, kk = base.reshape(-1), np.tile(np.arange(length), len(j))
            i1, i2, i3 = i0 + length, i0 + 2 * length, i0 + 3 * length
            a_r, a_i, b_r, b_i = re[:, i0], im[:, i0], re[:, i1], im[:, i1]
            c_r, c_i, d_r, d_i = re[:, i2], im[:, i2], re[:, i3], im[:, i3]
            f0r = ((a_r + c_r) + b_r) + d_r
            f0i = ((a_i + c_i) + b_i) + d_i
            f1r = ((a_r - c_r) + b_i) - d_i
            f1i = ((a_i - c_i) - b_r) + d_r
            f2r = ((a_r + c_r) - b_r) - d_r
            f2i = ((a_i + c_i) - b_i) - d_i
            f3r = ((a_r - c_r) - b_i) + d_i
            f3i = ((a_i - c_i) + b_r) - d_r
            re[:, i0], im[:, i0] = f0r, f0i
            for idx, fr, fi, mult in ((i1, f1r, f1i, 1), (i2, f2r, f2i, 2), (i3, f3r, f3i, 3)):
                wr, wi = t["w4"][kk * ws * mult, 0], t["w4"][kk * ws * mult, 1]
                re[:, idx] = fr * wr + fi * wi
                im[:, idx] = fi * wr - fr * wi
            m <<= 2
            ws <<= 2
        return re[:, t["rev4"]], im[:, t["rev4"]]

    def fft_real512(self, v):
        """(n, 512) float32 -> (n, 512) float32: the transform above followed by the arithmetic of
        dsps_cplx2real_fc32.  X[k] of the real frame at [2k], [2k+1] for k = 1..255, X[0] at [0], X[256] at [1]."""
        t = self.t
        n = v.shape[0]
        re, im = self.fft256(v)
        out_r, out_i = re.copy(), im.copy()
        out_r[:, 0] = re[:, 0] + im[:, 0]
        out_i[:, 0] = re[:, 0] - im[:, 0]
        k = np.arange(1, 129)
        pr, pi, nr, ni = re[:, k], im[:, k], re[:, 256 - k], im[:, 256 - k]
        f1r, f1i, f2r, f2i = pr + nr, pi - ni, pr - nr, pi + ni
        c, s_ = -t["w4"][k, 1], -t["w4"][k, 0]                          # table[k * wind_step + 1], + 0 as floats
        twr = c * f2r - s_ * f2i
        twi = s_ * f2r + c * f2i
        half = F32(0.5)
        out_r[:, k], out_i[:, k] = half * (f1r + twr), half * (f1i + twi)
        out_r[:, 256 - k], out_i[:, 256 - k] = half * (f1r - twr), half * (twi - f1i)      # also the last word on k = 128
        out = np.empty((n, 512), dtype=F32)
        out[:, 0::2], out[:, 1::2] = out_r, out_i
        return out

    def analyse_f(self, a, b):
        """a, b (n, 400) float32: the samples x[m - 1] and x[m] behind every pre-emphasised sample of a frame
        (0 where the window has none) -> mel power (n, 64) and cross term (n, bc), float32."""
        t = self.t
        n = a.shape[0]
        v = np.zeros((n, NFFT), dtype=F32)
        v[:, PADW:PADW + WLEN] = (a - b * PRE_F) * t["hann_f"]
        zr, zi = self.fft256(v)
        # 2 X[k] of the real frame from Z[k], the transform of the 256 complex points; this is the arithmetic of
        # dsps_cplx2real_fc32 without its factor 1/2 and with the signs of the table folded into the operations
        kw, bc = t["kw"], t["bc"]
        p = np.zeros((n, NFFT // 2), dtype=F32)
        q = np.zeros((n, kw), dtype=F32)
        x0 = F32(2) * (zr[:, 0] + zi[:, 0])
        p[:, 0] = x0 * x0
        q[:, 0] = x0 * t["dcw_f"][0, 0]
        i = np.arange(1, NFFT // 4 + 1)
        pr, pi, nr, ni = zr[:, i], zi[:, i], zr[:, 256 - i], zi[:, 256 - i]
        f1r, f1i, f2r, f2i = pr + nr, pi - ni, pr - nr, pi + ni
        c, s_ = t["w4"][i, 0], t["w4"][i, 1]
        u = c * f2i - s_ * f2r
        w = c * f2r + s_ * f2i
        ar, ai, br, bi = f1r + u, f1i - w, f1r - u, f1i + w
        p[:, 256 - i] = br * br + bi * bi
        p[:, i[:-1]] = (ar * ar + ai * ai)[:, :-1]
        q[:, 1:kw] = ar[:, :kw - 1] * t["dcw_f"][1:kw, 0] + ai[:, :kw - 1] * t["dcw_f"][1:kw, 1]
        mel = self.mel_bands(p, NMEL) * F32(0.25)
        cross = self.mel_bands(q, bc)
        assert mel.dtype == F32 and cross.dtype == F32
        return mel, cross

    def mel_bands(self, p, n_bands):
        """Weighted sums of the bins p (n, bins) over the first n_bands mel triangles, bin after bin."""
        t = self.t
        out = np.zeros((p.shape[0], n_bands), dtype=F32)
        lo, hi = None, np.zeros(p.shape[0], dtype=F32)
        k = 0
        for s in range(n_bands + 1):
            if s:
                lo, hi = hi, np.zeros(p.shape[0], dtype=F32)
            for _ in range(int(t["melf_seg"][s])):
                v = p[:, k]
                tt = v * t["melf_up"][k]
                hi = hi + tt
                if s:
                    lo = lo + (v - tt)
                k += 1
            if s:
                out[:, s - 1] = lo
        return out

    def features_f(self, mel, cross, s1, s2):
        """float mel (B, 21, 64), cross (B, 21, bc); integer sum and sum of squares of the Q4 window -> Q12."""
        t = self.t
        n = WIN + 1
        mu = s1.astype(F32) * MU_F
        var = (s2 - (s1 * s1) // n) // (n - 1)
        sd = (isqrt(var << 16) + STD_EPS_Q12).astype(F32)
        floor = (sd * sd) * FLOOR_F
        v = mel.copy()
        if self.dc:
            bc = t["bc"]
            m2, mm = (mu + mu)[:, None, None], (mu * mu)[:, None, None]
            v[:, :, :bc] = np.maximum((mel[:, :, :bc] - m2 * cross) + mm * t["dcd_f"], F32(0))
        v = v + floor[:, None, None]
        bits = f32_bits(v)
        lg = ((bits >> 23) << LOG_FRAC) + t["log_lut"][(bits >> 15) & 255]      # log2 + 127; the offset drops out
        d = NFRAMES * lg - lg.sum(axis=1, keepdims=True)
        df = d.astype(F32)
        vs = np.zeros((d.shape[0], NMEL), dtype=F32)
        for k in range(NFRAMES):
            vs = vs + df[:, k] * df[:, k]
        zero = vs == 0
        q = np.where(zero, F32(1), vs * NORM_Q_F).astype(F32)
        y = bits_f32(RSQRT_MAGIC - (f32_bits(q) >> 1))
        h = F32(0.5) * q
        for _ in range(3):
            y = y * (F32(1.5) - (h * y) * y)
        den = q * y + NORM_EPS_F
        for _ in range(3):
            y = y * (F32(2) - den * y)
        g = np.where(zero, F32(0), y * F32(4096)).astype(F32)[:, None, :]
        tt = df * g
        assert tt.dtype == F32
        return np.floor(tt + F32(32768.5)).astype(np.int64) - 32768     # round half up; |tt| stays below 2^15

    # -- network -----------------------------------------------------------------------------------------------
    def _count(self, name, raw, bits):
        lo, hi = -(1 << (bits - 1)), (1 << (bits - 1)) - 1
        self.sat_count[name] = self.sat_count.get(name, 0) + int(np.sum((raw < lo) | (raw > hi)))

    def forward(self, feat):
        """features (B, 21, 64) -> score (B,) in Q16."""
        net = self.net
        ab = net["act_bits"]
        if ab != 16:                                                     # study only: narrower feature word
            sh = FEAT_FRAC - net["fa"]["x"]
            feat = sat((feat + (1 << (sh - 1))) >> sh, ab)
        tens = {"x": feat}
        pending = None
        for name, kind, src, dst, relu, pad, dil in TOPOLOGY:
            lay = net["layers"][name]
            x = tens[src]
            if kind == "pw":
                acc = x @ lay["w"].T + lay["bias"]
            else:
                w = lay["w"]
                acc = np.zeros_like(x)
                for k in range(w.shape[1]):
                    off = k * dil - pad
                    lo, hi = max(0, -off), min(NFRAMES, NFRAMES - off)
                    if lo < hi:
                        acc[:, lo:hi, :] += x[:, lo + off:hi + off, :] * w[:, k]
            raw = acc >> lay["shift"]
            self._count(name, raw, ab)
            y = sat(raw, ab)
            if relu:
                y = np.maximum(y, 0)
            if dst == "add":
                if pending is None:
                    pending = y
                    continue
                raw = pending + y
                self._count("add", raw, ab)
                y = np.maximum(sat(raw, ab), 0)
            tens[dst] = y
        cls = net["cls"]
        acc = tens["conv5"].sum(axis=1) @ cls["w"] + cls["bias"]
        return sat(acc >> cls["shift"] if cls["shift"] >= 0 else acc << -cls["shift"], 32)

    # -- a whole recording ---------------------------------------------------------------------------------------
    def scores(self, x, hop=1, batch=1024, want_features=False):
        """int16 samples -> (window end in samples, score Q16) for every decision the streaming core produces when it
        is fed chunks of hop * 160 samples: a decision after every chunk once 3200 samples have been seen."""
        x = np.asarray(x, dtype=np.int64)
        chunk = hop * HOP
        ends = np.arange(chunk, len(x) + 1, chunk)
        ends = ends[ends >= WIN]
        if not len(ends):
            return ends, np.zeros(0, dtype=np.int64)
        starts = ends - WIN
        # pre-emphasised absolute signal in Q15, valid from index 1
        y = np.zeros(len(x), dtype=np.int64)
        y[1:] = (x[:-1] << 15) - PRE_Q15 * x[1:]
        fl = self.frontend == "float"
        xf = x.astype(F32)
        gmax = int(starts[-1] // HOP + 18)
        g = np.arange(2, gmax + 1)
        gmel = np.zeros((gmax + 1, NMEL), dtype=F32 if fl else np.int64)
        gcross = np.zeros((gmax + 1, self.t["bc"]), dtype=F32 if fl else np.int64)
        gexp = np.zeros(gmax + 1, dtype=np.int64)
        for i in range(0, len(g), 4096):
            gi = g[i:i + 4096]
            at = (gi * HOP - 200)[:, None] + np.arange(WLEN)[None, :]
            if fl:
                gmel[gi], gcross[gi] = self.analyse_f(xf[at - 1], xf[at])
            else:
                gmel[gi], gcross[gi], gexp[gi] = self.analyse(y[at])
        out, feats = [], []
        rel = np.concatenate([np.arange(k * HOP - 200, k * HOP + 200) for k in EDGES])      # (1600,)
        rel = np.where(rel < 0, -rel, rel)
        rel = np.where(rel > WIN, 2 * WIN - rel, rel)
        for i in range(0, len(starts), batch):
            st = starts[i:i + batch]
            b = len(st)
            win = x[st[:, None] + np.arange(WIN)[None, :]]
            yw15 = np.empty((b, WIN + 1), dtype=np.int64)                # the pre-emphasised window, Q15
            yw15[:, 0] = -PRE_Q15 * win[:, 0]
            yw15[:, 1:WIN] = (win[:, :-1] << 15) - PRE_Q15 * win[:, 1:]
            yw15[:, WIN] = win[:, -1] << 15
            yw = (yw15 + (1 << (Y_SHIFT - 1))) >> Y_SHIFT                # Q4, for the mean and the deviation
            if fl:
                wf = np.zeros((b, WIN + 2), dtype=F32)                  # x[-1] and x[3200] of the window count as 0
                wf[:, 1:WIN + 1] = win
                emel, ecross = self.analyse_f(wf[:, rel].reshape(b * 4, WLEN), wf[:, rel + 1].reshape(b * 4, WLEN))
            else:
                emel, ecross, eexp = self.analyse(yw15[:, rel].reshape(b * 4, WLEN))
                eexp = eexp.reshape(b, 4)
            emel, ecross = emel.reshape(b, 4, NMEL), ecross.reshape(b, 4, -1)
            inner = (st // HOP)[:, None] + np.arange(2, 19)[None, :]
            mel = np.concatenate([emel[:, :2], gmel[inner], emel[:, 2:]], axis=1)
            cross = np.concatenate([ecross[:, :2], gcross[inner], ecross[:, 2:]], axis=1)
            s1, s2 = yw.sum(axis=1), (yw * yw).sum(axis=1)
            if fl:
                feat = self.features_f(mel, cross, s1, s2)
            else:
                feat = self.features(mel, cross, np.concatenate([eexp[:, :2], gexp[inner], eexp[:, 2:]], axis=1),
                                     s1, s2)
            if want_features:
                feats.append(feat)
            out.append(self.forward(feat))
        if want_features:
            return ends, np.concatenate(out), np.concatenate(feats)
        return ends, np.concatenate(out)
