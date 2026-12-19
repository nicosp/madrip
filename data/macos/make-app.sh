#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# madrip as a macOS app: madrip.app, the window (madrip-gui) with the
# command line (madrip) beside it in Contents/MacOS, Qt's frameworks and
# the other libraries they need copied in (macdeployqt), signed ad hoc,
# and a disk image of it.
#
#   data/macos/make-app.sh BUILD OUT
#
# BUILD is a Meson build directory with the window (-Dgui=enabled); OUT
# gets madrip.app and madrip-VERSION.dmg.  Needs macdeployqt (Qt's,
# Homebrew's qt has it) and iconutil (macOS's).
set -eu

build=$1
out=$2
here=$(cd "$(dirname "$0")" && pwd)
icons=$here/../icons
version=$(plutil -extract CFBundleShortVersionString raw \
    "$build/data/Info.plist")

app=$out/madrip.app
rm -rf "$app" "$out/madrip.dmg" "$out/madrip-$version.dmg"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$build/gui/madrip-gui" "$build/cli/madrip" "$app/Contents/MacOS/"
cp "$build/data/Info.plist" "$app/Contents/"
cp "$here/../../COPYING" "$here/../../AUTHORS" "$here/../../README.md" \
    "$here/../../NEWS.md" "$app/Contents/Resources/"
# The catalogues of the libraries' and the command line's messages
# (po/DOMAIN, made by the build where gettext's msgfmt is), where libmadrip
# looks in an app: Contents/Resources/locale (madrip_translations_dir()).
for mo in "$build"/po/*/*/LC_MESSAGES/*.mo; do
    [ -f "$mo" ] || continue
    lang=$(basename "$(dirname "$(dirname "$mo")")")
    mkdir -p "$app/Contents/Resources/locale/$lang/LC_MESSAGES"
    cp "$mo" "$app/Contents/Resources/locale/$lang/LC_MESSAGES/"
done

# The licences of what the app carries: madrip's libraries', Qt's, and
# those of the Homebrew libraries Qt and madrip need (gettext's libintl),
# which macdeployqt copies in.
licences=$app/Contents/Resources/licences
sh "$here/../licences.sh" "$licences"
if command -v brew >/dev/null; then
    for f in qt gettext $(brew deps --installed --union qt gettext); do
        prefix=$(brew --prefix "$f")
        for l in "$prefix"/LICENSE* "$prefix"/LICENCE* "$prefix"/COPYING* \
                 "$prefix"/NOTICE*; do
            [ -f "$l" ] || continue
            mkdir -p "$licences/homebrew/$f"
            cp "$l" "$licences/homebrew/$f/"
        done
    done
fi

# The icon: macOS's sizes, from the PNGs make-icons.sh made (no 1024).
iconset=$out/madrip.iconset
rm -rf "$iconset"
mkdir -p "$iconset"
for s in 16 32 128 256 512; do
    cp "$icons/madrip-$s.png" "$iconset/icon_${s}x${s}.png"
done
cp "$icons/madrip-32.png" "$iconset/icon_16x16@2x.png"
cp "$icons/madrip-64.png" "$iconset/icon_32x32@2x.png"
cp "$icons/madrip-256.png" "$iconset/icon_128x128@2x.png"
cp "$icons/madrip-512.png" "$iconset/icon_256x256@2x.png"
iconutil -c icns -o "$app/Contents/Resources/madrip.icns" "$iconset"
rm -rf "$iconset"

# Qt and everything else not the system's, into the bundle; signed ad hoc
# (an arm64 Mac runs nothing unsigned), then a disk image.
macdeployqt "$app" -executable="$app/Contents/MacOS/madrip" \
    -codesign=- -always-overwrite
codesign --force --deep --sign - "$app"

# Nothing may still point outside the bundle but at the system.
bad=$(find "$app/Contents" -type f -perm -u+x -o -name '*.dylib' -type f |
      while read -r f; do
          otool -L "$f" 2>/dev/null | awk 'NR > 1 { print $1 }' |
              grep -Ev '^(/usr/lib/|/System/|@rpath/|@executable_path/|@loader_path/)' |
              sed "s|^|$f: |"
      done)
if [ -n "$bad" ]; then
    echo "make-app.sh: libraries from outside the bundle:" >&2
    echo "$bad" >&2
    exit 1
fi
# (Qt's own platform: macdeployqt bundles that one alone.)
"$app/Contents/MacOS/madrip-gui" --version
"$app/Contents/MacOS/madrip" --version

dmg=$out/madrip-$version.dmg
hdiutil create -volname "madrip $version" -srcfolder "$app" -ov \
    -format UDZO "$dmg"

# The disk image as it will be opened: mounted, both programs started
# from it.
mnt=$(mktemp -d)
hdiutil attach "$dmg" -nobrowse -readonly -mountpoint "$mnt" >/dev/null
status=0
"$mnt/madrip.app/Contents/MacOS/madrip-gui" --version || status=1
"$mnt/madrip.app/Contents/MacOS/madrip" --version || status=1
hdiutil detach "$mnt" >/dev/null
rmdir "$mnt"
[ $status = 0 ] || { echo "make-app.sh: the disk image's app does not start" >&2; exit 1; }
echo "$dmg"
