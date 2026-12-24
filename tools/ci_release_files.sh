#!/usr/bin/env bash
# CI glue for a tag's release: every package job of the three build workflows ends with it.
#   ci_release_files.sh <file>...   signs the files, adds them and their signatures to the release of $TAG, then
#                                   publishes that release if every file a release carries is attached
#   ci_release_files.sh --missing   the check alone: reads file names from stdin, prints the ones a release still lacks
# The Windows build makes the release as a draft, which players and the launcher's update do not see. Whichever job
# uploads last finds all the files there and publishes; while a job is still building, or failed, the release stays a
# draft, and re-running that job finishes it. So no launcher is offered a version whose package for its own system is
# not there yet. Needs GH_TOKEN (the run's token with `contents: write`), TAG and UCMR_UPDATE_KEY.
# Every file gets a signature, ECDSA P-256 over its SHA-256, which a launcher checks before it installs an update
# (launcher-qt/native/update_keys.h). While the release is a draft they are files, <file>.sig; the job that publishes
# puts them all into the release's description, in a comment GitHub does not show, and removes the files (publish), except
# the x64 Windows package's: the launchers of 0.86.088 to 0.86.103 there have the core of 0.86.087, which finds updates by it.
# UCMR_UPDATE_KEY is the signing key, the secret of the repository's release environment (the private key's PEM as one base64 line). Without it, or when a signature does
# not check out with the launcher's key (tools/update_signing/public_primary.pem), nothing is uploaded and the release
# stays a draft: a release is never published unsigned.
set -euo pipefail

# the files of a release, one line per package job; a new package is added here too (each with its .sig)
expected="
UCMR_windows_x64.zip
UCMR_windows_arm64.zip
UCMR_linux_x64.tar.gz UCMR_linux_x64.AppImage UCMR_linux_x64.AppImage.zsync
UCMR_linux_arm64.tar.gz UCMR_linux_arm64.AppImage UCMR_linux_arm64.AppImage.zsync
UCMR_macos_x64.dmg UCMR_macos_x64.zip
UCMR_macos_arm64.dmg UCMR_macos_arm64.zip"

# the expected names (and their signatures) that are not among the names on stdin
missing() {
    local have name
    have=$(tr -d '\r')
    for name in $expected; do
        grep -qxF -- "$name" <<< "$have" || echo "$name"
        grep -qxF -- "$name.sig" <<< "$have" || echo "$name.sig"
    done
}

# Moves the signatures from the draft's .sig files into its description and publishes it. The comment's text is an empty
# Markdown link, because launchers up to 0.86.087 show comments in their RELEASE NOTES tab, but not a link's address.
publish() {
    local dir name hex sig line="" old releases="repos/{owner}/{repo}/releases?per_page=100"
    dir=$(mktemp -d)
    # the SHA-256 GitHub states for each uploaded file: the one a launcher compares its download with
    gh api "$releases" --jq ".[] | select(.tag_name == \"$TAG\") | .assets[] | .name + \" \" + .digest" | tr -d '\r' > "$dir/digests"
    # a job that finished at the same moment may have published, and removed the files, already
    gh release download "$TAG" --pattern '*.sig' --dir "$dir" || true
    for name in $expected; do
        if [[ ! -s $dir/$name.sig ]]; then
            [[ $(gh release view "$TAG" --json isDraft --jq .isDraft) == false ]] && { echo "$TAG is published already"; return; }
            echo "::error::$name.sig could not be downloaded"
            return 1
        fi
        hex=$(sed -n "s/^$name sha256://p" "$dir/digests")
        printf "$(sed 's/../\\x&/g' <<< "$hex")" > "$dir/hash"
        openssl pkeyutl -verify -pubin -inkey "$root/tools/update_signing/public_primary.pem" -sigfile "$dir/$name.sig" \
            -in "$dir/hash" > /dev/null || { echo "::error::$name.sig does not fit the uploaded $name"; return 1; }
        sig=$(openssl base64 -A -in "$dir/$name.sig")
        line+=" $name=$sig"
    done
    gh release view "$TAG" --json body --jq .body | tr -d '\r' | sed '/(ucmr-signatures /d' > "$dir/notes"
    printf '\n<!-- [](ucmr-signatures%s) -->\n' "$line" >> "$dir/notes"
    gh release edit "$TAG" --notes-file "$dir/notes"
    gh release view "$TAG" --json body --jq .body | grep -qF -- "[](ucmr-signatures$line)" ||
        { echo "::error::the signatures are not in the description of $TAG"; return 1; }
    # The launcher of 0.86.087 knows only .sig files and skips releases without them. On x64 Windows every release has its
    # .sig file (below); on the other systems it updates to a bridge first: a release with both. The first release
    # made this way is the bridge (keep its .sig files); another one is made when no bridge is left in the 100 releases a launcher looks through.
    old=$(gh api "$releases" --jq "[.[] | select((.draft | not) and .tag_name != \"$TAG\")
        | select((.body // \"\") | contains(\"(ucmr-signatures \")) | select(any(.assets[]; .name == \"UCMR_linux_x64.tar.gz.sig\"))] | length" | tr -d '\r')
    gh release edit "$TAG" --draft=false --latest
    echo "$TAG is published with all its files"
    for name in $expected; do
        [[ $name == UCMR_windows_x64.zip ]] && continue   # the core in Windows launchers up to 0.86.103 finds updates by it
        # the files a launcher installs
        [[ $old == 0 && $name =~ \.(zip|tar\.gz|AppImage)$ ]] && continue
        gh release delete-asset "$TAG" "$name.sig" --yes || echo "::warning::$name.sig stays on the release"
    done
}

if [[ ${1:-} == --missing ]]; then
    missing
    exit 0
fi

# <file>.sig for every file, each checked with the launcher's key
[[ -n ${UCMR_UPDATE_KEY:-} ]] ||
    { echo "::error::no update signing key (UCMR_UPDATE_KEY, the release environment's secret): nothing is uploaded"; exit 1; }
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
key=$(mktemp)
trap 'rm -f "$key"' EXIT
printf '%s' "$UCMR_UPDATE_KEY" | openssl base64 -d -A > "$key"
signatures=()
for file in "$@"; do
    openssl dgst -sha256 -sign "$key" -out "$file.sig" "$file"
    openssl dgst -sha256 -verify "$root/tools/update_signing/public_primary.pem" -signature "$file.sig" "$file" > /dev/null ||
        { echo "::error::$file.sig does not check out with the launcher's key (is UCMR_UPDATE_KEY the right key?)"; exit 1; }
    signatures+=("$file.sig")
done
rm -f "$key"

draft=$(gh release view "$TAG" --json isDraft --jq .isDraft) ||
    { echo "::error::no release $TAG (did the Windows build fail?)"; exit 1; }
[[ $draft == true ]] || { echo "::error::the release $TAG is public already: nothing is added to it"; exit 1; }
# a re-run job replaces what its earlier attempt uploaded (a draft's files are not public yet)
gh release upload "$TAG" --clobber "$@" "${signatures[@]}"
# only files whose upload has finished count (another job may be in the middle of its own)
left=$(gh release view "$TAG" --json assets --jq '.assets[] | select(.state == "uploaded") | .name' | missing)
if [[ -n $left ]]; then
    echo "$TAG stays a draft until these are there too:" $left
    exit 0
fi
publish
