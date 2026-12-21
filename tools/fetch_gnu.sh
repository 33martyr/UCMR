#!/usr/bin/env bash
# tools/fetch_gnu.sh <path under gnu/> <sha256> <output file>: downloads a GNU release file (for example
# binutils/binutils-2.43.tar.xz) for the CI builds. ftp.gnu.org alone is sometimes out of reach for minutes, so the
# file is tried from the GNU mirror network and well-known mirrors first, then from ftp.gnu.org itself. Whatever
# server answers, the file is kept only when its sha256 is the one given (taken once from two of them that agreed).
set -euo pipefail
[[ $# -eq 3 ]] || { echo "usage: tools/fetch_gnu.sh <path under gnu/> <sha256> <output file>" >&2; exit 2; }
path=$1 want=$2 out=$3
sha256() { if command -v sha256sum > /dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -c1-64; }
for base in https://ftpmirror.gnu.org https://mirrors.kernel.org/gnu https://mirrors.dotsrc.org/gnu \
        https://ftp.gnu.org/gnu; do
    if curl -fsSL --connect-timeout 20 --max-time 600 --retry 2 -o "$out" "$base/$path"; then
        got=$(sha256 "$out")
        [[ $got == "$want" ]] && { echo "$path from $base"; exit 0; }
        echo "$base/$path: sha256 $got, not $want" >&2
    else
        echo "$base/$path: not downloaded" >&2
    fi
    rm -f "$out"
done
echo "$path: no server gave it" >&2
exit 1
