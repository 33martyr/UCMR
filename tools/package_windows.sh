#!/usr/bin/env bash
# package_windows.sh - assembles the Windows release: dist/UCMR_windows/ and its zip, dist/UCMR_windows.zip (x64), or
# from an MSYS2 CLANGARM64 shell dist/UCMR_windows_arm64/ and dist/UCMR_windows_arm64.zip (Windows on Arm; see setup).
# Players need 64-bit Windows 10 or 11 (on Arm: Windows 11) and a Vulkan graphics card; no Python or MSYS2 of their own.
#
# What the package holds:
#   UCMR_Launcher.exe        what players start: the launcher's window (Qt 6, launcher-qt/)
#   launcher-qt\             Qt's DLLs and plugins for it (a private assembly its manifest names)
#   launcher\native\         the launcher's core and the game starter
#   gow3_pc\                 the game runtime with its DLLs
#   u2mp\, u3mp\             the multiplayer importers (u2import.exe, u3import.exe, u3fix.exe, tables, the helper builds, ffmpeg, objdump)
#   tools\                   the base game's file list
#   licenses\                the licenses of everything bundled
#   recomplauncher.json      how RecompLauncher starts the port (docs/RECOMPLAUNCHER.md)
# Never any game file: each player points the launcher at their own copy. No Python: everything is C or C++.
#
# Run from Git Bash or an MSYS2 CLANG64 shell after gow3_pc/build.sh and tools/build_ffmpeg.sh. Settings:
#   MSYS2_ROOT              the MSYS2 folder (/c/msys64 by default)
#   X64_PACKAGE             arm64 package only: the unpacked x64 package of the same commit (the game runtime's source)
#   CLEAN_CORE              x64 release only: the launcher core to ship (tools/clean_core.sh) in place of this build's
#   NVIDIA_DLSS_LICENSE     the DLSS SDK's license file, when the DLSS files were fetched (tools/fetch_aa_files.sh)
set -euo pipefail
source "$(dirname -- "$0")/maintainer_key.sh"   # official with the maintainer key, else a test build
cd -- "$(dirname -- "$0")/.."

# ---------------------------------------------------------------------------------------------------------- setup

msys=${MSYS2_ROOT:-/c/msys64}
msys=${msys%/}   # MSYS2 at "/" (GitHub's runner) would otherwise make "//usr", a network path
# The processor the package is for: an MSYS2 CLANGARM64 shell makes the arm64 package (Windows on Arm,
# dist/UCMR_windows_arm64.zip), any other the x64 one. In the arm64 package everything is arm64 except the game runtime
# (gow3_pc: it runs the PS4's x86-64 code directly, so Windows runs it with its x64 emulation) and the programs whose
# output the import compares (FFmpeg, GNU objdump); those come from the x64 package, X64_PACKAGE (its unpacked folder).
if [[ ${MSYSTEM:-} == CLANGARM64 ]]; then arch=arm64 env=clangarm64; else arch=x64 env=clang64; fi
[[ -d $msys/$env/bin ]] && export PATH="$msys/$env/bin:$PATH"
small_ffmpeg=downloads/ffmpeg-8.1.1-min/bin   # tools/build_ffmpeg.sh: the decoders the port uses, nothing else
# ccache is optional: the CI installs it and restores .ccache, a local build without it compiles as before. The C++
# programs compile one object per source (several at once, compile_bg), so ccache can reuse the objects that did not
# change.
CXX=(clang++)
CMAKE_CACHE=()
if command -v ccache >/dev/null; then
    CXX=(ccache clang++)
    CMAKE_CACHE=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
# the importers compute the same bytes on every processor: no fused multiply-add (arm64 would round a*b+c once, x86-64
# twice) and a signed char, as on x86-64 (Linux on arm64 makes it unsigned); on x86-64 both change nothing
EXACT=(-ffp-contract=off -fsigned-char)
# compile_bg <object> <source> <flags...>: compiles in the background, one compile per processor at once;
# compiled_all waits for them all and stops when any failed. The callers keep their object lists in source order, so
# each program links exactly as when they compiled one after another.
compile_max=$(nproc 2> /dev/null || echo 4)
compile_bg() {
    local o=$1 s=$2
    shift 2
    "${CXX[@]}" "$@" -c "$s" -o "$o" &
    while (( $(jobs -rp | wc -l) >= compile_max )); do sleep 0.1; done
}
compiled_all() {
    local p failed=0
    for p in $(jobs -p); do wait "$p" || failed=$((failed + 1)); done
    (( failed == 0 )) || { echo "$failed sources did not compile" >&2; exit 1; }
}
obj=dist/stage/obj
source tools/winres/winres.sh   # winres: every program and DLL built here gets version information and a manifest

need() {   # need <file> <how to make it>
    [[ -f $1 ]] || { echo "Missing $1: $2" >&2; exit 1; }
}
if [[ $arch == arm64 ]]; then
    need "${X64_PACKAGE:-X64_PACKAGE}/gow3_pc/out/gow3-probe.exe" 'set X64_PACKAGE to the unpacked x64 package (UCMR_windows.zip)'
    x64=${X64_PACKAGE%/}
else
    need gow3_pc/out/gow3-probe.exe 'build the runtime first (gow3_pc/build.sh)'
    need "$small_ffmpeg/ffmpeg.exe" 'build the small FFmpeg first (tools/build_ffmpeg.sh)'
fi
export PATH="$PWD/$small_ffmpeg:$PATH"   # its DLLs carry FFmpeg's usual names: these are found before MSYS2's

# Only the latest helper build may be committed (AGENTS.md): a new build replaces the old folder, it is never copied
committed_builds=$(git ls-files u3mp/patcher/build | cut -d/ -f4 | sort -u)
if (( $(grep -c . <<< "$committed_builds") > 1 )); then
    echo "More than one helper build committed under u3mp/patcher/build:" $committed_builds >&2
    echo "Keep only the latest: git rm -r the older folders (they stay in git history)." >&2
    exit 1
fi

out=dist/stage/UCMR_windows
lic=$out/licenses
rm -rf -- dist/stage
mkdir -p "$out/gow3_pc/out" "$out/tools" "$out/launcher/assets" "$out/launcher/native" \
    "$out/analysis/uncharted-user" "$lic"

# shipped_dlls <program or DLL>...: the DLLs they load that Windows does not have: the small FFmpeg's own, every other
# one from CLANG64, each followed through its own imports. Read from the import tables (llvm-objdump -p), not with ldd:
# under Windows on Arm ldd lists only some of them (0.86.027's arm64 launcher shipped without FreeType, HarfBuzz, the
# ICU data and libiconv). By name, never by the folder PATH finds first (0.10.117 shipped without libz-1.dll because the
# runner had UCRT64's first). A DLL that is in neither and not in Windows' own folder stops the package.
sys32=$(cygpath -S)
shipped_dlls() {
    local -A seen=()
    local todo=("$@") file names name found
    while (( ${#todo[@]} )); do
        file=${todo[0]}
        todo=("${todo[@]:1}")
        names=$(llvm-objdump -p "$file" | awk '/DLL Name:/ {print $3}') || { echo "llvm-objdump failed on $file" >&2; return 1; }
        while read -r name; do
            [[ -n $name && -z ${seen[${name,,}]:-} ]] || continue
            seen[${name,,}]=1
            case ${name,,} in api-ms-win-* | ext-ms-win-* | vulkan-1.dll) continue ;; esac   # API sets; the driver's Vulkan
            if [[ -f $sys32/$name ]]; then continue   # Windows' own
            elif [[ -f $small_ffmpeg/$name ]]; then found=$small_ffmpeg/$name
            elif [[ -f $msys/$env/bin/$name ]]; then found=$msys/$env/bin/$name
            else echo "$file needs $name, which is neither in Windows, the small FFmpeg nor MSYS2's $env" >&2; return 1
            fi
            echo "$found"
            todo+=("$found")
        done <<< "$names"
    done
}

# copy_dlls <program> <folder>: shipped_dlls into the folder (a failure stops the package)
copy_dlls() {
    local dlls dll
    dlls=$(shipped_dlls "$1")
    while read -r dll; do [[ -n $dll ]] && cp "$dll" "$2/"; done <<< "$dlls"
}

# MSYS2 files that ship: licenses\ covers their packages (msys2_licenses at the end)
from_msys=()
note_msys_file() {   # note_msys_file <clang64 | ucrt64> <shipped file>; the small FFmpeg's are our own build
    [[ -f $small_ffmpeg/$(basename -- "$2") ]] && return 0
    from_msys+=("$(cygpath -m "$msys/$1/bin/$(basename -- "$2")")")
}

drop_caches() {
    find "$1" -name __pycache__ -prune -exec rm -rf {} +
}

# ---------------------------------------------------------------------------------------------------------- parts

runtime() {   # the game runtime, without debug information, and what it loads
    if [[ $arch == arm64 ]]; then   # x86-64 on every machine: the x64 package's, with its DLLs and the DLAA files
        cp -R "$x64/gow3_pc/." "$out/gow3_pc/"
        return
    fi
    llvm-strip --strip-debug -o "$out/gow3_pc/out/gow3-probe.exe" gow3_pc/out/gow3-probe.exe
    local dll
    copy_dlls gow3_pc/out/gow3-probe.exe "$out/gow3_pc/out"
    for dll in "$out"/gow3_pc/out/*.dll; do note_msys_file clang64 "$dll"; done
}

u2_import() {   # Uncharted 2's importer and its list of what it makes (it reads the player's own game)
    mkdir -p "$out/u2mp/docs" "$out/u2mp/bin"
    cp u2mp/README.md "$out/u2mp/"
    cp u2mp/docs/import-list.tsv "$out/u2mp/docs/"
    # u2import.exe (u2mp/patcher/importer): the import, the menu overlay and the launcher's version check; it links the
    # Uncharted 3 importer's helpers and converters (from u3mp/patcher: the bank envelope table; u3mp/bin: ffmpeg, objdump)
    local fx=u3mp/patcher/tools/fixes im=u3mp/patcher/importer u2=u2mp/patcher/importer
    local flags=(-std=c++20 -O2 -municode "${EXACT[@]}" -I"$u2" -I"$im" -I"$fx/dctools" -Ilauncher-qt/native)
    local dir=$obj/u2import s o objs=()
    mkdir -p "$dir"
    for s in "$u2/u2import.cpp" "$u2/sources.cpp" "$u2/sound.cpp" "$u2/registry.cpp" "$u2/texts.cpp" "$u2/levels.cpp" "$u2/stage.cpp" \
        "$u2/netimg.cpp" "$u2/netpatch.cpp" "$u2/actor.cpp" "$u2/actorparts.cpp" "$u2/actors.cpp" "$u2/havok.cpp" "$u2/twin.cpp" \
        "$u2/overlay.cpp" "$u2/stagecheck.cpp" "$u2/validate.cpp" "$u2/devtools.cpp" "$im/common.cpp" "$im/servers.cpp" "$fx/dctools/psarc.cpp" "$fx/dctools/dc.cpp" "$fx/dctools/proc.cpp" "$fx/dctools/fixlib.cpp" \
        "$fx/sound-banks/convert_banks.cpp" "$fx/dctools/ndpak.cpp" "$fx/dctools/ps4writer.cpp" "$fx/dctools/ps4ingame.cpp" \
        "$fx/dctools/ps4stage.cpp" "$fx/dctools/stageplan.cpp" "$fx/dctools/ps3bg.cpp" "$fx/dctools/visinfo.cpp" "$fx/dctools/collision.cpp" \
        "$fx/dctools/texcodec.cpp" "$fx/dctools/hkconvert.cpp" "$fx/dctools/ps3fp.cpp" "$fx/dctools/ps4mats.cpp" "$fx/dctools/ps4actor.cpp" \
        "$fx/dctools/anim.cpp" "$fx/dctools/skel.cpp" "$fx/dctools/fgcoll.cpp" "$fx/dctools/dcconv.cpp" "$fx/dctools/normal_blend.cpp" "$fx/dctools/slicepak.cpp" "$fx/dctools/serverdata.cpp"; do
        o=$dir/${s//\//_}.o
        compile_bg "$o" "$s" "${flags[@]}"
        objs+=("$o")
    done
    compiled_all
    # a version of its own that stays the same: the import knows this program by its bytes (u2import --shipped-id), and the
    # launcher's version in it made every release convert all of Uncharted 2's files and server sets again
    WINRES_VERSION=1.0.0 winres "$dir/winres.o" u2import.exe "UCMR Uncharted 2 multiplayer import"
    "${CXX[@]}" -municode -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp "${objs[@]}" "$dir/winres.o" \
        -lbcrypt -lshell32 -lole32 -luuid -ladvapi32 -o "$out/u2mp/bin/u2import.exe"
}

u3_import() {   # Uncharted 3's importer, its recipe and tools, and the newest multiplayer helper build
    mkdir -p "$out/u3mp/bin"
    cp -r u3mp/patcher "$out/u3mp/patcher"
    rm -rf "$out/u3mp/patcher/maintainer"   # the maintainers' own scripts
    drop_caches "$out/u3mp/patcher"
    # The package carries the committed build and nothing else: stop when its helper link (link.json) is missing or is
    # not the one its build.json names.
    local builds=$out/u3mp/patcher/build newest=$committed_builds d want have
    for d in "$builds"/v*/; do [[ $(basename -- "$d") == "$newest" ]] || rm -rf -- "$d"; done
    # the helper's link (link.json: its bytes and where they go in the menu shell, made by the helper build)
    want=$(grep -o '"link.json": *"[0-9a-f]*"' "$builds/$newest/build.json" | grep -o '[0-9a-f]\{64\}')
    have=$(sha256sum "$builds/$newest/link.json" 2>/dev/null | cut -c1-64 || true)   # empty when it is missing
    if [[ -z $want || $want != "$have" ]]; then
        echo "The helper of build $newest is missing or is not the one its build.json names" >&2
        exit 1
    fi
    echo "multiplayer helper build in the package: $newest"
    cp gow3_pc/LICENSE "$out/u3mp/patcher/LICENSE.txt"
    # u3fix.exe: the recipe steps written in C++ (the list is in tools/fixes/dctools/u3fix.cpp); the steps run it from
    # u3mp/bin, which the importer puts on PATH. Static, no DLL of ours. Without it those steps fail: stop here.
    local fx=u3mp/patcher/tools/fixes
    local flags=(-std=c++20 -O2 -municode "${EXACT[@]}" -I"$fx/dctools" -Ilauncher-qt/native)
    local dir=$obj/u3fix s o objs=()
    mkdir -p "$dir"
    : > "$dir/objects.txt"
    for s in "$fx/dctools/u3fix.cpp" "$fx/dctools/fixlib.cpp" "$fx/dctools/backup_folder.cpp" "$fx/dctools/dc.cpp" "$fx/dctools/eula_box.cpp" "$fx/dctools/slicepak.cpp" "$fx/dctools/serverdata.cpp" \
        "$fx/no-rpcn-menu/remove_rpcn_page.cpp" "$fx/netgame-order/netgame_order.cpp" \
        "$fx/enemy-stall/apply_ss_option_defaults.cpp" \
        "$fx/coop-chars/apply_coop_desc_fix.cpp" "$fx/airport-igc3/airport_igc3.cpp" \
        "$fx/dctools/psarc.cpp" "$fx/text1-merge/merge_text1.cpp" "$fx/coop-audit/apply_option_defaults_2.cpp" \
        "$fx/registry/run_mkregistry.cpp" "$fx/pak23-registry/apply_registry.cpp" "$fx/hat-chloe/apply_hair_key.cpp" \
        "$fx/pak23-levels/levels.cpp" "$fx/actor33/build_actors.cpp" "$fx/dctools/proc.cpp" "$fx/dctools/ndpak.cpp" \
        "$fx/dctools/ps4writer.cpp" "$fx/dctools/ps4ingame.cpp" "$fx/dctools/vischeat.cpp" "$fx/dctools/windoff.cpp" \
        "$fx/dctools/texcodec.cpp" "$fx/dctools/ps3bg.cpp" "$fx/dctools/stageplan.cpp" "$fx/dctools/ps4stage.cpp" \
        "$fx/dctools/collision.cpp" "$fx/dctools/visinfo.cpp" "$fx/dctools/ps3fp.cpp" "$fx/dctools/anim.cpp" \
        "$fx/dctools/skel.cpp" "$fx/dctools/hkconvert.cpp" "$fx/dctools/fgcoll.cpp" "$fx/dctools/ps4actor.cpp" "$fx/dctools/ps4mats.cpp" \
        "$fx/dctools/dcconv.cpp" "$fx/dcconv/convert_dc1.cpp" "$fx/dcconv/apply_recipes.cpp" "$fx/dcconv/server_values.cpp" "$fx/sound-banks/convert_banks.cpp" \
        "$fx/part-emitters/build_part_modules.cpp" "$fx/audio-defs/audio_defs.cpp" "$fx/music-streams/copy_music.cpp" "$fx/actor33/actors_hk.cpp" "$fx/coop-vo/apply_vo.cpp" \
        "$fx/coop-voice2/apply_coop_vox.cpp" "$fx/dctools/net_edits.cpp" \
        "$fx/eula-batch/make_eula.cpp" "$fx/wall-emblem/make_emblem.cpp" "$fx/dctools/lab_reg.cpp" "$fx/world-levels/world_levels.cpp" "$fx/dctools/normal_blend.cpp"; do
        o=$dir/${s//\//_}.o
        compile_bg "$o" "$s" "${flags[@]}" -MMD -MF "$o.d"
        objs+=("$o")
        echo "$o $s" >> "$dir/objects.txt"
    done
    compiled_all
    # the code id of every u3fix step (tools/code_ids.cpp: a hash of the compiled code that step runs, written into
    # u3fix.exe): the import reruns a recipe step only when its own code changed, not when any of u3fix.exe changed
    "${CXX[@]}" -std=c++20 -O2 -municode -static -s -o "$obj/code_ids.exe" tools/code_ids.cpp -lbcrypt
    llvm-nm -A -P -g "${objs[@]}" > "$dir/nm.txt"
    "$obj/code_ids.exe" "$fx/dctools/u3fix.cpp" "$dir/objects.txt" "$dir/nm.txt" "$(clang++ --version | head -1)" "$dir/code_ids.cpp" > "$dir/code_ids.log"
    "${CXX[@]}" "${flags[@]}" -c "$dir/code_ids.cpp" -o "$dir/code_ids.o"
    winres "$dir/winres.o" u3fix.exe "UCMR Uncharted 3 multiplayer import steps"
    "${CXX[@]}" -municode -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp "${objs[@]}" "$dir/code_ids.o" "$dir/winres.o" \
        -Wl,-u,u3fix_code_ids -o "$out/u3mp/bin/u3fix.exe"
    grep -aq 'U3FIX-CODE-IDS 1' "$out/u3mp/bin/u3fix.exe" || { echo "u3fix.exe carries no code ids" >&2; exit 1; }
    # u3import.exe: the import the launcher runs (u3mp/patcher/importer: the image, the recipe driver, staged updates);
    # it links the launcher's own prepare / module link code for the base image
    local im=u3mp/patcher/importer
    flags=(-std=c++20 -O2 -municode "${EXACT[@]}" -DJSON_KEY_INDEX -I"$im" -I"$fx/dctools" -Ilauncher-qt/native)   # JSON_KEY_INDEX: launcher-qt/native/json.h
    dir=$obj/u3import
    objs=()
    mkdir -p "$dir"
    for s in "$im/u3import.cpp" "$im/recipe.cpp" "$im/mpimage.cpp" "$im/ps3keep.cpp" "$im/ps3values.cpp" "$im/common.cpp" "$im/servers.cpp" "$fx/dctools/psarc.cpp" "$fx/dctools/serverdata.cpp" "$fx/dctools/dc.cpp" "$fx/dctools/fixlib.cpp" \
        launcher-qt/native/prepare.cpp launcher-qt/native/link.cpp launcher-qt/native/system.cpp; do
        o=$dir/${s//\//_}.o
        compile_bg "$o" "$s" "${flags[@]}"
        objs+=("$o")
    done
    compiled_all
    winres "$dir/winres.o" u3import.exe "UCMR Uncharted 3 multiplayer import"
    "${CXX[@]}" -municode -static -s -Wl,--gc-sections -Wl,--no-insert-timestamp "${objs[@]}" "$dir/winres.o" \
        -lbcrypt -lshell32 -lole32 -luuid -ladvapi32 -o "$out/u3mp/bin/u3import.exe"
    # the recipe id (recipe/CONTENT_ID: the launcher reads it instead of hashing recipe/ and tools/ at every start)
    "$out/u3mp/bin/u3import.exe" --recipe-fingerprint | tr -d '\r' > "$out/u3mp/patcher/recipe/CONTENT_ID"
    # ffmpeg (the EULA pages) and, when installed, GNU objdump (the characters' Havok
    # tables; mingw-w64-ucrt-x86_64-binutils: without it the import skips that step)
    local dll
    if [[ $arch == arm64 ]]; then
        # the x64 package's FFmpeg and GNU objdump (MSYS2 has no arm64 binutils): FFmpeg is pinned so the import's
        # pages and sounds stay the same bytes, and its x64 build under Windows' emulation gives exactly those (an arm64
        # build takes other SIMD code paths)
        cp "$x64"/u3mp/bin/ffmpeg.exe "$x64"/u3mp/bin/*.dll "$out/u3mp/bin/"
        [[ -d $x64/u3mp/bin/binutils ]] && cp -R "$x64/u3mp/bin/binutils" "$out/u3mp/bin/"
        return
    fi
    cp "$small_ffmpeg/ffmpeg.exe" "$out/u3mp/bin/"
    copy_dlls "$small_ffmpeg/ffmpeg.exe" "$out/u3mp/bin"
    for dll in "$out"/u3mp/bin/*.dll; do note_msys_file clang64 "$dll"; done
    local objdump=$msys/ucrt64/bin/objdump.exe
    if [[ -f $objdump ]]; then
        mkdir -p "$out/u3mp/bin/binutils"
        cp "$objdump" "$out/u3mp/bin/binutils/"
        from_msys+=("$(cygpath -m "$objdump")")
        ldd "$objdump" | awk -v tree="$(cygpath -u "$msys/ucrt64/bin")" 'index($3, tree) == 1 {print $3}' | sort -u |
            while read -r dll; do cp "$dll" "$out/u3mp/bin/binutils/"; done
        for dll in "$out"/u3mp/bin/binutils/*.dll; do if [[ -f $dll ]]; then note_msys_file ucrt64 "$dll"; fi; done
    else
        echo "Note: no GNU objdump in $msys/ucrt64/bin: the multiplayer import will skip the Havok tables" >&2
    fi
}

launcher_core() {   # the launcher's native code: its core and the game starter (which also installs updates)
    CLANG64="$msys/$env" bash launcher-qt/native/build.sh
    cp launcher-qt/native/uncharted_native.dll launcher-qt/native/game_starter.exe "$out/launcher/native/"
    # a release ships the core antivirus programs are known to accept (tools/clean_core.sh)
    if [[ $arch == x64 && ${IS_RELEASE:-} == true ]]; then
        need "${CLEAN_CORE:-}" "run tools/clean_core.sh and set CLEAN_CORE"
        cp "$CLEAN_CORE" "$out/launcher/native/uncharted_native.dll"
    fi
    if [[ $arch == arm64 ]]; then   # the Controls page's SDL3 (gamepads.cpp): the game runtime's is x86-64
        need "$msys/$env/bin/SDL3.dll" "install SDL3 in MSYS2's $env (its sdl3 package)"
        cp "$msys/$env/bin/SDL3.dll" "$out/launcher/native/"
        copy_dlls "$out/launcher/native/SDL3.dll" "$out/launcher/native"
        local dll
        for dll in "$out"/launcher/native/*.dll; do
            [[ $(basename -- "$dll") == uncharted_native.dll ]] || note_msys_file "$env" "$dll"
        done
    fi
    cp tools/game_files_102.json.gz "$out/tools/"
    bash tools/fetch_orbis.sh windows "$out/tools/orbis" "$lic/orbis"   # unpacks the player's own dump packages (x64 on Arm too)
    cp launcher-qt/assets/UCMR.ico launcher-qt/assets/icon.png launcher-qt/assets/window_icon.bmp "$out/launcher/assets/"
}

# the Qt window with what it loads and nothing else
qt_window() {
    need "$msys/$env/bin/windeployqt6.exe" "install Qt 6 in MSYS2's $env (its qt6-declarative package)"
    # UCMR_Launcher.exe in the top folder is the window itself, as rpcs3.exe is (a small program there that only started
    # launcher-qt\UCMRLauncher.exe was taken for a dropper by an antivirus engine); Qt stays in launcher-qt\, which its
    # manifest names (UCMR_QT_FOLDER, launcher-qt/assets/UCMR_Launcher.manifest) and which holds the list of its DLLs
    local build=dist/stage/qt-build win=$out/launcher-qt
    cmake -S launcher-qt -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang \
        -DCMAKE_CXX_COMPILER=clang++ "${CMAKE_CACHE[@]}" -DUCMR_QT_FOLDER=ON > /dev/null
    ninja -C "$build" UCMRLauncher > "$build.log" 2>&1 || { tail -40 "$build.log" >&2; exit 1; }
    mkdir -p "$win"
    llvm-strip -o "$win/UCMR_Launcher.exe" "$build/UCMR_Launcher.exe"
    # the window is C++ only (no QML): Qt's libraries it links and the plugins they load, no QML imports
    PATH="$msys/$env/share/qt6/bin:$PATH" windeployqt6 --qtpaths "$msys/$env/bin/qtpaths6.exe" --release \
        --no-quick-import --no-translations --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime \
        "$win/UCMR_Launcher.exe" > "$build-deploy.log" 2>&1 || { tail -40 "$build-deploy.log" >&2; exit 1; }
    # the Windows platform plugin, the widget style of its file dialogs and the .ico reader; the rest goes
    rm -rf "$win/qml" "$win/qmltooling" "$win/generic" "$win/tls" "$win/networkinformation"
    rm -f "$win/Qt6QuickEffects.dll"   # the window's blur is its own C++ (launcher-qt/src/effects.cpp)
    find "$win/imageformats" -name '*.dll' ! -name qico.dll -delete
    # the MSYS2 DLLs the program, Qt and its plugins load (windeployqt only brings Qt's own), from their import tables
    # (shipped_dlls)
    local dll dlls roots=("$win/UCMR_Launcher.exe")
    while IFS= read -r -d '' dll; do roots+=("$dll"); done < <(find "$win" -mindepth 2 -name '*.dll' -print0)   # plugins
    dlls=$(shipped_dlls "${roots[@]}") || exit 1
    while read -r dll; do
        [[ -z $dll || -f $win/$(basename -- "$dll") ]] || cp "$dll" "$win/"
    done <<< "$dlls"
    # keep only the top-level DLLs reachable through the imports of the program and its plugins
    declare -A have=() reached=()
    for dll in "$win"/*.dll; do
        local base=${dll##*/}
        have[${base,,}]=$dll
    done
    local todo=("$win/UCMR_Launcher.exe") file name
    while IFS= read -r -d '' file; do todo+=("$file"); done < <(find "$win" -mindepth 2 -name '*.dll' -print0)
    while (( ${#todo[@]} )); do
        file=${todo[0]}
        todo=("${todo[@]:1}")
        while read -r name; do
            name=${name,,}
            if [[ -n ${have[$name]:-} && -z ${reached[$name]:-} ]]; then
                reached[$name]=1
                todo+=("${have[$name]}")
            fi
        done < <(llvm-objdump -p "$file" | awk '/DLL Name:/ {print $3}')
    done
    for name in "${!have[@]}"; do
        [[ -n ${reached[$name]:-} ]] || rm -f -- "${have[$name]}"
    done
    for dll in "$win"/*.dll; do from_msys+=("$(cygpath -m "$msys/$env/bin/$(basename -- "$dll")")"); done
    echo "launcher window: $(du -sh "$win" | cut -f1)"
    # launcher-qt\ as the private assembly the program's manifest asks for: every DLL in it, for the program and for the
    # Qt plugins it loads later (their own folders below it are read through the qt.conf built into the program)
    {
        printf '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\r\n'
        printf '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">\r\n'
        printf '  <assemblyIdentity type="win32" name="launcher-qt" version="1.0.0.0" processorArchitecture="%s"/>\r\n' \
            "$([[ $arch == arm64 ]] && echo arm64 || echo amd64)"
        for dll in "$win"/*.dll; do printf '  <file name="%s"/>\r\n' "$(basename -- "$dll")"; done
        printf '</assembly>\r\n'
    } > "$win/launcher-qt.manifest"
    mv "$win/UCMR_Launcher.exe" "$out/UCMR_Launcher.exe"
}

texts() {
    cp tools/VERSION "$out/VERSION"   # the update check compares this with the releases
    ucmr_mark_build "$out"   # TEST_BUILD without the maintainer key (tools/maintainer_key.sh)
    cp tools/README-Windows.txt "$out/README.txt"
    cp recomplauncher.json "$out/"   # RecompLauncher reads it from the top of the zip (docs/RECOMPLAUNCHER.md)
    cp gow3_pc/LICENSE "$out/LICENSE.txt"
    cp tools/defaults/disabled-optimizations.txt "$out/analysis/uncharted-user/"   # what Uncharted can't take
}

aa_files() {   # DLAA and AMD's FSR 4, when tools/fetch_aa_files.sh fetched them (else the in-game menu leaves them out)
    [[ $arch == arm64 ]] && return 0   # the arm64 package has the x64 package's runtime folder, these included
    if [[ -f gow3_pc/out/gow3_dlss.dll && -f gow3_pc/out/nvngx_dlss.dll ]]; then
        cp gow3_pc/out/gow3_dlss.dll gow3_pc/out/nvngx_dlss.dll "$out/gow3_pc/out/"
        local license=${NVIDIA_DLSS_LICENSE:-} f
        if [[ -z $license ]]; then
            for f in downloads/dlss-sdk-*/LICENSE.txt; do [[ -f $f ]] && { license=$f; break; }; done
        fi
        [[ -f $license ]] || { echo 'The DLSS files ship only with their license: set NVIDIA_DLSS_LICENSE.' >&2; exit 1; }
        mkdir -p "$lic/nvidia-dlss" "$lic/gow3-dlss-bridge"
        cp "$license" "$lic/nvidia-dlss/LICENSE.txt"
        cp gow3_pc/gpu/dlss_bridge/LICENSE.txt "$lic/gow3-dlss-bridge/"
    fi
    if [[ -f gow3_pc/out/amd_fidelityfx_loader_vk.dll && -f gow3_pc/out/amd_fidelityfx_upscaler_vk.dll ]]; then
        cp gow3_pc/out/amd_fidelityfx_loader_vk.dll gow3_pc/out/amd_fidelityfx_upscaler_vk.dll "$out/gow3_pc/out/"
        [[ -f downloads/fsr-sdk-2.4.0/license.md ]] ||
            { echo "AMD's FSR 4 DLLs ship only with their license: run tools/fetch_aa_files.sh amd." >&2; exit 1; }
        mkdir -p "$lic/amd-fsr-sdk"
        cp downloads/fsr-sdk-2.4.0/license.md "$lic/amd-fsr-sdk/license.md"
    fi
}

licenses() {
    local d f
    if [[ $arch == arm64 ]]; then
        # the licenses of what comes from the x64 package (the runtime and its DLLs, FFmpeg, objdump); this build's own
        # MSYS2 packages are listed after it in THIRD-PARTY.txt
        cp -R "$x64/licenses/." "$lic/"
        mv "$lic/THIRD-PARTY.txt" "$lic/THIRD-PARTY-x64.txt"
    fi
    for d in gow3_pc/gpu/third_party/* gow3_pc/third_party/*; do   # the runtime's bundled sources
        for f in "$d"/LICENSE* "$d"/COPYING* "$d"/COPYRIGHT*; do
            [[ -f $f ]] && { mkdir -p "$lic/${d##*/}"; cp "$f" "$lic/${d##*/}/"; }
        done
    done
    head -n 24 gow3_pc/gpu/third_party/gcn/include/gcn/si_ci_vi_merged_offset.h > "$lic/gcn-headers.txt"   # in its head
    if [[ -d $msys/$env/share/licenses/opus ]]; then   # Opus, in the runtime for Uncharted 2's voice chat
        mkdir -p "$lic/opus"
        cp "$msys/$env"/share/licenses/opus/* "$lic/opus/"
    fi
    # Zydis and Zycore, linked into the runtime (the CI's static build in downloads/, as on Linux and macOS)
    if [[ -d downloads/zydis-4.1.1-static/share/licenses ]]; then
        cp -R downloads/zydis-4.1.1-static/share/licenses/. "$lic/"
    fi
    mkdir -p "$lic/bearssl" "$lic/ffmpeg"
    cp tools/licenses/bearssl/LICENSE.txt tools/licenses/bearssl/SOURCE.txt "$lic/bearssl/"   # TLS of the online parts
    mkdir -p "$lic/mpeg4-celp" && cp tools/licenses/mpeg4-celp/LICENSE.txt tools/licenses/mpeg4-celp/SOURCE.txt "$lic/mpeg4-celp/"   # PS3 voice codec of the runtime
    [[ $arch == arm64 ]] || cp "$small_ffmpeg/../COPYING.LGPLv2.1" "$lic/ffmpeg/"   # arm64: the x64 package's copy
    printf '%s\n' "FFmpeg 8.1.1 (https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz), LGPL 2.1 or later, unchanged; built by" \
        "tools/build_ffmpeg.sh in the port's source with only the decoders, formats and filters the port uses." \
        > "$lic/ffmpeg/SOURCE.txt"
    msys2_licenses
}

# every MSYS2 package that has a file in the package: its license files and, in THIRD-PARTY.txt, its version, license
# and source; pacman is asked three times in all (once per file takes minutes on GitHub's runner)
msys2_licenses() {
    local pacman packages f
    pacman=$(command -v pacman || echo "$msys/usr/bin/pacman")
    mapfile -t packages < <({ "$pacman" -Qqo "${from_msys[@]}" 2>/dev/null || true; } | sort -u)
    while read -r f; do
        local rel=${f#*/share/licenses/}
        mkdir -p "$lic/msys2/$(dirname -- "$rel")"
        cp "$msys$f" "$lic/msys2/$rel"
    done < <({ "$pacman" -Qlq "${packages[@]}" | grep '/share/licenses/.*[^/]$' || true; })
    {
        echo "Third-party packages whose files ship in this package (MSYS2 builds)."
        echo "Source code for each: https://repo.msys2.org/mingw/sources/ (package pages: https://packages.msys2.org/)"
        "$pacman" -Qi "${packages[@]}" | awk '$1 == "Name" { print "" } $1 ~ /^(Name|Version|Licenses|URL)$/ { print }'
    } > "$lic/THIRD-PARTY.txt"
}

# nothing from a game or a player may be in the package: executables and data, saves, caches, logs, settings files,
# and no folder of converted files (the recipe's own overlay-* folders hold descriptions only)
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

# the arm64 package: what this build made is arm64; only the game runtime's folder, orbis, FFmpeg, GNU objdump and u2_online.dll
# (Uncharted 2's online library, which the x86-64 game runtime loads) are x86-64. u3_online.dll, which the launcher and
# the importers load, is arm64.
processors() {
    local f machine bad=
    while IFS= read -r -d '' f; do
        machine=$(llvm-objdump -f "$f" | awk -F': ' '/^architecture/ {print $2}')
        case ${f#"$out"/} in
            gow3_pc/*|tools/orbis/*|u3mp/bin/binutils/*|u3mp/bin/ffmpeg.exe|u3mp/bin/*.dll|u3mp/patcher/online/u2_online.dll)
                [[ $machine == x86_64 ]] || bad+="${f#"$out"/} ($machine, must be x86-64)"$'\n' ;;
            *) [[ $machine == aarch64 ]] || bad+="${f#"$out"/} ($machine)"$'\n' ;;
        esac
    done < <(find "$out" \( -iname '*.exe' -o -iname '*.dll' \) -print0)
    if [[ -n $bad ]]; then printf 'Not arm64 in the arm64 package:\n%s' "$bad" >&2; exit 1; fi
    echo "arm64 package: every program and DLL of this build is arm64; the game runtime stays x86-64"
}

# ---------------------------------------------------------------------------------------------------------- build

runtime
u2_import
u3_import
launcher_core
qt_window
texts
aa_files
licenses
nothing_from_games

[[ $arch == arm64 ]] && processors

name=UCMR_windows   # the x64 package; the release names it UCMR_windows_x64.zip
[[ $arch == arm64 ]] && name=UCMR_windows_arm64
rm -rf "dist/$name" "dist/$name.zip"
# the zip: tools/mkzip.cpp (zlib from MSYS2, linked statically), a build tool only: it does not ship
"${CXX[@]}" -std=c++17 -O2 -municode -static -s -o dist/stage/mkzip.exe tools/mkzip.cpp -lz
dist/stage/mkzip.exe "dist/$name.zip" "$out"
mv "$out" "dist/$name"
du -sh "dist/$name" "dist/$name.zip"
