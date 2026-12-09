# winres.sh - sourced by the shell builds (tools/package_windows.sh, launcher-qt/native/build.sh). It fills in
# tools/winres/ucmr.rc.in (version information from tools/VERSION, the manifest tools/winres/ucmr.manifest and an
# optional icon) and compiles it with windres into a COFF object to link into the program or DLL:
#   winres <object.o> <file name> <file description> [<icon id> <icon file>]
# A file name ending in .dll gets the DLL's version type and manifest id (2); any other is a program (manifest id 1).
# WINRES_VERSION=x.y.z (set for one call) gives that file its own fixed version instead of the release's.

winres_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)

winres_abs() {   # a file's absolute path in Windows form with forward slashes (C:/...), as the .rc needs it
    cygpath -m "$(cd -- "$(dirname -- "$1")" && pwd)/$(basename -- "$1")"
}

winres() {
    local obj=$1 file=$2 description=$3 version type=VFT_APP manifest_id=1 icon_line=''
    version=${WINRES_VERSION:-$(tr -d '\r\n' < "$winres_dir/../VERSION")}
    [[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "tools/VERSION is not x.y.z: $version" >&2; return 1; }
    # Plain decimal parts: the resource compiler reads "008" as a bad octal number (0.86.008).
    local parts; IFS=. read -r -a parts <<< "$version"
    local comma="$((10#${parts[0]})),$((10#${parts[1]})),$((10#${parts[2]})),0"
    [[ $file == *.dll ]] && { type=VFT_DLL; manifest_id=2; }
    [[ -n ${4:-} ]] && icon_line="$4 ICON \"$(winres_abs "$5")\""
    sed -e "s|@UCMR_ICON_LINE@|$icon_line|" \
        -e "s|@UCMR_MANIFEST_LINE@|$manifest_id 24 \"$(winres_abs "$winres_dir/ucmr.manifest")\"|" \
        -e "s|@UCMR_VERSION_COMMA@|$comma|g" -e "s|@UCMR_VERSION@|$version|g" \
        -e "s|@UCMR_FILETYPE@|$type|" -e "s|@UCMR_DESCRIPTION@|$description|" \
        -e "s|@UCMR_COPYRIGHT@|GNU GPL v2 or later|" -e "s|@UCMR_INTERNAL_NAME@|${file%.*}|" -e "s|@UCMR_FILENAME@|$file|" \
        "$winres_dir/ucmr.rc.in" > "${obj%.o}.rc"
    windres "${obj%.o}.rc" -O coff -o "$obj"
}
