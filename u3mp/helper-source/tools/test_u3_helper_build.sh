#!/bin/bash
# test_u3_helper_build.sh [<new helper.bin>]: proofs for u3_helper_build (P1 link, P2 image by reuse). Run from anywhere.
#   Proof 1: P1 (--no-high-bss; v7.212 already has .bss.u3ext.x3x) of the v7.212 source gives the shipped v7.212 profile-helper.bin; P2 with the reference container gives
#            the three shipped v7.212 images byte for byte (high BSS on and off).
#   Proof 1b: P2 from the v7.212 references with the v7.211 and v7.210 containers gives the images the original builder
#            shipped for those versions.
#   Proof 2: for <new helper.bin> (default: a high-BSS P1 build of the size-check merge candidate), checked here with
#            dd / cmp only: every image byte outside the helper areas is unchanged (header: only the rw2 segment length
#            and the image size), each helper area holds exactly the container's region (then zeros), X's builder window
#            comes from the reference, and the grown tail is zero.
# U3HB: the tool (default u3mp-project/scratch/u3x-tools/u3_helper_build.exe); U3HB_TEST: work folder.
set -e
C=${U3MP_ROOT:?set U3MP_ROOT to the project folder}
P=$C/u3mp-project
T=${U3HB:-$P/scratch/u3x-tools/u3_helper_build.exe}
REF=$P/outputs/builds/lan-lobby-v7.212
W=${U3HB_TEST:-$P/scratch/builder-port/reuse/test-out}
mkdir -p "$W"
NAMES=(boot-linked boot-loop-a boot-loop-b)
ok() { echo "ok   $*"; }
bad() { echo "FAIL $*"; exit 1; }

# --- Proof 1
( cd "$P/scratch/builder-port/ref" && "$T" link --no-high-bss u3_lan_profiles.c "$W/p1.bin" > /dev/null 2>&1 )
cmp -s "$W/p1.bin" "$REF/profile-helper.bin" && ok "P1 --no-high-bss of the v7.212 source = shipped profile-helper.bin" || bad "P1 differs"
for l in 0 1 2; do
    for o in "" --no-high-bss; do
        "$T" image $o "$REF" "$REF/profile-helper.bin" $l "$W/ref-$l.bin" > /dev/null
        cmp -s "$W/ref-$l.bin" "$REF/${NAMES[$l]}.bin" && ok "P2 loop $l ${o:-high-bss} = shipped v7.212 ${NAMES[$l]}.bin" || bad "P2 loop $l $o differs"
    done
    for v in 7.211 7.210; do
        "$T" image "$REF" "$P/outputs/builds/lan-lobby-v$v/profile-helper.bin" $l "$W/v$v-$l.bin" > /dev/null
        cmp -s "$W/v$v-$l.bin" "$P/outputs/builds/lan-lobby-v$v/${NAMES[$l]}.bin" && ok "P2 loop $l, v$v container = shipped v$v ${NAMES[$l]}.bin" || bad "v$v loop $l differs"
    done
done
rm -f "$W"/ref-*.bin "$W"/v7.21*.bin

# --- Proof 2
NEW=$1
if [ -z "$NEW" ]; then
    mkdir -p "$W/hi"
    cp "$P"/scratch/u3x-tools/size-check/p2/*.{c,h,inc} "$W/hi/"
    ( cd "$W/hi" && "$T" link u3_lan_profiles.c profile-helper.bin > /dev/null 2>&1 )
    NEW=$W/hi/profile-helper.bin
fi
u32() { od -An -tu4 -j $2 -N4 "$1" | tr -d ' '; }
u64() { od -An -tu8 -j $2 -N8 "$1" | tr -d ' '; }
cut_() { dd if="$1" bs=64K iflag=skip_bytes,count_bytes skip=$2 count=$3 status=none; }
NA=$(u32 "$NEW" 8); NB=$(u32 "$NEW" 16); NC=$(u32 "$NEW" 24); CI=$(u32 "$NEW" 28)
IP=$((0x257958)); HELPER=$((0x2055000)); RX2=$((0x2068000)); RW2=$((0x2118000)); W0=$((0x3a70)); W1=$((0x44f8))
SEG=$(( NC > 0xf4000 ? (NC + 0x3fff) / 0x4000 * 0x4000 : 0xf4000 ))
SEGLEN_AT=$((0x11d8 - 24 + 8))   # the rw2 entry is the last of the 14 segment entries; namespos 0x11d8
printf 'new helper: A %#x B %#x C %#x (initial %#x), rw2 segment %#x\n' $NA $NB $NC $CI $SEG
expect() {   # <region bytes from the container at off, n> <area length>
    { cut_ "$NEW" $1 $2; head -c $(($3 - $2)) /dev/zero; }
}
for l in 0 1 2; do
    R=$REF/${NAMES[$l]}.bin; O=$W/new-$l.bin
    "$T" image "$REF" "$NEW" $l "$O" > /dev/null
    [ $(stat -c %s "$O") -eq $(( $(stat -c %s "$R") + SEG - 0xf4000 )) ] || bad "loop $l: image size"
    # every differing byte of the reference's length lies in a helper area or is one of the two grown header fields
    cmp -l "$R" "$O" 2>/dev/null | awk -v ip=$IP -v h=$HELPER -v b=$RX2 -v c=$RW2 -v s=$SEGLEN_AT '
        { o = $1 - 1; va = o - ip
          if ((o >= 8 && o < 16) || (o >= s && o < s + 8)) next
          if ((va >= h && va < h + 0xe000) || (va >= b && va < b + 0xa8000) || (va >= c && va < c + 0xf4000)) next
          printf "outside byte at file %#x\n", o; n++ }
        END { exit n > 0 }' || bad "loop $l: bytes changed outside the helper areas"
    [ "$(u64 "$O" 8)" -eq $((RW2 + SEG)) ] && [ "$(u64 "$O" $SEGLEN_AT)" -eq $SEG ] || bad "loop $l: header fields"
    cmp -s <(cut_ "$O" $((IP + HELPER)) $((0xe000))) <(expect 32 $NA $((0xe000))) || bad "loop $l: area A"
    cmp -s <(cut_ "$O" $((IP + RX2)) $((0xa8000))) <(expect $((32 + NA)) $NB $((0xa8000))) || bad "loop $l: area B"
    cmp -s <(cut_ "$O" $((IP + RX2 + 0xa8000)) $((0x8000))) <(cut_ "$R" $((IP + RX2 + 0xa8000)) $((0x8000))) || bad "loop $l: x-stub area"
    E=$W/c-$l.bin
    expect $((32 + NA + NB)) $CI $SEG > "$E"
    cut_ "$R" $((IP + RW2 + W0)) $((W1 - W0)) | dd of="$E" bs=64K oflag=seek_bytes seek=$W0 conv=notrunc status=none
    cmp -s <(cut_ "$O" $((IP + RW2)) $SEG) "$E" || bad "loop $l: area C"
    cmp -s <(cut_ "$NEW" $((32 + NA + NB + W0)) $((W1 - W0)) 2>/dev/null | tr -d '\0') /dev/null || bad "loop $l: helper data in the X window"
    rm -f "$E"
    ok "Proof 2 loop $l: outside unchanged, A/B/C = container regions (+ X window, zeros), x-stub area unchanged"
done

# --- Proof 3 (P4 relink, the build without the game): an earlier image relinked with a container is P2's image of it.
# RELINK_EARLIER: a shipped image of v7.286 or later (default outputs/builds/lan-lobby-v7.324/boot-linked.bin);
# RELINK_HELPERS: the containers to try (default its own and, when present, the region C / D size variants in U3HB_TEST).
E3=${RELINK_EARLIER:-$P/outputs/builds/lan-lobby-v7.324/boot-linked.bin}
for h in ${RELINK_HELPERS:-$P/outputs/builds/lan-lobby-v7.324/profile-helper.bin $(ls "$W"/var-*/profile-helper.bin 2>/dev/null)}; do
    "$T" relink-check "$REF" "$E3" "$h" > /dev/null && ok "Proof 3: relink of ${E3##*/} with $h = P2" || bad "Proof 3: relink differs from P2 for $h"
done
echo "all proofs passed"
