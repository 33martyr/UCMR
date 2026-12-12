// gow3_split_view.h
#include "gow3_split_view.h"

#include <atomic>
#include <mutex>
#include <vector>

namespace {
// the frames named last: a frame is flipped a frame or two after it was named
struct Named {
    long long frame = -1;
    int screen = -1;
};
std::mutex g_lock;
Named g_named[32];
std::atomic<bool> g_active{false};
// each screen's emblem as told last; number 0: never told
struct Emblem {
    unsigned serial = 0;
    int edge = 0;
    std::vector<unsigned char> rgba;
};
Emblem g_emblem[2];
} // namespace

extern "C" void gow3gpu_split_emblem(int screen, int edge, const unsigned char *rgba) {
    if (screen != 0 && screen != 1) return;
    std::lock_guard<std::mutex> guard(g_lock);
    Emblem& emblem = g_emblem[screen];
    if (edge > 0 && rgba) {
        emblem.edge = edge;
        emblem.rgba.assign(rgba, rgba + static_cast<size_t>(edge) * edge * 4);
    } else {   // none: one clear pixel, so the corner is drawn black
        emblem.edge = 1;
        emblem.rgba.assign(4, 0);
    }
    if (++emblem.serial == 0) emblem.serial = 1;
}

bool Gow3SplitView::EmblemNews(int screen, unsigned* serial, int* edge, std::vector<unsigned char>* rgba) {
    if (screen != 0 && screen != 1) return false;
    std::lock_guard<std::mutex> guard(g_lock);
    const Emblem& emblem = g_emblem[screen];
    if (emblem.serial == *serial) return false;
    *serial = emblem.serial;
    *edge = emblem.edge;
    *rgba = emblem.rgba;
    return true;
}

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
