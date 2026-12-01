#!/usr/bin/env bash
# CI glue: pick_private_files.sh <private files checkout>. Run from the repository root after cloning the private
# package files (with their history) and before applying them. The package step needs the helper link of the build
# this checkout names (u3mp/patcher/build/v<X>/build.json, its "link.json" SHA-256). The private files' main holds only
# the newest helper, so a pull request a helper version behind (or the public main before the public helper PR is
# merged) found nothing and failed. This takes the newest private commit, on any of their branches, that holds exactly
# that link; with main already holding it, main stays. A release (IS_RELEASE=true) takes main only, as before: its helper must be merged.
set -euo pipefail
files=${1:?the private files checkout}
build=$(git ls-files u3mp/patcher/build | cut -d/ -f4 | sort -u | tail -1)   # one build folder (the newest helper only)
[[ -n $build ]] || { echo "no helper build in u3mp/patcher/build: nothing to match"; exit 0; }
want=$(grep -o '"link.json": *"[0-9a-f]*"' "u3mp/patcher/build/$build/build.json" | grep -o '[0-9a-f]\{64\}' || true)
[[ -n $want ]] || { echo "build $build names no link.json: nothing to match"; exit 0; }
link=launcher-files/u3mp/patcher/build/$build/link.json
sha() { if command -v sha256sum > /dev/null; then sha256sum; else shasum -a 256; fi | cut -c1-64; }
if [[ -f $files/$link ]] && [[ $(sha < "$files/$link") == "$want" ]]; then
    echo "private files: their main holds helper $build"
    exit 0
fi
if [[ ${IS_RELEASE:-} == true ]]; then
    echo "::error::a release needs helper $build in the private files' main: merge its private pull request first"
    exit 1
fi
# every branch of the private files (their PR branch too: a pull request whose private part is not merged yet), the
# newest commit first
for c in $(git -C "$files" log --all --format=%H -- "$link"); do
    if [[ $(git -C "$files" show "$c:$link" 2> /dev/null | sha) == "$want" ]]; then
        git -C "$files" checkout -q "$c"
        echo "private files: commit ${c:0:8}, which holds helper $build (their main holds another)"
        exit 0
    fi
done
echo "::warning::no commit of the private files holds helper $build (its private pull request is not merged yet?)"
