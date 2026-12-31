#!/usr/bin/env bash
# package_macos.sh - assembles the macOS package: dist/UCMR.app, its zip dist/UCMR_macos.zip (what the launcher's
# update downloads) and its disk image dist/UCMR_macos.dmg (what players download), from the same sources as the
# Windows and Linux packages (tools/package_windows.sh, tools/package_linux.sh).
#
# Everything is x86-64: an Intel Mac runs it directly, Apple silicon with Rosetta 2 (the game runtime runs the PS4's
# x86-64 code itself). The app:
#   UCMR.app/Contents/MacOS/UCMRLauncher    the launcher's window (Qt 6), what players start
#   UCMR.app/Contents/Frameworks, PlugIns   Qt's libraries and plugins (macdeployqt)
#   UCMR.app/Contents/Resources/UCMR/       the package's files in the layout of the Windows zip:
#     launcher/native/                      the launcher core (libuncharted_native.dylib) and the game starter
#     gow3_pc/out/                          the game runtime (gow3-probe) with SDL3, the Vulkan loader and MoltenVK
#     u2mp/, u3mp/                          the multiplayer importers (u2import, u3import, u3fix, tables, the helper
#                                           build, ffmpeg)
#     tools/, licenses/                     the base game's file list, the update's installer; every license
# The launcher writes to ~/Library/Application Support/UCMR (or a folder UCMR_data next to UCMR.app), never into the
# app (launcher-qt/src/main.cpp). Never any game file.
#
# Run on macOS from the repository root after tools/build_ffmpeg.sh. Settings:
#   QT_DIR     the Qt 6 (6.5 or newer) to build against and ship, e.g. ~/Qt/6.8.3/macos; default: qtpaths6 on PATH
#   DEPS_PREFIX the folder with the runtime's libraries (the CI's ~/deps: the Vulkan loader, MoltenVK, licenses)
# "package_macos.sh runtime" stages only the game runtime (dist/runtime).
set -euo pipefail
source "$(dirname -- "$0")/maintainer_key.sh"   # official with the maintainer key, else a test build
cd -- "$(dirname -- "$0")/.."

ffmpeg=downloads/ffmpeg-8.1.1-min-macos   # tools/build_ffmpeg.sh
need() {   # need <file> <how to make it>
    [[ -e $1 ]] || { echo "Missing $1: $2" >&2; exit 1; }
}
be32() {   # be32 <n>: n as 4 big-endian bytes
    printf "$(printf '\\%03o\\%03o\\%03o\\%03o' $(($1 >> 24 & 255)) $(($1 >> 16 & 255)) $(($1 >> 8 & 255)) $(($1 & 255)))"
}
deps=${DEPS_PREFIX:-$HOME/deps}
# The processor: this Mac's. On Apple silicon it makes the arm64 package (dist/UCMR_macos_arm64.zip / .dmg): everything
# arm64 except the game runtime (gow3_pc: it runs the PS4's x86-64 code directly, so Rosetta 2 runs it) and FFmpeg (pinned,
# so the import's pages stay the same bytes); both come from the x64 package of the same commit, X64_PACKAGE (the
# x64 app's Contents/Resources/UCMR). The Vulkan loader beside the runtime becomes universal there (the launcher lists
# the GPUs through it), from the x64 one and DEPS_PREFIX's arm64 build; DEPS_PREFIX also gives the launcher's SDL3
# (the Controls page) and GNU objdump, both arm64.
case $(uname -m) in arm64 | aarch64) arch=arm64 machine=arm64 ;; *) arch=x64 machine=x86_64 ;; esac
if [[ $arch == arm64 ]]; then
    need "${X64_PACKAGE:-X64_PACKAGE}/gow3_pc/out/gow3-probe" 'set X64_PACKAGE to the x64 app'"'"'s Contents/Resources/UCMR'
    x64=${X64_PACKAGE%/}
else
    need "$ffmpeg/bin/ffmpeg" 'build the small FFmpeg first (tools/build_ffmpeg.sh)'
fi

# ---------------------------------------------------------------------------------------------------------- libraries

# The libraries a program loads from outside the system (/usr/lib and /System are always there), as otool lists them
# (its first line names the file itself).
foreign_libs() {
    otool -L "$1" | tail -n +2 | awk '{print $1}' | grep -v -E '^(/usr/lib/|/System/)' || true
}
# bundle_libs <folder> <file>: every foreign library <file> loads, copied into <folder> (once, with what it loads in
# turn) and named @rpath/<name> there and in <file>; <file> finds them through its run path (@executable_path or
# @loader_path: the same folder).
bundle_libs() {
    local dest=$1 file=$2 dep name path
    for dep in $(foreign_libs "$file"); do
        name=$(basename -- "$dep")
        [[ $dep == "@rpath/$name" && -f $dest/$name ]] && continue
        if [[ ! -f $dest/$name ]]; then
            path=$dep
            case $dep in
                @rpath/*|@loader_path/*|@executable_path/*)
                    path=
                    for d in "$deps/lib" "$(dirname -- "$file")"; do [[ -f $d/$name ]] && { path=$d/$name; break; }; done
                    [[ -n $path ]] || { echo "$file needs $dep, which is not in $deps/lib" >&2; exit 1; }
                    ;;
            esac
            cp -L "$path" "$dest/$name"
            chmod 644 "$dest/$name"
            install_name_tool -id "@rpath/$name" "$dest/$name"
            install_name_tool -add_rpath @loader_path "$dest/$name" 2>/dev/null || true
            bundle_libs "$dest" "$dest/$name"
        fi
        [[ $dep == "@rpath/$name" ]] || install_name_tool -change "$dep" "@rpath/$name" "$file"
    done
}

# The game runtime (gow3_pc/build.sh) staged in dist/runtime: gow3-probe without debug information, the libraries it
# loads beside it (SDL3, the Vulkan loader), MoltenVK with the manifest the Vulkan loader reads it from
# (gow3_pc/out/MoltenVK_icd.json, beside gow3-probe; the launcher points VK_DRIVER_FILES at it) and their licenses.
runtime_stage=dist/runtime
stage_runtime() {
    # the runtime as gow3_pc/build.sh made it (the CI's runtime job just did); built now when it is not there
    if [[ ! -x gow3_pc/out/gow3-probe ]]; then
        PKG_CONFIG_PATH="$deps/lib/pkgconfig:$PWD/$ffmpeg/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}" bash gow3_pc/build.sh
    fi
    local dest=$runtime_stage/gow3_pc/out rlic=$runtime_stage/licenses
    rm -rf -- "$runtime_stage"
    mkdir -p "$dest" "$rlic/runtime"
    cp gow3_pc/out/gow3-probe "$dest/gow3-probe"
    strip -S "$dest/gow3-probe"
    # only @executable_path: the build folder's library paths go (they name the build machine)
    local rp
    for rp in $(otool -l "$dest/gow3-probe" | awk '/cmd LC_RPATH/ {r=1} r && $1 == "path" {print $2; r=0}'); do
        [[ $rp == @* ]] || install_name_tool -delete_rpath "$rp" "$dest/gow3-probe"
    done
    bundle_libs "$dest" "$dest/gow3-probe"
    [[ -f $dest/libvulkan.1.dylib ]] || cp -L "$deps/lib/libvulkan.1.dylib" "$dest/"
    cp -L "$deps/moltenvk/libMoltenVK.dylib" "$dest/"
    install_name_tool -id @rpath/libMoltenVK.dylib "$dest/libMoltenVK.dylib"
    # the driver's manifest beside the runtime, where the renderer points the Vulkan loader (vk_platform.cpp: the
    # program's own folder), its library next to it
    sed 's|"library_path": *"[^"]*"|"library_path": "./libMoltenVK.dylib"|' "$deps/moltenvk/MoltenVK_icd.json" \
        > "$dest/MoltenVK_icd.json"
    echo "runtime: $(du -sh "$dest" | cut -f1) with $(cd "$dest" && ls | grep -c '\.dylib$') bundled libraries"
    mkdir -p "$rlic/runtime/LibAtrac9"
    cp gow3_pc/third_party/LibAtrac9/LICENSE* "$rlic/runtime/LibAtrac9/" 2>/dev/null || true
    [[ -d $deps/share/licenses ]] && cp -R "$deps/share/licenses/." "$rlic/runtime/"
    return 0
}
if [[ ${1:-} == runtime ]]; then
    stage_runtime
    exit 0
fi

qtpaths=${QT_DIR:+$QT_DIR/bin/qtpaths}
[[ -n $qtpaths && -x $qtpaths ]] || qtpaths=$(command -v qtpaths6 || command -v qtpaths || true)
[[ -x $qtpaths ]] || { echo "No Qt 6 found: set QT_DIR (the folder with bin/qtpaths)" >&2; exit 1; }
qt_prefix=$("$qtpaths" --query QT_INSTALL_PREFIX)
qt_bins=$("$qtpaths" --query QT_INSTALL_BINS)
echo "Qt $("$qtpaths" --query QT_VERSION) from $qt_prefix"

# Only the latest helper build may be committed (AGENTS.md), as the other packages check it
committed_builds=$(git ls-files u3mp/patcher/build | cut -d/ -f4 | sort -u)
if (( $(grep -c . <<< "$committed_builds") > 1 )); then
    echo "More than one helper build committed under u3mp/patcher/build:" $committed_builds >&2
    exit 1
fi

stage=dist/stage-macos
app=$stage/UCMR.app
out=$app/Contents/Resources/UCMR
lic=$out/licenses
obj=$stage/obj
rm -rf -- "$stage"
mkdir -p "$obj"

drop_caches() {
    find "$1" -name __pycache__ -prune -exec rm -rf {} +
}

# ---------------------------------------------------------------------------------------------------------- parts

# the Qt window as the app, with Qt's libraries and plugins (macdeployqt), named UCMR.app
qt_window() {
    local build=$obj/qt-build launch=()
    command -v ccache >/dev/null && launch=(-DCMAKE_CXX_COMPILER_LAUNCHER=ccache)   # optional, as in the other builds
    cmake -S launcher-qt -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$qt_prefix" \
        ${launch[@]+"${launch[@]}"} -DCMAKE_OSX_ARCHITECTURES=$machine > "$build.log" 2>&1 || { cat "$build.log" >&2; exit 1; }
    ninja -C "$build" UCMRLauncher >> "$build.log" 2>&1 || { tail -40 "$build.log" >&2; exit 1; }
    cp -R "$build/UCMRLauncher.app" "$app"
    # the app's icon, from the launcher's PNG: an .icns is "icns" + its size, then per entry a type, its size and a
    # PNG (written here, as iconutil refuses scaled sets on some macOS versions)
    local set=$obj/UCMR.icon entry type size body=$obj/UCMR.icns.body
    mkdir -p "$set"
    : > "$body"
    for entry in icp4:16 icp5:32 ic07:128 ic08:256 ic09:512 ic10:1024; do
        type=${entry%%:*} size=${entry##*:}
        sips -z "$size" "$size" -s format png launcher-qt/assets/icon.png --out "$set/$size.png" > /dev/null
        { printf '%s' "$type"; be32 $(( $(wc -c < "$set/$size.png") + 8 )); cat "$set/$size.png"; } >> "$body"
    done
    mkdir -p "$app/Contents/Resources"   # the built app has no Resources folder before macdeployqt
    { printf 'icns'; be32 $(( $(wc -c < "$body") + 8 )); cat "$body"; } > "$app/Contents/Resources/UCMR.icns"
    "$qt_bins/macdeployqt" "$app" -verbose=1 > "$obj/macdeployqt.log" 2>&1 ||
        { cat "$obj/macdeployqt.log" >&2; exit 1; }
    # the offscreen platform plugin too (checks without a screen, as the Linux package has it), finding the app's Qt
    local plugins
    plugins=$("$qtpaths" --query QT_INSTALL_PLUGINS)
    if [[ -f $plugins/platforms/libqoffscreen.dylib ]]; then
        cp "$plugins/platforms/libqoffscreen.dylib" "$app/Contents/PlugIns/platforms/"
        install_name_tool -add_rpath @loader_path/../../Frameworks "$app/Contents/PlugIns/platforms/libqoffscreen.dylib" 2>/dev/null || true
    fi
    rm -rf "$app/Contents/Resources/qml"   # the window is C++ only: no QML imports
    mkdir -p "$out" "$lic"
    echo "launcher window: $(du -sh "$app" | cut -f1)"
}

importers() {   # u2import, u3import and u3fix (tools/build_importers_linux.sh: the sources the other packages build)
    OUT=$obj/importers bash tools/build_importers_linux.sh
    mkdir -p "$out/u2mp/docs" "$out/u2mp/bin" "$out/u3mp/bin"
    cp u2mp/README.md "$out/u2mp/"
    cp u2mp/docs/import-list.tsv "$out/u2mp/docs/"
    cp "$obj/importers/u2mp/bin/u2import" "$out/u2mp/bin/"
    cp "$obj/importers/u3mp/bin/u3import" "$obj/importers/u3mp/bin/u3fix" "$out/u3mp/bin/"
    if [[ $arch == arm64 ]]; then cp "$x64/u3mp/bin/ffmpeg" "$out/u3mp/bin/"   # x86-64, under Rosetta 2 (see setup)
    else cp "$ffmpeg/bin/ffmpeg" "$out/u3mp/bin/"; fi   # the EULA pages and the sound banks (FFmpeg 8.1.1, as everywhere)
    # GNU objdump for the Uncharted 3 import's Havok tables (macOS's own objdump is LLVM's, with other output): the
    # CI builds it from binutils into $deps/binutils, as the Windows package ships MSYS2's
    if [[ -x $deps/binutils/objdump ]]; then
        cp "$deps/binutils/objdump" "$out/u3mp/bin/objdump"
        mkdir -p "$lic/binutils"
        cp "$deps/binutils/COPYING"* "$lic/binutils/" 2>/dev/null || true
        printf '%s\n' "GNU binutils' objdump ($(cat "$deps/binutils/VERSION" 2>/dev/null || echo binutils)," \
            "https://ftp.gnu.org/gnu/binutils/), GPL 3 or later, unchanged; the Uncharted 3 import runs it." \
            > "$lic/binutils/SOURCE.txt"
    else
        echo "Note: no GNU objdump in $deps/binutils: the Uncharted 3 import's Havok tables step will say it is missing"
    fi
}

runtime() {   # the game runtime and what it loads (staged before, by the CI's runtime job, or now)
    if [[ $arch == arm64 ]]; then   # x86-64 on every Mac: the x64 package's, with its libraries and their licenses
        mkdir -p "$out/gow3_pc"
        cp -R "$x64/gow3_pc/out" "$out/gow3_pc/"
        rm -f "$out/gow3_pc/out/Uncharted"   # made at the first start from gow3-probe (starter_files.cpp)
        chmod 755 "$out/gow3_pc/out/gow3-probe"
        cp -R "$x64/licenses/runtime" "$lic/"
        # the Vulkan loader for both: the runtime takes its x86-64 half, the launcher's GPU list (display.cpp) the arm64 one
        local loader=$out/gow3_pc/out/libvulkan.1.dylib
        need "$deps/lib/libvulkan.1.dylib" "an arm64 Vulkan loader in $deps/lib (DEPS_PREFIX)"
        lipo -create "$x64/gow3_pc/out/libvulkan.1.dylib" "$deps/lib/libvulkan.1.dylib" -output "$loader.universal"
        mv "$loader.universal" "$loader"
        install_name_tool -id @rpath/libvulkan.1.dylib "$loader"
        lipo -archs "$loader"
        lipo -archs "$out/gow3_pc/out/libMoltenVK.dylib" | grep -qw arm64 ||
            { echo "MoltenVK in the x64 package has no arm64 half" >&2; exit 1; }
        return
    fi
    [[ -f $runtime_stage/gow3_pc/out/gow3-probe ]] || stage_runtime
    mkdir -p "$out/gow3_pc"
    cp -R "$runtime_stage/gow3_pc/out" "$out/gow3_pc/"
    chmod 755 "$out/gow3_pc/out/gow3-probe"   # (a CI artifact keeps no file modes)
    cp -R "$runtime_stage/licenses/runtime" "$lic/"
}

u3_patcher() {   # the Uncharted 3 recipe and tools, and the newest multiplayer helper build (as on Windows)
    cp -R u3mp/patcher "$out/u3mp/patcher"
    rm -rf "$out/u3mp/patcher/maintainer"
    drop_caches "$out/u3mp/patcher"
    local builds=$out/u3mp/patcher/build newest=$committed_builds d want have
    for d in "$builds"/v*/; do [[ $(basename -- "$d") == "$newest" ]] || rm -rf -- "$d"; done
    want=$(grep -o '"link.json": *"[0-9a-f]*"' "$builds/$newest/build.json" | grep -o '[0-9a-f]\{64\}')
    have=$(shasum -a 256 "$builds/$newest/link.json" 2>/dev/null | cut -c1-64 || true)
    if [[ -z $want || $want != "$have" ]]; then
        echo "The helper of build $newest is missing or is not the one its build.json names" >&2
        exit 1
    fi
    echo "multiplayer helper build in the package: $newest"
    cp gow3_pc/LICENSE "$out/u3mp/patcher/LICENSE.txt"
    # the recipe id (recipe/CONTENT_ID: the launcher reads it instead of hashing recipe/ and tools/ at every start)
    "$out/u3mp/bin/u3import" --recipe-fingerprint > "$out/u3mp/patcher/recipe/CONTENT_ID"
}

launcher_core() {   # the launcher's native code: its core and the game starter
    bash launcher-qt/native/build.sh
    mkdir -p "$out/launcher/native" "$out/launcher/assets" "$out/tools" "$out/analysis/uncharted-user"
    cp launcher-qt/native/libuncharted_native.dylib launcher-qt/native/game_starter "$out/launcher/native/"
    if [[ $arch == arm64 ]]; then   # the Controls page's SDL3 (gamepads.cpp): the game runtime's is x86-64
        need "$deps/lib/libSDL3.0.dylib" "an arm64 SDL3 in $deps/lib (DEPS_PREFIX)"
        cp -L "$deps/lib/libSDL3.0.dylib" "$out/launcher/native/libSDL3.0.dylib"
        chmod 644 "$out/launcher/native/libSDL3.0.dylib"
        install_name_tool -id @rpath/libSDL3.0.dylib "$out/launcher/native/libSDL3.0.dylib"
        mkdir -p "$lic/SDL3"
        [[ -d $deps/share/licenses/SDL3 ]] && cp -R "$deps/share/licenses/SDL3/." "$lic/SDL3/"
    fi
    cp launcher-qt/native/apply_update "$out/tools/"   # for launchers up to 0.10.188 (apply_update.cpp)
    cp tools/game_files_102.json.gz tools/game_files_tlou.json.gz "$out/tools/"
    bash tools/fetch_orbis.sh "macos-$arch" "$out/tools/orbis" "$lic/orbis"   # unpacks the player's own dump packages
    cp launcher-qt/assets/UCMR.ico launcher-qt/assets/icon.png launcher-qt/assets/window_icon.bmp "$out/launcher/assets/"
}

texts() {
    cp tools/VERSION "$out/VERSION"   # the update check compares this with the releases
    ucmr_mark_build "$out"   # TEST_BUILD without the maintainer key (tools/maintainer_key.sh)
    cp tools/README-macOS.txt "$out/README.txt"
    cp recomplauncher.json "$out/"
    cp gow3_pc/LICENSE "$out/LICENSE.txt"
    cp tools/defaults/disabled-optimizations.txt "$out/analysis/uncharted-user/"
}

licenses() {
    mkdir -p "$lic/bearssl" "$lic/ffmpeg" "$lic/qt"
    cp tools/licenses/bearssl/LICENSE.txt tools/licenses/bearssl/SOURCE.txt "$lic/bearssl/"   # TLS of the online parts
    mkdir -p "$lic/base02" && cp tools/licenses/base02/Readme.txt "$lic/base02/"   # the launcher's title font
    mkdir -p "$lic/mpeg4-celp" && cp tools/licenses/mpeg4-celp/LICENSE.txt tools/licenses/mpeg4-celp/SOURCE.txt "$lic/mpeg4-celp/"   # PS3 voice codec of the runtime
    if [[ $arch == arm64 ]]; then cp "$x64/licenses/ffmpeg/COPYING.LGPLv2.1" "$lic/ffmpeg/"
    else cp "$ffmpeg/COPYING.LGPLv2.1" "$lic/ffmpeg/"; fi
    printf '%s\n' "FFmpeg 8.1.1 (https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz), LGPL 2.1 or later, unchanged; built by" \
        "tools/build_ffmpeg.sh in the port's source with only the decoders, formats and filters the port uses." \
        > "$lic/ffmpeg/SOURCE.txt"
    local f
    for f in "$qt_prefix"/../../Licenses/* "$qt_prefix"/LICENSES/*; do [[ -f $f ]] && cp "$f" "$lic/qt/"; done
    printf '%s\n' "Qt $("$qtpaths" --query QT_VERSION) (https://download.qt.io/official_releases/qt/), the frameworks" \
        "and plugins in UCMR.app/Contents, unchanged, under the GNU LGPL 3." \
        "Their source: https://download.qt.io/official_releases/qt/ (qtbase, qtdeclarative)." > "$lic/qt/SOURCE.txt"
}

# nothing from a game or a player may be in the package (the same check as the other packages)
nothing_from_games() {
    drop_caches "$out"
    local found
    found=$(find "$out" \( -iname eboot.bin -o -iname '*.elf' -o -iname sce_sys -o -iname savedata -o -iname cache \
        -o -iname '*.log' -o -iname 'probe*.ini' -o -iname '*.pkg' -o -iname '*.psarc' -o -iname '*.pak' \
        -o -iname 'boot*.bin' -o -iname '*.dds' -o -iname '*.at9' \) -print)
    found+=$(find "$out" -type d -iname 'overlay-*' -not -path '*/u3mp/patcher/tools/*' -not -path '*/u3mp/patcher/recipe/*' -print)
    found+=$(find "$out/u3mp/patcher" -type d -iname 'overlay-*' -exec find {} -type f \
        \( -iname '*.pak' -o -iname '*.bin' -o -iname '*.psarc' -o -iname '*.dds' \) \; 2>/dev/null)
    if [[ -n $found ]]; then
        printf 'These must not be in the package:\n%s\n' "$found" >&2
        exit 1
    fi
}

# every program and library is for the package's processor (the arm64 package: the x86-64 game runtime folder and
# FFmpeg aside) and none asks for a newer macOS than the app's LSMinimumSystemVersion
baseline() {
    local want newest=0 f v bad= need_arch
    want=$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$app/Contents/Info.plist")
    while IFS= read -r f; do
        file -b "$f" | grep -q 'Mach-O' || continue
        need_arch=$machine
        # x86-64 in every package: the game runtime, FFmpeg and u2_online.dylib (the runtime loads it)
        case ${f#"$out"/} in gow3_pc/out/*|u3mp/bin/ffmpeg|u3mp/patcher/online/u2_online.dylib) need_arch=x86_64 ;; esac
        lipo -archs "$f" 2>/dev/null | grep -qw "$need_arch" || bad+="$f (not $need_arch)"$'\n'
        v=$(otool -l "$f" | awk '/LC_BUILD_VERSION/ {b=1} b && $1 == "minos" {print $2; exit} /LC_VERSION_MIN_MACOSX/ {m=1} m && $1 == "version" {print $2; exit}')
        [[ -z $v ]] && continue
        if awk -v a="$v" -v b="$want" 'BEGIN { n = split(a, x, "."); m = split(b, y, ".");
                for (i = 1; i <= (n > m ? n : m); i++) { if ((x[i] + 0) != (y[i] + 0)) exit !((x[i] + 0) > (y[i] + 0)) }
                exit 1 }'; then bad+="$f (macOS $v)"$'\n'; fi
    done < <(find "$app" -type f \( -perm -u+x -o -name '*.dylib' -o -path '*.framework/Versions/*' \))
    if [[ -n $bad ]]; then printf 'Built for another Mac than the app says (%s, macOS %s):\n%s' "$machine" "$want" "$bad" >&2; exit 1; fi
    echo "every program and library: $machine (the game runtime, FFmpeg and u2_online: x86-64), macOS $want or newer"
}

# ---------------------------------------------------------------------------------------------------------- build

qt_window
importers
runtime
u3_patcher
launcher_core
texts
licenses
nothing_from_games
baseline
# signed for this machine only (ad hoc: no Apple certificate): one signature over the whole app, so macOS sees an
# unchanged app; players confirm the first start (README.txt)
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"

name=UCMR_macos   # the x64 package; the release names it UCMR_macos_x64
[[ $arch == arm64 ]] && name=UCMR_macos_arm64
rm -rf dist/UCMR.app "dist/$name.zip" "dist/$name.dmg"
mv "$app" dist/UCMR.app
ditto -c -k --sequesterRsrc --keepParent dist/UCMR.app "dist/$name.zip"
# hdiutil now and then fails with "Resource busy" on a build machine: three tries, its message shown
for try in 1 2 3; do
    hdiutil create -volname UCMR -srcfolder dist/UCMR.app -ov -format UDZO "dist/$name.dmg" > "$obj/hdiutil.log" 2>&1 && break
    cat "$obj/hdiutil.log" >&2
    [[ $try == 3 ]] && { echo "the disk image could not be made" >&2; exit 1; }
    sleep 5
done
du -sh dist/UCMR.app "dist/$name.zip" "dist/$name.dmg"
