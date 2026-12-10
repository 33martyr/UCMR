#!/usr/bin/env bash
# CI glue (macOS): puts ccache on the PATH of the following steps, from ccache's own release (one universal binary for
# Intel and Apple silicon, checked against its SHA-256), not from Homebrew.
# Why not Homebrew: since 9 Dec 2026 Homebrew has no bottles for macOS on Intel (a "Tier 3" platform), so on the
# macos-15-intel runners `brew install ccache` built ccache and its whole chain (cmake, fmt, blake3, zstd, ...) from
# source, which took over an hour and looked like a hung "Tools" step. Homebrew's ccache also brought libraries (fmt)
# that had to be kept out of /usr/local; this binary brings none.
set -euo pipefail
version=4.14.4
sha=de1429cbcd37d761c5b01153aa99f6f7df7b9a6796d0bd6661bea72782954c72
dir=$HOME/deps/ccache-$version
if [[ ! -x $dir/ccache ]]; then
    tmp=$(mktemp -d)
    curl -fsSL --retry 5 --retry-delay 5 -o "$tmp/ccache.tar.gz" \
        "https://github.com/ccache/ccache/releases/download/v$version/ccache-$version-darwin.tar.gz"
    echo "$sha  $tmp/ccache.tar.gz" | shasum -a 256 -c - > /dev/null
    tar -xzf "$tmp/ccache.tar.gz" -C "$tmp"
    mkdir -p "$dir"
    cp "$(find "$tmp" -type f -name ccache -perm -u+x | head -1)" "$dir/ccache"
    rm -rf "$tmp"
fi
echo "$dir" >> "$GITHUB_PATH"
"$dir/ccache" --version | head -1
