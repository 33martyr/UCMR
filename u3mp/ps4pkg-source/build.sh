#!/bin/sh
# build.sh - the PS4 update maker (Windows: MSYS2 clang64 from Git Bash; Linux: system clang++, CXX chooses another):
#   sh build.sh             -> ./ucmr_ps4pkg (the program the launcher runs) and ./ps4pkg_tool (tests, maintainer)
#   sh build.sh --install   -> also copies ucmr_ps4pkg into ../patcher/ps4pkg/ (the package file)
set -e
cd "$(dirname "$0")"
if ! command -v "${CXX:-clang++}" > /dev/null 2>&1 && [ -x /c/msys64/clang64/bin/clang++.exe ]; then PATH=/c/msys64/clang64/bin:$PATH; fi
CXX=${CXX:-clang++}
EXTRA=""
EXE=""
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) EXTRA="-static"; EXE=".exe" ;;   # no MSYS2 runtime DLLs next to the .exe
  Darwin) EXTRA="" ;;                                       # Apple clang: no static libstdc++
  *) EXTRA="-static-libstdc++ -static-libgcc" ;;            # only the C library needed, as the online programs
esac
COMMON="sfo.cpp fself.cpp image2elf.cpp ps4link.cpp sha256.cpp"
$CXX -std=c++17 -O2 -Wall -Wextra $EXTRA -o ps4pkg_tool $COMMON ps4pkg_tool.cpp
$CXX -std=c++17 -O2 -Wall -Wextra $EXTRA -I. -o ucmr_ps4pkg $COMMON gp4.cpp maker.cpp
echo "built $(pwd)/ucmr_ps4pkg$EXE and ps4pkg_tool$EXE"
if [ "${1:-}" = --install ]; then
    mkdir -p ../patcher/ps4pkg
    cp "ucmr_ps4pkg$EXE" ../patcher/ps4pkg/
    echo "installed ../patcher/ps4pkg/ucmr_ps4pkg$EXE"
fi
