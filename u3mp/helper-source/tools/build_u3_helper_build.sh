#!/bin/bash
# Builds u3_helper_build into u3mp-project/scratch/u3x-tools/ (u3_helper_build.exe with MSYS2 clang64 on Windows;
# u3_helper_build with the system's clang++ on Linux and macOS, which needs zlib). Run from anywhere.
# U3MP_ROOT: the maintainer's project folder (the one holding u3mp-project/), on every system.
# LAUNCHER_REPO: another checkout of this repository (default: the one this script is in). CXX: other
# compiler. U3HB_INC: extra include folder, U3HB_OUT: other output path (development only). The importer's mpimage.cpp /
# common.cpp are linked for parse_g3, the files, hashes and the process runner.
set -e
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*)
    C=${U3MP_ROOT:?set U3MP_ROOT to the project folder}
    export PATH=/c/msys64/clang64/bin:$PATH
    exe=.exe flags=(-municode -static -Wl,--gc-sections) libs=(-lz -lbcrypt -lshell32 -lole32 -luuid -ladvapi32) ;;
Darwin)
    C=${U3MP_ROOT:?set U3MP_ROOT to the project folder}
    exe= flags=(-Wl,-dead_strip) libs=(-lz) ;;
*)
    C=${U3MP_ROOT:?set U3MP_ROOT to the project folder}
    exe= flags=(-Wl,--gc-sections) libs=(-lz -lpthread) ;;
esac
L=${LAUNCHER_REPO:-$(cd "$(dirname "$0")/../../.." && pwd)}; im=$L/u3mp/patcher/importer; fx=$L/u3mp/patcher/tools/fixes
# the launcher core: launcher-qt/native since the public launcher/ folder moved into launcher-qt/ (older checkouts: launcher/native)
N=$L/launcher-qt/native; [[ -d $N ]] || N=$L/launcher/native
${CXX:-clang++} -std=c++20 -O2 "${flags[@]}" ${U3HB_INC:+-I"$U3HB_INC"} -I"$im" -I"$fx/dctools" -I"$N" \
    "$(dirname "$0")/u3_helper_build.cpp" "$im/mpimage.cpp" "$im/common.cpp" "$fx/dctools/dc.cpp" "$fx/dctools/fixlib.cpp" \
    "$N/prepare.cpp" "$N/link.cpp" "$N/system.cpp" \
    "${libs[@]}" -o "${U3HB_OUT:-$C/u3mp-project/scratch/u3x-tools/u3_helper_build$exe}"
# The source this tool was built from (git blob id), beside the tool: build_helper.sh refuses a default tool whose id
# is not the one of origin/main's source. An older tool leaves image patches out without any message (helpers v7.297
# to v7.302 were built that way and lost the v7.287 / v7.289 / v7.290 / v7.294 patches).
out=${U3HB_OUT:-$C/u3mp-project/scratch/u3x-tools/u3_helper_build$exe}
git hash-object "$(dirname "$0")/u3_helper_build.cpp" > "${out%$exe}.source-id"
