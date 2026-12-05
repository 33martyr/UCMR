// apply_update.cpp - tools/apply_update in the Linux and macOS packages, kept for launchers up to 0.10.188: they install
// a downloaded update by starting the staged copy of the new version's tools/apply_update --root <folder> --wait-pid
// <pid>. This program replaces itself with that copy's launcher/native/game_starter --apply-update <this program's path>
// <the arguments given>, which runs the installer (un_apply_update in the launcher core, apply.cpp); its output is this
// program's output. Newer launchers start game_starter --apply-update themselves (updater.cpp start_apply).
// Windows has no such program: there the package's tools\apply_update.exe is game_starter.exe itself, byte for byte
// (tools/package_windows.sh), because antivirus engines took a small program that only starts another one for a
// dropper.
#include "port.h"

#include <cstdio>
#include <string>
#include <vector>

#include <unistd.h>

int main(int argc, char **argv) {
    const std::string self = port::executable_path().string();
    const std::string tools = self.substr(0, self.find_last_of('/'));
    const std::string starter = tools.substr(0, tools.find_last_of('/')) + "/launcher/native/game_starter";
    std::vector<char *> args = {const_cast<char *>(starter.c_str()), const_cast<char *>("--apply-update"),
                                const_cast<char *>(self.c_str())};
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    args.push_back(nullptr);
    if (!self.empty()) ::execv(starter.c_str(), args.data());
    std::fprintf(stderr, "apply_update: %s could not be started\n", starter.c_str());
    return 1;
}
