// Uncharted 3 1.02, 20 Nov 2026: skeleton retargets use their multiplayer settings while a net game runs, as on PS3.
//
// Each entry of the skeleton retarget list (dc1 skel-retargets) carries three switches: the one in use, single player and
// multiplayer. The PS3 game copies the multiplayer switch into the one in use for every entry when a multiplayer or
// co-op game starts, and the single-player switch back when the campaign starts. The PS4 game was released without
// multiplayer and never makes the switch, so co-op ran with the campaign's retargets; the one from Cutter's skeleton to
// the MP Drake body (cutter-base -> proto, entry 8: campaign 1, multiplayer 0) then leaves the rescued Drake of the co-op
// Monastery in his bind pose.
//
// The game keeps the list's entries in its retarget table (image 0x1c09d00, 0x28 bytes per entry, the first word a
// pointer to the list entry: +0 in use, +4 single player, +8 multiplayer, +0xc / +0x10 the two skeleton names; count at
// 0x1c0a480). A small thread looks at the net-game byte (image 0x17d5c61) every 20 ms. When a net game starts, every
// entry's switch in use takes its multiplayer value; when it ends, the values the game had before are put back, so the
// campaign stays exactly as the PS4 game has it.
//
// 11 Dec 2026: the switch is also kept while the net game runs. The game itself only ever writes 0 into the switch in
// use (image 0xfaccd0, for the retargets onto a character's skeleton; the list's symbol 0xfe014fd2 is read only by the
// loader 0xdcb5ae); a non-zero value where the multiplayer value is 0 can only be the list's own values coming back,
// which for entry 8 is the campaign value that gives the Monastery T-pose. Such a value is set to the multiplayer value again and printed; a table entry that points to another
// list entry than at the switch (the list loaded again elsewhere) or a new one takes the multiplayer value as at the
// switch; a table with more entries than its 48 is printed once instead of being skipped without a word.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace u3fix {

namespace {

constexpr uint64_t kTable = 0x1c09d00, kCount = 0x1c0a480, kNetGame = 0x17d5c61;

uint32_t read32(const unsigned char *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
void write32(unsigned char *p, uint32_t v) { std::memcpy(p, &v, 4); }

unsigned char *list_entry(unsigned char *image, uint32_t i) {
    unsigned char *e = nullptr;
    std::memcpy(&e, image + kTable + 0x28ull * i, sizeof e);
    return e;
}

// the switch takes the multiplayer value; what it had is kept for the end of the net game
void take_multiplayer(RetargetModeState &s, uint32_t i, unsigned char *e) {
    s.entry[i] = e;
    s.saved[i] = read32(e);
    s.applied[i] = read32(e + 8);
    write32(e, s.applied[i]);
}

void watch(unsigned char *image) {
    RetargetModeState s;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        retarget_mode_look(image, s);
    }
}

}  // namespace

int retarget_mode_look(unsigned char *image, RetargetModeState &s) {
    const uint32_t count = read32(image + kCount);
    if (count == 0) return 0;
    if (count > RetargetModeState::kMaxEntries) {
        if (!s.too_many_told) {
            s.too_many_told = true;
            std::printf("Uncharted 3: the skeleton retarget table holds %u entries, more than its %u: left as it is\n",
                        count, RetargetModeState::kMaxEntries);
            std::fflush(stdout);
        }
        return kRetargetTooMany;
    }
    const bool net = image[kNetGame] != 0;
    if (net != s.multiplayer) {
        uint32_t used = 0;
        if (net) {
            for (uint32_t i = 0; i < count; i++) {
                s.entry[i] = list_entry(image, i);
                if (!s.entry[i]) continue;
                take_multiplayer(s, i, s.entry[i]);
                used += s.applied[i] != 0;
            }
            s.count = count;
        } else {
            for (uint32_t i = 0; i < s.count && i < count; i++) {
                unsigned char *e = list_entry(image, i);
                if (!e) continue;
                // a list loaded again during the net game holds its own values already
                if (e == s.entry[i]) write32(e, s.saved[i]);
                used += read32(e) != 0;
            }
        }
        s.multiplayer = net;
        std::printf("Uncharted 3: skeleton retargets use their %s settings (%u of %u active)\n",
                    net ? "multiplayer" : "original", used, count);
        std::fflush(stdout);
        return kRetargetSwitched;
    }
    if (!net) return 0;

    int what = 0;
    uint32_t again = 0;
    for (uint32_t i = 0; i < count; i++) {
        unsigned char *e = list_entry(image, i);
        if (!e) continue;
        if (i >= s.count || e != s.entry[i]) {
            take_multiplayer(s, i, e);
            again++;
            continue;
        }
        const uint32_t v = read32(e);
        if (v == s.applied[i]) continue;
        if (v == 0) {   // the game's own write (0xfaccd0): kept from now on
            s.applied[i] = 0;
            continue;
        }
        write32(e, s.applied[i]);
        what |= kRetargetPutBack;
        if (++s.put_back <= 16 || s.put_back % 1000 == 0) {
            std::printf("Uncharted 3: skeleton retarget %u (#%08x -> #%08x) had %u again in a net game: multiplayer "
                        "value %u put back (%u so far)\n",
                        i, read32(e + 0xc), read32(e + 0x10), v, s.applied[i], s.put_back);
            std::fflush(stdout);
        }
    }
    s.count = count;
    if (again) {
        std::printf("Uncharted 3: skeleton retarget list loaded again in a net game: %u of %u entries take their "
                    "multiplayer settings again\n",
                    again, count);
        std::fflush(stdout);
        what |= kRetargetListAgain;
    }
    return what;
}

bool install_retarget_mode(unsigned char *image, uint64_t size) {
    if (!image || size <= kCount + 4) return false;
    // only in the build the offsets are for: the retarget list loader, mov edi,0xfe014fd2 at image 0xdcb5ae
    constexpr unsigned char kLoader[] = {0xbf, 0xd2, 0x4f, 0x01, 0xfe, 0xe8};
    if (find_unique(image, size, kLoader, sizeof kLoader) != 0xdcb5ae) return false;
    std::thread(watch, image).detach();
    std::printf("Uncharted 3: skeleton retargets follow the multiplayer settings in net games, as on PS3\n");
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
