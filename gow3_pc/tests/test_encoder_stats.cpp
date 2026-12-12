// The Metal encoders MoltenVK makes of a command buffer's commands, as the performance log counts
// them (video_core/renderer_vulkan/vk_encoder_stats.h): which commands share an encoder, what ends
// a compute encoder, and what lay between a render pass and the next one on the same attachments.

#include <cassert>
#include <cstdint>
#include <cstdio>

#include "video_core/renderer_vulkan/vk_encoder_stats.h"

namespace {

using namespace Vulkan::EncoderStats;

std::uint64_t Started(const Counts& counts, Kind kind) {
    return counts.started[std::size_t(kind)];
}

std::uint64_t EndedBy(const Counts& counts, Ender ender) {
    return counts.compute_ended_by[std::size_t(ender)];
}

// Dispatches with nothing between them are one compute encoder.
void DispatchesShareAnEncoder() {
    Model model;
    Counts counts;
    for (int i = 0; i < 5; ++i) {
        model.On(Event::Compute, counts);
    }
    model.On(Event::End, counts);
    assert(Started(counts, Kind::Compute) == 1);
    assert(EndedBy(counts, Ender::End) == 1);
    assert(EndedBy(counts, Ender::Barrier) == 0);
}

// A barrier between two dispatches ends the encoder: the second dispatch starts another.
void BarrierEndsTheComputeEncoder() {
    Model model;
    Counts counts;
    model.On(Event::Compute, counts);
    model.On(Event::Barrier, counts);
    model.On(Event::Compute, counts);
    model.On(Event::Barrier, counts); // nothing open after it either
    model.On(Event::Barrier, counts);
    model.On(Event::End, counts);
    assert(Started(counts, Kind::Compute) == 2);
    assert(EndedBy(counts, Ender::Barrier) == 2);
    assert(EndedBy(counts, Ender::End) == 0);
}

// A copy between two dispatches uses the copy encoder; copies share one.
void CopiesSwitchEncoders() {
    Model model;
    Counts counts;
    model.On(Event::Compute, counts);
    model.On(Event::Copy, counts);
    model.On(Event::Copy, counts);
    model.On(Event::Compute, counts);
    model.On(Event::BeginRendering, counts, 7);
    model.On(Event::EndRendering, counts);
    model.On(Event::End, counts);
    assert(Started(counts, Kind::Compute) == 2);
    assert(Started(counts, Kind::Copy) == 1);
    assert(Started(counts, Kind::Render) == 1);
    assert(EndedBy(counts, Ender::Copy) == 1);
    assert(EndedBy(counts, Ender::Render) == 1);
}

// Image blits, resolves and clears end the open encoder and use one of their own each.
void OtherCommandsUseTheirOwnEncoder() {
    Model model;
    Counts counts;
    model.On(Event::Compute, counts);
    model.On(Event::Other, counts);
    model.On(Event::Other, counts);
    model.On(Event::Compute, counts);
    model.On(Event::End, counts);
    assert(Started(counts, Kind::Other) == 2);
    assert(Started(counts, Kind::Compute) == 2);
    assert(EndedBy(counts, Ender::Other) == 1);
    assert(EndedBy(counts, Ender::End) == 1);
}

// A barrier inside a render pass ends nothing; outside, it is what lay between two passes.
void PassesOnTheSameAttachments() {
    Model model;
    Counts counts;
    model.On(Event::BeginRendering, counts, 1);
    model.On(Event::Barrier, counts); // inside the pass
    model.On(Event::EndRendering, counts);
    model.On(Event::Barrier, counts);
    model.On(Event::BeginRendering, counts, 1); // the same attachments after a barrier
    model.On(Event::EndRendering, counts);
    model.On(Event::BeginRendering, counts, 1); // and with nothing between
    model.On(Event::EndRendering, counts);
    model.On(Event::Compute, counts);
    model.On(Event::Copy, counts);
    model.On(Event::BeginRendering, counts, 1); // after a dispatch and a copy
    model.On(Event::EndRendering, counts);
    model.On(Event::Barrier, counts);
    model.On(Event::BeginRendering, counts, 2); // other attachments: not counted
    model.On(Event::EndRendering, counts);
    model.On(Event::End, counts);
    assert(Started(counts, Kind::Render) == 5);
    assert(counts.resumed_after[BetweenBarrier] == 1);
    assert(counts.resumed_after[0] == 1);
    assert(counts.resumed_after[BetweenCompute | BetweenCopy] == 1);
    std::uint64_t all = 0;
    for (const std::uint64_t count : counts.resumed_after) {
        all += count;
    }
    assert(all == 3);
}

// A new command buffer starts with no encoder and no pass before it.
void CommandBuffersStartClean() {
    Model model;
    Counts counts;
    model.On(Event::BeginRendering, counts, 1);
    model.On(Event::EndRendering, counts);
    model.On(Event::End, counts);
    model.On(Event::BeginRendering, counts, 1);
    model.On(Event::EndRendering, counts);
    model.On(Event::End, counts);
    assert(Started(counts, Kind::Render) == 2);
    for (const std::uint64_t count : counts.resumed_after) {
        assert(count == 0);
    }
}

} // namespace

int main() {
    DispatchesShareAnEncoder();
    BarrierEndsTheComputeEncoder();
    CopiesSwitchEncoders();
    OtherCommandsUseTheirOwnEncoder();
    PassesOnTheSameAttachments();
    CommandBuffersStartClean();
    std::puts("encoder stats: ok");
    return 0;
}
