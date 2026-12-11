// Uncharted 3 1.02, 11 Dec 2026: a script module's memory is reserved for the size its file has now, so a module file the
// multiplayer sync made bigger (the server's net.bin) loads whole in the running game instead of overrunning its block.
//
// The script module loader sets each module load up in one place (0x11fe380, the "Loader::Start" set-up): it reserves
// the larger of two sizes, the load request's (+0x20) and the queued module's (+0x28, which comes from the module list
// dc1/ps4/modules.bin the game read at boot), and takes a block of that size plus its header from the module heap. The
// load (0x11ffd5d) then compares the file's size with that reservation and reads the whole file into the block. After
// the in-game sync of the server's data (runtime_level_sync.cpp) net.bin can be three times the size modules.bin held at
// boot: the game asserted "size exceeds the reserved memory size" and read the file over the end of its block. A
// restart reads the new modules.bin, whose entry is the file's size. Here the set-up's queued size is raised to the
// file's current size before the set-up takes the larger one, which is what that restart gives, for every module load
// after the sync, Play Online and LAN alike. A size the game knew already is never lowered. The file is the one the load
// reads: the queued module's own path (+0x18) when it has one, else "<root>/build/main/dc1/ps4/<name>.bin" with the
// request's name (+0x10) and the root the queued module's flag (+0x2d) picks ([0x1da6958] + 0x408, or + 8 when set).
// A size the request carried (+0x20, kept as the file size the load would read without asking) that is not the file's
// size any more is dropped, so the load asks the file system as it does when there is none.
// Found by the exact bytes at each address (the 1.02 image only); the runtime hands the size of a guest file
// (set_guest_file_size). UNCHARTED_U3_MODULE_SIZE=0 leaves the set-up alone (a restart is then needed after a sync that
// changes a module file).
#include "u3fix.h"
#include "u3fix_hook.h"

#include <climits>
#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

constexpr uint64_t kHook = 0x11fe471;   // movsxd rax,[r15+0x28]; cmp r14,rax; mov rdx,rax (10 bytes)
constexpr unsigned kHookLength = 10;
constexpr uint64_t kRoot = 0x1da6958;   // pointer to the loader's settings: the roots at +0x408 and +0x8
constexpr uint64_t kFormat = 0x14b1077;
constexpr char kFormatText[] = "%s/build/main/dc%u/ps4/%s.bin";
constexpr int64_t kMostBytes = 0x40000000;   // 1 GiB: a size above this is not taken

// the set-up before the hook: request into +0x430, its name (+0x10) into +0x438, the queued module's kind and the
// request's +0x18 kept, then the cached file size +0x420 = the request's size (+0x20) for a fresh object, else 0
constexpr unsigned char kSetUp[] = {
    0x4c, 0x89, 0xa3, 0x30, 0x04, 0x00, 0x00, 0x49, 0x8b, 0x4c, 0x24, 0x10, 0x48, 0x89, 0x8b, 0x38, 0x04, 0x00, 0x00,
    0x45, 0x8b, 0x6f, 0x20, 0x44, 0x89, 0xab, 0x40, 0x04, 0x00, 0x00, 0x41, 0x8b, 0x44, 0x24, 0x18, 0x89, 0x83, 0x98,
    0x04, 0x00, 0x00, 0x83, 0xbb, 0x28, 0x04, 0x00, 0x00, 0x00, 0x4d, 0x8b, 0x74, 0x24, 0x20, 0x4c, 0x89, 0xf0, 0x74,
    0x02, 0x31, 0xc0, 0x4c, 0x8d, 0x83, 0x28, 0x04, 0x00, 0x00, 0x48, 0x89, 0x83, 0x20, 0x04, 0x00, 0x00};
// the hooked size choice: +0x428 = max(request size, queued size); then the queued module's path (+0x18) into +0x10
constexpr unsigned char kChoice[] = {0x49, 0x63, 0x47, 0x28, 0x49, 0x39, 0xc6, 0x48, 0x89, 0xc2, 0x49, 0x0f, 0x47, 0xd6, 0x44,
                                     0x0f, 0x46, 0xf0, 0x44, 0x89, 0xb3, 0x28, 0x04, 0x00, 0x00, 0xc6, 0x83, 0xa2, 0x04, 0x00,
                                     0x00, 0x00, 0x49, 0x8b, 0x77, 0x18, 0x48, 0x8d, 0x7b, 0x10, 0x48, 0x85, 0xf6};
// later in the set-up: the root flag +0x49d = the queued module's +0x2d (queued module kept at [rbp-0x150])
constexpr unsigned char kRootFlag[] = {0x48, 0x8b, 0x8d, 0xb0, 0xfe, 0xff, 0xff, 0x8a, 0x41, 0x2c, 0x88, 0x83, 0x9c, 0x04, 0x00, 0x00,
                                       0xc6, 0x83, 0x9f, 0x04, 0x00, 0x00, 0x00, 0xc6, 0x83, 0xa0, 0x04, 0x00, 0x00, 0x01, 0xc6, 0x83,
                                       0xa1, 0x04, 0x00, 0x00, 0x01, 0x8a, 0x41, 0x2d, 0x88, 0x83, 0x9d, 0x04, 0x00, 0x00};
// the load's path: +0x10 when it has one, else format(root [0x1da6958] + 0x408 (flag 0) or + 8, 1, name +0x438)
constexpr unsigned char kLoadPath[] = {
    0x41, 0x80, 0x7f, 0x10, 0x00, 0x75, 0x26, 0x41, 0x80, 0xbf, 0x9d, 0x04, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x15, 0xeb, 0x6c,
    0xba, 0x00, 0x4d, 0x8b, 0x87, 0x38, 0x04, 0x00, 0x00, 0x75, 0x33, 0x4c, 0x89, 0x64, 0x24, 0x08, 0x48, 0x81, 0xc2, 0x08,
    0x04, 0x00, 0x00, 0xeb, 0x2e, 0x4c, 0x89, 0x64, 0x24, 0x08, 0x49, 0x8d, 0x77, 0x10, 0x48, 0x8d, 0xbc, 0x24, 0x20, 0x02,
    0x00, 0x00, 0xba, 0xff, 0x03, 0x00, 0x00, 0xe8, 0xa1, 0xca, 0x19, 0x00, 0xc6, 0x84, 0x24, 0x1f, 0x06, 0x00, 0x00, 0x00,
    0xeb, 0x24, 0x4c, 0x89, 0x64, 0x24, 0x08, 0x48, 0x83, 0xc2, 0x08, 0x48, 0x8d, 0x35, 0xbe, 0x13, 0x2b, 0x00, 0x48, 0x8d,
    0xbc, 0x24, 0x20, 0x02, 0x00, 0x00, 0xb9, 0x01, 0x00, 0x00, 0x00, 0x31, 0xc0, 0xe8, 0xb3, 0xc3, 0x3a, 0xff};
// the load's check: the reservation +0x428 against the file's size r13
constexpr unsigned char kLoadCheck[] = {0x49, 0x63, 0x97, 0x28, 0x04, 0x00, 0x00, 0x4c, 0x39, 0xea, 0x0f, 0x83, 0xd4, 0x00, 0x00, 0x00};

struct Site {
    uint64_t at;
    const unsigned char *bytes;
    size_t length;
};
const Site kSites[] = {
    {0x11fe427, kSetUp, sizeof kSetUp},
    {kHook, kChoice, sizeof kChoice},
    {0x11fec57, kRootFlag, sizeof kRootFlag},
    {0x11ffc57, kLoadPath, sizeof kLoadPath},
    {0x11ffd5d, kLoadCheck, sizeof kLoadCheck},
    {kFormat, reinterpret_cast<const unsigned char *>(kFormatText), sizeof kFormatText},
};

unsigned char *g_image = nullptr;
GuestFileSize g_file_size = nullptr;
bool g_follow = false;

// a guest string that is there and not empty (the game's own strings: names and paths)
bool text_at(const char *p) { return p && *p; }

}  // namespace

// The hook (rdi = the queued module, rsi = the request, rdx = the module object): the queued size raised to the file's.
// Exposed for the stand-in image test.
extern "C" __attribute__((sysv_abi)) void u3fix_module_size(unsigned char *queued, unsigned char *request, unsigned char *module) {
    if (!g_file_size || !queued || !request || !module) return;
    char path[1100];
    const char *own = *reinterpret_cast<const char *const *>(queued + 0x18);
    const char *name = *reinterpret_cast<const char *const *>(request + 0x10);
    if (text_at(own)) {
        std::snprintf(path, sizeof path, "%s", own);
    } else {
        const unsigned char *settings = g_image ? *reinterpret_cast<const unsigned char *const *>(g_image + kRoot) : nullptr;
        if (!settings || !text_at(name)) return;
        const char *root = reinterpret_cast<const char *>(settings + (queued[0x2d] ? 0x8 : 0x408));
        if (std::snprintf(path, sizeof path, kFormatText, root, 1u, name) >= static_cast<int>(sizeof path)) return;
    }
    const int64_t now = g_file_size(path);
    if (now <= 0 || now > kMostBytes) return;
    // a cached file size that is not the file's any more: the load asks the file system instead
    uint64_t &cached = *reinterpret_cast<uint64_t *>(module + 0x420);
    if (cached != 0 && cached != static_cast<uint64_t>(now)) cached = 0;
    int32_t &queued_size = *reinterpret_cast<int32_t *>(queued + 0x28);
    const int64_t request_size = *reinterpret_cast<const int64_t *>(request + 0x20);
    if (now <= queued_size || now <= request_size) return;
    std::printf("Uncharted 3: script module %s: its file is %lld bytes, the game had reserved %d: the reservation follows the "
                "file\n",
                path, static_cast<long long>(now), queued_size > request_size ? queued_size : static_cast<int32_t>(request_size));
    std::fflush(stdout);
    queued_size = static_cast<int32_t>(now);
}

bool install_module_size(unsigned char *image, uint64_t size) {
    g_follow = false;
    g_image = nullptr;
    if (!image) return false;
    unsigned same = 0;
    bool all = true;
    for (const Site &s : kSites) {
        if (s.at + s.length <= size && std::memcmp(image + s.at, s.bytes, s.length) == 0) ++same;
        else all = false;
    }
    if (!same) return false;   // another game's image
    if (!all) {
        bytes_differ("script module reservations");
        return false;
    }
    if (switched_off("UNCHARTED_U3_MODULE_SIZE")) return false;
    g_image = image;
    const unsigned char *stub = call_stub(image, size, {0x4c, 0x89, 0xff, 0x4c, 0x89, 0xe6, 0x48, 0x89, 0xda},   // rdi=r15 rsi=r12 rdx=rbx
                                          reinterpret_cast<uint64_t>(&u3fix_module_size), kChoice, kHookLength, kHook + kHookLength);
    if (!stub || !jump_to(image, kHook, kHookLength, stub)) {
        g_image = nullptr;
        return false;
    }
    g_follow = true;
    std::printf("Uncharted 3: script modules reserve the size their file has now (set-up %#llx): a module the multiplayer "
                "sync makes bigger loads whole\n",
                static_cast<unsigned long long>(kHook));
    std::fflush(stdout);
    return true;
}

void set_guest_file_size(GuestFileSize size) { g_file_size = size; }
bool module_sizes_follow_files() { return g_follow; }

void module_size_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length)) {
    for (const Site &s : kSites) each(s.at, s.bytes, s.length);
}

}  // namespace u3fix
