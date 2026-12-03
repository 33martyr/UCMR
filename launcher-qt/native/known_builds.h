// known_builds.h - the game builds the port is made for, by the exact byte count of their executables: a dump of
// another region (a title id the launcher does not list) is taken when its executables have the same sizes as these.
// Numbers only: no game data and no game code. Shared by the launcher (core.cpp) and the Uncharted 3 import
// (recipe.cpp, u3import.cpp); Windows, Linux and macOS.
#pragma once

#include <cstdint>
#include <filesystem>
#include <system_error>

namespace known_builds {

// Uncharted: The Nathan Drake Collection on PS4, the three executables of one game version (bytes)
struct Ps4Build {
    const char *version;
    uint64_t eboot, big2, big3;   // eboot.bin (Uncharted 1 and the menu), big2-ps4_Shipping.elf, big3-ps4_Shipping.elf
};
inline constexpr Ps4Build PS4[] = {
    {"1.00", 10623894, 16380966, 22924462},
    {"1.02", 10368210, 18351602, 25961642},   // a dump with update 1.02 merged in
};

// the decrypted PS3 EBOOT.elf of the version the multiplayer import reads (RPCS3's Decrypt PS3 Binaries)
inline constexpr uint64_t U3_PS3_119_ELF = 18778872;   // Uncharted 3 1.19
inline constexpr uint64_t U2_PS3_110_ELF = 14812320;   // Uncharted 2 1.10 (Game of the Year, NPUA80698)
inline constexpr uint64_t U2_PS3_109_ELF = 14812288;   // Uncharted 2 1.09 (the disc release's update, BCES00757)

// the size of a file, 0 when it is not there
inline uint64_t bytes_of(const std::filesystem::path &p) {
    std::error_code ec;
    const auto n = std::filesystem::file_size(p, ec);
    return ec ? 0 : uint64_t(n);
}

// the version a PS4 game folder (the one holding eboot.bin, or its uroot) is by its executables' sizes, else nullptr
inline const char *ps4_version(const std::filesystem::path &root) {
    const uint64_t e = bytes_of(root / "eboot.bin"), b2 = bytes_of(root / "big2-ps4_Shipping.elf"),
                   b3 = bytes_of(root / "big3-ps4_Shipping.elf");
    for (const Ps4Build &b : PS4)
        if (e == b.eboot && b2 == b.big2 && b3 == b.big3) return b.version;
    return nullptr;
}

}  // namespace known_builds
