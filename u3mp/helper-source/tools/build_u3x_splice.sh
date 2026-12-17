#!/bin/bash
# Builds u3x_splice into u3mp-project/scratch/u3x-tools/ (u3x_splice.exe with MSYS2 clang64 on Windows; u3x_splice with
# the system's clang++ on Linux and macOS). Run from anywhere.
# U3MP_ROOT: the maintainer's project folder (the one holding u3mp-project/), on every system.
# CXX: other compiler. U3XS_OUT: other output path (development only).
set -e
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*)
    C=${U3MP_ROOT:?set U3MP_ROOT to the project folder}
    export PATH=/c/msys64/clang64/bin:$PATH
    exe=.exe static=-static ;;
*)
    C=${U3MP_ROOT:?set U3MP_ROOT to the project folder}
    exe= static= ;;
esac
${CXX:-clang++} -std=c++20 -O2 $static "$(dirname "$0")/u3x_splice.cpp" -o "${U3XS_OUT:-$C/u3mp-project/scratch/u3x-tools/u3x_splice$exe}"
