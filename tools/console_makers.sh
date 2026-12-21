#!/usr/bin/env bash
# The console package makers into u3mp/patcher/ps4pkg and u3mp/patcher/ps3pkg (the launcher's Crossplay rows,
# launcher-qt/native/core.cpp ps4pkg_* / ps3pkg_*): each program is built from its source in u3mp/<maker>-source
# (build.sh --install) and put next to the ready-made data file committed there (the PS4 helper link, the PS3 network
# layer). Then the PS3 maker's self-test runs. See u3mp/docs/CONSOLE-PACKAGE-MAKERS.md.
#
# Usage: tools/console_makers.sh      (CXX picks the compiler; default clang++)
set -euo pipefail
repo=$(cd "$(dirname -- "$0")/.." && pwd)
export CXX=${CXX:-clang++}
for m in ps4pkg ps3pkg; do
    sh "$repo/u3mp/$m-source/build.sh" --install || { echo "::error::the $m maker did not build"; exit 1; }
done
tool=$repo/u3mp/ps3pkg-source/ps3pkg_tool
[[ -f $tool.exe ]] && tool=$tool.exe
"$tool" selftest || { echo "::error::the PS3 maker's self-test failed"; exit 1; }
for f in ps4pkg/u3mp-ps4.link ps3pkg/ps3net.bin; do
    [[ -s $repo/u3mp/patcher/$f ]] || { echo "::error::u3mp/patcher/$f is missing"; exit 1; }
done
for m in ps4pkg ps3pkg; do
    exe=$repo/u3mp/patcher/$m/ucmr_$m
    [[ -f $exe || -f $exe.exe ]] || { echo "::error::ucmr_$m was not installed"; exit 1; }
    echo "$m: $(cd "$repo/u3mp/patcher/$m" && ls | tr '\n' ' ')"
done
