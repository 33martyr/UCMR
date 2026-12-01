#!/bin/sh
# u3mp/bin/ffmpeg in the arm64 Linux package (tools/package_linux.sh). The import needs FFmpeg's exact bytes (the EULA
# pages are checked against fixed checksums), which only the x64 package's FFmpeg gives, so that build ships beside this
# file (x86_64/ffmpeg) and runs under the system's x86-64 translator: as it is when the kernel starts x86-64 programs
# itself (FEX-Emu or box64 registered for them, as their distribution packages do), else through FEXInterpreter or
# box64 from PATH.
prog=$(dirname -- "$0")/x86_64/ffmpeg
if "$prog" -version > /dev/null 2>&1; then exec "$prog" "$@"; fi
for t in FEXInterpreter box64; do
    if command -v "$t" > /dev/null 2>&1; then exec "$t" "$prog" "$@"; fi
done
echo "ffmpeg: this arm64 system cannot start x86-64 programs; install FEX-Emu or box64" >&2
exit 127
