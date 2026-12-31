// ps3updates.h - the newest PS3 title update of Uncharted 2 and 3 and The Last of Us on Sony's update server (core.cpp ps3_prepare): per
// title id, the last package of Sony's update list for that title (version, size, the SHA-1 of the package without its
// last 32 bytes, and its path on the download host). Only its EBOOT is needed, so the versions before it are not
// listed. The lists of these games no longer change. The launcher downloads a package over plain http (the host has
// no certificate for its own name) and installs it only when its size and SHA-1 match this table. Titles not listed
// have no update (their disc or download already carries the last version).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ps3updates {

inline constexpr const char *HOST = "http://b0.ww.np.dl.playstation.net/";   // Sony's PS3 update download host

struct Package {
    const char *title, *version;
    uint64_t size;
    const char *sha1, *path;   // path: below HOST
};

inline constexpr Package PACKAGES[] = {
    {"BCAS20097", "01.09", 15134144, "75d16625cb4fdfb190d1b9b0a46c0643e84bcd74",
     "tppkg/np/BCAS20097/BCAS20097_T8/91654e179049c706/HP9000-BCAS20097_00-UNCHARTED2PATCH9-A0109-V0100-PE.pkg"},
    {"BCAS25009", "01.19", 558629936, "6231e7c4e1b754e84b59771afa6f66ee1e1d54ba",
     "tppkg/np/BCAS25009/BCAS25009_T19/cf834b87bb9df23f/HP9000-BCAS25009_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCAS25014", "01.19", 558629936, "15ea4a0c7616f248fb451105eb69a8caf71fcfe7",
     "tppkg/np/BCAS25014/BCAS25014_T10/bdffd46a80c87f73/HP9000-BCAS25014_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCES00509", "01.09", 15133984, "995fbcff0da01d7062a245ba66774e9c294eb1d7",
     "tppkg/np/BCES00509/BCES00509_T9/6a0b84e0ad59a60b/EP9000-BCES00509_00-UNCHARTED2PATCH9-A0109-V0100-PE.pkg"},
    {"BCES00727", "01.09", 15133984, "ffffba802ffd01240a18d19a0147835c94cb7980",
     "tppkg/np/BCES00727/BCES00727_T8/04ea6fa12b0a20e9/EP9000-BCES00727_00-UNCHARTED2PATCH9-A0109-V0100-PE.pkg"},
    {"BCES00757", "01.09", 15133984, "590f3ee039815afd9e1204836864ae2a42427992",
     "tppkg/np/BCES00757/BCES00757_T8/7618cc5694cf0c9d/EP9000-BCES00757_00-UNCHARTED2PATCH9-A0109-V0100-PE.pkg"},
    {"BCES01175", "01.19", 558630544, "6b96ec45572bb36ead97aad474ee9deb6faec9da",
     "tppkg/np/BCES01175/BCES01175_T18/044e31f29b0498e7/EP9000-BCES01175_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCES01176", "01.19", 558629776, "514c8b05c65814f38105c86970a8e4f4ca35ab46",
     "tppkg/np/BCES01176/BCES01176_T18/9b6d1af311158c0a/EP9000-BCES01176_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCES01670", "01.19", 558630544, "31b3c19698b0b408854b1aea84e906dbb0eb3adc",
     "tppkg/np/BCES01670/BCES01670_T9/0178aa0150673bf8/EP9000-BCES01670_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCES01692", "01.19", 558629776, "3cc80e5a08c20562e2e5ee64707c1ed9d18ea990",
     "tppkg/np/BCES01692/BCES01692_T9/03dff39bae9e59bf/EP9000-BCES01692_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCJS30035", "01.09", 15133984, "af54d7d57bec73052b84b8eff4de927c702bd358",
     "tppkg/np/BCJS30035/BCJS30035_T9/43f16e3e66b782b0/JP9000-BCJS30035_00-UNCHARTED2PATCH9-A0109-V0100-PE.pkg"},
    {"BCJS37004", "02.17", 558629936, "4aa6bdd03335d0a5a160e68e706cc294a238ee9e",
     "tppkg/np/BCJS37004/BCJS37004_T17/4c243a67065bcd8f/JP9000-BCJS37004_00-UNCHARTED3PATC19-A0217-V0100-PE.pkg"},
    {"BCUS98123", "01.09", 15133984, "6e613b6a63477328824ae538db5fbf1a05fec9ce",
     "tppkg/np/BCUS98123/BCUS98123_T9/d9a4490f00b04dae/UP9000-BCUS98123_00-UNCHARTED2PATCH9-A0109-V0100-PE.pkg"},
    {"BCUS98233", "01.19", 558630080, "137951849b42139d22e4c033f72784029287ebe1",
     "tppkg/np/BCUS98233/BCUS98233_T21/55bc1a694d05470b/UP9000-BCUS98233_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    {"BCUS99086", "01.19", 558630080, "2d54ce542874752054629a28a65525dbe8008693",
     "tppkg/np/BCUS99086/BCUS99086_T10/a8a86a7874d97382/UP9000-BCUS99086_00-UNCHARTED3PATC19-A0119-V0100-PE.pkg"},
    // Uncharted 3's free-to-play multiplayer (ps3titles.h package_only_ids): for the PS3 package maker only
    {"NPEA00422", "01.19", 558631200, "7780024380079ec70f25985a11870c0956ecb3de",
     "tppkg/np/NPEA00422/NPEA00422_T2/b7c0aeb320e44c5a/EP9000-NPEA00422_00-UNCHARTED3FREEMP-A0119-V0100-PE.pkg"},
    {"NPUA80858", "01.19", 558630736, "4b3eba6fef480ad7aab0d70d063588de700f9cf7",
     "tppkg/np/NPUA80858/NPUA80858_T2/3ca27f2a4c1012a5/UP9000-NPUA80858_00-UNCHARTED3FREEMP-A0119-V0100-PE.pkg"},
    // The Last of Us
    {"BCUS98174", "01.11", 284414928, "5f978c88721962b54f5b12053ee06f896ef3b4a1",
     "tppkg/np/BCUS98174/BCUS98174_T11/e5171f7aa057da9a/UP9000-BCUS98174_00-LASTOFUSPATCH111-A0111-V0100-PE.pkg"},
    {"NPUA80960", "01.11", 284415600, "32b9c00f9818a27d3581e852f015e4bd4aec8ef1",
     "tppkg/np/NPUA80960/NPUA80960_T11/827ef59bdf1dd500/UP9000-NPUA80960_00-THELASTOFUSDIG01-A0111-V0100-PE.pkg"},
    {"BCES01584", "01.11", 284414928, "78ba4f101280d24bba3f412282a9a76fe741f316",
     "tppkg/np/BCES01584/BCES01584_T12/aabf0aa0df19f5f3/EP9000-BCES01584_00-LASTOFUSPATCH111-A0111-V0100-PE.pkg"},
    {"BCES01585", "01.11", 284415088, "451a340aaccc8f82cdc099ba78858fc3fba0f4ee",
     "tppkg/np/BCES01585/BCES01585_T11/305c0a61ed61fb14/EP9000-BCES01585_00-LASTOFUSPATCH111-A0111-V0100-PE.pkg"},
    {"NPEA00435", "01.11", 284415744, "f77ec629ad75eb485284fc12bac3ef44d13cbcf0",
     "tppkg/np/NPEA00435/NPEA00435_T11/0e3e54ed33a264db/EP9000-NPEA00435_00-THELASTOFUSDIG01-A0111-V0100-PE.pkg"},
    {"BCJS37010", "01.11", 285449008, "8b5d323bfe5806ac6f49b49ef54f722e71e07b83",
     "tppkg/np/BCJS37010/BCJS37010_T12/5769c3d41ab4fcf9/JP9000-BCJS37010_00-LASTOFUSPATCH111-A0111-V0100-PE.pkg"},
    {"NPJA00096", "01.11", 285449680, "73c006b6ea8c00c869304eec76233317d41d74c9",
     "tppkg/np/NPJA00096/NPJA00096_T11/cb72ad90286e67bf/JP9000-NPJA00096_00-THELASTOFUSDIG01-A0111-V0100-PE.pkg"},
    {"BCAS20270", "01.11", 284414928, "f57b96e059936cd6dde5e112acd61d4cf4f219d9",
     "tppkg/np/BCAS20270/BCAS20270_T11/67617097c7ab073c/HP9000-BCAS20270_00-LASTOFUSPATCH111-A0111-V0100-PE.pkg"},
    {"NPHA80243", "01.11", 284415600, "5fc95d180b8ba0468c80d8feaca4383607b94d14",
     "tppkg/np/NPHA80243/NPHA80243_T11/7deb659e0ad1d873/HP9000-NPHA80243_00-THELASTOFUSDIG01-A0111-V0100-PE.pkg"},
};

// The releases of a game (`ids`: its title ids, ps3titles.h) that have an update here, in the order of `ids`. The PS3
// package maker offers them: a package for one of them is made from Sony's update alone, with no copy of the game
// (core.cpp ps3pkg_release). The maker was run on the EBOOT of every one of Uncharted's, and on BCUS98174's.
inline std::vector<std::string> releases(const std::vector<std::string> &ids) {
    std::vector<std::string> out;
    for (const std::string &id : ids)
        for (const Package &pkg : PACKAGES)
            if (id == pkg.title) {
                out.push_back(id);
                break;
            }
    return out;
}

}  // namespace ps3updates
