/* Reads one file out of an archive of the player's own game (.psarc). C++17: the PS3 package maker uses it too, and each
 * program brings its own zlib. */
#pragma once
#include <algorithm>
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
            entries_.push_back({number(table, i * kEntry + 16, 4), number(table, i * kEntry + 20, 5), number(table, i * kEntry + 25, 5)});
    }
    /* The file with this name; nothing if the archive has no such file or cannot be read. */
    std::optional<std::string> read(std::string_view name) {
        const auto names = at(0); /* the first file is the list of the others' names */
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
    struct Entry { uint64_t block, size, offset; };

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
        auto [block, size, offset] = entries_[index];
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
