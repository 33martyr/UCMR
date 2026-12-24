#!/usr/bin/env bash
# tools/update_orbis.sh <version> - moves this repository to another orbis release (tools/fetch_orbis.sh): the version
# and the SHA-256 of each system's file there, from the release's own SHA256SUMS, and the submodule tools/orbis to the
# release's tag. It changes the files and the index only; the workflow orbis-update.yml commits them for a pull request.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
version=${1:?usage: tools/update_orbis.sh <version>, for example 0.6.0}
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Not a release version: $version" >&2; exit 1; }
source=https://github.com/Antti/orbis script=tools/fetch_orbis.sh

# the tag's commit: the last line, which for an annotated tag is the commit it points at (^{})
commit=$(git ls-remote "$source" "refs/tags/v$version" "refs/tags/v$version^{}" | tail -n 1 | cut -f1)
[[ $commit =~ ^[0-9a-f]{40}$ ]] || { echo "orbis has no tag v$version" >&2; exit 1; }

sums=$(curl -fsSL --retry 5 --retry-delay 5 "$source/releases/download/v$version/SHA256SUMS")
text=$(sed "s/^version=.*/version=$version/" "$script")
for file in $(grep -o 'file=[^ ]*' "$script" | grep -v '[$]' | cut -d= -f2); do
    sum=$(awk -v name="orbis-cli-$version-$file" '{ sub(/^\*/, "", $2) } $2 == name { print $1 }' <<< "$sums")
    [[ $sum =~ ^[0-9a-f]{64}$ ]] || { echo "orbis $version has no file orbis-cli-$version-$file (renamed?)" >&2; exit 1; }
    text=$(sed "/file=$file/{n;s/sum=[0-9a-f]*/sum=$sum/;}" <<< "$text")
done
printf '%s\n' "$text" > "$script"
git update-index --cacheinfo "160000,$commit,tools/orbis"
echo "orbis $version ($commit)"
