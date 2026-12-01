#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Flatpak bundle of the source tree this script is in, built as the
# manifest says (flatpak-builder, the KDE runtime and SDK installed):
# OUT/madrip-VERSION-ARCH.flatpak, which `flatpak install --user` takes.
#
#   flatpak/make-bundle.sh OUT VERSION
set -eu

out=$1
version=$2
here=$(cd "$(dirname "$0")" && pwd)
arch=$(flatpak --default-arch)
mkdir -p "$out"
flatpak-builder --user --force-clean --state-dir="$out/.flatpak-builder" \
    --repo="$out/flatpak-repo" "$out/flatpak-build" \
    "$here/io.github.nicosp.madrip.yml"
flatpak build-bundle "$out/flatpak-repo" \
    "$out/madrip-$version-$arch.flatpak" io.github.nicosp.madrip
echo "$out/madrip-$version-$arch.flatpak"
