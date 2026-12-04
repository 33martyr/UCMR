// gow3: a fence written once several things it waits for are done, each reported from its own
// thread (RunEventWriteEop: the readback it follows lands, and the guest memory copies queued
// before it are done). Whichever part finishes last writes the fence.
//
// Fences stay in order when every part of a kind completes in order on its own queue (the
// readback landings in order, the recording thread's signals in order): a later fence's last
// part comes after the same kind of part of every earlier fence, and the earlier fence was
// written by the time its own last part returned (tests/test_fence_parts.cpp).
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <utility>

namespace AmdGpu {

/// A callable to run once per part; the call that completes the last of `parts` runs `signal`.
template <class Signal>
std::function<void()> FenceAfterParts(int parts, Signal signal) {
    auto left = std::make_shared<std::atomic<int>>(parts);
    return [left, signal = std::move(signal)] {
        if (left->fetch_sub(1, std::memory_order_acq_rel) == 1) {
            signal();
        }
    };
}

} // namespace AmdGpu
