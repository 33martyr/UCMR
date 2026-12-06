// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <optional>

// Small rules about depth images and their HTILE and stencil planes, over plain values so they
// can be tested without a GPU.
namespace VideoCore {

/// The pending HTILE clear bits a depth image takes over when it is made again larger (more
/// array layers) in place of a cached one. The bits are per slice and slices keep their index
/// when layers are added at the end, so the old image's live bits carry over exactly: drawn
/// slices have no bit and their contents are copied, slices still pending are cleared at their
/// first bind, as the hardware's HTILE would say. Only for depth made from depth at the same
/// HTILE surface; otherwise 0 ("not cleared": a depth image made from a colour image's bytes).
inline int32_t GrownDepthClearMask(bool old_is_depth, bool request_is_depth, uint64_t old_htile,
                                   uint64_t request_htile, std::optional<int32_t> live_mask) {
    if (!old_is_depth || !request_is_depth || old_htile == 0 || old_htile != request_htile ||
        !live_mask) {
        return 0;
    }
    return *live_mask;
}

/// The shape of a compute dispatch that copies one guest surface into another, one dword per
/// thread: 64 threads in x, two formatted buffers and no images, one buffer read and the other
/// written, both of the same size, and one thread group per 256 bytes.
struct SurfaceCopyDispatch {
    uint32_t threads_x = 0;
    uint32_t num_buffers = 0;
    uint32_t num_images = 0;
    bool formatted[2] = {};
    bool written[2] = {};
    uint64_t size[2] = {};
    uint64_t dim_x = 0;
};

inline bool IsSurfaceCopyDispatch(const SurfaceCopyDispatch& d) {
    return d.threads_x == 64 && d.num_buffers == 2 && d.num_images == 0 && d.formatted[0] &&
           d.formatted[1] && d.written[0] != d.written[1] && d.size[0] == d.size[1] &&
           d.dim_x == d.size[0] / 256;
}

/// One side of such a copy seen as a stencil plane: whether the buffer starts exactly at an image
/// standing for a stencil plane that is linked to a live depth image, and that depth image.
struct StencilPlaneSide {
    bool found = false;     ///< a stencil-plane image with a valid linked depth image
    uint64_t plane_size = 0; ///< the stencil-plane image's size in guest memory
    uint64_t depth_id = 0;   ///< the linked depth image (to tell the two sides apart)
    bool has_stencil = false;
    uint32_t format = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t samples = 0;
};

/// Whether a surface copy (IsSurfaceCopyDispatch) of `copy_size` bytes from `src` to `dst` is a
/// copy of one stencil plane into another that the linked depth images can do instead: two
/// different single-sample depth images with stencil, of the same format and size, and a copy
/// no larger than either plane.
inline bool IsStencilPlaneCopy(const StencilPlaneSide& src, const StencilPlaneSide& dst,
                               uint64_t copy_size) {
    return src.found && dst.found && src.depth_id != dst.depth_id && src.has_stencil &&
           dst.has_stencil && src.format == dst.format && src.width == dst.width &&
           src.height == dst.height && src.samples == 1 && dst.samples == 1 &&
           copy_size <= src.plane_size && copy_size <= dst.plane_size;
}

} // namespace VideoCore
