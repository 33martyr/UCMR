#!/usr/bin/env bash
# The console package makers into u3mp/patcher/ps4pkg and u3mp/patcher/ps3pkg (the launcher's Crossplay rows,
# launcher-qt/native/core.cpp ps4pkg_* / ps3pkg_*): each maker is built from a checkout of the makers' private
# repository (its <maker>-source/build.sh), next to the data files that checkout ships ready-made in
# launcher-files/u3mp/patcher/<maker> (the PS4 helper link, the PS3 network layer). A maker the checkout lacks is
# left out: the launcher then says it is not in the package.
#
# Usage: tools/console_makers.sh <checkout>      (CXX picks the compiler; default clang++)
set -euo pipefail
src=$1
repo=$(cd "$(dirname -- "$0")/.." && pwd)
for m in ps4pkg ps3pkg; do
    [[ -f $src/$m-source/build.sh ]] || { echo "$m: not in the checkout, left out"; continue; }
    # no compiler output in the log: it would quote the private source
    CXX=${CXX:-clang++} sh "$src/$m-source/build.sh" > /dev/null 2>&1 ||
        { echo "::error::the $m maker did not build"; exit 1; }
    dest=$repo/u3mp/patcher/$m
    rm -rf "$dest"
    mkdir -p "$dest"
    if [[ -d $src/launcher-files/u3mp/patcher/$m ]]; then   # the ready-made data files, not the checked-in program
        find "$src/launcher-files/u3mp/patcher/$m" -maxdepth 1 -type f ! -name "ucmr_$m*" -exec cp {} "$dest/" \;
    fi
    exe=$src/$m-source/ucmr_$m
    [[ -f $exe.exe ]] && exe=$exe.exe
    install -m 755 "$exe" "$dest/"
    echo "$m: $(cd "$dest" && ls | tr '\n' ' ')"
done
