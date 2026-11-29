#pragma once
// The game's "in a net game" byte (multiplayer and co-op), for renderer changes only net games may take: the campaign
// keeps the PS4 look. Uncharted 3 names its flag at start (src/u3fix/hook.cpp, the byte retarget_mode.cpp and
// lut_grading.cpp read); with no flag named (Uncharted 2, the tests) Active() is false.
// Header only (inline variables): the u3fix tests link it without the renderer.

#include <atomic>

namespace Gow3NetGame {

inline std::atomic<const volatile unsigned char*> flag{nullptr};

inline void Watch(const volatile unsigned char* game_flag) {
    flag.store(game_flag, std::memory_order_release);
}

inline bool Active() {
    const volatile unsigned char* f = flag.load(std::memory_order_acquire);
    return f && *f != 0;
}

} // namespace Gow3NetGame
