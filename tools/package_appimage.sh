#!/usr/bin/env bash
# package_appimage.sh - the Linux package as one file: dist/UCMR_linux.AppImage, made from the folder
# tools/package_linux.sh assembled (dist/UCMR_linux), so both packages hold the same files.
#
# An AppImage is the AppImage project's runtime (a small static program that mounts what follows it with FUSE, or
# unpacks it with --appimage-extract-and-run where FUSE is missing) followed by a SquashFS image of the package folder
# (the "AppDir"). Inside the AppDir:
#   AppRun                   -> UCMR_Launcher (tools/linux_starter: as the AppImage it writes to a data folder of its
#                               own, ~/.local/share/UCMR or UCMR_data beside the AppImage; launcher-qt/native/port.h)
#   UCMR_Launcher.desktop    the menu entry AppImage tools read (launcher-qt/linux), ucmr-launcher.png its icon
#   usr/share/metainfo/      what software centres and AppImage tools show about it (AppStream, launcher-qt/linux)
#   gow3_pc/out/Uncharted    the runtime under its game name, made here: the image can't be written, and the game
#                            starter (starter_files.cpp game_executable) uses it when it matches gow3-probe
# The runtime is a pinned release of https://github.com/AppImage/type2-runtime (MIT), checked by its SHA-256. Its
# .upd_info section gets the update information of the AppImage specification (UPDATE_INFO: this project's releases),
# so AppImageUpdate and the tools built on it (Gear Lever, AppImageLauncher) can update the file too, by the
# .zsync file made beside it (zsyncmake; left out when zsync isn't installed). The launcher updates
# itself without these (launcher-qt/native/updater.cpp).
#
# Run on Linux from the repository root after tools/package_linux.sh. Needs mksquashfs (squashfs-tools 4.4 or newer,
# zstd), objdump (binutils) and curl; zsyncmake (zsync) for the .zsync file.
set -euo pipefail
source "$(dirname -- "$0")/maintainer_key.sh"   # official with the maintainer key, else a test build
cd -- "$(dirname -- "$0")/.."

RUNTIME_RELEASE=20251108
# the processor of the package (this machine's: the arm64 package is made on an arm64 Linux), the runtime for it and
# the release's name for the AppImage: UCMR_linux_x64.AppImage or UCMR_linux_arm64.AppImage, each with its .zsync (below)
case $(uname -m) in
    aarch64 | arm64) arch=arm64 machine=aarch64 RUNTIME_SHA256=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444 ;;
    *) arch=x64 machine=x86_64 RUNTIME_SHA256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d ;;
esac
runtime=downloads/appimage-runtime-$RUNTIME_RELEASE-$machine
pkg=${PKG:-dist/UCMR_linux}          # PKG / IMAGE: another package folder and AppImage (the CI's update test)
appdir=$pkg.AppDir
image=${IMAGE:-dist/UCMR_linux.AppImage}
UPDATE_INFO=${UPDATE_INFO-gh-releases-zsync|UC-Resurrected|UCMR|latest|UCMR_linux_$arch.AppImage.zsync}

[[ -x $pkg/UCMR_Launcher ]] || { echo "Missing $pkg: run tools/package_linux.sh first" >&2; exit 1; }
command -v mksquashfs > /dev/null || { echo "mksquashfs is missing (squashfs-tools)" >&2; exit 1; }

if [[ ! -f $runtime ]] || ! sha256sum "$runtime" | grep -q "^$RUNTIME_SHA256 "; then
    mkdir -p downloads
    curl -fsSL -o "$runtime.part" \
        "https://github.com/AppImage/type2-runtime/releases/download/$RUNTIME_RELEASE/runtime-$machine"
    sha256sum "$runtime.part" | grep -q "^$RUNTIME_SHA256 " ||
        { echo "The AppImage runtime's SHA-256 is not the pinned one" >&2; rm -f "$runtime.part"; exit 1; }
    mv "$runtime.part" "$runtime"
fi

named=$(dirname -- "$image")/$(basename -- "$image" .AppImage)_$arch.AppImage   # the release's name for it
rm -rf "$appdir" "$image" "$image.zsync" "$named.zsync"
cp -a "$pkg" "$appdir"
ln -s UCMR_Launcher "$appdir/AppRun"
cp launcher-qt/linux/UCMR_Launcher.desktop "$appdir/"
cp launcher-qt/assets/icon.png "$appdir/ucmr-launcher.png"
ln -s ucmr-launcher.png "$appdir/.DirIcon"
mkdir -p "$appdir/usr/share/metainfo"
version=$(tr -d '[:space:]' < "$pkg/VERSION")   # the metadata names this version and the day of its commit
day=$(git log -1 --format=%cs 2> /dev/null || date -u +%F)
sed "s|</component>|  <releases>\n    <release version=\"$version\" date=\"$day\"/>\n  </releases>\n</component>|" \
    launcher-qt/linux/io.github.uc_resurrected.UCMR.metainfo.xml > "$appdir/usr/share/metainfo/io.github.uc_resurrected.UCMR.metainfo.xml"
cp -p "$appdir/gow3_pc/out/gow3-probe" "$appdir/gow3_pc/out/Uncharted"   # same size and time: used as it is
mkdir -p "$appdir/licenses/appimage-runtime"
printf '%s\n' "The AppImage runtime (the start of UCMR_linux.AppImage): https://github.com/AppImage/type2-runtime release" \
    "$RUNTIME_RELEASE, unchanged, MIT license (https://github.com/AppImage/type2-runtime/blob/main/LICENSE)." \
    > "$appdir/licenses/appimage-runtime/SOURCE.txt"

# identical files (gow3-probe and Uncharted) are stored once
mksquashfs "$appdir" "$image.squashfs" -root-owned -noappend -comp zstd -Xcompression-level 19 -b 1M -quiet
# the update information goes into the runtime's .upd_info section (zero-filled, 1024 bytes in this runtime)
cp "$runtime" "$image.runtime"
read -r size offset < <(objdump -h "$runtime" | awk '$2 == ".upd_info" { print $3, $6 }') || true
[[ -n ${offset:-} ]] || { echo "The runtime has no .upd_info section" >&2; exit 1; }
(( ${#UPDATE_INFO} < 16#$size )) || { echo "UPDATE_INFO is longer than .upd_info" >&2; exit 1; }
printf '%s' "$UPDATE_INFO" | dd of="$image.runtime" bs=1 seek=$((16#$offset)) conv=notrunc status=none
cat "$image.runtime" "$image.squashfs" > "$image"
rm -f "$image.squashfs" "$image.runtime"
chmod 755 "$image"
rm -rf "$appdir"
if command -v zsyncmake > /dev/null; then
    # the .zsync names the AppImage by its file name: AppImageUpdate finds it beside the .zsync in the release, under
    # the release's name for it (this AppImage's update information)
    (cd "$(dirname -- "$image")" &&
        zsyncmake -u "$(basename -- "$named")" -f "$(basename -- "$named")" -o "$(basename -- "$named").zsync" "$(basename -- "$image")" > /dev/null)
else
    echo "zsyncmake is missing (zsync): no $named.zsync" >&2
fi
du -sh "$image"
