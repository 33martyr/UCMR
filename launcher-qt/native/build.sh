#!/usr/bin/env bash
# build.sh - builds uncharted_native.dll (the launcher's native code) with MSYS2 CLANG64, statically linked: it needs
# only Windows system DLLs. Output: launcher-qt/native/uncharted_native.dll (tools/package_windows.sh runs this).
# On Linux it builds libuncharted_native.so and game_starter instead (docs/WINDOWS-DEPENDENCIES.md §4.1, §7.4), on macOS
# libuncharted_native.dylib and game_starter.
set -euo pipefail
source "$(dirname -- "$0")/../../tools/maintainer_key.sh"   # official with the maintainer key, else a test build
cd -- "$(dirname -- "$0")"
SOURCES=(session_value appimage steam hang memstat config display controls system gamepads patcher starter runtime_env starter_files
         patch_tables prepare link start play updater gamefiles gameupdate netcheck pages trophies shortcuts ps4save actions updates core apply ps3)
# the same bytes on every processor (the game image this core prepares): no fused multiply-add (arm64 would round a*b+c
# once, x86-64 twice) and a signed char (Linux on arm64 makes it unsigned); on x86-64 both change nothing
EXACT=(-ffp-contract=off -fsigned-char)
# compile_all <compiler and flags...>: every source of SOURCES into build/<source>.o, one compile per processor at once;
# OBJECTS lists them in SOURCES' order (the link order stays the same). Stops after all ran when any failed.
compile_all() {
    local s p pids=() failed=0 n
    n=$(nproc 2> /dev/null || getconf _NPROCESSORS_ONLN 2> /dev/null || echo 4)
    OBJECTS=()
    for s in "${SOURCES[@]}"; do
        "$@" -c "$s.cpp" -o "build/$s.o" &
        pids+=($!)
        OBJECTS+=("build/$s.o")
        while (( $(jobs -rp | wc -l) >= n )); do sleep 0.1; done
    done
    for p in "${pids[@]}"; do wait "$p" || failed=$((failed + 1)); done
    (( failed == 0 )) || { echo "$failed of ${#SOURCES[@]} sources did not compile" >&2; exit 1; }
}
# bearssl <compiler and C flags...>: build/bearssl.o, BearSSL (third-party C, unchanged: u3mp/helper-source's
# amalgamation without the helper's section pragmas) compiled as C on its own, in the background while compile_all
# runs; updater.cpp checks an update's signature with it (update_keys.h). wait "$BEARSSL" before linking.
bearssl() {
    sed -e '/^#pragma clang section/d' ../../u3mp/helper-source/u3_bearssl.inc > build/u3_bearssl.inc
    printf '%s\n' '#include <stdint.h>' '#include <stddef.h>' '#include "u3_bearssl.inc"' > build/bearssl_unit.c
    "$@" -x c -w -c build/bearssl_unit.c -o build/bearssl.o &
    BEARSSL=$!
}
if [[ $(uname -s) == Linux ]]; then
    # CXX picks the compiler (clang++ by default, as on Windows); CXXFLAGS adds flags (an include folder, for example)
    CXX=(${CXX:-clang++})
    command -v ccache >/dev/null && CXX=(ccache "${CXX[@]}")
    FLAGS=(-O2 -DNDEBUG "${EXACT[@]}" -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -std=c++17 -Wall -Wextra
           -Wno-unused-parameter ${CXXFLAGS:-})
    mkdir -p build
    bearssl "${CXX[@]}" -O2 -DNDEBUG -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections ${CXXFLAGS:-}
    compile_all "${CXX[@]}" "${FLAGS[@]}"
    wait "$BEARSSL"
    # every symbol resolved at link time; the C++ runtime linked in, so the library needs only the system's C library
    "${CXX[@]}" -shared -s -Wl,--gc-sections -Wl,--no-undefined -static-libstdc++ -static-libgcc \
        -o libuncharted_native.so "${OBJECTS[@]}" build/bearssl.o -ldl -lpthread -lcurl -lz   # libcurl: the launcher update (updater.cpp); zlib: Steam artwork (steam.cpp)
    sha256sum libuncharted_native.so
    "${CXX[@]}" "${FLAGS[@]}" -s -static-libstdc++ -static-libgcc -o game_starter game_starter.cpp -ldl
    # tools/apply_update in the package (apply_update.cpp): it starts game_starter --apply-update; the installer itself
    # (apply.cpp) is in the library
    "${CXX[@]}" "${FLAGS[@]}" -s -static-libstdc++ -static-libgcc -o apply_update apply_update.cpp
    exit 0
fi
if [[ $(uname -s) == Darwin ]]; then
    # macOS: libuncharted_native.dylib, game_starter and apply_update, with the system's C++ library, curl and zlib
    CXX=(${CXX:-clang++})
    command -v ccache >/dev/null && CXX=(ccache "${CXX[@]}")
    FLAGS=(-O2 -DNDEBUG "${EXACT[@]}" -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -std=c++17 -Wall -Wextra
           -Wno-unused-parameter ${CXXFLAGS:-})
    mkdir -p build
    bearssl "${CXX[@]}" -O2 -DNDEBUG -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections ${CXXFLAGS:-}
    compile_all "${CXX[@]}" "${FLAGS[@]}"
    wait "$BEARSSL"
    # every symbol resolved at link time (the linker's default); the window loads it by its path
    "${CXX[@]}" -dynamiclib -Wl,-dead_strip -install_name @rpath/libuncharted_native.dylib \
        -o libuncharted_native.dylib "${OBJECTS[@]}" build/bearssl.o -lpthread -lcurl -lz
    strip -x libuncharted_native.dylib
    shasum -a 256 libuncharted_native.dylib
    "${CXX[@]}" "${FLAGS[@]}" -Wl,-dead_strip -o game_starter game_starter.cpp
    "${CXX[@]}" "${FLAGS[@]}" -Wl,-dead_strip -o apply_update apply_update.cpp   # tools/apply_update, as on Linux
    strip game_starter apply_update
    exit 0
fi
CLANG64=${CLANG64:-/c/msys64/clang64}
export PATH="$CLANG64/bin:$PATH"
# ccache is optional (the CI installs it and restores .ccache); without it this compiles as before.
CXX=(clang++)
command -v ccache >/dev/null && CXX=(ccache clang++)
mkdir -p build
source ../../tools/winres/winres.sh   # winres: version information and manifest of each file built here
FLAGS=(-O2 -DNDEBUG "${EXACT[@]}" -fno-ident -ffunction-sections -fdata-sections -std=c++17 -Wall -Wextra -Wno-unused-parameter -municode)
bearssl "${CXX[@]}" -O2 -DNDEBUG -fno-ident -ffunction-sections -fdata-sections
compile_all "${CXX[@]}" "${FLAGS[@]}"
wait "$BEARSSL"
# a version of its own, not the release's: so the core stays the same file, scanned once, until its source changes
# (tools/clean_core.sh)
WINRES_VERSION=1.0.0 winres build/uncharted_native.res.o uncharted_native.dll "UCMR launcher core"
"${CXX[@]}" -shared -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp -Wl,--out-implib,build/libuncharted_native.dll.a \
    -o uncharted_native.dll \
    "${OBJECTS[@]}" build/bearssl.o build/uncharted_native.res.o \
    -lole32 -lwindowscodecs -luuid -ladvapi32 -luser32 -ldbghelp -ldxgi -lgdi32 -lshell32 -lbcrypt -lwinhttp -lws2_32
llvm-objdump -p uncharted_native.dll | grep "DLL Name" | sort -u
sha256sum uncharted_native.dll
# The game starter PLAY runs (game_starter.cpp: a console program; it imports un_start_game from uncharted_native.dll,
# next to it, through the import library written above).
winres build/game_starter.res.o game_starter.exe "UCMR game starter"
"${CXX[@]}" "${FLAGS[@]}" -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp -o game_starter.exe game_starter.cpp \
    build/game_starter.res.o build/libuncharted_native.dll.a
llvm-objdump -p game_starter.exe | grep "DLL Name" | sort -u
