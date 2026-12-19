// A copy of a graphics pipeline key has to be found under the same hash, whatever was in the memory it is copied to:
// the key is hashed and compared as raw bytes, padding included.

#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"

namespace {

using Vulkan::GraphicsPipelineKey;

int failures = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

/// Memory for one T in which every byte has been used before.
template <typename T>
struct UsedMemory {
    alignas(T) unsigned char bytes[sizeof(T)];
    UsedMemory() {
        std::memset(bytes, 0xA5, sizeof(bytes));
        std::launder(reinterpret_cast<volatile unsigned char*>(bytes))[0] = 0xA5;
    }
};

} // namespace

int main() {
    GraphicsPipelineKey key{};
    key.stage_hashes[0] = 0x1234567890abcdefULL;
    key.num_color_attachments = 2;
    key.mrt_mask = 3;
    const std::hash<GraphicsPipelineKey> hash{};

    UsedMemory<GraphicsPipelineKey> constructed;
    const auto* copy = new (constructed.bytes) GraphicsPipelineKey(key);
    Check(*copy == key && hash(*copy) == hash(key), "copy construction");

    UsedMemory<std::pair<GraphicsPipelineKey, int>> paired;
    const auto* pair = new (paired.bytes) std::pair<GraphicsPipelineKey, int>(key, 1);
    Check(pair->first == key && hash(pair->first) == hash(key), "copy into a pair");

    UsedMemory<GraphicsPipelineKey> moved;
    const auto* target = new (moved.bytes) GraphicsPipelineKey(std::move(*std::make_unique<GraphicsPipelineKey>(key)));
    Check(*target == key && hash(*target) == hash(key), "move construction");

    UsedMemory<GraphicsPipelineKey> assigned;
    auto* destination = reinterpret_cast<GraphicsPipelineKey*>(assigned.bytes);
    *destination = key;
    Check(*destination == key && hash(*destination) == hash(key), "assignment");

    std::printf("pipeline key copy: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
