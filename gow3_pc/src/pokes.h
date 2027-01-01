/* pokes: values the runtime keeps set in guest memory for the whole session (GOW3_POKE, Windows build).
 *
 * The launcher's reward unlocks and extra-quality flags are switches the games keep in their data; the launcher passes
 * their image offsets in GOW3_POKE and the runtime holds them (pokes.cpp). Its cheats, debug mode and game speeds are
 * live switches (GOW3_LIVE_POKE) that the live settings file turns on and off while the game runs. */
#ifndef GOW3_POKES_H
#define GOW3_POKES_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reads GOW3_POKE and, when it names any value, starts the thread that holds them. image: the guest image base. */
void pokes_start(unsigned char *image);

#ifdef __cplusplus
}

#include <string>
#include <vector>

namespace pokes {

struct Poke {
    bool deref = false;     // offset names a pointer; the value lives add bytes past where it points
    std::string row;        // or the value behind this row of the game's debug menus (row_value)
    uint64_t offset = 0;    // image offset
    uint64_t add = 0;
    uint32_t value = 1;
    unsigned width = 1;     // 1 or 4 bytes
    bool has_off = false;   // a live switch's entry gives the value written when it goes off ("=<value>/<off>")
    uint32_t off = 0;
};

// The entries of a GOW3_POKE text, in order (see pokes.cpp for the format).
std::vector<Poke> parse(const char *text);

// Whether the live switch `name` may be held as the settings file `text` asks. The launcher's cheats and game speeds
// ("cheat_<name>", "game_speed_<value>") need the cheat password's key ("cheat_key=" in the file; launcher-qt/native
// cheat_lock.h) in a game started with multiplayer; everything else, and every switch without multiplayer, may.
bool switch_allowed(const std::string &name, const std::string &text, bool multiplayer);

// "@<row>" entries: where the value of the named row is, 0 while unknown (The Last of Us, runtime_tlou_settings.cpp).
extern uintptr_t (*row_value)(const std::string &name);
// Reads this process's own memory; false where it is not mapped.
bool read_memory(uintptr_t address, void *out, size_t size);

}  // namespace pokes
#endif
#endif
