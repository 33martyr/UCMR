#!/usr/bin/env bash
# CI glue (macOS): installs ccache for the builds without changing what they compile against. Homebrew's ccache brings
# libraries of its own (fmt, ...); linked into /usr/local, their headers came before the ones the runtime builds
# against in ~/deps (fmt 12.1.0) and the link failed. Every formula this install adds besides ccache is unlinked again,
# so /usr/local is as it was; ccache itself still finds them through Homebrew's opt folders.
set -euo pipefail
before=$(brew list --formula -1 | sort)
brew install ccache > /dev/null
for f in $(comm -13 <(printf '%s\n' "$before") <(brew list --formula -1 | sort)); do
    [[ $f == ccache ]] || brew unlink "$f" > /dev/null
done
ccache --version | head -1
