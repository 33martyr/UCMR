/* Voice chat of The Last of Us as the game sends it: one stream of bytes per player, cut into messages wherever it likes,
 * and a lost message leaves a hole. Each 20 ms piece (an Opus packet) therefore starts with a mark, its size, its number
 * and two check bytes, so the reader finds the next good piece after a hole. */
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace tlou {

class VoiceStream {
public:
    static constexpr size_t kHeader = 6, kLargest = 0x300; /* what the game keeps for one player */

    static void write(std::string &stream, uint16_t number, std::string_view packet) {
        if (packet.empty() || packet.size() > 255) return;
        const std::string head{kMark, static_cast<char>(packet.size()), static_cast<char>(number), static_cast<char>(number >> 8)};
        stream += head;
        stream += check(head, packet);
        stream += packet;
    }
    /* Adds bytes from the network and calls use(number, packet) for each whole piece. */
    template <class Use> void read(std::string_view bytes, Use use) {
        bytes_ += bytes;
        size_t at = 0;
        while ((at = bytes_.find(kMark, at)) != bytes_.npos && bytes_.size() - at >= kHeader) {
            const std::string_view head(bytes_.data() + at, 4);
            const size_t size = static_cast<uint8_t>(head[1]);
            if (size && bytes_.size() - at < kHeader + size) break; /* the rest comes with the next message */
            const std::string_view packet = std::string_view(bytes_).substr(at + kHeader, size);
            if (!size || std::string_view(bytes_).substr(at + 4, 2) != check(head, packet)) { ++at; continue; }
            use(static_cast<uint16_t>(static_cast<uint8_t>(head[2]) | static_cast<uint8_t>(head[3]) << 8), packet);
            at += kHeader + size;
        }
        bytes_.erase(0, std::min(at, bytes_.size()));
    }

private:
    static constexpr char kMark = '\xD6';
    static std::string check(std::string_view head, std::string_view packet) {
        uint32_t sum = 0x5A;
        for (const std::string_view part : {head, packet})
            for (const char c : part) sum = sum * 31 + static_cast<uint8_t>(c);
        sum ^= sum >> 16;
        return {static_cast<char>(sum), static_cast<char>(sum >> 8)};
    }
    std::string bytes_;
};

}  // namespace tlou
