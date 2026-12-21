#!/usr/bin/env bash
# run_shots.sh <mode> <appdata folder> : the hacked window's screenshots on a fresh copy of the test root
set -u
S=${SHOTS_DIR:?set SHOTS_DIR to the working folder (testroot/ and qt-shots/ in it)}
mode=$1 appdata=$2
run=$S/runroot-$mode out=$S/shots-$mode
rm -rf "$run" "$out"
cp -r "$S/testroot" "$run"
cp "$appdata/Uncharted Launcher/launcher.json" "$run/launcher.json"
mkdir -p "$out"
W=$(cygpath -w "$run") A=$(cygpath -w "$appdata")
export PATH=/c/msys64/clang64/bin:$PATH
export UNCHARTED_LAUNCHER_ROOT="$W"
export APPDATA="$A" LOCALAPPDATA="$A\local"
export UNCHARTED_UPDATE_API=http://127.0.0.1:9/none
export QT_QPA_PLATFORM=windows:dpiawareness=0
timeout 400 "$S/qt-shots/UCMRLauncher.exe" --screenshots "$(cygpath -w "$out")" > "$out.log" 2>&1
echo "exit $?"
ls "$out" | wc -l
