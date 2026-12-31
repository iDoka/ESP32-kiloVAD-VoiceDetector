#!/bin/sh
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# render_figures.sh -- rebuild the figures of the documents from their sources in img/.
#
#   tools/render_figures.sh CHART_PY
#
# CHART_PY is the chart generator the figures were made with (chart.py of the article-writer skill: JSON spec in,
# SVG out; its format is described in that skill).  Every img/NAME.chart.json gives img/NAME.svg with a
# white background (the text is dark, so a figure needs one on a dark page) and, if rsvg-convert is installed,
# img/NAME.png at twice the size.  Specs whose name ends in _ru are written with a decimal comma.  The font is
# IBM Plex Mono, named in the SVG, not embedded.
# The composite figures, img/NAME.figure.json, are drawn the same way by summary_figures.py of this folder.
set -eu
[ $# -eq 1 ] || { sed -n '2,9p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
for spec in "$here"/../img/*.chart.json "$here"/../img/*.figure.json; do
    case $spec in
        *.chart.json) name=${spec%.chart.json}; gen=$1 ;;
        *) name=${spec%.figure.json}; gen=$here/summary_figures.py ;;
    esac
    case $name in *_ru) dec=, ;; *) dec=. ;; esac
    python3 -B "$gen" "$spec" -o "$name.svg" --bg white --decimal "$dec"
    if command -v rsvg-convert > /dev/null 2>&1; then
        rsvg-convert -z 2 "$name.svg" -o "$name.png"
    fi
    echo "$(basename "$name").svg"
done
