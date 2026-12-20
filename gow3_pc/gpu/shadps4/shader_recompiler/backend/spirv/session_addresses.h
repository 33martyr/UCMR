// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Shader::Backend::SPIRV {

/// gow3 19 Dec 2026: the motion vertex shaders (EmitVertexMotion) hold two buffer addresses that are only
/// valid in this run of the game, so they could not be kept in the shader cache: every pipeline with motion
/// vectors was compiled again in every session when it was first seen (long frames while turning around).
/// With GOW3_MOTION_WARMUP the generated and stored shader holds these four placeholders instead, the low
/// and the high half of each address, and FillSessionAddresses puts the addresses in before the driver gets
/// the shader. Arbitrary values that no shader is expected to use as a constant.
inline constexpr std::array<std::uint32_t, 4> SessionAddressPlaceholders{0x9e1c5a31u, 0x9e1c5a32u,
                                                                       0x9e1c5a33u, 0x9e1c5a34u};

/// Calls `fn(value, index)` for every 32-bit constant of `spirv` that is a placeholder.
template <typename Word, typename Fn>
void ForEachSessionAddress(std::span<Word> spirv, Fn&& fn) {
    constexpr std::uint32_t OpConstant = 43;
    constexpr std::uint32_t OpFunction = 54; // constants come before the first function
    constexpr std::size_t HeaderWords = 5;
    for (std::size_t at = HeaderWords; at < spirv.size();) {
        const std::uint32_t words = spirv[at] >> 16;
        const std::uint32_t opcode = spirv[at] & 0xffff;
        if (words == 0 || words > spirv.size() - at || opcode == OpFunction) {
            return;
        }
        if (opcode == OpConstant && words == 4) { // type, result, one word of value
            for (std::size_t i = 0; i < SessionAddressPlaceholders.size(); ++i) {
                if (spirv[at + 3] == SessionAddressPlaceholders[i]) {
                    fn(spirv[at + 3], i);
                    break;
                }
            }
        }
        at += words;
    }
}

/// Whether the shader holds every placeholder (it can be stored and used in another session).
[[nodiscard]] inline bool HasSessionAddresses(std::span<const std::uint32_t> spirv) {
    unsigned found = 0;
    ForEachSessionAddress(spirv, [&](const std::uint32_t&, std::size_t i) { found |= 1u << i; });
    return found == (1u << SessionAddressPlaceholders.size()) - 1;
}

/// Puts this session's addresses in the place of the placeholders.
inline void FillSessionAddresses(std::span<std::uint32_t> spirv, std::uint64_t first, std::uint64_t second) {
    const std::array<std::uint32_t, 4> values{static_cast<std::uint32_t>(first),
                                              static_cast<std::uint32_t>(first >> 32),
                                              static_cast<std::uint32_t>(second),
                                              static_cast<std::uint32_t>(second >> 32)};
    ForEachSessionAddress(spirv, [&](std::uint32_t& value, std::size_t i) { value = values[i]; });
}

} // namespace Shader::Backend::SPIRV
