// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: where images start in the pages compute shaders write into
// (TextureCache::InvalidateMemoryFromGPU). Only an image that starts exactly at a written address is
// touched there, and Uncharted 3's crowd skinning (~5,000 written bindings a frame) writes memory
// that holds no image: each binding took the cache lock to find that out (1.3% of the draw recording
// thread). A page is remembered as one bit per hashed start address, for one state of the cache's
// image registrations (TextureCache::RegistryGeneration).
#pragma once

#include <array>

#include "common/types.h"

namespace VideoCore {

class ImageStarts {
public:
    static constexpr u32 PageBits = 20;

    /// The page of `address` was noted at `generation`.
    [[nodiscard]] bool Noted(u64 address, u64 generation) const noexcept {
        const Page& page = pages[Slot(address)];
        return page.generation == generation && page.number == address >> PageBits;
    }

    /// The page was noted and no image noted there starts at `address`. False: one may.
    [[nodiscard]] bool NoneAt(u64 address, u64 generation) const noexcept {
        return Noted(address, generation) && !(pages[Slot(address)].starts & Bit(address));
    }

    /// Notes the page of `address` at `generation`, so far without an image (Add).
    void Begin(u64 address, u64 generation) noexcept {
        pages[Slot(address)] = {address >> PageBits, generation, 0};
    }

    /// An image starts at `start`, in the page Begin was last called for (others are ignored).
    void Add(u64 start) noexcept {
        Page& page = pages[Slot(start)];
        if (page.number == start >> PageBits) {
            page.starts |= Bit(start);
        }
    }

private:
    struct Page {
        u64 number = ~u64{0};
        u64 generation = 0;
        u64 starts = 0;
    };
    std::array<Page, 256> pages{};

    static u32 Slot(u64 address) noexcept {
        return (address >> PageBits) % 256;
    }
    static u64 Bit(u64 address) noexcept {
        return u64{1} << ((address * 0x9E3779B97F4A7C15ull) >> 58);
    }
};

} // namespace VideoCore
