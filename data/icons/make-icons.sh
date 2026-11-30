#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Render madrip's icon from its two drawings: madrip.svg for 32 px and up,
# madrip-small.svg (bolder, four bars) for 16 and 24.  Writes the hicolor
# PNGs and madrip.ico (16 to 256) next to this script.  The results are
# kept in the repository, so a build needs no SVG renderer: run this
# after changing a drawing.
#
# Needs ImageMagick, and rsvg-convert or else Chrome/Chromium (headless).
set -eu
cd "$(dirname "$0")"

render() { # SVG SIZE OUT
    if command -v rsvg-convert >/dev/null; then
        rsvg-convert -w "$2" -h "$2" -o "$3" "$1"
        return
    fi
    for chrome in google-chrome chromium chromium-browser; do
        if command -v "$chrome" >/dev/null; then
            tmp=$(mktemp -d)
            "$chrome" --headless=new --disable-gpu --hide-scrollbars \
                --default-background-color=00000000 --window-size=512,512 \
                --screenshot="$tmp/big.png" "file://$PWD/$1" >/dev/null 2>&1
            magick "$tmp/big.png" -filter Lanczos -resize "$2x$2" "$3"
            rm -rf "$tmp"
            return
        fi
    done
    echo "make-icons.sh: needs rsvg-convert, or Chrome or Chromium" >&2
    exit 1
}

for size in 16 24 32 48 64 128 256 512; do
    svg=madrip.svg
    [ "$size" -le 24 ] && svg=madrip-small.svg
    render "$svg" "$size" "madrip-$size.png"
done
magick madrip-16.png madrip-24.png madrip-32.png madrip-48.png \
    madrip-64.png madrip-128.png madrip-256.png madrip.ico
