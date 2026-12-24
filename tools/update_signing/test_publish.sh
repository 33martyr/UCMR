#!/usr/bin/env bash
# test_publish.sh <web folder> <base address> <file>... - runs tools/ci_release_files.sh for two releases, v98.0.0 and
# v99.0.0, against a stand-in for GitHub: <web folder>/releases.json is the releases list, <web folder>/<tag>/ holds a
# release's files, signed with the test key. <file>... are v99.0.0's real files; the others hold a line of text.
# Checks: the first release keeps the .sig files a launcher of 0.86.087 needs (the bridge), the second only
# the x64 Windows package's (Windows launchers up to 0.86.103 need it), both
# have every signature in the description. The update test of build-linux.yml then lets a launcher update from the list.
set -euo pipefail
web=$1 base=$2
shift 2
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$web" "$work/bin" "$work/tools/update_signing"
echo '[]' > "$web/releases.json"
cp "$here/../ci_release_files.sh" "$work/tools/"
cp "$here/public_test.pem" "$work/tools/update_signing/public_primary.pem"   # the test key signs here

# the calls ci_release_files.sh makes, on releases.json
cat > "$work/bin/gh" <<'GH'
#!/usr/bin/env bash
set -euo pipefail
list=$WEB/releases.json
change() { jq "$@" "$list" > "$list.new" && mv "$list.new" "$list"; }
of_tag='map(if .tag_name == $tag then'
if [[ $1 == api ]]; then
    [[ $3 == --jq ]] && exec jq -r "$4" "$list"
fi
[[ $1 == release ]] || { echo "gh stand-in: $*" >&2; exit 2; }
action=$2 tag=$3
shift 3
case $action in
view)   # --json <fields> --jq <filter>
    jq --arg tag "$tag" '.[] | select(.tag_name == $tag) | {isDraft: .draft, body, assets: [.assets[] | . + {state: "uploaded"}]}' "$list" | jq -r "$4" ;;
upload)   # --clobber <file>...
    shift
    mkdir -p "$WEB/$tag"
    for file in "$@"; do
        name=${file##*/}
        cp "$file" "$WEB/$tag/$name"
        change --arg tag "$tag" --arg name "$name" --arg sha "sha256:$(sha256sum "$file" | cut -d' ' -f1)" \
            --argjson size "$(stat -c %s "$file")" --arg url "$BASE/$tag/$name" \
            "$of_tag .assets |= map(select(.name != \$name)) + [{name: \$name, size: \$size, digest: \$sha, browser_download_url: \$url}] else . end)"
    done ;;
download) cp "$WEB/$tag/"*.sig "$4/" ;;   # --pattern '*.sig' --dir <folder>
edit)
    if [[ $1 == --notes-file ]]; then change --arg tag "$tag" --rawfile body "$2" "$of_tag .body = \$body else . end)"
    else change --arg tag "$tag" "$of_tag .draft = false else . end)"; fi ;;
delete-asset)
    rm "$WEB/$tag/$1"
    change --arg tag "$tag" --arg name "$1" "$of_tag .assets |= map(select(.name != \$name)) else . end)" ;;
*) echo "gh stand-in: release $action" >&2; exit 2 ;;
esac
GH
chmod +x "$work/bin/gh"

jobs=("UCMR_windows_x64.zip" "UCMR_windows_arm64.zip"
      "UCMR_linux_x64.tar.gz UCMR_linux_x64.AppImage UCMR_linux_x64.AppImage.zsync"
      "UCMR_linux_arm64.tar.gz UCMR_linux_arm64.AppImage UCMR_linux_arm64.AppImage.zsync"
      "UCMR_macos_x64.dmg UCMR_macos_x64.zip" "UCMR_macos_arm64.dmg UCMR_macos_arm64.zip")
query() { jq -r --arg tag "$tag" ".[] | select(.tag_name == \$tag) | $1" "$web/releases.json"; }
fail() { echo "FAIL $tag: $1"; exit 1; }
for tag in v98.0.0 v99.0.0; do
    jq --arg tag "$tag" '[{tag_name: $tag, draft: true, body: "## Fixes\n\n* A fix.\n", assets: []}] + .' "$web/releases.json" > "$work/list"
    mv "$work/list" "$web/releases.json"
    for job in "${jobs[@]}"; do
        [[ $(query .draft) == true ]] || fail "published before all files were there"
        files=()
        for name in $job; do
            echo "$name of $tag" > "$work/$name"
            for file in "$@"; do
                if [[ $tag == v99.0.0 && ${file##*/} == "$name" ]]; then cp "$file" "$work/$name"; fi
            done
            files+=("$work/$name")
        done
        WEB=$web BASE=$base TAG=$tag PATH=$work/bin:$PATH UCMR_UPDATE_KEY=$(openssl base64 -A -in "$here/test_key.pem") \
            bash "$work/tools/ci_release_files.sh" "${files[@]}"
    done
    [[ $(query .draft) == false ]] || fail "not published"
    [[ $(query .body | grep -c '^<!-- \[\](ucmr-signatures .*) -->$') == 1 ]] || fail "no signatures in the description"
    [[ $(query .body | grep -o ' UCMR_[^ =]*=M[^ )]*' | wc -l) == 12 ]] || fail "not every file's signature is in the description"
    query .body | grep -qF '* A fix.' || fail "the notes are gone"
    left=$(query '.assets[].name' | grep '\.sig$' | sort | tr '\n' ' ' || true)
    want="UCMR_windows_x64.zip.sig "
    [[ $tag == v98.0.0 ]] && want="UCMR_linux_arm64.AppImage.sig UCMR_linux_arm64.tar.gz.sig UCMR_linux_x64.AppImage.sig UCMR_linux_x64.tar.gz.sig UCMR_macos_arm64.zip.sig UCMR_macos_x64.zip.sig UCMR_windows_arm64.zip.sig UCMR_windows_x64.zip.sig "
    [[ $left == "$want" ]] || fail "its .sig files: $left"
    echo "ok   $tag: published, 12 signatures in the description, .sig files: ${left:-none}"
done
