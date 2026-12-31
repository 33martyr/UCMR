#!/bin/sh
# build_ppu.sh - builds the PS3 network layer (64-bit PowerPC, big-endian ELFv2, freestanding) with clang + ld.lld:
#   sh ppu/build_ppu.sh           -> out/ps3net.elf (with symbols) and out/ps3net.bin (the flat image the maker reads)
#   sh ppu/build_ppu.sh --smoke   -> out/ps3net-smoke.elf / .bin: rt + glue + crt + smoke.cpp only (no network layer)
# The layer: every ppu/*.cpp except rt_host.cpp (the PC test runtime) and smoke.cpp, every ppu/tls/*.cpp, and the
# third-party C sources listed in ppu/tls/sources.txt (one path per line, relative to ppu/tls/ or absolute; lines
# starting with "-" are extra compiler flags for those C files and ppu/tls/*.cpp, e.g. -I<BearSSL inc> (relative -I
# paths are relative to ppu/tls/); globs such as bearssl/src/*/*.c are allowed; "#" starts a comment).
set -e
cd "$(dirname "$0")"
PPU=$(pwd)
OUT=$PPU/../out
if [ -x /c/msys64/clang64/bin/clang.exe ]; then PATH=/c/msys64/clang64/bin:$PATH; fi
CC=${PPU_CC:-clang}
LD=${PPU_LD:-ld.lld}
OBJCOPY=${PPU_OBJCOPY:-llvm-objcopy}

SMOKE=0
[ "${1:-}" = --smoke ] && SMOKE=1
NAME=ps3net
[ $SMOKE = 1 ] && NAME=ps3net-smoke
OBJ=$OUT/obj-$NAME
rm -rf "$OBJ"
mkdir -p "$OBJ"

# -mcpu=ppc64: the Cell PPU's PowerPC 2.02 base (no isel / popcntd / ldbrx); -fno-pic: fixed address, absolute refs
TARGET="--target=powerpc64-unknown-none-elf -mabi=elfv2 -mcpu=ppc64 -mno-altivec -fno-pic"
COMMON="$TARGET -ffreestanding -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -O2 -ffunction-sections -fdata-sections -Wall -Wextra"
CXXFLAGS="$COMMON -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -I$PPU"
CFLAGS="$COMMON -std=c99"

OBJS=""
compile_cpp() {
    o="$OBJ/$(echo "$1" | sed 's|^.*/ppu/||; s|[/.]|_|g').o"
    # The Last of Us's files small: the layer's code stays within 5 pages of 64 KiB, so it costs Uncharted no more memory
    case "$1" in */tlou_*) SMALL=-Os ;; *) SMALL= ;; esac
    $CC $CXXFLAGS $SMALL -c "$1" -o "$o"
    OBJS="$OBJS $o"
}

if [ $SMOKE = 1 ]; then
    for f in rt.cpp glue.cpp crt.cpp smoke.cpp; do compile_cpp "$PPU/$f"; done
else
    for f in "$PPU"/*.cpp; do
        case "$(basename "$f")" in rt_host.cpp|smoke.cpp) continue ;; esac
        compile_cpp "$f"
    done
    # ppu/tls/sources.txt: flags first (they also apply to ppu/tls/*.cpp), then the C sources (globs allowed)
    TLSFLAGS=""
    CSRC=""
    if [ -f "$PPU/tls/sources.txt" ]; then
        while IFS= read -r line || [ -n "$line" ]; do
            line=$(printf '%s' "$line" | sed 's/#.*//; s/^[[:space:]]*//; s/[[:space:]]*$//')
            [ -z "$line" ] && continue
            case "$line" in
              -I/*|-I[A-Za-z]:*) TLSFLAGS="$TLSFLAGS $line" ;;
              -I*) TLSFLAGS="$TLSFLAGS -I$PPU/tls/${line#-I}" ;;   # relative to ppu/tls/
              -*) TLSFLAGS="$TLSFLAGS $line" ;;
              /*|[A-Za-z]:*) CSRC="$CSRC $line" ;;
              *) CSRC="$CSRC $PPU/tls/$line" ;;
            esac
        done < "$PPU/tls/sources.txt"
    fi
    for f in "$PPU"/tls/*.cpp; do
        [ -f "$f" ] || continue
        o="$OBJ/tls_$(basename "$f" .cpp).o"
        $CC $CXXFLAGS $TLSFLAGS -c "$f" -o "$o"
        OBJS="$OBJS $o"
    done
    for c in $CSRC; do   # unquoted on purpose: globs expand here (paths without spaces)
        [ -f "$c" ] || { echo "build_ppu: $c (ppu/tls/sources.txt) not found"; exit 1; }
        o="$OBJ/c_$(echo "$c" | sed 's|^.*/tls/||; s|[/.:]|_|g').o"
        $CC $CFLAGS $TLSFLAGS -c "$c" -o "$o"
        OBJS="$OBJS $o"
    done
fi

$LD -m elf64ppc -static --gc-sections --no-undefined -T "$PPU/link.ld" -o "$OUT/$NAME.elf" $OBJS
$OBJCOPY -O binary "$OUT/$NAME.elf" "$OUT/$NAME.bin"

# guards: r13 (the PS3's TLS pointer) is never written, no instruction the Cell PPU lacks
DIS=$OUT/$NAME.dis
llvm-objdump -d --no-show-raw-insn "$OUT/$NAME.elf" > "$DIS"
if grep -Eq '^\s+[0-9a-f]+:\s+[a-z.]+\s+13,' "$DIS"; then
    grep -E '^\s+[0-9a-f]+:\s+[a-z.]+\s+13,' "$DIS" | grep -Ev '^\s+[0-9a-f]+:\s+(std|stw|stb|sth|stdu|stwu|cmp[a-z]*|tw|td|b[a-z]*[+-]?|cr[a-z]*)\s' | head -5 > "$OUT/$NAME.r13" || true
    if [ -s "$OUT/$NAME.r13" ]; then echo "build_ppu: r13 is written:"; cat "$OUT/$NAME.r13"; exit 1; fi
fi
rm -f "$OUT/$NAME.r13"
if grep -Eq '\s(isel|popcntd|popcntw|ldbrx|stdbrx|cmpb|mfvsrd|mtvsrd|lxvd2x|stxvd2x|xxlor|xxspltd|divde|divdeu|cnttzw|cnttzd)\s' "$DIS"; then
    echo "build_ppu: an instruction the Cell PPU does not have:"
    grep -E '\s(isel|popcntd|popcntw|ldbrx|stdbrx|cmpb|mfvsrd|mtvsrd|lxvd2x|stxvd2x|xxlor|xxspltd|divde|divdeu|cnttzw|cnttzd)\s' "$DIS" | head -5
    exit 1
fi
echo "built $OUT/$NAME.elf and $NAME.bin ($(wc -c < "$OUT/$NAME.bin") bytes)"
