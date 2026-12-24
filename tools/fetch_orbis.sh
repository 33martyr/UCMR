#!/usr/bin/env bash
# tools/fetch_orbis.sh <system> <program folder> <license folder> - puts orbis into a package: the PS4 PKG
# tool of github.com/Antti/orbis (Apache-2.0 or MIT; its source is the submodule tools/orbis), which the launcher
# runs to unpack the player's own dump packages (launcher-qt/native/core.cpp, "the PS4 packages").
#
#   <system>   windows | linux-x64 | linux-arm64 | macos-x64 | macos-arm64; orbis has no Windows on Arm build, so that
#              package takes the x64 one (Windows runs it with its emulation, as the game runtime)
#
# It is the project's own release build of the version the submodule stands at, checked by SHA-256; a file that is
# already in downloads/ is not downloaded again. The workflow orbis-update.yml proposes each new version by itself
# (tools/update_orbis.sh changes the version and sums here and moves the submodule).
set -euo pipefail
version=0.6.0
system=$1 programs=$2 licenses=$3
root=$(cd -- "$(dirname -- "$0")/.." && pwd)

program=orbis
case $system in
    windows)     file=x86_64-pc-windows-msvc.zip       program=orbis.exe
                 sum=9cc8f9e420a262b62a30f68ad5c5220b2641392ad81cd60c3beb1cbc59b075d0 ;;
    linux-x64)   file=linux-x86_64.AppImage
                 sum=698328815d4ffc3395bb4364b65095598c06bef34d900ac4bfe5b30fd77efbdd ;;
    linux-arm64) file=linux-aarch64.AppImage
                 sum=d35a44fdd77a0ac3fa90871addb7d6ff03c0f9b62a6a8357a26dfd7f74a370f2 ;;
    macos-x64)   file=x86_64-apple-darwin.tar.gz
                 sum=3d66f8db749d2c3a2fbf17c7dbe7edc40f7c83dd2d073ad9d292fcf4cb22bd60 ;;
    macos-arm64) file=aarch64-apple-darwin.tar.gz
                 sum=bc5a7d81449b78414c630fbf90475a3a3c882b09be3955be310eaeb9e25fd597 ;;
    *) echo "fetch_orbis.sh: unknown system $system" >&2; exit 1 ;;
esac

sha256() { if command -v sha256sum > /dev/null; then sha256sum < "$1"; else shasum -a 256 < "$1"; fi | cut -c1-64; }

archive=$root/downloads/orbis-$version/$file
if [[ ! -s $archive ]]; then
    mkdir -p -- "${archive%/*}"
    curl -fsSL --retry 5 --retry-delay 5 -o "$archive.part" \
        "https://github.com/Antti/orbis/releases/download/v$version/orbis-cli-$version-$file"
    mv -- "$archive.part" "$archive"
fi
if [[ $(sha256 "$archive") != "$sum" ]]; then
    echo "$archive is not orbis $version's release file: delete it and run this again" >&2
    exit 1
fi

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
case $file in
    *.zip) (cd -- "$stage" && "$(cygpath -S)/tar.exe" -xf "$(cygpath -m "$archive")") ;;   # Windows' own tar reads zip files
    *.tar.gz) tar -xzf "$archive" -C "$stage" ;;
    *.AppImage)   # unpacks itself, without FUSE
        cp -- "$archive" "$stage/orbis.AppImage"
        chmod +x "$stage/orbis.AppImage"
        (cd -- "$stage" && ./orbis.AppImage --appimage-extract > /dev/null) ;;
esac

mkdir -p -- "$programs" "$licenses"
for name in "$program" LICENSE-APACHE LICENSE-MIT; do
    found=$(find "$stage" -type f -name "$name" -print | head -n 1)
    [[ -n $found ]] || { echo "No $name in $archive" >&2; exit 1; }
    if [[ $name == "$program" ]]; then
        cp -- "$found" "$programs/"
        chmod 755 "$programs/$program"
    else
        cp -- "$found" "$licenses/"
    fi
done
printf '%s\n' "orbis $version (https://github.com/Antti/orbis), Apache-2.0 or MIT, unchanged: the project's own release build." \
    > "$licenses/SOURCE.txt"
