#!/bin/sh
# build.sh - the PS3 package maker (Windows: MSYS2 clang64 from Git Bash; Linux / macOS: system clang++, CXX chooses
# another). Reuses sfo.h/.cpp and json.h of ../ps4pkg-source.
#   sh build.sh             -> ./ucmr_ps3pkg (the program the launcher runs), ./ps3pkg_tool (tests, maintainer) and
#                              ./glue_test (runs the hook path of an injected EBOOT on a PPU interpreter)
#   sh build.sh --install   -> also copies ucmr_ps3pkg and out/ps3net.bin (the layer, sh ppu/build_ppu.sh) into
#                              ../patcher/ps3pkg/ (the launcher's package files; ps3net.bin there is committed)
set -e
cd "$(dirname "$0")"
if ! command -v "${CXX:-clang++}" > /dev/null 2>&1 && [ -x /c/msys64/clang64/bin/clang++.exe ]; then PATH=/c/msys64/clang64/bin:$PATH; fi
CXX=${CXX:-clang++}
EXTRA=""
EXE=""
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) EXTRA="-static"; EXE=".exe" ;;   # no MSYS2 runtime DLLs next to the .exe
  Darwin) EXTRA="" ;;
  *) EXTRA="-static-libstdc++ -static-libgcc" ;;
esac
FLAGS="-std=c++17 -O2 -Wall -Wextra -I. -I../ps4pkg-source"
COMMON="ps3elf.cpp pkgfile.cpp fakeself.cpp selfsign.cpp selfcrypto.cpp sha1.cpp ../ps4pkg-source/sfo.cpp"
$CXX $FLAGS $EXTRA -o ps3pkg_tool $COMMON ps3pkg_tool.cpp
$CXX $FLAGS $EXTRA -o ucmr_ps3pkg $COMMON maker.cpp
$CXX $FLAGS $EXTRA -o glue_test ps3elf.cpp glue_test.cpp   # test: runs the hook path of an injected EBOOT
echo "built $(pwd)/ucmr_ps3pkg$EXE and ps3pkg_tool$EXE"
if [ "${1:-}" = --install ]; then
    D=../patcher/ps3pkg
    mkdir -p "$D"
    cp "ucmr_ps3pkg$EXE" "$D/"
    echo "installed $D/ucmr_ps3pkg$EXE"
    if [ -f out/ps3net.bin ]; then
        cp out/ps3net.bin "$D/"
        echo "installed $D/ps3net.bin"
    else
        echo "no newly built layer (out/ps3net.bin, sh ppu/build_ppu.sh): the committed $D/ps3net.bin stays"
    fi
fi
