#!/usr/bin/env bash
# tools/build_moltenvk.sh - builds the MoltenVK the macOS package ships (Vulkan on Metal, the Vulkan driver beside the
# game runtime): Khronos's MoltenVK 1.4.2 source (Apache License 2.0) with the project's changes, the patches in
# tools/moltenvk (tools/moltenvk/CHANGES.txt says what each does and why), into
# downloads/moltenvk-1.4.2-ucmr:
#   libMoltenVK.dylib    universal (x86_64 for the game runtime under Rosetta 2, arm64 for the launcher's GPU list)
#   MoltenVK_icd.json    the manifest the Vulkan loader reads it from
#   licenses/            MoltenVK's LICENSE, CHANGES.txt and the patches (the notice of the changes, for the package)
# Run on macOS with Xcode, from anywhere; a finished build of the same patches is kept. Prints the folder.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."

tag=v1.4.2
commit=db66022459ffb663aa2b50f6b018bc2e124f5edf   # what the tag names: the build stops if it ever names another
patches=(tools/moltenvk/*.patch)
out=downloads/moltenvk-1.4.2-ucmr

same=0
if [[ -f $out/libMoltenVK.dylib && -f $out/MoltenVK_icd.json ]]; then
    same=1
    for p in "${patches[@]}"; do cmp -s "$p" "$out/licenses/${p##*/}" || same=0; done
    # a patch removed since that build
    for p in "$out"/licenses/*.patch; do [[ -f tools/moltenvk/${p##*/} ]] || same=0; done
fi
if ((same)); then
    echo "$out"
    exit 0
fi
[[ $(uname -s) == Darwin ]] || { echo "MoltenVK is built on macOS (it needs Xcode)" >&2; exit 1; }

src=${RUNNER_TEMP:-${TMPDIR:-/tmp}}/moltenvk-$tag
rm -rf -- "$src"
git clone -q --depth 1 -b "$tag" https://github.com/KhronosGroup/MoltenVK.git "$src"
[[ $(git -C "$src" rev-parse HEAD) == "$commit" ]] ||
    { echo "MoltenVK $tag is not commit $commit any more" >&2; exit 1; }
# stops when a patch does not fit the source exactly
for p in "${patches[@]}"; do git -C "$src" apply --verbose "$PWD/$p"; done

# its own libraries (SPIRV-Cross and the rest, at the revisions the tag names), then MoltenVK itself: Khronos's two
# build steps for a macOS-only release build
step() {   # step <log name> <command...>: quiet, with the end of the log when it fails
    (cd "$src" && "${@:2}") > "$src/$1.log" 2>&1 || { tail -150 "$src/$1.log" >&2; exit 1; }
}
step fetch ./fetchDependencies --macos
step build make macos

built=$src/Package/Latest/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib
[[ -f $built ]] || { echo "the build made no $built" >&2; tail -40 "$src/build.log" >&2; exit 1; }
archs=$(lipo -archs "$built")
[[ " $archs " == *" x86_64 "* && " $archs " == *" arm64 "* ]] ||
    { echo "libMoltenVK.dylib is not universal: $archs" >&2; exit 1; }

rm -rf -- "$out"
mkdir -p "$out/licenses"
cp "$built" "$src/MoltenVK/icd/MoltenVK_icd.json" "$out/"
cp "$src/LICENSE" tools/moltenvk/CHANGES.txt "${patches[@]}" "$out/licenses/"
ls -l "$out" >&2
echo "$out"
