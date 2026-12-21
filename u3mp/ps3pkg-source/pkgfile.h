// pkgfile.h - writes (and, for the checks, reads back) a PS3 package file (.pkg) of the unsigned kind.
//
// A .pkg is a header, a few metadata records and one data area: a table of items, their names and their bytes. In the
// unsigned ("debug") kind the data area is scrambled with a key stream made from the package's own digest by SHA-1, so
// no key of anybody is needed and none is in here; nothing is signed either. RPCS3 installs such a package (File >
// Install Packages) into dev_hdd0/game/<title id>, the title id taken from the content id. The retail kind (AES with
// the console's package key, plus signatures) is not written or read.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ps3pkg {

using Bytes = std::vector<uint8_t>;

struct PkgItem {
    std::string name;      // path below the title's folder, "/" between parts: "PARAM.SFO", "USRDIR/EBOOT.BIN"
    Bytes data;            // empty for a folder
    bool folder = false;
};

struct PkgFile {
    std::string content_id;   // 36 characters: EP9000-BCES01670_00-V119202612010830
    bool patch = true;        // an update of an installed game (the installer then checks APP_VER against the game's)
    uint8_t version[2] = {1, 0};   // the package version as two BCD bytes: 01.19 -> {0x01, 0x19}
    std::vector<PkgItem> items;    // a folder comes before what is in it
};

Bytes write_pkg(const PkgFile &pkg);   // throws std::runtime_error on names or a content id the format cannot hold
PkgFile read_pkg(const Bytes &file);   // only what write_pkg writes (the unsigned kind); throws on anything else

}  // namespace ps3pkg
