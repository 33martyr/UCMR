#!/usr/bin/env bash
# clean_core.sh <uncharted_native.dll>: checks that a build's launcher core (x64 Windows) is the file that antivirus
# programs were seen to accept.
# Microsoft Defender's machine learning takes some builds of this unsigned library for a trojan (Wacatac, 0.86.088),
# others with nearly the same source not, and a blocked core means a launcher that neither starts nor updates itself.
# The build is reproducible: the same source and tools give the same file, on any of GitHub's machines and for every
# release (launcher-qt/native/build.sh gives it a fixed version). So the file can be scanned before a release, and a
# release ships that file only.
#
# When launcher-qt/native (or the compiler) changes, a release stops here. Then:
#   - take launcher/native/uncharted_native.dll from the package of main's Build Windows run (its artifact
#     windows-x64-package) and have it scanned on virustotal.com;
#   - when it is clean, Microsoft's line above all, put its SHA-256 below. When it is not, change the core until it is.
set -euo pipefail

scanned=9a7b637fccf01deeb4a2905c2aedfd6d7c23c3584d99f31af183322b508f0cd9   # 24 December 2026: 0 of 70 engines

built=$(sha256sum < "$1" | cut -d ' ' -f 1)
if [[ $built != "$scanned" ]]; then
    what="this build's launcher core ($built) is not the one that was scanned (tools/clean_core.sh says what to do)"
    if [[ ${IS_RELEASE:-} == true ]]; then echo "::error title=Launcher core::$what"; exit 1; fi
    echo "::warning title=Launcher core::$what"
    exit 0
fi
echo "launcher core: the scanned one ($scanned)"
