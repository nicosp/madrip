#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The licences of madrip and of the libraries a binary package of it
# carries, into OUT: madrip's (COPYING), each subproject's that the build
# used (its own COPYING or LICENSE files, not its Meson files'), and Qt's
# (Qt.txt, LGPL-3.0.txt).
#
#   data/licences.sh OUT
set -eu

out=$1
here=$(cd "$(dirname "$0")" && pwd)
top=$here/..
mkdir -p "$out"
cp "$top/COPYING" "$out/COPYING"
cp "$here/licences/Qt.txt" "$here/licences/LGPL-3.0.txt" "$out/"
for dir in "$top"/subprojects/*/; do
    name=$(basename "$dir")
    case $name in packagefiles|packagecache) continue ;; esac
    found=0
    for f in "$dir"COPYING* "$dir"LICENSE* "$dir"LICENCE*; do
        [ -f "$f" ] || continue
        case $(basename "$f") in LICENSE.build) continue ;; esac
        mkdir -p "$out/$name"
        cp "$f" "$out/$name/"
        found=1
    done
    if [ $found = 0 ]; then
        echo "licences.sh: no licence file in subprojects/$name" >&2
        exit 1
    fi
done
