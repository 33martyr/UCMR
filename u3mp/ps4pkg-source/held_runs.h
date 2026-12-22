// Which stretches of a built file does the player's game hold too? The helper's link.json (u3_helper_build) and the PS4
// executable's link (ps4link) ship only our own bytes; what the game has is copied from the player's own file. The long
// copies are found first by each tool in its own way; this finds the short ones that are left among the inserted bytes
// (the instructions a hook moves out of its way).

#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

const size_t HELD_MIN = 12;       // the shortest stretch looked for; shorter ones are found by chance
const size_t HELD_NON_ZERO = 8;   // so many of its bytes are not 0: padding and small numbers are no game content

struct HeldRun {
    size_t at, len, src;   // file[at, at + len) == game[src, src + len)
};

// The stretches of HELD_MIN bytes or more within the ranges [first, second) of `file` that `game` holds, in order and
// apart from each other. Give it the places where the game's own code is changed, not the helper's compiled code: a
// compiler begins and ends its functions with the same instructions in both.
inline std::vector<HeldRun> held_runs(const std::vector<uint8_t>& game, const std::vector<uint8_t>& file,
                                      const std::vector<std::pair<size_t, size_t>>& ranges) {
    auto key = [](const uint8_t* p) {
        uint64_t k;
        std::memcpy(&k, p, 8);
        return k;
    };
    auto content = [&](size_t from, size_t n) {
        size_t k = 0;
        for (size_t i = 0; i < n; i++) k += file[from + i] != 0;
        return k >= HELD_NON_ZERO;
    };
    struct Best {
        size_t at, end, len = 0, src = 0;
    };
    std::vector<Best> spots;                                // every place a stretch can start at
    std::unordered_map<uint64_t, std::vector<size_t>> by;   // its first 8 bytes -> spots
    std::vector<bool> seen(1 << 16);                        // the first two bytes that occur: skips most of the game quickly
    for (const auto& [from, to] : ranges)
        for (size_t p = from; p + HELD_MIN <= to; p++) {
            if (!content(p, HELD_MIN)) continue;
            by[key(&file[p])].push_back(spots.size());
            spots.push_back({p, to});
            seen[size_t(file[p] | file[p + 1] << 8)] = true;
        }
    for (size_t s = 0; s + HELD_MIN <= game.size(); s++) {
        if (!seen[size_t(game[s] | game[s + 1] << 8)]) continue;
        const auto it = by.find(key(&game[s]));
        if (it == by.end()) continue;
        for (const size_t i : it->second) {
            Best& b = spots[i];
            size_t n = 8;
            while (b.at + n < b.end && s + n < game.size() && file[b.at + n] == game[s + n]) n++;
            if (n >= HELD_MIN && n > b.len) b.len = n, b.src = s;
        }
    }
    std::vector<HeldRun> out;
    size_t free = 0;
    for (const Best& b : spots)
        if (b.len && b.at >= free) out.push_back({b.at, b.len, b.src}), free = b.at + b.len;
    return out;
}
