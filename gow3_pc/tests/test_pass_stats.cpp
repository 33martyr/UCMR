// What a render pass asks of a tile-based GPU (video_core/renderer_vulkan/vk_pass_stats.h): which
// attachments count as loaded and stored, and when a pass has the attachments of the pass before.
// The states below have the members of RenderState (vk_scheduler.h), with numbers as image views.

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>

#include "video_core/renderer_vulkan/vk_pass_stats.h"

namespace {

struct Attachment {
    int image_view{};
    bool is_clear{};
    bool has_depth{}, depth_clear{}, has_stencil{}, stencil_clear{};
};

struct State {
    std::array<Attachment, 8> color_attachments{};
    Attachment depth_stencil_attachment{};
    std::uint16_t width{}, height{}, num_layers{}, num_color_attachments{};
};

State Scene() {
    State state;
    state.width = 1280;
    state.height = 800;
    state.num_layers = 1;
    state.num_color_attachments = 2;
    state.color_attachments[0].image_view = 11;
    state.color_attachments[1].image_view = 12;
    state.depth_stencil_attachment.image_view = 20;
    state.depth_stencil_attachment.has_depth = true;
    state.depth_stencil_attachment.has_stencil = true;
    return state;
}

constexpr std::uint64_t Area = 1280 * 800;

} // namespace

int main() {
    using Vulkan::MeasurePass;
    const State scene = Scene();

    // The first pass: nothing before it; every attachment is loaded and stored.
    auto load = MeasurePass<State>(nullptr, scene);
    assert(!load.resumed && load.loaded_pixels == 3 * Area && load.stored_pixels == 3 * Area);

    // The same attachments again (a pass cut in two): resumed, the same load.
    load = MeasurePass(&scene, scene);
    assert(load.resumed && load.loaded_pixels == 3 * Area && load.stored_pixels == 3 * Area);

    // Cleared attachments are not loaded, but stored; the pass still has the same attachments.
    State cleared = scene;
    cleared.color_attachments[0].is_clear = true;
    cleared.depth_stencil_attachment.depth_clear = true;
    cleared.depth_stencil_attachment.stencil_clear = true;
    load = MeasurePass(&scene, cleared);
    assert(load.resumed && load.loaded_pixels == 1 * Area && load.stored_pixels == 3 * Area);

    // Depth cleared, stencil kept: the depth-stencil image is still loaded, and counted once.
    State stencil_kept = scene;
    stencil_kept.depth_stencil_attachment.depth_clear = true;
    load = MeasurePass(&scene, stencil_kept);
    assert(load.resumed && load.loaded_pixels == 3 * Area && load.stored_pixels == 3 * Area);

    // Another color image, another depth image, another size, layer count or attachment count:
    // each is a pass on other attachments.
    State other = scene;
    other.color_attachments[1].image_view = 13;
    assert(!MeasurePass(&scene, other).resumed);
    other = scene;
    other.depth_stencil_attachment.image_view = 21;
    assert(!MeasurePass(&scene, other).resumed);
    other = scene;
    other.width = 640;
    load = MeasurePass(&scene, other);
    assert(!load.resumed && load.stored_pixels == 3 * 640 * 800);
    other = scene;
    other.num_layers = 6;
    load = MeasurePass(&scene, other);
    assert(!load.resumed && load.loaded_pixels == 6 * 3 * Area);
    other = scene;
    other.num_color_attachments = 1;
    load = MeasurePass(&scene, other);
    assert(!load.resumed && load.stored_pixels == 2 * Area);

    // A pass without depth or stencil has no depth-stencil attachment, whatever view the state
    // holds; with or without it are different attachments.
    State no_depth = scene;
    no_depth.depth_stencil_attachment.has_depth = false;
    no_depth.depth_stencil_attachment.has_stencil = false;
    load = MeasurePass(&scene, no_depth);
    assert(!load.resumed && load.loaded_pixels == 2 * Area && load.stored_pixels == 2 * Area);
    assert(MeasurePass(&no_depth, no_depth).resumed);

    // A color slot without an image view is left out of the pass: neither loaded nor stored.
    State hole = scene;
    hole.color_attachments[0].image_view = 0;
    load = MeasurePass(&scene, hole);
    assert(!load.resumed && load.loaded_pixels == 2 * Area && load.stored_pixels == 2 * Area);
    assert(MeasurePass(&hole, hole).resumed);

    // A layer count of 0 counts as one layer.
    State flat = scene;
    flat.num_layers = 0;
    assert(MeasurePass<State>(nullptr, flat).stored_pixels == 3 * Area);

    std::printf("pass-stats-test: ok\n");
    return 0;
}
