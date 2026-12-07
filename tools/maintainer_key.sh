# maintainer_key.sh - sourced by the build and package scripts: official UCMR builds come from its maintainer only.
# Official means built with the maintainer key: the file UCMR_MAINTAINER_KEY_FILE names (the CI writes it from the
# secret UCMR_MAINTAINER_KEY), or maintainer-tools/maintainer.key in a folder above this repository (the maintainer's
# own tools). tools/maintainer_key.sha256 holds its SHA-256; tools/maintainer_key.cmake does the same check for CMake.
# Without the key everything still builds, as an unofficial test build for trying changes before a pull request: its
# package carries a TEST_BUILD file, and a launcher with one says so and never updates itself. A release
# (IS_RELEASE=true, a tag build in the CI) needs the key.
ucmr_check_maintainer_key() {
    local root dir key=${UCMR_MAINTAINER_KEY_FILE:-} want got=
    root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
    if [[ -z $key ]]; then
        dir=$root
        while :; do
            if [[ -f $dir/maintainer-tools/maintainer.key ]]; then key=$dir/maintainer-tools/maintainer.key; break; fi
            [[ $(dirname -- "$dir") == "$dir" ]] && break
            dir=$(dirname -- "$dir")
        done
    fi
    want=$(tr -d ' \r\n' < "$root/tools/maintainer_key.sha256")
    if [[ -n $key && -f $key ]]; then
        if command -v sha256sum > /dev/null 2>&1; then got=$(sha256sum < "$key"); else got=$(shasum -a 256 < "$key"); fi
        got=${got%% *}
    fi
    UCMR_OFFICIAL_BUILD=0
    if [[ $got == "$want" ]]; then UCMR_OFFICIAL_BUILD=1; return 0; fi
    if [[ ${IS_RELEASE:-} == true ]]; then
        echo "A UCMR release is built by its maintainer only: the maintainer key is missing or wrong." >&2
        exit 1
    fi
    echo "Unofficial test build (no maintainer key): fine for testing a change; official builds come from the maintainer." >&2
}
# A package folder: TEST_BUILD in it for an unofficial build (the launcher shows it and never updates itself), none for
# an official one.
ucmr_mark_build() {
    if [[ $UCMR_OFFICIAL_BUILD == 1 ]]; then
        rm -f "$1/TEST_BUILD"
    else
        printf 'Unofficial test build, not an official UCMR release: it does not update itself.\n' > "$1/TEST_BUILD"
    fi
}
ucmr_check_maintainer_key
