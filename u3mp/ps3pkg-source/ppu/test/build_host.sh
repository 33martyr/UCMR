#!/bin/sh
# build_host.sh - builds and runs the PS3 network layer's host tests (Windows with MSYS2 clang64, Linux, macOS):
#   sh ppu/test/build_host.sh           offline tests (parsers, NP structures through the hooks, signaling + P2P on
#                                       127.0.0.1; binds UDP 3658.. like the console)
#   sh ppu/test/build_host.sh --live    also TLS to np.rpcs3.net:31313 and its greeting (no login)
# The layer's own sources are compiled for the PC with rt_host.cpp in place of rt.cpp / glue.cpp / crt.cpp.
# BearSSL (ppu/tls/bearssl) is compiled as C, as in the PS3 build.
set -e
cd "$(dirname "$0")/.."
PPU=$(pwd)
OUT=$PPU/../out/host-test
mkdir -p "$OUT"
if [ -x /c/msys64/clang64/bin/clang++.exe ]; then PATH=/c/msys64/clang64/bin:$PATH; fi
CXX=${HOST_CXX:-clang++}
CC=${HOST_CC:-clang}
LIBS="-lpthread"
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) LIBS="-lws2_32"; EXE=.exe ;; esac

$CC -O2 -std=c11 -w -c "$PPU/tls/bearssl/bearssl.c" -o "$OUT/bearssl.o"
SRC=""
for f in "$PPU"/*.cpp "$PPU"/tls/*.cpp; do
    case "$(basename "$f")" in rt.cpp|glue.cpp|crt.cpp|smoke.cpp) continue ;; esac
    SRC="$SRC $f"
done
# shellcheck disable=SC2086
$CXX -O2 -g -std=c++17 -Wall -Wextra -I"$PPU" -I"$PPU/tls/bearssl/inc" $SRC "$PPU/test/host_test.cpp" "$OUT/bearssl.o" \
    -o "$OUT/host_test$EXE" $LIBS
"$OUT/host_test$EXE" --tlou
"$OUT/host_test$EXE" "$@"
