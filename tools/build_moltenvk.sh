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
cross_patches=(tools/moltenvk/spirv-cross/*.patch)   # for SPIRV-Cross, the library MoltenVK writes its Metal shaders with
out=downloads/moltenvk-1.4.2-ucmr

same=0
if [[ -f $out/libMoltenVK.dylib && -f $out/MoltenVK_icd.json && -f $out/revision ]]; then
    same=1
    for p in "${patches[@]}" "${cross_patches[@]}"; do cmp -s "$p" "$out/licenses/${p##*/}" || same=0; done
    # a patch removed since that build
    for p in "$out"/licenses/*.patch; do [[ -f tools/moltenvk/${p##*/} || -f tools/moltenvk/spirv-cross/${p##*/} ]] || same=0; done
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
# MoltenVK writes its Git revision into the id of its pipeline cache, which the game runtime keeps between sessions: a
# commit that names the patches, so that shaders converted by a build with other patches are never taken over
rev=$(cat "${patches[@]}" "${cross_patches[@]}" | shasum -a 256)
GIT_AUTHOR_DATE="@0 +0000" GIT_COMMITTER_DATE="@0 +0000" git -C "$src" -c commit.gpgsign=false \
    -c user.name=UCMR -c user.email=ucmr@localhost commit -q -a -m "UCMR's changes ${rev%% *}"

# its own libraries (SPIRV-Cross and the rest, at the revisions the tag names), then MoltenVK itself: Khronos's two
# build steps for a macOS-only release build
step() {   # step <log name> <command...>: quiet, with the end of the log when it fails
    (cd "$src" && "${@:2}") > "$src/$1.log" 2>&1 || { tail -150 "$src/$1.log" >&2; exit 1; }
}
cross=$src/SPIRV-Cross-ucmr
git clone -q https://github.com/KhronosGroup/SPIRV-Cross.git "$cross"
git -C "$cross" checkout -q "$(<"$src/ExternalRevisions/SPIRV-Cross_repo_revision")"
for p in "${cross_patches[@]}"; do git -C "$cross" apply --verbose "$PWD/$p"; done
step fetch ./fetchDependencies --macos --spirv-cross-root "$cross"
step build make macos

built=$src/Package/Latest/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib
[[ -f $built ]] || { echo "the build made no $built" >&2; tail -40 "$src/build.log" >&2; exit 1; }
archs=$(lipo -archs "$built")
[[ " $archs " == *" x86_64 "* && " $archs " == *" arm64 "* ]] ||
    { echo "libMoltenVK.dylib is not universal: $archs" >&2; exit 1; }

rm -rf -- "$out"
mkdir -p "$out/licenses"
cp "$built" "$src/MoltenVK/icd/MoltenVK_icd.json" "$out/"
cp "$src/LICENSE" tools/moltenvk/CHANGES.txt "${patches[@]}" "${cross_patches[@]}" "$out/licenses/"
git -C "$src" rev-parse HEAD > "$out/revision"
ls -l "$out" >&2
echo "$out"
