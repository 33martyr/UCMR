#!/usr/bin/env bash
# ci_build_helper.sh <work folder> [<new version>]: builds the Uncharted 3 helper from u3mp/helper-source without the game
# (GitHub: .github/workflows/helper.yml; the same on a maintainer's PC). Run from anywhere in the repository.
#   1. the two build tools (u3x_splice, u3_helper_build) into <work>/bin;
#   2. the sources into <work>/src, the C++ part spliced in (u3x_fixes.cpp + u3x_private.cpp, -Os), P1 (link) gives the
#      container <work>/src/profile-helper.bin;
#   3. P4 (relink) with the one committed build folder u3mp/patcher/build/v<old> gives <work>/out/v<new>: link.json,
#      build.json (no image hash: the importer checks the link.json and the menu shell instead), menu-shell.json.
# <new version>: default the next one (7.324 -> 7.325). Clang: clang, clang++ and ld.lld on PATH (GitHub: LLVM 22, the
# version the maintainer builds with, so the container is the same bytes), or U3MP_CLANG / U3X_CLANGXX.
# GAME=<PS4 game folder> REF=<frozen v7.212 build folder> (maintainer only, for a helper that needs a new image hook):
# step 3 builds the full image instead and its link.json against the game's menu shell (u3_helper_build link-game);
# build.json then has the image hash too.
# Nothing in the repository changes: run ship_helper.sh (or the workflow) to move <work>/out/v<new> into place.
set -euo pipefail
R=$(cd "$(dirname "$0")/../../.." && pwd)
mkdir -p "$1"
W=$(cd "$1" && pwd)
case $(uname -s) in MINGW* | MSYS* | CYGWIN*) exe=.exe ;; *) exe= ;; esac

builds=("$R"/u3mp/patcher/build/v*)
[[ ${#builds[@]} == 1 && -f ${builds[0]}/link.json ]] || { echo "u3mp/patcher/build must hold exactly one build folder" >&2; exit 1; }
old=${builds[0]##*/v}
new=${2:-${old%.*}.$((10#${old##*.} + 1))}
[[ $new =~ ^[0-9]+\.[0-9]+$ ]] || { echo "bad version: $new" >&2; exit 1; }

echo "== tools"
mkdir -p "$W/bin"
U3MP_ROOT=$W U3XS_OUT=$W/bin/u3x_splice$exe bash "$R/u3mp/helper-source/tools/build_u3x_splice.sh"
U3MP_ROOT=$W U3HB_OUT=$W/bin/u3_helper_build$exe bash "$R/u3mp/helper-source/tools/build_u3_helper_build.sh"

echo "== helper v$new (P1)"
rm -rf "$W/src"
mkdir -p "$W/src"
cp "$R"/u3mp/helper-source/*.cpp "$R"/u3mp/helper-source/*.inc "$R"/u3mp/helper-source/*.h "$W/src/"
"$W/bin/u3x_splice$exe" "$W/src" "$W/src/u3x_private.cpp" --opt=Os
(cd "$W/src" && "$W/bin/u3_helper_build$exe" link --Os --region-d u3_lan_profiles.cpp profile-helper.bin)

rm -rf "$W/out"
if [[ -n ${GAME:-} ]]; then
    # a helper with a new image hook, on the maintainer's PC: the full image (P2, the frozen v7.212 references in REF)
    # and its link.json against the menu shell made from the PS4 game (P5)
    echo "== image and link.json with the game (P5)"
    "$W/bin/u3_helper_build$exe" link-game "${builds[0]}" "$W/src/profile-helper.bin" "${REF:?set REF to the frozen v7.212 build folder}" \
        "$GAME" "$W/out/v$new" "$new"
else
    echo "== link.json from v$old (P4)"
    "$W/bin/u3_helper_build$exe" relink "${builds[0]}" "$W/src/profile-helper.bin" "$W/out/v$new" "$new"
fi
echo "$new" > "$W/out/VERSION"
echo "$old" > "$W/out/OLD_VERSION"
