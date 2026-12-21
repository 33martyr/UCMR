#!/usr/bin/env bash
# tools/check_helper_built.sh [--list]: does the latest helper version hold every change to the helper's source?
# The helper's source: u3mp/helper-source without its notes (*.md), spec/ and the tools that do not make the helper
# (public_scan.cpp, test_u3_helper_build.sh), the same list as the push paths of .github/workflows/helper.yml.
# The latest helper version: the latest commit that changed u3mp/patcher/build.
# Without --list: exit 1, naming them, when commits after that one changed the helper's source (tools/release.sh and
# the release build run it, so no release ships helper changes without their helper). --list: print only their
# subjects (the title of the Helper workflow's automatic build).
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
last=$(git log -1 --format=%H -- u3mp/patcher/build)
if [[ -z $last ]]; then
    echo "no helper version in this history (a shallow clone?)" >&2
    exit 2
fi
format='%h %s'
[[ ${1:-} != --list ]] || format='%s'
changes=$(git log --format="$format" "$last..HEAD" -- u3mp/helper-source \
    ':(exclude,glob)u3mp/helper-source/**/*.md' ':(exclude)u3mp/helper-source/spec' \
    ':(exclude)u3mp/helper-source/tools/public_scan.cpp' ':(exclude)u3mp/helper-source/tools/test_u3_helper_build.sh')
if [[ ${1:-} == --list ]]; then
    [[ -z $changes ]] || echo "$changes"
    exit 0
fi
if [[ -n $changes ]]; then
    echo "The helper's source changed after the latest helper version ($(git log -1 --format='%h %s' "$last")):" >&2
    echo "$changes" | sed 's/^/  /' >&2
    echo "Build and merge the next helper version first (the Helper workflow on main)." >&2
    exit 1
fi
echo "helper up to date: no change to its source after $(git log -1 --format='%h %s' "$last")"
