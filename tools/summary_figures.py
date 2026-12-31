#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""summary_figures.py -- the two composite figures of the README: JSON spec in, SVG out, no dependencies.

Usage:  python3 summary_figures.py SPEC.figure.json -o OUT.svg [--bg white|transparent] [--decimal ,|.]

The single charts of the documents (img/*.chart.json) are drawn by an external generator, see render_figures.sh.
It has no figure of several panels, so this script draws the two that need one, in the same style (IBM Plex Mono,
the same colours, thin marks, direct labels).  A spec has "type":

  panels     charts side by side under one title and one legend.  Every panel has "kind": "line" (values over
             ordered categories, every point labelled; "labels" of a series puts them above or below the line,
             "label_dx" moves single ones sideways) or "bars" (groups of bars, one bar per series).
  scorecard  rows of two horizontal bars, one row per quantity; the first value of a row belongs to the first
             name of "names".  A row has its own scale unless it names one in "scale": rows with the same
             "scale" are drawn to one scale, so their bars can be compared across rows.

All numbers of a figure are in its spec; "source" says where they come from.  Texts are taken as written, so a
figure in another language is another spec.
"""
import argparse
import json
import math
from xml.sax.saxutils import escape

FONT = "'IBM Plex Mono', 'SF Mono', Menlo, Consolas, 'DejaVu Sans Mono', monospace"
ADV = 0.6                                       # advance of a glyph of the monospace font, in em
INK, INK2, MUTED, GRID = "#1a1a18", "#52514e", "#8a8985", "#e4e3df"
SERIES = ["#C0284A", "#4f68b0"]                 # kiloVAD and VADNet, as in the single charts of the comparison
TINT = ["#ecbcc7", "#c1cae3"]                   # the same hues, light: second segment of a stacked bar
S_TITLE, S_SUB, S_HEAD, S_LABEL, S_TICK, S_FOOT = 15, 12, 13, 12, 11, 11
LH = 1.38
MARGIN = 24
DEC = "."


def tw(s, size):
    return len(str(s)) * size * ADV


def text(x, y, s, size=S_LABEL, fill=INK, anchor="start", weight=None):
    a = f' text-anchor="{anchor}"' if anchor != "start" else ""
    w = f' font-weight="{weight}"' if weight else ""
    return f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{fill}"{a}{w}>{escape(str(s))}</text>'


def fmt(v, decimals, unit=""):
    s = f"{v:.{decimals}f}".replace(".", DEC).replace("-", "\u2212")
    return f"{s} {unit}" if unit else s


def wrap(s, size, width):
    limit = max(8, int(width / (size * ADV)))
    out, cur = [], ""
    for word in str(s).split(" "):
        if cur and len(cur) + 1 + len(word) > limit:
            out.append(cur)
            cur = word
        else:
            cur = f"{cur} {word}" if cur else word
    return out + ([cur] if cur else [])


def lines(s):
    return [s] if isinstance(s, str) else list(s or [])


def para(parts, x, y, raw, size, fill, width, weight=None, step=None):
    """Wrapped lines below y; returns the baseline of the last one."""
    for item in lines(raw):
        for s in wrap(item, size, width):
            y += step or size * LH
            parts.append(text(x, y, s, size, fill, weight=weight))
    return y


def para_height(raw, size, width, step=None):
    return sum(len(wrap(item, size, width)) for item in lines(raw)) * (step or size * LH)


def bar_h(x, y, w, h, r=3):
    r = min(r, h / 2, w)
    return (f'M{x:.1f},{y:.1f} H{x + w - r:.1f} Q{x + w:.1f},{y:.1f} {x + w:.1f},{y + r:.1f} '
            f'V{y + h - r:.1f} Q{x + w:.1f},{y + h:.1f} {x + w - r:.1f},{y + h:.1f} H{x:.1f} Z')


def bar_v(x, base, w, h, r=4):
    r = min(r, w / 2, h)
    top = base - h
    return (f'M{x:.1f},{base:.1f} V{top + r:.1f} Q{x:.1f},{top:.1f} {x + r:.1f},{top:.1f} '
            f'H{x + w - r:.1f} Q{x + w:.1f},{top:.1f} {x + w:.1f},{top + r:.1f} V{base:.1f} Z')


# ---------------------------------------------------------------------------------------------------- panels

PLOT_H = 190
GUTTER = 30                                     # room for the tick labels of the y axis


def panel_head_height(p, w):
    return S_HEAD + para_height(p.get("subtitle"), S_TICK, w) + 30


def grid(parts, p, x0, top, w):
    """Horizontal grid lines and tick labels; returns the function value -> y."""
    ymax, step = p["y_max"], p["y_step"]
    base = top + PLOT_H

    def ypos(v):
        return base - v / ymax * PLOT_H

    t = 0.0
    while t <= ymax + 1e-9:
        y = ypos(t)
        parts.append(f'<line x1="{x0 + GUTTER:.1f}" y1="{y:.1f}" x2="{x0 + w:.1f}" y2="{y:.1f}" stroke="{GRID}" '
                     f'stroke-width="1"/>')
        parts.append(text(x0 + GUTTER - 6, y + 4, fmt(t, 0), S_TICK, MUTED, anchor="end"))
        t += step
    return ypos


def category_labels(parts, xs, cats, y):
    """Labels under the plot, "\\n" starts a second line; returns the lowest baseline."""
    low = y
    for x, cat in zip(xs, cats):
        for i, s in enumerate(str(cat).split("\n")):
            yy = y + 16 + i * S_TICK * LH
            parts.append(text(x, yy, s, S_TICK, INK2 if i == 0 else MUTED, anchor="middle"))
            low = max(low, yy)
    return low


def panel_line(parts, p, x0, top, w):
    ypos = grid(parts, p, x0, top, w)
    n = len(p["categories"])
    pad = 46
    xs = [x0 + GUTTER + pad + i * (w - GUTTER - 2 * pad) / (n - 1) for i in range(n)]
    for k, ser in enumerate(p["series"]):
        pts = [(x, ypos(v)) for x, v in zip(xs, ser["values"])]
        d = " ".join(f"{'M' if i == 0 else 'L'}{x:.1f},{y:.1f}" for i, (x, y) in enumerate(pts))
        parts.append(f'<path d="{d}" fill="none" stroke="{SERIES[k]}" stroke-width="2" stroke-linejoin="round"/>')
    for k, ser in enumerate(p["series"]):
        above = ser.get("labels", "above") == "above"
        shift = ser.get("label_dx", [0] * n)                # a label moved aside where a line would cross it
        for x, v, dx in zip(xs, ser["values"], shift):
            y = ypos(v)
            parts.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="4" fill="{SERIES[k]}" stroke="#ffffff" '
                         f'stroke-width="2"/>')
            parts.append(text(x + dx, y - 9 if above else y + 18, fmt(v, p.get("decimals", 1)), S_LABEL, INK,
                              anchor="middle"))
    return category_labels(parts, xs, p["categories"], top + PLOT_H)


def panel_bars(parts, p, x0, top, w):
    ypos = grid(parts, p, x0, top, w)
    base = top + PLOT_H
    n, m = len(p["categories"]), len(p["series"])
    bw, gap = 46, 2
    slot = (w - GUTTER) / n
    xs = []
    for i in range(n):
        cx = x0 + GUTTER + slot * (i + 0.5)
        xs.append(cx)
        left = cx - (m * bw + (m - 1) * gap) / 2
        for k, ser in enumerate(p["series"]):
            v = ser["values"][i]
            x = left + k * (bw + gap)
            parts.append(f'<path d="{bar_v(x, base, bw, base - ypos(v))}" fill="{SERIES[k]}"/>')
            parts.append(text(x + bw / 2, ypos(v) - 6, fmt(v, p.get("decimals", 1)), S_LABEL, INK, anchor="middle"))
    return category_labels(parts, xs, p["categories"], base)


def render_panels(spec, parts, y, W):
    names = spec["names"]
    x = MARGIN
    for k, name in enumerate(names):                       # one legend for all panels
        parts.append(f'<rect x="{x:.1f}" y="{y:.1f}" width="10" height="10" rx="2" fill="{SERIES[k]}"/>')
        parts.append(text(x + 16, y + 9.5, name, S_LABEL, INK))
        x += 16 + tw(name, S_LABEL) + 24
    y += 10 + 22
    panels = spec["panels"]
    gap = 40
    w = (W - 2 * MARGIN - gap * (len(panels) - 1)) / len(panels)
    head = max(panel_head_height(p, w) for p in panels)    # the plots start on one line
    low = y
    for i, p in enumerate(panels):
        x0 = MARGIN + i * (w + gap)
        yy = y + S_HEAD
        parts.append(text(x0, yy, p["title"], S_HEAD, INK, weight=600))
        para(parts, x0, yy, p.get("subtitle"), S_TICK, INK2, w)
        top = y + head
        draw = panel_line if p["kind"] == "line" else panel_bars
        yy = draw(parts, p, x0, top, w) + 8
        yy = para(parts, x0, yy, p.get("note"), S_TICK, MUTED, w)
        low = max(low, yy)
    return low + 6


# ------------------------------------------------------------------------------------------------- scorecard

def render_scorecard(spec, parts, y, W):
    names = spec["names"]
    label_w = 196
    name_x = MARGIN + label_w + 12 + max(tw(n, S_TICK) for n in names)       # the names end here
    bar_x = name_x + 8
    bar_max = spec.get("bar_width", 200)
    bh, bgap, pad = 16, 4, 14

    def total(v):
        return sum(v) if isinstance(v, list) else v

    shared = {}                                            # largest value of every named scale
    for row in spec["rows"]:
        if "scale" in row:
            shared[row["scale"]] = max(shared.get(row["scale"], 0), *(total(v) for v in row["values"]))
    for i, row in enumerate(spec["rows"]):
        if i:
            parts.append(f'<line x1="{MARGIN}" y1="{y:.1f}" x2="{W - MARGIN}" y2="{y:.1f}" stroke="{GRID}" '
                         f'stroke-width="1"/>')
        top = y + pad
        yy = top + S_HEAD - 2
        parts.append(text(MARGIN, yy, row["title"], S_HEAD, INK, weight=600))
        yy = para(parts, MARGIN, yy, row.get("verdict"), S_LABEL, INK2, label_w, step=16)
        vmax = shared[row["scale"]] if "scale" in row else max(total(v) for v in row["values"])
        for k, v in enumerate(row["values"]):
            by = top + k * (bh + bgap)
            parts.append(text(name_x, by + 12, names[k], S_TICK, INK2, anchor="end"))
            segs = v if isinstance(v, list) else [v]
            x = bar_x
            for j, s in enumerate(segs):
                wpx = s / vmax * bar_max
                last = j == len(segs) - 1
                if wpx < 1.5:                              # nothing to draw: a short tick marks zero
                    parts.append(f'<rect x="{x:.1f}" y="{by:.1f}" width="2" height="{bh}" fill="{SERIES[k]}"/>')
                    x += 2
                    continue
                fill = SERIES[k] if j == 0 else TINT[k]
                shape = (f'<path d="{bar_h(x, by, wpx, bh)}" fill="{fill}"/>' if last else
                         f'<rect x="{x:.1f}" y="{by:.1f}" width="{wpx:.1f}" height="{bh}" fill="{fill}"/>')
                parts.append(shape)
                x += wpx + (0 if last else 2)
            parts.append(text(x + 8, by + 12.5, row["labels"][k], S_LABEL, INK))
        y = max(yy, top + 2 * bh + bgap) + pad
    return y


# ------------------------------------------------------------------------------------------------------ main

def render(spec, bg):
    W = spec.get("width", 760)
    parts = []
    y = MARGIN + S_TITLE - S_TITLE * LH
    y = para(parts, MARGIN, y, spec["title"], S_TITLE, INK, W - 2 * MARGIN, weight=600)
    y = para(parts, MARGIN, y, spec.get("subtitle"), S_SUB, INK2, W - 2 * MARGIN, step=S_SUB * LH + 2)
    y += 16
    kind = spec["type"]
    if kind == "panels":
        y = render_panels(spec, parts, y, W)
    elif kind == "scorecard":
        y = render_scorecard(spec, parts, y, W)
    else:
        raise SystemExit(f"unknown figure type {kind}")
    y = para(parts, MARGIN, y + 4, spec.get("source"), S_FOOT, MUTED, W - 2 * MARGIN)
    H = math.ceil(y + MARGIN)
    head = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" '
            f'font-family="{escape(FONT)}">\n<title>{escape(spec["title"])}</title>\n')
    if bg == "white":
        head += f'<rect width="{W}" height="{H}" fill="#ffffff"/>\n'
    return head + "\n".join(parts) + "\n</svg>\n"


def main():
    global DEC
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("spec")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--bg", choices=["white", "transparent"], default="white")
    ap.add_argument("--decimal", choices=[",", "."], default=".")
    a = ap.parse_args()
    with open(a.spec, encoding="utf-8") as f:
        spec = json.load(f)
    DEC = spec.get("decimal", a.decimal)
    with open(a.out, "w", encoding="utf-8") as f:
        f.write(render(spec, a.bg))


if __name__ == "__main__":
    main()
