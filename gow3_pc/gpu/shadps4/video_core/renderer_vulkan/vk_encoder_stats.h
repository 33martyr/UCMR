// SPDX-FileCopyrightText: Copyright 2026 gow3_pc
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>

namespace Vulkan::EncoderStats {

/// gow3 12 Dec 2026 (Mac performance: an Apple M5 Pro runs Uncharted 3 at 25-40 FPS with its
/// processor nearly idle, waiting about 19 ms of every frame for the GPU): Metal has no single
/// command stream. Every command is encoded with a render, a compute or a copy ("blit") encoder,
/// only one of them is open at a time, and each encoder is a pass of its own on the GPU. This
/// models, from the Vulkan commands of one command buffer, the encoders MoltenVK 1.4.2 makes of
/// them (MVKCommandEncoder::getMTLComputeEncoder / getMTLBlitEncoder / endCurrentMetalEncoding),
/// so the cost of a frame's command order can be counted on any system:
///  - a render pass is one render encoder, ended by vkCmdEndRendering;
///  - dispatches (and vkCmdFillBuffer) share one compute encoder until something else ends it;
///  - buffer and image copies share one copy encoder until something else ends it;
///  - image blits, resolves and clears end the open encoder and use one of their own;
///  - a pipeline barrier outside a render pass ends the open encoder too (MVKCmdPipelineBarrier,
///    with Metal argument buffers and residency sets, which Apple silicon on macOS 15+ has).
enum class Kind : std::uint8_t { None, Render, Compute, Copy, Other, Count };

enum class Event : std::uint8_t { BeginRendering, EndRendering, Compute, Copy, Other, Barrier, End };

/// What ended a compute encoder.
enum class Ender : std::uint8_t { Barrier, Copy, Render, Other, End, Count };

/// What lay between a render pass and the next one on the same attachments, as bits.
enum Between : std::uint8_t { BetweenBarrier = 1, BetweenCompute = 2, BetweenCopy = 4, BetweenOther = 8 };

struct Counts {
    std::array<std::uint64_t, std::size_t(Kind::Count)> started{};
    std::array<std::uint64_t, std::size_t(Ender::Count)> compute_ended_by{};
    std::array<std::uint64_t, 16> resumed_after{}; ///< by the Between bits
};

class Model {
public:
    /// `attachments`: for BeginRendering, a value that is equal for two passes exactly when they
    /// draw on the same attachments (0 otherwise).
    void On(Event event, Counts& counts, std::uint64_t attachments = 0) {
        switch (event) {
        case Event::BeginRendering:
            Close(counts, Ender::Render);
            if (had_pass && attachments == last_attachments) {
                ++counts.resumed_after[between];
            }
            had_pass = true;
            last_attachments = attachments;
            open = Kind::Render;
            ++counts.started[std::size_t(Kind::Render)];
            break;
        case Event::EndRendering:
            open = Kind::None;
            between = 0;
            break;
        case Event::Compute:
            Use(Kind::Compute, Ender::End, counts);
            between |= BetweenCompute;
            break;
        case Event::Copy:
            Use(Kind::Copy, Ender::Copy, counts);
            between |= BetweenCopy;
            break;
        case Event::Other:
            Close(counts, Ender::Other);
            ++counts.started[std::size_t(Kind::Other)];
            between |= BetweenOther;
            break;
        case Event::Barrier:
            if (open != Kind::Render) {
                Close(counts, Ender::Barrier);
                between |= BetweenBarrier;
            }
            break;
        case Event::End:
            Close(counts, Ender::End);
            had_pass = false;
            between = 0;
            break;
        }
    }

private:
    void Use(Kind kind, Ender ender, Counts& counts) {
        if (open == kind) {
            return;
        }
        Close(counts, ender);
        open = kind;
        ++counts.started[std::size_t(kind)];
    }

    void Close(Counts& counts, Ender ender) {
        if (open == Kind::Compute) {
            ++counts.compute_ended_by[std::size_t(ender)];
        }
        open = Kind::None;
    }

    Kind open = Kind::None;
    bool had_pass = false;
    std::uint8_t between = 0;
    std::uint64_t last_attachments = 0;
};

/// Counts the commands of every command buffer from here on, into Gow3Stats (gow3_toggles.h):
/// call once, after the device's functions were loaded into the default dispatcher.
void Install();

} // namespace Vulkan::EncoderStats
