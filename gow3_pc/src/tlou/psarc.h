/* Reads one file out of an archive of the player's own game (.psarc). C++17: the PS3 package maker uses it too, and each
 * program brings its own zlib. */
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tlou {

class Psarc {
public:
    /* Unpacks a zlib stream into exactly the size `plain` has; false: it is broken. */
    using Unzip = bool (*)(const std::string &packed, std::string &plain);
    Psarc(const std::filesystem::path &path, Unzip unzip) : unzip_(unzip), file_(path, std::ios::binary) {
        const std::string head = bytes(0, 32);
        if (head.size() != 32 || head.compare(0, 4, "PSAR")) return;
        const uint64_t contents = number(head, 12, 4), entry = number(head, 16, 4), count = number(head, 20, 4);
        block_ = number(head, 24, 4);
        if (contents > 64 << 20 || entry != kEntry || !block_ || block_ > 16 << 20 || 32 + count * kEntry > contents) return;
        const std::string table = bytes(32, contents - 32);
        if (table.size() != contents - 32) return;
        const int width = block_ <= 1 << 16 ? 2 : block_ <= 1 << 24 ? 3 : 4;
        for (uint64_t at = count * kEntry; at + width <= table.size(); at += width) blocks_.push_back(number(table, at, width));
        for (uint64_t i = 0; i < count; ++i)
            entries_.push_back({table.substr(i * kEntry, 16), number(table, i * kEntry + 16, 4), number(table, i * kEntry + 20, 5), number(table, i * kEntry + 25, 5)});
    }
    /* The file with this name; nothing if the archive has no such file or cannot be read. */
    std::optional<std::string> read(std::string_view name) {
        /* Every file carries the MD5 of its name. The list of names can be in another order (The Last of Us' update). */
        const std::string digest = md5(name);
        for (size_t i = 1; i < entries_.size(); ++i)
            if (entries_[i].name == digest) return at(i);
        const auto names = at(0); /* no such MD5: the first file is the list of the others' names */
        if (!names) return std::nullopt;
        size_t index = 1;
        for (std::string_view left = *names; !left.empty(); ++index) {
            const size_t end = std::min(left.find_first_of(std::string_view("\0\n", 2)), left.size());
            if (left.substr(0, end) == name) return at(index);
            left.remove_prefix(std::min(end + 1, left.size()));
        }
        return std::nullopt;
    }

private:
    static constexpr uint64_t kEntry = 30, kLargest = 64 << 20;
    struct Entry { std::string name; uint64_t block, size, offset; };

    static std::string md5(std::string_view text) {
        static constexpr int kTurns[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
        std::string data(text);
        data += '\x80';
        data.resize((data.size() + 8 + 63) / 64 * 64 - 8);
        for (int i = 0; i < 8; ++i) data += static_cast<char>(static_cast<uint64_t>(text.size()) * 8 >> 8 * i);
        std::array<uint32_t, 4> sum{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
        for (size_t block = 0; block < data.size(); block += 64) {
            auto [a, b, c, d] = sum;
            for (uint32_t i = 0; i < 64; ++i) {
                const uint32_t round = i / 16;
                const uint32_t mixed = round == 0 ? (b & c) | (~b & d) : round == 1 ? (d & b) | (~d & c)
                                       : round == 2 ? b ^ c ^ d : c ^ (b | ~d);
                const uint32_t word = (round == 0 ? i : round == 1 ? 5 * i + 1 : round == 2 ? 3 * i + 5 : 7 * i) % 16;
                uint32_t value = a + mixed + static_cast<uint32_t>(std::floor(std::fabs(std::sin(i + 1.0)) * 4294967296.0));
                for (int k = 0; k < 4; ++k)
                    value += static_cast<uint32_t>(static_cast<unsigned char>(data[block + word * 4 + k])) << 8 * k;
                const int turn = kTurns[round][i % 4];
                a = d, d = c, c = b, b += value << turn | value >> (32 - turn);
            }
            sum[0] += a, sum[1] += b, sum[2] += c, sum[3] += d;
        }
        std::string out;
        for (const uint32_t part : sum)
            for (int k = 0; k < 4; ++k) out += static_cast<char>(part >> 8 * k);
        return out;
    }

    static uint64_t number(std::string_view from, uint64_t at, int size) {
        uint64_t value = 0;
        for (const char c : from.substr(at, size)) value = value << 8 | static_cast<unsigned char>(c);
        return value;
    }
    std::string bytes(uint64_t at, uint64_t size) {
        std::string data(size, '\0');
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(at));
        file_.read(data.data(), static_cast<std::streamsize>(size));
        data.resize(static_cast<size_t>(file_.gcount()));
        return data;
    }
    std::optional<std::string> at(size_t index) {
        if (index >= entries_.size() || entries_[index].size > kLargest) return std::nullopt;
        auto [name, block, size, offset] = entries_[index];
        std::string all;
        while (all.size() < size) {
            if (block >= blocks_.size()) return std::nullopt;
            const uint64_t plain = std::min(block_, size - all.size()), stored = blocks_[block] ? blocks_[block] : plain;
            const std::string part = bytes(offset, stored);
            offset += stored, ++block;
            if (part.size() == plain) { all += part; continue; } /* a block that did not get smaller is stored as it is */
            std::string room(plain, '\0');
            if (!unzip_(part, room)) return std::nullopt;
            all += room;
        }
        return all;
    }

    Unzip unzip_;
    std::ifstream file_;
    uint64_t block_ = 0;
    std::vector<uint64_t> blocks_;
    std::vector<Entry> entries_;
};

}  // namespace tlou
