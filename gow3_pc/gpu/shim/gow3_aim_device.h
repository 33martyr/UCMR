#pragma once
// Which local player aims with the mouse and keyboard, for the aim-assist rule (src/u3fix/aim_assist.cpp): aim assist
// is the game's own with a controller and off with the mouse and keyboard. The window thread writes it
// (gow3_mouse.cpp: mouse or keyboard use while the mouse is captured sets player one's byte, a controller button or a
// stick pushed past a quarter clears it; a split-screen guest who owns the mouse is player two). The game reads the
// bytes from a stub, so they are plain bytes at a fixed address.
// Header only (inline variables): the u3fix tests link it without SDL.

#include <atomic>

namespace Gow3AimDevice {

constexpr unsigned kPlayers = 4;

// one byte per local player: 1 while that player aims with the mouse and keyboard
inline std::atomic<unsigned char> keyboard_mouse[kPlayers]{};
static_assert(sizeof(std::atomic<unsigned char>) == 1, "the stub reads the bytes directly");

inline void Set(unsigned player, bool on) {
    if (player < kPlayers) keyboard_mouse[player].store(on ? 1 : 0, std::memory_order_relaxed);
}

inline bool Get(unsigned player) {
    return player < kPlayers && keyboard_mouse[player].load(std::memory_order_relaxed) != 0;
}

} // namespace Gow3AimDevice
