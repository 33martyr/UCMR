// gow3_split_view.h
#include "gow3_split_view.h"

#include <atomic>
#include <mutex>

namespace {
// the frames named last: a frame is flipped a frame or two after it was named
struct Named {
    long long frame = -1;
    int screen = -1;
};
std::mutex g_lock;
Named g_named[32];
std::atomic<bool> g_active{false};
} // namespace

extern "C" void gow3gpu_split_view(long long frame, int screen) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_named[frame & 31] = {frame, screen == 0 || screen == 1 ? screen : -1};
    g_active.store(screen == 0 || screen == 1, std::memory_order_relaxed);
}

int Gow3SplitView::Of(long long frame) {
    std::lock_guard<std::mutex> guard(g_lock);
    const Named& named = g_named[frame & 31];
    return named.frame == frame ? named.screen : -1;
}

bool Gow3SplitView::Active() {
    return g_active.load(std::memory_order_relaxed);
}
