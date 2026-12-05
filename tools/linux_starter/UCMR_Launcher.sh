#!/bin/sh
# UCMR_Launcher - what players start on Linux (on Windows UCMR_Launcher.exe is the window itself). It runs
# the launcher window (launcher-qt/UCMRLauncher, beside it) from the package's folder with the same arguments - --play
# u1 | u2 | u3 included - and becomes that window (exec), so its exit code is the window's. The window finds its Qt
# libraries through its own run path ($ORIGIN/lib) and its plugins through launcher-qt/qt.conf.
# Libraries a desktop does not always have (libOpenGL.so.0 is a package of its own on Debian and Ubuntu) ship as
# fallbacks in launcher-qt/fallback/<name>/ (tools/package_linux.sh fallback_libs): only those this system lacks go on
# LD_LIBRARY_PATH, so the system's own copy (and its graphics stack) always wins; on a system that has them all, that
# variable is not set and nothing the launcher opens (a file manager, a browser) inherits it. Each start writes a start
# log (below; UCMR_START_LOG names it to the window).
# Shipped as UCMR_Launcher by tools/package_linux.sh.
here=$(dirname -- "$(readlink -f -- "$0")")
window=$here/launcher-qt/UCMRLauncher
if [ ! -x "$window" ]; then
    echo "The launcher window (launcher-qt/UCMRLauncher) is not next to this program. Unpack the whole package into" \
         "one folder and start the launcher from there." >&2
    exit 1
fi

# The dynamic linker's cache, read once ("<tab>name (libc6,x86-64...) => path" lines; "(libc6,AArch64" in the arm64
# package). Only the shell itself is used here (no awk or grep: a minimal install, openSUSE's for one, has no awk).
case $(uname -m) in
    aarch64 | arm64) abi='libc6,AArch64' triplet=aarch64-linux-gnu ;;
    *) abi='libc6,x86-64' triplet=x86_64-linux-gnu ;;
esac
cache=
for ldc in ldconfig /sbin/ldconfig /usr/sbin/ldconfig; do
    if command -v "$ldc" > /dev/null 2>&1; then cache=$("$ldc" -p 2>/dev/null); break; fi
done
tab=$(printf '\t')
# has_lib <name>: the system's dynamic linker finds a 64-bit library of that name (its cache, else the usual folders)
has_lib() {
    if [ -n "$cache" ]; then   # the cache knows the 64-bit ones (/usr/lib may hold 32-bit copies: Fedora)
        case $cache in *"$tab$1 ($abi"*) return 0 ;; esac
        return 1
    fi
    for d in /usr/lib/$triplet /lib/$triplet /usr/lib64 /lib64 /usr/lib /lib; do
        [ -e "$d/$1" ] && return 0
    done
    return 1
}
extra=
for dir in "$here"/launcher-qt/fallback/*/; do
    [ -d "$dir" ] || continue
    name=${dir%/}
    name=${name##*/}
    has_lib "$name" || extra=${extra:+$extra:}${dir%/}
done
# libxkbcommon-x11 reads libxkbcommon's internals: the package's copy only works with the package's libxkbcommon, so
# where the system lacks the X11 half both come from the package (a mixed pair crashed Qt's X11 start, SteamOS Gaming
# Mode 2026-12-03)
case :$extra: in
    *"/libxkbcommon-x11.so.0:"*)
        case :$extra: in
            *"/libxkbcommon.so.0:"*) ;;
            *) [ -d "$here/launcher-qt/fallback/libxkbcommon.so.0" ] && extra=$extra:$here/launcher-qt/fallback/libxkbcommon.so.0 ;;
        esac ;;
esac
if [ -n "$extra" ]; then
    LD_LIBRARY_PATH=$extra${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
    export LD_LIBRARY_PATH
fi

# Started as the AppImage (tools/package_appimage.sh: its AppRun is this script; the AppImage's runtime sets APPIMAGE and
# APPDIR): the package's folder is the read-only image, so the launcher writes to a data folder of its own
# (UNCHARTED_DATA_ROOT, launcher-qt/native/port.h data_root, an absolute path): a folder UCMR_data beside the AppImage when
# the player made one (everything kept next to it, as with the tarball), else $XDG_DATA_HOME/UCMR (~/.local/share/UCMR).
# Always worked out here, from this AppImage: a value inherited from another copy's launcher is not taken over.
if [ -n "${APPIMAGE:-}" ] && [ -n "${APPDIR:-}" ] && [ "$(readlink -f -- "$APPDIR")" = "$here" ]; then
    UNCHARTED_DATA_ROOT=$(dirname -- "$(readlink -f -- "$APPIMAGE")")/UCMR_data
    if [ ! -d "$UNCHARTED_DATA_ROOT" ]; then
        data=${XDG_DATA_HOME:-}
        case $data in /*) ;; *) data=$HOME/.local/share ;; esac
        UNCHARTED_DATA_ROOT=$data/UCMR
        # a tar.gz install whose data the player chose to use (the first start's question, launcher-qt/native/appimage.cpp
        # takeover): its folder is on the first line of uses-install.txt, used while it holds a launcher.json
        if [ -f "$UNCHARTED_DATA_ROOT/uses-install.txt" ]; then
            other=
            IFS= read -r other < "$UNCHARTED_DATA_ROOT/uses-install.txt" || :
            case $other in /*) [ -f "$other/launcher.json" ] && UNCHARTED_DATA_ROOT=$other ;; esac
        fi
    fi
    mkdir -p -- "$UNCHARTED_DATA_ROOT" && UNCHARTED_DATA_ROOT=$(cd -- "$UNCHARTED_DATA_ROOT" && pwd -P) || exit 1
    export UNCHARTED_DATA_ROOT
    cd -- "$UNCHARTED_DATA_ROOT" || exit 1
else   # the tarball: everything in its folder, even when started from a program an AppImage launcher opened
    unset UNCHARTED_DATA_ROOT APPIMAGE APPDIR
    cd -- "$here" || exit 1
fi

# The start log, launcher-start.log in the data folder (the package's folder; the AppImage's data folder): what this
# start found, the libraries the window lacks, then the window's own lines (launcher-qt/src/startup.cpp: the Qt platform
# it took, Qt's warnings and errors, its first frame, how it ended). A start that fails (issue #129: Steam's Gaming Mode)
# can be read there afterwards. Earlier starts' logs stay 15 days as launcher-start.<YYYYMMDD-HHMMSS>.log, as the
# launcher's other logs (launcher-qt/native/log_history.h). Nothing stops the start when the folder can't be written.
log=$PWD/launcher-start.log
if [ -f "$log" ] && stamp=$(date -r "$log" +%Y%m%d-%H%M%S 2>/dev/null); then
    mv -f -- "$log" "$PWD/launcher-start.$stamp.log" 2>/dev/null
fi
find "$PWD" -maxdepth 1 -name 'launcher-start.*.log' -mtime +14 -exec rm -f -- {} + 2>/dev/null
note() {
    printf '%s starter: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >> "$log" 2>/dev/null
}
version=
[ -f "$here/VERSION" ] && IFS= read -r version < "$here/VERSION"
note "UCMR ${version:-(no VERSION file)} from $here, arguments: $*"
# the session (gamescope: Steam's Gaming Mode) and what Steam hands its games
for v in XDG_SESSION_TYPE XDG_CURRENT_DESKTOP DISPLAY WAYLAND_DISPLAY GAMESCOPE_WAYLAND_DISPLAY SteamDeck SteamGamepadUI \
         SteamAppId QT_QPA_PLATFORM QT_QUICK_BACKEND SDL_VIDEO_DRIVER LD_PRELOAD LD_LIBRARY_PATH; do
    eval "value=\${$v-} isset=\${$v+yes}"
    [ -n "$isset" ] && note "  $v=$value"
done
[ -n "$extra" ] && note "  this system lacks, taken from the package: $extra"

# The libraries the window loads, listed by the dynamic linker without starting it (what ldd does): one that is missing
# or too old ends the start before the window can write anything, so it is written here. Steam starts games with its
# runtime's libraries first on the library path; when an older copy there is what fails, the window starts without them.
steamless() {   # steamless <library path>: without Steam's runtime folders
    rest=$1 kept=
    while [ -n "$rest" ]; do
        part=${rest%%:*}
        case $rest in *:*) rest=${rest#*:} ;; *) rest= ;; esac
        case $part in ''|*/steam-runtime*|*/ubuntu12_32*|*/ubuntu12_64*) ;; *) kept=${kept:+$kept:}$part ;; esac
    done
    printf '%s' "$kept"
}
not_found() {   # not_found <ldd-style listing>: its "not found" lines into the log; false when there are none
    case $1 in *"not found"*) ;; *) return 1 ;; esac
    printf '%s\n' "$1" | while IFS= read -r line; do
        case $line in *"not found"*) note "  $line" ;; esac
    done
}
listing=$(LD_TRACE_LOADED_OBJECTS=1 "$window" 2>&1)
if not_found "$listing"; then
    note "the launcher window lacks the libraries above"
    path=$(steamless "${LD_LIBRARY_PATH-}")
    if [ -n "${LD_LIBRARY_PATH-}" ] && [ "$path" != "$LD_LIBRARY_PATH" ]; then
        if [ -n "$path" ]; then listing=$(LD_LIBRARY_PATH=$path LD_TRACE_LOADED_OBJECTS=1 "$window" 2>&1)
        else listing=$(env -u LD_LIBRARY_PATH LD_TRACE_LOADED_OBJECTS=1 "$window" 2>&1); fi
        case $listing in
            *"not found"*) note "the same without Steam's runtime libraries" ;;
            *) note "starting without Steam's runtime libraries on the library path"
               if [ -n "$path" ]; then LD_LIBRARY_PATH=$path; export LD_LIBRARY_PATH; else unset LD_LIBRARY_PATH; fi ;;
        esac
    fi
fi

# Steam preloads its overlay (gameoverlayrenderer.so) into every program it starts. It is made for games: it hooks the
# display and graphics calls, and in SteamOS's Gaming Mode the window crashed (signal 11) as Qt opened its display. The
# window starts without it; the original LD_PRELOAD is kept in UCMR_STEAM_LD_PRELOAD, which the window puts back for the
# programs it starts (launcher-qt/src/startup.cpp), so the game still has the overlay.
case ${LD_PRELOAD-} in
    *gameoverlayrenderer*)
        UCMR_STEAM_LD_PRELOAD=$LD_PRELOAD
        export UCMR_STEAM_LD_PRELOAD
        kept=
        set -f   # the list split at ':' and ' ' (as the dynamic linker reads it), without file name expansion
        IFS=': '
        for part in $LD_PRELOAD; do
            case $part in *gameoverlayrenderer*) ;; *) kept=${kept:+$kept:}$part ;; esac
        done
        unset IFS
        set +f
        if [ -n "$kept" ]; then LD_PRELOAD=$kept; export LD_PRELOAD; else unset LD_PRELOAD; fi
        note "starting the window without Steam's overlay (the game gets it)"
        ;;
esac

UCMR_START_LOG=$log
export UCMR_START_LOG
note "starting the launcher window"
exec "$window" "$@"
