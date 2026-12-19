// The depth test before the shader for pixel shaders that only note memory faults
// (shader_recompiler/backend/spirv/early_fragment_tests.h): which SPIR-V modules get the mode and
// where it goes. No game or Vulkan device needed.

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <vector>

#include "shader_recompiler/backend/spirv/early_fragment_tests.h"

namespace {

using Shader::Backend::SPIRV::AddEarlyFragmentTests;
using Shader::Backend::SPIRV::OnlyWritesFaultBuffer;
using Words = std::vector<std::uint32_t>;

constexpr std::uint32_t Vertex = 0, Fragment = 4;

void Append(Words& module, std::uint32_t op, std::initializer_list<std::uint32_t> operands) {
    module.push_back(static_cast<std::uint32_t>(operands.size() + 1) << 16 | op);
    module.insert(module.end(), operands);
}

/// A module with one entry point (id 7) and, if given, one more instruction in its place.
Words Module(std::uint32_t model, std::uint32_t op = 0, std::initializer_list<std::uint32_t> operands = {}) {
    Words module{0x07230203, 0x00010600, 0, 100, 0};
    Append(module, 17, {1}); // OpCapability Shader
    if (op == 17) {
        Append(module, op, operands);
    }
    Append(module, 14, {0, 1});                       // OpMemoryModel
    Append(module, 15, {model, 7, 0x6E69616D, 0, 9}); // OpEntryPoint "main"
    Append(module, 16, {7, 7});                       // OpExecutionMode OriginUpperLeft
    if (op == 16 || op == 71) {
        Append(module, op, operands);
    }
    Append(module, 54, {2, 7, 0, 3}); // OpFunction
    Append(module, 16, {7, 12});      // behind the first function: not looked at
    return module;
}

void Unchanged(Words module) {
    const Words before = module;
    assert(!AddEarlyFragmentTests(module));
    assert(module == before);
}

struct Buffer {
    enum class Kind { Guest, BdaPagetable, FaultBuffer } buffer_type;
    bool is_written;
};
struct Image {
    bool is_written;
};
struct Info {
    bool uses_dma;
    std::vector<Buffer> buffers;
    std::vector<Image> images;
};

} // namespace

int main() {
    // The mode goes right behind the entry point; everything else stays as it is.
    Words module = Module(Fragment);
    const Words before = module;
    assert(AddEarlyFragmentTests(module));
    assert(module.size() == before.size() + 3);
    std::size_t at = 0;
    while (module[at] == before[at]) {
        ++at;
    }
    // The next instruction has the same first two words (an execution mode of the same entry point).
    assert(module[at] == 9 && module[at - 1] == 7 && module[at - 2] == (3u << 16 | 16u));
    module.erase(module.begin() + static_cast<std::ptrdiff_t>(at) - 2,
                 module.begin() + static_cast<std::ptrdiff_t>(at) + 1);
    assert(module == before);

    // A second call finds the mode.
    module = before;
    assert(AddEarlyFragmentTests(module));
    Unchanged(module);

    Unchanged(Module(Vertex));
    Unchanged(Module(Fragment, 17, {5379}));       // discards pixels
    Unchanged(Module(Fragment, 16, {7, 12}));      // writes depth
    Unchanged(Module(Fragment, 16, {7, 5027}));    // writes the stencil reference
    Unchanged(Module(Fragment, 71, {9, 11, 20}));  // sample mask
    Unchanged(Module(Fragment, 71, {9, 11, 22}));  // depth
    module = Module(Fragment, 71, {9, 11, 15});    // the pixel's position: harmless
    assert(AddEarlyFragmentTests(module));

    // Not SPIR-V, and a module cut off before its entry point.
    Unchanged({});
    Unchanged({1, 2, 3, 4, 5, 6});
    Words cut = Module(Fragment);
    cut.resize(9);
    Unchanged(cut);

    using Kind = Buffer::Kind;
    const Info faults{true, {{Kind::Guest, false}, {Kind::BdaPagetable, true}, {Kind::FaultBuffer, true}}, {{false}}};
    assert(OnlyWritesFaultBuffer(faults));
    Info other = faults;
    other.uses_dma = false; // no fault buffer: the GPU tests depth first anyway
    assert(!OnlyWritesFaultBuffer(other));
    other = faults;
    other.buffers[0].is_written = true;
    assert(!OnlyWritesFaultBuffer(other));
    other = faults;
    other.images[0].is_written = true;
    assert(!OnlyWritesFaultBuffer(other));

    std::puts("early-fragment-tests-test: ok");
    return 0;
}
