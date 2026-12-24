#!/usr/bin/env bash
# build.sh - builds the two online libraries with MSYS2 CLANG64 (C:/msys64/clang64), statically linked: they need only
# Windows system DLLs.
#   u3_online.dll  the launcher's online part (account client, online section, relay, the imports' game-data downloads):
#                  the launcher loads it into its own process (launcher-qt/native/core.cpp), the imports for a download
#   u2_online.dll  Uncharted 2's in-game link (rooms, signaling): the game runtime loads it (gow3_pc/src/u2mp/online_link.cpp)
# Output: build/u3_online.dll, build/u2_online.dll (.so on Linux, .dylib on macOS). Install (build.sh --install):
# copies both to ../patcher/online/ (u3mp/patcher/online/ of this repository, where the package scripts take them) and
# removes the programs of before there (uncharted_online.exe, u2_online.exe).
# build.sh --test: the tests (no server needed; the relay test uses this repository's game runtime sources, or those of
# LAUNCHER_REPO).
set -euo pipefail
cd -- "$(dirname -- "$0")"
CLANG64=${CLANG64:-/c/msys64/clang64}
export PATH="$CLANG64/bin:$PATH"
mkdir -p build
# BearSSL: the helper's amalgamation (third-party C, unchanged) without its blob section pragmas, compiled as C on its
# own; the C++ code includes only BearSSL's public headers (the helper's u3_bearssl.h)
helper=../helper-source/   # the helper's BearSSL (u3mp/helper-source)
sed -e '/^#pragma clang section/d' "${helper}u3_bearssl.inc" > build/u3_bearssl_dll.inc
cp "${helper}u3_bearssl.h" build/u3_bearssl.h
printf '%s\n' '#include <stdint.h>' '#include <stddef.h>' '#include "u3_bearssl_dll.inc"' > build/bearssl_unit.c
FLAGS=(-O2 -DNDEBUG -fno-ident -ffunction-sections -fdata-sections)
U3_SOURCES=(u3_online_api u3_online online_section fetch_common fetch_data fetch_data_u2 tls_bearssl)
# Linux (the Linux package job builds them on its oldest supported system, so they run where the launcher runs):
# build/u3_online.so and build/u2_online.so, the same sources (online_port.h and tls_os.cpp give them the Win32 names
# they use), the C++ library linked in; they need the C library, libz and nothing else. CC / CXX choose the compiler.
# macOS: build/u3_online.dylib and build/u2_online.dylib with the system's C++ library (the macOS package job builds
# them; MACOSX_DEPLOYMENT_TARGET sets the oldest macOS they run on).
if [[ $(uname -s) == Linux || $(uname -s) == Darwin ]]; then
    LX=("${CXX:-clang++}" "${FLAGS[@]}" -fPIC -std=c++17 -Wall -Wextra -Wno-unused-parameter)
    "${CC:-clang}" "${FLAGS[@]}" -fPIC -std=c11 -w -Ibuild -c build/bearssl_unit.c -o build/bearssl.o
    for s in "${U3_SOURCES[@]}" tls_os u2_online; do
        "${LX[@]}" -Ibuild -c $s.cpp -o build/$s.o
    done
    if [[ $(uname -s) == Darwin ]]; then EXT=dylib; LINK=("${CXX:-clang++}" -dynamiclib -Wl,-dead_strip)
    else EXT=so; LINK=("${CXX:-clang++}" -shared -s -Wl,--gc-sections -static-libstdc++ -static-libgcc); fi
    u3objs=(); for s in "${U3_SOURCES[@]}" tls_os; do u3objs+=(build/$s.o); done
    "${LINK[@]}" -o build/u3_online.$EXT "${u3objs[@]}" build/bearssl.o -lz -lpthread
    "${LINK[@]}" -o build/u2_online.$EXT build/u2_online.o -lpthread
    if [[ "${1:-}" == --test ]]; then   # the Windows tests (below), plus online_port.h's own
        pub=${LAUNCHER_REPO:-../..}/gow3_pc/src
        diff -q --strip-trailing-cr u2_online_abi.h "$pub/u2mp/u2_online_abi.h"
        "${LX[@]}" -I. -o build/online_port_test test/online_port_test.cpp -lpthread
        build/online_port_test
        "${LX[@]}" -I. -o build/recent_players_test test/recent_players_test.cpp
        build/recent_players_test
        LT=("${LX[@]}" -include "$pub/linux_compat.h" -I"$pub/u2mp" -I.)   # the runtime's copies of the headers first
        "${LT[@]}" -o build/relay_signout_test test/relay_signout_test.cpp "$pub/u2mp/online_link.cpp" -lpthread -ldl
        build/relay_signout_test "$PWD/build/u3_online.$EXT" "$PWD/build/u2_online.$EXT"
        "${LT[@]}" -o build/room_port_test test/room_port_test.cpp "$pub/u2mp/online_link.cpp" -lpthread -ldl
        build/room_port_test "$PWD/build/u2_online.$EXT"
        "${LX[@]}" -I. -o build/handoff_test test/handoff_test.cpp -ldl
        build/handoff_test "$PWD/build/u3_online.$EXT" login
        build/handoff_test "$PWD/build/u3_online.$EXT" nologin
        "${LX[@]}" -I. -o build/per_game_test test/per_game_test.cpp -ldl
        build/per_game_test "$PWD/build/u3_online.$EXT"
        build/per_game_test "$PWD/build/u3_online.$EXT" own-u2
        "${LX[@]}" -I. -o build/dns_check_test test/dns_check_test.cpp "${u3objs[@]}" build/bearssl.o -lz -lpthread
        build/dns_check_test
        "${LX[@]}" -I. -o build/pause_resume_test test/pause_resume_test.cpp "${u3objs[@]}" build/bearssl.o -lz -lpthread
        build/pause_resume_test
        # Uncharted 2's ticket check: its address in the server list, the ticket sent until answered (a port on this PC)
        noticket=($(printf '%s\n' "${u3objs[@]}" | grep -v fetch_data_u2))
        "${LX[@]}" -Ibuild -I. -o build/ticket_check_test test/ticket_check_test.cpp "${noticket[@]}" build/bearssl.o -lz -lpthread
        build/ticket_check_test
        # the seal keys of the player's EBOOT.elf: at the known offsets, or found in another build (a file made there)
        "${LX[@]}" -Ibuild -I. -o build/seal_keys_test test/seal_keys_test.cpp "${noticket[@]}" build/bearssl.o -lz -lpthread
        build/seal_keys_test
    fi
    if [[ $(uname -s) == Darwin ]]; then strip -x build/u3_online.dylib build/u2_online.dylib; shasum -a 256 build/u3_online.dylib build/u2_online.dylib
    else sha256sum build/u3_online.so build/u2_online.so; fi
    if [[ "${1:-}" == --install ]]; then   # into the package's folder, as on Windows (below)
        mkdir -p ../patcher/online
        cp build/u3_online.$EXT build/u2_online.$EXT ../patcher/online/
        echo installed
    fi
    exit 0
fi
CXX=(clang++ "${FLAGS[@]}" -std=c++17 -Wall -Wextra -Wno-unused-parameter)
clang "${FLAGS[@]}" -std=c11 -w -Ibuild -c build/bearssl_unit.c -o build/bearssl.o
# u3_online.dll: the account client, the online section (json.h is a copy of the launcher's launcher-qt/native/json.h),
# the entry points (u3_online_api.cpp) and the imports' game-data downloads (fetch_data.cpp (U3) and fetch_data_u2.cpp
# (U2) on fetch_common.cpp, with CLANG64's static zlib)
u3objs=()
for s in "${U3_SOURCES[@]}"; do
    "${CXX[@]}" -Ibuild -c $s.cpp -o build/$s.o
    u3objs+=(build/$s.o)
done
clang++ -shared -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp -o build/u3_online.dll \
    "${u3objs[@]}" build/bearssl.o -lws2_32 -lbcrypt -lcrypt32 -lshell32 -lz
# u2_online.dll: Uncharted 2's in-game link (rooms, signaling); plain sockets, no TLS (it talks to the launcher's relay)
"${CXX[@]}" -c u2_online.cpp -o build/u2_online.o
clang++ -shared -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp -o build/u2_online.dll build/u2_online.o -lws2_32
for bin in u3_online.dll u2_online.dll; do
    llvm-objdump -p build/$bin | grep "DLL Name" | sort -u
    sha256sum build/$bin
done
if [[ "${1:-}" == --test ]]; then
    pub=${LAUNCHER_REPO:-../..}/gow3_pc/src/u2mp
    # the runtime's copy must be the same (line ends aside)
    diff -q --strip-trailing-cr u2_online_abi.h "$pub/u2_online_abi.h"
    # the relay while nothing is signed in: both games get it, a link hears "signed out" (no server needed); the
    # runtime's client (online_link.cpp of the launcher repository) loads the real u2_online.dll
    "${CXX[@]}" -I"$pub" -o build/relay_signout_test.exe test/relay_signout_test.cpp "$pub/online_link.cpp" -static -lws2_32
    build/relay_signout_test.exe "$(pwd -W)/build/u3_online.dll" "$(pwd -W)/build/u2_online.dll"
    # u2_online takes UDP 3658 with the first room, not for the menu's Friends list (no server needed)
    "${CXX[@]}" -I"$pub" -o build/room_port_test.exe test/room_port_test.cpp "$pub/online_link.cpp" -static -lws2_32
    build/room_port_test.exe "$(pwd -W)/build/u2_online.dll"
    # Uncharted 3 on a server that is not the official one: the relay and the login (no server needed)
    "${CXX[@]}" -o build/handoff_test.exe test/handoff_test.cpp -static -lcrypt32
    build/handoff_test.exe "$(pwd -W)/build/u3_online.dll" login
    build/handoff_test.exe "$(pwd -W)/build/u3_online.dll" nologin
    # the "Recently played" file: u2_online's writer and the online section's reader (recent_players.h)
    "${CXX[@]}" -I. -o build/recent_players_test.exe test/recent_players_test.cpp -static
    build/recent_players_test.exe
    # each game's own Community DNS and RPCN account (no server needed)
    "${CXX[@]}" -I. -o build/per_game_test.exe test/per_game_test.cpp -static
    build/per_game_test.exe "$(pwd -W)/build/u3_online.dll"
    build/per_game_test.exe "$(pwd -W)/build/u3_online.dll" own-u2
    # each game's DNS check asks for that game's own server (a DNS server on this PC, no network)
    "${CXX[@]}" -I. -o build/dns_check_test.exe test/dns_check_test.cpp "${u3objs[@]}" build/bearssl.o -static -lws2_32 -lbcrypt -lcrypt32 -lshell32 -lz
    build/dns_check_test.exe
    # a paused account signs in again; a game linking through its relay waits for that (a closed local port, no network)
    "${CXX[@]}" -I. -o build/pause_resume_test.exe test/pause_resume_test.cpp "${u3objs[@]}" build/bearssl.o -static -lws2_32 -lbcrypt -lcrypt32 -lshell32 -lz
    build/pause_resume_test.exe
    # Uncharted 2's ticket check: its address in the server list, the ticket sent until answered (a port on this PC)
    noticket=($(printf '%s\n' "${u3objs[@]}" | grep -v fetch_data_u2))
    "${CXX[@]}" -Ibuild -I. -o build/ticket_check_test.exe test/ticket_check_test.cpp "${noticket[@]}" build/bearssl.o -static -lws2_32 -lbcrypt -lcrypt32 -lshell32 -lz
    build/ticket_check_test.exe
    # the seal keys of the player's EBOOT.elf: at the known offsets, or found in another build (a file made there)
    "${CXX[@]}" -Ibuild -I. -o build/seal_keys_test.exe test/seal_keys_test.cpp "${noticket[@]}" build/bearssl.o -static -lws2_32 -lbcrypt -lcrypt32 -lshell32 -lz
    build/seal_keys_test.exe
fi
if [[ "${1:-}" == --install ]]; then
    dest=../patcher/online
    mkdir -p "$dest"
    cp build/u3_online.dll "$dest/u3_online.dll"
    cp build/u2_online.dll "$dest/u2_online.dll"
    rm -f "$dest/uncharted_online.exe" "$dest/u2_online.exe"
    echo installed
fi
