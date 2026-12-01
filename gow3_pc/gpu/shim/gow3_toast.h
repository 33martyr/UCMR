// Notifications at the top right of the game window (src/uncharted_toast.h): the queue behind uncharted_toast. The
// overlay (gow3_overlay.cpp) asks for the toasts to draw each frame; the rules (how long, how many, how long a text)
// live here, apart from ImGui, so tests/test_toast.cpp checks them with its own clock.
#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Gow3Toast {

using Clock = std::chrono::steady_clock;

constexpr float ShowSeconds = 5.0f;  ///< on screen, fade included
constexpr float FadeInSeconds = 0.25f;
constexpr float FadeOutSeconds = 0.6f; ///< the last part of ShowSeconds
constexpr std::size_t MaxShown = 3;  ///< at once; later ones wait for a free place
constexpr std::size_t MaxWaiting = 32; ///< beyond that the oldest waiting one is dropped
constexpr std::size_t MaxBytes = 160; ///< UNCHARTED_TOAST_MAX_BYTES

/// The text as shown: line breaks and tabs become spaces, other control bytes and the spaces at both ends are
/// dropped, cut to MaxBytes at a UTF-8 boundary with "..." at the end when it was longer.
std::string Clean(std::string_view text);

struct Shown {
    std::string text;
    float alpha; ///< 0..1: fade in at the start, fade out at the end
};

/// Thread-safe: Push from any thread, Current from the overlay.
class Queue {
public:
    void Push(std::string_view text);
    /// The toasts on screen at `now`, newest first. Expired ones leave; waiting ones take free places (their time
    /// starts here, so a toast pushed while nothing is drawn is not missed).
    std::vector<Shown> Current(Clock::time_point now);
    /// Something is shown or waiting.
    bool Active();

private:
    struct Item {
        std::string text;
        Clock::time_point shown;
    };
    std::mutex mutex;
    std::deque<Item> shown;   ///< oldest first
    std::deque<std::string> waiting;
};

/// The runtime's queue (uncharted_toast).
Queue& Global();

} // namespace Gow3Toast
