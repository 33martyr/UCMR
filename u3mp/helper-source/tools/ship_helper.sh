#!/usr/bin/env bash
# ship_helper.sh <work folder> <title> [--push]: commits the helper that ci_build_helper.sh built into <work folder> as
# the next helper version, on a new branch helper-v<new> of this checkout (from the commit it is on now):
# u3mp/patcher/build/v<old> is moved to v<new> with git mv (only the latest version is kept) and gets the new
# link.json and build.json. Commit subject "U3 helper v<new>: <title>". --push also pushes the branch to origin.
# The Helper workflow (.github/workflows/helper.yml) runs it on GitHub; the maintainer runs it after a build with the
# game (GAME / REF). Then open the branch's pull request; it merges like any other once its builds pass.
set -euo pipefail
[[ $# -ge 2 ]] || { echo "usage: ship_helper.sh <work folder> <title> [--push]" >&2; exit 2; }
W=$1 TITLE=$2 PUSH=${3:-}
cd "$(dirname "$0")/../../.."
new=$(cat "$W/out/VERSION") old=$(cat "$W/out/OLD_VERSION")
[[ -d u3mp/patcher/build/v$old && ! -e u3mp/patcher/build/v$new ]] || { echo "u3mp/patcher/build does not hold v$old alone" >&2; exit 1; }
git diff --quiet HEAD -- u3mp/patcher/build || { echo "u3mp/patcher/build has uncommitted changes" >&2; exit 1; }
git switch -c "helper-v$new"
git mv "u3mp/patcher/build/v$old" "u3mp/patcher/build/v$new"
cp "$W/out/v$new/link.json" "$W/out/v$new/build.json" "u3mp/patcher/build/v$new/"
git add "u3mp/patcher/build/v$new"
how="without the game (relink)"
grep -q '"image_sha256"' "u3mp/patcher/build/v$new/build.json" && how="with the game"
printf 'U3 helper v%s: %s\n\nThe helper built %s from %s: build.json and link.json; the build folder renamed\nfrom v%s.\n' \
    "$new" "$TITLE" "$how" "$(git rev-parse --short HEAD)" "$old" | git commit -q -F -
git log --oneline -1
[[ $PUSH != --push ]] || git push origin "helper-v$new"
