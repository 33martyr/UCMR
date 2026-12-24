#!/usr/bin/env bash
# build.sh wasm <file>   the page's RPCN client as WebAssembly (needs clang and lld)
# build.sh relay         build/ucmr-relay, the program the page connects through
# build.sh test          both as native code, and the test (needs OpenSSL)
# Windows: run it from MSYS2 with clang64's programs in PATH.
set -euo pipefail
cd "$(dirname -- "${BASH_SOURCE[0]}")"
mkdir -p build
bearssl=../../../u3mp/helper-source
CXX=${CXX:-clang++}
CC=${CC:-clang}
# the helper's BearSSL, without the lines that place it inside the helper
{ printf '#include <stddef.h>\n#include <stdint.h>\n'; grep -vE '^#pragma (clang section|GCC visibility)' "$bearssl/u3_bearssl.inc"; } > build/bearssl.c
exe=; libs=(-O2); static=(-O2)   # never empty: the bash of macOS stops at an empty list
case $(uname -s) in
    MINGW*|MSYS*) exe=.exe; libs=(-lws2_32); static=(-static) ;;
    Linux) libs=(-pthread); static=(-static-libstdc++ -static-libgcc) ;;
esac
warn=(-Wall -Wextra -Wno-missing-field-initializers -Wno-bitwise-op-parentheses)

relay() { "$CXX" -O2 -std=c++20 "${warn[@]}" relay.cpp -o "build/ucmr-relay$exe" "${static[@]}" "${libs[@]}"; }
case ${1:-} in
wasm)
    target=(--target=wasm32 -O2 -ffreestanding -nostdlib -mbulk-memory)
    "$CC" "${target[@]}" -std=c11 -w -DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -c build/bearssl.c -o build/bearssl.wasm.o
    "$CXX" "${target[@]}" -std=c++20 "${warn[@]}" -fno-exceptions -fno-rtti -fno-threadsafe-statics -I "$bearssl" \
        -c rpcn_client.cpp -o build/rpcn_client.wasm.o
    "$CXX" "${target[@]}" -Wl,--no-entry,--gc-sections,--strip-all,-z,stack-size=131072 \
        build/rpcn_client.wasm.o build/bearssl.wasm.o -o "${2:-build/rpcn.wasm}"
    ;;
relay) relay ;;
test)
    relay & relay_build=$!
    "$CC" -O2 -std=c11 -w -DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -c build/bearssl.c -o build/bearssl.o
    # shellcheck disable=SC2086   # OPENSSL_FLAGS: where OpenSSL is, if the compiler does not know
    "$CXX" -O2 -std=c++20 "${warn[@]}" -I "$bearssl" ${OPENSSL_FLAGS:-} test/account_test.cpp rpcn_client.cpp build/bearssl.o \
        -o "build/account_test$exe" -lssl -lcrypto "${libs[@]}"
    wait $relay_build
    "build/ucmr-relay$exe" --listen 127.0.0.1:18031 --allow-private & relay=$!
    "build/ucmr-relay$exe" --listen 127.0.0.1:18032 --visitor-header X-Forwarded-For & strict=$!
    trap 'kill $relay $strict 2>/dev/null || true' EXIT
    sleep 1
    "build/account_test$exe" 18031 18032
    ;;
*) sed -n '2,5p' "$0"; exit 2 ;;
esac
