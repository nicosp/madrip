#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Whether libmadrip and libmadrip-app still have the ABI of the last
# release, so that a program built with it runs with these: CI runs it.
#
#   .github/abi-check.sh [BASELINE]
#
# BASELINE is a git revision; by default the last release's tag (v0.1.0,
# say) before HEAD.  With none, there is no ABI to keep yet, and it
# passes.  Both are built with debugging information and compared by
# libabigail's abidiff, their public headers' types alone.  An addition
# passes; a change a program built with the release would break on fails,
# unless the library's soname changed with it, as an incompatible version
# changes it.  Run from the source tree, with abidiff and what madrip
# builds with installed; ABIDIFF names another abidiff.
set -eu

abidiff=${ABIDIFF:-abidiff}
base=${1:-$(git describe --tags --abbrev=0 --match 'v[0-9]*' HEAD 2>/dev/null ||
    true)}
if [ -z "$base" ]; then
    echo "No release yet: no ABI to keep."
    exit 0
fi
echo "Comparing with $base ($(git rev-parse --short "$base"))"

work=$(mktemp -d)
cleanup() {
    git worktree remove --force "$work/old-src" 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT
git worktree add --quiet --detach "$work/old-src" "$base"

# Each, built as a release's users have it: shared, with its headers.
# What Meson says is shown if it fails.
build() {
    log="$work/$2.log"
    if ! { meson setup "$work/$2-build" "$1" --prefix=/usr --libdir=lib \
        -Dbuildtype=debug -Ddefault_library=shared -Dcli=disabled \
        -Dgui=disabled -Dtests=false -Ddocs=disabled &&
        meson compile -C "$work/$2-build" &&
        meson install -C "$work/$2-build" --destdir "$work/$2"; } \
        >"$log" 2>&1; then
        cat "$log"
        echo "$2 ($1): not built"
        exit 1
    fi
}
build "$work/old-src" old
build "$(pwd)" new

soname() {
    objdump -p "$1" | awk '$1 == "SONAME" { print $2 }'
}

failed=0
for lib in madrip madrip-app; do
    old=$(find "$work/old/usr/lib" -maxdepth 1 -type f -name "lib$lib.so.*")
    new=$(find "$work/new/usr/lib" -maxdepth 1 -type f -name "lib$lib.so.*")
    if [ -z "$old" ] || [ -z "$new" ]; then
        echo "lib$lib: not built"
        failed=1
        continue
    fi
    status=0
    "$abidiff" --no-added-syms \
        --headers-dir1 "$work/old/usr/include/madrip" \
        --headers-dir1 "$work/old/usr/include/madrip-app" \
        --headers-dir2 "$work/new/usr/include/madrip" \
        --headers-dir2 "$work/new/usr/include/madrip-app" \
        "$old" "$new" || status=$?
    # abidiff's status is bits: 1 an error, 2 a usage error, 4 a change,
    # 8 an incompatible one.
    if [ $((status & 3)) -ne 0 ]; then
        echo "lib$lib: abidiff failed ($status)"
        failed=1
    elif [ $((status & 8)) -ne 0 ]; then
        if [ "$(soname "$old")" != "$(soname "$new")" ]; then
            echo "lib$lib: incompatible, as its soname says:" \
                "$(soname "$old") is $(soname "$new")"
        else
            echo "lib$lib: incompatible with $base, its soname" \
                "$(soname "$new") the same"
            failed=1
        fi
    else
        echo "lib$lib: compatible with $base"
    fi
done
exit $failed
