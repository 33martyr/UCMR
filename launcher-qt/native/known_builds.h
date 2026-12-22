// known_builds.h - the PS3 programs the multiplayer import reads, by the exact byte count of the files.
// Numbers only: no game data and no game code. Shared by the launcher (core.cpp) and the Uncharted 3 import
// (recipe.cpp, u3import.cpp); Windows, Linux and macOS.
#pragma once

#include <cstdint>
#include <filesystem>
#include <system_error>

namespace known_builds {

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

}  // namespace known_builds
