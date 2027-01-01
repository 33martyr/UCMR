/* The Last of Us Remastered: changes to its code in memory, found by their bytes (versions 1.00 and 1.11 differ only in
 * where they are). Installed instead of the Uncharted fixes, before the image gets its protection. */
#include "runtime.h"
#include "runtime_tlou_settings.h"
#include "tlou/online.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <string_view>

extern "C" int runtime_is_tlou(void) {
    static const bool is = [] {
        const char *game = std::getenv("UNCHARTED_GAME");
        return game && !std::strcmp(game, "tlou");
    }();
    return is;
}

namespace {

/* The only place these bytes are at, or null. */
unsigned char *find_only(unsigned char *begin, unsigned char *end, std::string_view bytes) {
    const auto *first = reinterpret_cast<const unsigned char *>(bytes.data());
    const std::boyer_moore_searcher searcher(first, first + bytes.size());
    unsigned char *at = std::search(begin, end, searcher);
    return at != end && std::search(at + 1, end, searcher) == end ? at : nullptr;
}

/* The game halts when a frame takes the GPU over 2 seconds (WaitOnContextDone). A PC compiles an area's new shaders in
 * the middle of a frame, which can take longer the first time, so the limit becomes 20 seconds: the comparison reads
 * another number of the image. A GPU that really hangs still ends in the game's halt. */
const char *longer_frame_limit(unsigned char *image, uint64_t size) {
    /* vaddss xmm0,xmm1,xmm0 (the elapsed time); vucomiss xmm0,[2.0]; ja */
    constexpr std::string_view kBefore("\xC5\xF2\x58\xC0\xC5\xF8\x2E\x05", 8);
    constexpr std::string_view kMessage("A frame did not complete in %.2f seconds.");
    unsigned char *const end = image + size;
    const unsigned char *message = find_only(image, end, kMessage);
    if (!message) return "message not found";
    const std::boyer_moore_searcher searcher(kBefore.begin(), kBefore.end());
    unsigned char *found = nullptr;
    for (char *from = reinterpret_cast<char *>(image), *to = reinterpret_cast<char *>(end);;) {
        from = std::search(from, to, searcher);
        if (to - from < 18) break;
        auto *operand = reinterpret_cast<unsigned char *>(from) + kBefore.size();
        ++from;
        int32_t distance;
        std::memcpy(&distance, operand, 4);
        const int64_t constant = operand + 4 + distance - image;
        float limit = 0;
        if (constant >= 0 && constant + 4 <= static_cast<int64_t>(size)) std::memcpy(&limit, image + constant, 4);
        if (limit != 2.0f || operand[4] != 0x77 || end - operand < 256) continue;
        bool halts = false; /* the message is printed a little further on: lea rdi,[message] */
        for (const unsigned char *code = operand; code < operand + 249 && !halts; ++code)
            if (code[0] == 0x48 && code[1] == 0x8D && code[2] == 0x3D) {
                std::memcpy(&distance, code + 3, 4);
                halts = code + 7 + distance == message;
            }
        if (!halts) continue;
        if (found) return "comparison found twice";
        found = operand;
    }
    if (!found) return "comparison not found";
    constexpr float kLimit = 20.0f;
    for (unsigned char *at = image; at + 4 <= found; at += 4) /* the code itself, which never changes */
        if (!std::memcmp(at, &kLimit, 4)) {
            const auto distance = static_cast<int32_t>(at - (found + 4));
            std::memcpy(found, &distance, 4);
            return nullptr;
        }
    return "no 20.0 in the image";
}

/* The engine's six job workers spin while they have nothing to do, as in the Uncharted games: about five of the
 * processor's cores all the time, in menus too. Its job manager has a sleep mode the game leaves off (a flag read in
 * three places): after 1000 spins a worker waits until a job is submitted or 10 ms pass. Here the flag reads as on,
 * and the wait is 1 ms at most, for work that gets ready without being submitted. The same change as the launcher's
 * for Uncharted (patch_tables.cpp job_sleep); its setting "Waiting game threads: Spin" leaves the game as it was. */
const char *idle_workers_sleep(unsigned char *image, uint64_t size) {
    const char *const setting = std::getenv("UNCHARTED_JOB_SLEEP");
    if (setting && !std::strcmp(setting, "0")) return "off";
    unsigned char *const end = image + size;
    /* the worker's loop (1.11: the flag is the upper byte of a word it loaded; 1.00): the jump past its endless spin */
    unsigned char *loop = find_only(image, end, std::string_view("\x3D\x00\x01\x00\x00\x73\x04\xF3\x90", 9));
    if (loop) loop += 5;
    else if ((loop = find_only(image, end, std::string_view("\x80\x7F\x59\x00\x75\x04\xF3\x90", 8)))) loop += 4;
    /* before the wait: a jump over it when the flag is off, and the wait's limit in milliseconds (1.11 and 1.00) */
    unsigned char *wait = find_only(image, end, std::string_view("\x80\x78\x59\x00\x74\x1B\x48\x89\xC7\x48\x83", 11));
    if (!wait) wait = find_only(image, end, std::string_view("\x80\x78\x59\x00\x74\x22\x48\x89\xC7\x48\x83", 11));
    unsigned char *const limit = wait && end - wait > 40 ? find_only(wait, wait + 40, std::string_view("\xBA\x0A\x00\x00\x00", 5)) : nullptr;
    /* submitting a job: a jump over waking the workers */
    unsigned char *const submit = find_only(image, end, std::string_view("\x80\x7F\x59\x00\x74\x2D\x48\x83\xC7\x60\xBE", 11));
    if (!loop || !limit || !submit) return "not found";
    loop[0] = 0xEB;
    wait[4] = wait[5] = submit[4] = submit[5] = 0x90;
    limit[1] = 1;
    return nullptr;
}

/* Going online, the game downloads patches of its maps and newer menu texts from its maker's server, which is gone. A
 * switch in the game leaves them out and uses what the disc (or the update) has: those branches are always taken. */
const char *no_downloads(unsigned char *image, uint64_t size) {
    constexpr std::string_view kSwitch("\x3D\x2E\0\0\0", 5);        /* the end of: cmp byte [register+2E3Dh],0; then je */
    constexpr std::string_view kPatches("\xBF\x9F\xF1\x45\x4E", 5); /* or the list of patches: mov edi,4E45F19Fh */
    constexpr std::string_view kTexts("\x49\x8D\x88\x18\x05", 5);   /* or the download folder: lea rcx,[r8+518h] */
    auto *const text = reinterpret_cast<char *>(image);
    const std::boyer_moore_searcher searcher(kSwitch.begin(), kSwitch.end());
    bool patches = false, texts = false;
    for (char *from = text + 2, *to = text + size; (from = std::search(from, to, searcher)) != to; ++from) {
        char *const jump = from + kSwitch.size();
        if (from[-2] != '\x80' || to - jump < 40) continue;
        const std::string_view next(jump, 36), at = next.substr(6, 5);
        bool *const found = at == kPatches ? &patches : at == kTexts ? &texts : nullptr;
        if (!found) continue;
        if (jump[0] == '\x74') jump[0] = '\xEB';
        else if (jump[0] == '\x0F' && jump[1] == '\x84') jump[0] = '\x90', jump[1] = '\xE9';
        else continue;
        *found = true;
    }
    return !patches ? "patches not found" : !texts ? "texts not found" : nullptr;
}

/* Factions in version 1.11 opens only when the free map download is installed. The game's own way past that question
 * (the one of Left Behind sold on its own) is always taken. Nothing tells the game that the maps are there: what it
 * offers and tells other players stays true. Version 1.00 does not ask. */
const char *no_map_download(unsigned char *image, uint64_t size) {
    /* test byte [rax+1CCh],8; jne past it; mov edi,(the list of downloads) */
    constexpr std::string_view kQuestion("\xF6\x80\xCC\x01\0\0\x08\x75\x56\xBF\x15\x19\x5E\x83", 14);
    unsigned char *const found = find_only(image, image + size, kQuestion);
    if (!found) return "not asked for";
    found[7] = 0xEB;
    return nullptr;
}

/* ---- crossplay: version 1.11 talks to version 1.11 on a PS3 ----
 * Both number their messages between players alike, except that the PS4 game has one more, at 57h: a group of up to 16
 * changes that a PS3 only knows one by one. Here the group goes out one by one and the messages after it are sent and
 * read with the PS3's numbers. Two PS4 games with this change understand each other the same way. */
constexpr uint8_t kGroup = 0x57;
struct Change { /* one entry of the group */
    uint8_t kind;
    uint32_t values[3];
};
using SendChange = void(ABI *)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
using QueueMessage = int64_t(ABI *)(void *, unsigned char *, uint32_t);
SendChange send_change;
QueueMessage queue_message;
thread_local const Change *change_sent;

ABI void send_changes(int32_t count, const Change *const *changes, uint32_t to) {
    for (int32_t i = 0; i < count; ++i) {
        change_sent = changes[i];
        const uint32_t *values = change_sent->values;
        send_change(0, values[0], values[1], values[2], to);
    }
    change_sent = nullptr;
}
/* The game's own sender of a single change always makes it kind 2; ours keep their kind. */
ABI int64_t queue_change(void *players, unsigned char *message, uint32_t to) {
    if (change_sent) message[0x14] = change_sent->kind;
    return queue_message(players, message, to);
}

unsigned char *call_target(unsigned char *call) {
    int32_t distance;
    std::memcpy(&distance, call + 1, 4);
    return call + 5 + distance;
}
void set_call_target(unsigned char *call, const unsigned char *target) {
    const auto distance = static_cast<int32_t>(target - (call + 5));
    std::memcpy(call + 1, &distance, 4);
}
template <class Function> unsigned char *put_jump(unsigned char *at, Function *function) { /* mov rax,function; jmp rax */
    const auto address = reinterpret_cast<uint64_t>(function);
    std::memcpy(at, "\x48\xB8", 2);
    std::memcpy(at + 2, &address, 8);
    std::memcpy(at + 10, "\xFF\xE0", 2);
    return at + 12;
}

const char *speak_with_ps3(unsigned char *image, uint64_t size) {
    unsigned char *const end = image + size;
    /* a new message's fields: number, 0, 1 ... */
    constexpr std::string_view kNewChange("\xC6\x43\x08\x56\xC6\x43\x0A\x01\xC6\x43\x0B\x01\xC6\x43\x0C\x01\xC6\x43\x0D\x00", 20);
    constexpr std::string_view kSetKind("\xC6\x43\x14\x02\xE8", 5);
    constexpr std::string_view kNewGroup("\xC6\x43\x08\x57\xC6\x43\x0A\x01\xC6\x43\x0B\x00\xC6\x43\x0C\x01\xC6\x43\x0D\x00\x48\x83\xC1\x10\x45\x85\xE4", 27); /* then add rcx,10h; test r12d,r12d */
    constexpr std::string_view kStart("\x55\x48\x89\xE5\x41\x57\x41\x56", 8); /* of a function */
    /* a number read from a player: cmp edi,77h; ja; lea rax,[table]; movsxd rcx,[rax+rdi*4]; add rcx,rax; jmp rcx */
    constexpr std::string_view kNumbers("\x83\xFF\x77\x77\x58\x48\x8D\x05", 8), kUseNumber("\x48\x63\x0C\xB8\x48\x01\xC1\xFF\xE1", 9);
    constexpr std::string_view kWriteNumber("\x4C\x89\xF7\x0F\xB6\x70\x08\xE8", 8); /* mov rdi,r14; movzx esi,[rax+8]; call */

    const auto start_before = [&](unsigned char *at) -> unsigned char * {
        for (unsigned char *from = at; from > image && at - from < 0x80; --from)
            if (!std::memcmp(from, kStart.data(), kStart.size())) return from;
        return nullptr;
    };
    unsigned char *const change = find_only(image, end, kNewChange), *const group = find_only(image, end, kNewGroup);
    unsigned char *const numbers = find_only(image, end, kNumbers);
    if (!change || !group || !numbers) return "not this version";
    unsigned char *const change_start = start_before(change), *const group_start = start_before(group);
    unsigned char *const kind = find_only(change, change + 0x40, kSetKind);
    if (!change_start || !group_start || !kind || std::memcmp(numbers + 12, kUseNumber.data(), kUseNumber.size())) return "another shape";
    unsigned char *writes[4] = {};
    size_t count = 0;
    const std::boyer_moore_searcher searcher(kWriteNumber.begin(), kWriteNumber.end());
    for (char *from = reinterpret_cast<char *>(image), *to = reinterpret_cast<char *>(end); (from = std::search(from, to, searcher)) != to; ++from) {
        unsigned char *const call = reinterpret_cast<unsigned char *>(from) + kWriteNumber.size() - 1;
        if (count == std::size(writes) || (count && call_target(call) != call_target(writes[0]))) return "other writers";
        writes[count++] = call;
    }
    int32_t distance;
    std::memcpy(&distance, numbers + 8, 4);
    unsigned char *const table = numbers + 12 + distance;
    if (count != std::size(writes) || table < image || table + 4 * 0x78 > end) return "writers or table not found";

    send_change = reinterpret_cast<SendChange>(change_start);
    queue_message = reinterpret_cast<QueueMessage>(call_target(kind + 4));
    /* the group's sender is replaced, and the rest of its room holds two small steps */
    unsigned char *room = put_jump(group_start, send_changes);
    set_call_target(kind + 4, room);
    room = put_jump(room, queue_change);
    unsigned char *const write_number = room, *const write = call_target(writes[0]);
    std::memcpy(room, "\x83\xFE\x57\x76\x02\xFF\xCE\xE9", 8); /* cmp esi,57h; jbe +2; dec esi; jmp write */
    set_call_target(room + 7, write);
    for (unsigned char *call : writes) set_call_target(call, write_number);
    std::memmove(table + 4 * kGroup, table + 4 * (kGroup + 1), 4 * (0x77 - kGroup));
    return nullptr;
}

}  // namespace

void runtime_tlou_install(unsigned char *image, uint64_t size) {
    runtime_tlou_online_install(image, size);
    const char *why = longer_frame_limit(image, size);
    std::printf("The Last of Us: a frame may take 20 seconds: %s\n", why ? why : "on");
    why = idle_workers_sleep(image, size);
    std::printf("The Last of Us: idle job workers sleep: %s\n", why ? why : "on");
    runtime_tlou_settings_install(image, size);
    if (!tlou::online_enabled()) return;
    why = no_downloads(image, size);
    std::printf("The Last of Us: no downloads from its old server: %s\n", why ? why : "on");
    why = no_map_download(image, size);
    std::printf("The Last of Us: Factions without the free map download: %s\n", why ? why : "on");
    why = speak_with_ps3(image, size);
    tlou::crossplay = !why;
    std::printf("The Last of Us: crossplay with PS3: %s\n", why ? why : "on");
}
