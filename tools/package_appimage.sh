#!/usr/bin/env bash
# package_appimage.sh - the Linux package as one file: dist/UCMR_linux.AppImage, made from the folder
# tools/package_linux.sh assembled (dist/UCMR_linux), so both packages hold the same files.
#
# An AppImage is the AppImage project's runtime (a small static program that mounts what follows it with FUSE, or
# unpacks it with --appimage-extract-and-run where FUSE is missing) followed by a SquashFS image of the package folder
# (the "AppDir"). Inside the AppDir:
#   AppRun                   -> UCMR_Launcher (tools/linux_starter: as the AppImage it writes to a data folder of its
#                               own, ~/.local/share/UCMR or UCMR_data beside the AppImage; launcher/native/port.h)
#   UCMR_Launcher.desktop    the menu entry AppImage tools read (launcher-qt/linux), ucmr-launcher.png its icon
#   gow3_pc/out/Uncharted    the runtime under its game name, made here: the image can't be written, and the game
#                            starter (starter_files.cpp game_executable) uses it when it matches gow3-probe
# The runtime is a pinned release of https://github.com/AppImage/type2-runtime (MIT), checked by its SHA-256.
#
# Run on Linux from the repository root after tools/package_linux.sh. Needs mksquashfs (squashfs-tools 4.4 or newer,
# zstd) and curl.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."

RUNTIME_RELEASE=20251108
RUNTIME_SHA256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
runtime=downloads/appimage-runtime-$RUNTIME_RELEASE-x86_64
pkg=${PKG:-dist/UCMR_linux}          # PKG / IMAGE: another package folder and AppImage (the CI's update test)
appdir=$pkg.AppDir
image=${IMAGE:-dist/UCMR_linux.AppImage}

[[ -x $pkg/UCMR_Launcher ]] || { echo "Missing $pkg: run tools/package_linux.sh first" >&2; exit 1; }
command -v mksquashfs > /dev/null || { echo "mksquashfs is missing (squashfs-tools)" >&2; exit 1; }

if [[ ! -f $runtime ]] || ! sha256sum "$runtime" | grep -q "^$RUNTIME_SHA256 "; then
    mkdir -p downloads
    curl -fsSL -o "$runtime.part" \
        "https://github.com/AppImage/type2-runtime/releases/download/$RUNTIME_RELEASE/runtime-x86_64"
    sha256sum "$runtime.part" | grep -q "^$RUNTIME_SHA256 " ||
        { echo "The AppImage runtime's SHA-256 is not the pinned one" >&2; rm -f "$runtime.part"; exit 1; }
    mv "$runtime.part" "$runtime"
fi

rm -rf "$appdir" "$image"
cp -a "$pkg" "$appdir"
ln -s UCMR_Launcher "$appdir/AppRun"
cp launcher-qt/linux/UCMR_Launcher.desktop "$appdir/"
cp launcher/assets/icon.png "$appdir/ucmr-launcher.png"
ln -s ucmr-launcher.png "$appdir/.DirIcon"
cp -p "$appdir/gow3_pc/out/gow3-probe" "$appdir/gow3_pc/out/Uncharted"   # same size and time: used as it is
mkdir -p "$appdir/licenses/appimage-runtime"
printf '%s\n' "The AppImage runtime (the start of UCMR_linux.AppImage): https://github.com/AppImage/type2-runtime release" \
    "$RUNTIME_RELEASE, unchanged, MIT license (https://github.com/AppImage/type2-runtime/blob/main/LICENSE)." \
    > "$appdir/licenses/appimage-runtime/SOURCE.txt"

# identical files (gow3-probe and Uncharted) are stored once
mksquashfs "$appdir" "$image.squashfs" -root-owned -noappend -comp zstd -Xcompression-level 19 -b 1M -quiet
cat "$runtime" "$image.squashfs" > "$image"
rm -f "$image.squashfs"
chmod 755 "$image"
rm -rf "$appdir"
du -sh "$image"
