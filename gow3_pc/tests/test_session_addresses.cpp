// SPDX-License-Identifier: GPL-2.0-or-later
// The placeholders for this session's buffer addresses in the stored motion vertex shaders
// (shader_recompiler/backend/spirv/session_addresses.h).

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "shader_recompiler/backend/spirv/session_addresses.h"

using namespace Shader::Backend::SPIRV;

namespace {

using Words = std::vector<std::uint32_t>;
constexpr std::uint32_t Constant = (4u << 16) | 43u;

Words Module(const Words& constants) {
    Words words{0x07230203, 0x00010500, 0, 100, 0, (2u << 16) | 17u, 1};
    std::uint32_t id = 10;
    for (const std::uint32_t value : constants) {
        words.insert(words.end(), {Constant, 5, id++, value});
    }
    // A 64-bit constant, whose second word looks like a placeholder, and a function.
    words.insert(words.end(), {(5u << 16) | 43u, 6, id++, 1, SessionAddressPlaceholders[0]});
    words.insert(words.end(), {(5u << 16) | 54u, 2, id++, 0, 3});
    words.insert(words.end(), {Constant, 5, id, SessionAddressPlaceholders[1]}); // not a module constant
    return words;
}

} // namespace

int main() {
    const auto& p = SessionAddressPlaceholders;
    Words shader = Module({16, p[2], p[0], 7, p[1], p[3]});
    assert(HasSessionAddresses(shader));
    FillSessionAddresses(shader, 0x000000033ec00000, 0x0000001012345670);
    assert(shader == Module({16, 0x12345670, 0x3ec00000, 7, 0x3, 0x10}));
    assert(!HasSessionAddresses(shader));

    // A shader of an earlier build, with the addresses of its session, or only a part of the placeholders.
    assert(!HasSessionAddresses(Module({16, 0x3ec00000, 0x3})));
    assert(!HasSessionAddresses(Module({p[0], p[1], p[2]})));

    // Damaged files: nothing is read past the end.
    Words cut = Module({p[0], p[1], p[2], p[3]});
    cut.resize(5 + 2 + 6);
    assert(!HasSessionAddresses(cut));
    assert(!HasSessionAddresses(Words{}));
    cut[7] = 0; // an instruction without a length
    FillSessionAddresses(cut, 1, 2);
    std::puts("session addresses: ok");
}
