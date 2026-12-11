// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 11 Dec 2026: what a frame's render passes ask of a tile-based GPU (the "Perf frames" line).
//
// A tile-based GPU (Apple silicon) keeps the pixels of a pass in tile memory: a pass that loads an
// attachment first reads all of it into the tiles, and a pass that stores one writes all of it
// back, however few draws the pass holds. An immediate-mode GPU (the desktop cards) draws into the
// attachment where it lies, so there a pass boundary costs next to nothing. Every pass here stores
// all its attachments and loads each one it does not clear (Scheduler::BeginRendering).
//
// Three Mac logs (Apple M5 Pro, MoltenVK, Uncharted 3) had the game wait 17-19 ms of every frame
// for the GPU to finish work it had been sent (25.8 ms a frame in a menu of 350 draws, 28-34 ms
// in game), while the game used one to two processor cores; on Windows (a laptop RTX 3050) those
// waits were 0.1 ms a frame at about the same processor time per frame. Nothing in those logs says
// what the GPU spent that time on. These counts are the part this renderer decides: how many
// passes a frame begins, how many of them have the attachments of the pass before (one pass cut in
// two by a copy, a barrier or a dispatch, or begun again with other load operations), and how many
// attachment pixels the passes load and store.

#pragma once

#include <algorithm>
#include <cstdint>

namespace Vulkan {

struct PassLoad {
    /// The pass before had the same attachments, size and layers.
    bool resumed{};
    /// Pixels (width x height x layers) of the attachments the pass loads, and of all it has: each
    /// is stored when the pass ends.
    std::uint64_t loaded_pixels{}, stored_pixels{};
};

/// The load of the pass `next` begins. `previous` is the pass begun before it, null for the first.
/// `State` is RenderState (vk_scheduler.h); a template only so that its test needs no Vulkan.
/// An attachment counts as Scheduler::BeginRendering hands it over: a color slot with an image
/// view, and the depth-stencil image once when the pass has depth or stencil.
template <typename State>
PassLoad MeasurePass(const State* previous, const State& next) {
    PassLoad load;
    const std::uint64_t area =
        std::uint64_t{next.width} * next.height * std::max<std::uint64_t>(next.num_layers, 1);
    const auto& depth = next.depth_stencil_attachment;
    load.resumed = previous && previous->width == next.width && previous->height == next.height &&
                   previous->num_layers == next.num_layers &&
                   previous->num_color_attachments == next.num_color_attachments &&
                   previous->depth_stencil_attachment.image_view == depth.image_view &&
                   previous->depth_stencil_attachment.has_depth == depth.has_depth &&
                   previous->depth_stencil_attachment.has_stencil == depth.has_stencil;
    for (unsigned i = 0; i < next.num_color_attachments; ++i) {
        const auto& color = next.color_attachments[i];
        if (load.resumed && previous->color_attachments[i].image_view != color.image_view) {
            load.resumed = false;
        }
        if (!color.image_view) {
            continue; // a slot the pass leaves out
        }
        load.stored_pixels += area;
        if (!color.is_clear) {
            load.loaded_pixels += area;
        }
    }
    if (depth.has_depth || depth.has_stencil) {
        load.stored_pixels += area;
        if ((depth.has_depth && !depth.depth_clear) || (depth.has_stencil && !depth.stencil_clear)) {
            load.loaded_pixels += area;
        }
    }
    return load;
}

} // namespace Vulkan
