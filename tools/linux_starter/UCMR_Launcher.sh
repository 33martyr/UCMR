#!/bin/sh
# UCMR_Launcher - what players start on Linux (the Windows package's UCMR_Launcher.exe, tools/windows_starter). It runs
# the launcher window (launcher-qt/UCMRLauncher, beside it) from the package's folder with the same arguments - --play
# u1 | u2 | u3 included - and becomes that window (exec), so its exit code is the window's. The window finds its Qt
# libraries through its own run path ($ORIGIN/lib) and its plugins and QML through launcher-qt/qt.conf.
# Libraries a desktop does not always have (libOpenGL.so.0 is a package of its own on Debian and Ubuntu) ship as
# fallbacks in launcher-qt/fallback/<name>/ (tools/package_linux.sh fallback_libs): only those this system lacks go on
# LD_LIBRARY_PATH, so the system's own copy (and its graphics stack) always wins; on a system that has them all, no
# environment variable is set and nothing the launcher opens (a file manager, a browser) inherits anything.
# Shipped as UCMR_Launcher by tools/package_linux.sh.
here=$(dirname -- "$(readlink -f -- "$0")")
window=$here/launcher-qt/UCMRLauncher
if [ ! -x "$window" ]; then
    echo "The launcher window (launcher-qt/UCMRLauncher) is not next to this program. Unpack the whole package into" \
         "one folder and start the launcher from there." >&2
    exit 1
fi

# The dynamic linker's cache, read once ("<tab>name (libc6,x86-64...) => path" lines). Only the shell itself is used
# here (no awk or grep: a minimal install, openSUSE's for one, has no awk).
cache=
for ldc in ldconfig /sbin/ldconfig /usr/sbin/ldconfig; do
    if command -v "$ldc" > /dev/null 2>&1; then cache=$("$ldc" -p 2>/dev/null); break; fi
done
tab=$(printf '\t')
# has_lib <name>: the system's dynamic linker finds a 64-bit library of that name (its cache, else the usual folders)
has_lib() {
    if [ -n "$cache" ]; then   # the cache knows the 64-bit ones (/usr/lib may hold 32-bit copies: Fedora)
        case $cache in *"$tab$1 (libc6,x86-64"*) return 0 ;; esac
        return 1
    fi
    for d in /usr/lib/x86_64-linux-gnu /lib/x86_64-linux-gnu /usr/lib64 /lib64 /usr/lib /lib; do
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
if [ -n "$extra" ]; then
    LD_LIBRARY_PATH=$extra${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
    export LD_LIBRARY_PATH
fi

# Started as the AppImage (tools/package_appimage.sh: its AppRun is this script; the AppImage's runtime sets APPIMAGE and
# APPDIR): the package's folder is the read-only image, so the launcher writes to a data folder of its own
# (UNCHARTED_DATA_ROOT, launcher/native/port.h data_root, an absolute path): a folder UCMR_data beside the AppImage when
# the player made one (everything kept next to it, as with the tarball), else $XDG_DATA_HOME/UCMR (~/.local/share/UCMR).
# Always worked out here, from this AppImage: a value inherited from another copy's launcher is not taken over.
if [ -n "${APPIMAGE:-}" ] && [ -n "${APPDIR:-}" ] && [ "$(readlink -f -- "$APPDIR")" = "$here" ]; then
    UNCHARTED_DATA_ROOT=$(dirname -- "$(readlink -f -- "$APPIMAGE")")/UCMR_data
    if [ ! -d "$UNCHARTED_DATA_ROOT" ]; then
        data=${XDG_DATA_HOME:-}
        case $data in /*) ;; *) data=$HOME/.local/share ;; esac
        UNCHARTED_DATA_ROOT=$data/UCMR
        # a tar.gz install whose data the player chose to use (the first start's question, launcher/native/appimage.cpp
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
exec "$window" "$@"
