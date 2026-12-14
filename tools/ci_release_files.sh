#!/usr/bin/env bash
# CI glue for a tag's release: every package job of the three build workflows ends with it.
#   ci_release_files.sh <file>...   adds the files to the release of $TAG, then publishes that release if every file a
#                                   release carries is attached
#   ci_release_files.sh --missing   the check alone: reads file names from stdin, prints the ones a release still lacks
# The Windows build makes the release as a draft, which players and the launcher's update do not see. Whichever job
# uploads last finds all the files there and publishes; while a job is still building, or failed, the release stays a
# draft, and re-running that job finishes it. So no launcher is offered a version whose package for its own system is
# not there yet. Needs GH_TOKEN (the run's token with `contents: write`) and TAG.
set -euo pipefail

# the files of a release, one line per package job; a new package is added here too
expected="
UCMR_windows_x64.zip
UCMR_windows_arm64.zip
UCMR_linux_x64.tar.gz UCMR_linux_x64.AppImage UCMR_linux_x64.AppImage.zsync
UCMR_linux_arm64.tar.gz UCMR_linux_arm64.AppImage UCMR_linux_arm64.AppImage.zsync
UCMR_macos_x64.dmg UCMR_macos_x64.zip
UCMR_macos_arm64.dmg UCMR_macos_arm64.zip"

# the expected names that are not among the names on stdin
missing() {
    local have name
    have=$(tr -d '\r')
    for name in $expected; do
        grep -qxF -- "$name" <<< "$have" || echo "$name"
    done
}

if [[ ${1:-} == --missing ]]; then
    missing
    exit 0
fi

draft=$(gh release view "$TAG" --json isDraft --jq .isDraft) ||
    { echo "::error::no release $TAG (did the Windows build fail?)"; exit 1; }
[[ $draft == true ]] || { echo "::error::the release $TAG is public already: nothing is added to it"; exit 1; }
# a re-run job replaces what its earlier attempt uploaded (a draft's files are not public yet)
gh release upload "$TAG" --clobber "$@"
# only files whose upload has finished count (another job may be in the middle of its own)
left=$(gh release view "$TAG" --json assets --jq '.assets[] | select(.state == "uploaded") | .name' | missing)
if [[ -n $left ]]; then
    echo "$TAG stays a draft until these are there too:" $left
    exit 0
fi
gh release edit "$TAG" --draft=false --latest
echo "$TAG is published with all its files"
