#!/usr/bin/env bash
# clean_core.sh <file>: fetches the launcher core (uncharted_native.dll, x64) that antivirus programs accept.
# Windows only. Microsoft Defender's machine learning takes some builds of this unsigned library for a trojan (Wacatac,
# 0.86.088), others with nearly the same source not, and its verdict on a new build cannot be known before players have
# it. A blocked core means a launcher that neither starts nor updates itself. So a release ships the core of an earlier
# release that was found clean, the very same file, as long as the core's source here is the one the values below name.
# It is taken from that public release (keep it there) and checked against both checksums.
#
# When launcher-qt/native changes, a release stops here until somebody decides:
#   - the change does not have to ship yet: set `source` to the new `git rev-parse HEAD:launcher-qt/native`;
#   - the change ships: remove this script, its two steps in build-windows.yml and CLEAN_CORE in package_windows.sh, or
#     name a newer release whose core is known to be clean.
set -euo pipefail

release=v0.86.087
package=2f86c18fccc76b8a6e9719cdf1a5bd7b0354809fb6875235deb7ecfc8bf71382   # UCMR_windows_x64.zip
core=1428e53c2896011079cd92012b9a8b2488c9e7d51f1ec15de14d868f68581989      # launcher/native/uncharted_native.dll in it
source=2de7229389d5a21c52def677eb3d333987595b20                            # git rev-parse HEAD:launcher-qt/native

out=$1
here=$(git -C "$(dirname -- "${BASH_SOURCE[0]}")/.." rev-parse HEAD:launcher-qt/native)
if [[ $here != "$source" ]]; then
    what="launcher-qt/native has changed, and the Windows package would ship the core of $release without that change (tools/clean_core.sh says what to do)"
    if [[ ${IS_RELEASE:-} == true ]]; then echo "::error title=Launcher core::$what"; exit 1; fi
    echo "::warning title=Launcher core::$what"
fi

zip=$(mktemp)
trap 'rm -f "$zip"' EXIT
curl -fsSL --retry 5 --retry-all-errors -o "$zip" \
    "https://github.com/UC-Resurrected/UCMR/releases/download/$release/UCMR_windows_x64.zip"
echo "$package *$zip" | sha256sum -c --quiet - || { echo "::error title=Launcher core::the package of $release is not the known one"; exit 1; }
# Windows' own tar reads zip files
"$(cygpath -u "$SYSTEMROOT")/System32/tar.exe" -xOf "$(cygpath -w "$zip")" UCMR_windows/launcher/native/uncharted_native.dll > "$out"
echo "$core *$out" | sha256sum -c --quiet - || { echo "::error title=Launcher core::the core of $release is not the known one"; exit 1; }
echo "launcher core of $release: $out"
