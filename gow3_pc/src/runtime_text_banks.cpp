// Uncharted 3 1.02 and Uncharted 2, 11 Dec 2026: a text bank the multiplayer sync changed (build/main/text1/ps4/
// <n>.networking, the server's networking text: Lab map names, playlists) is loaded again in the running game, as PS3
// reads the server's text once it is online, instead of asking for a restart.
//
// Both games keep three text databases (their language switch loads all three for the new language). A database holds
// one bank: its extension (char * at +0x20: "networking", "common", "subtitles"), the language it has loaded (s32
// +0x28, -1 none), its file buffer (+0x18) and that buffer's size (s32 +0x34, from the memory settings at boot), a
// count of readers (+0x40) and its file root (+0x48). Its load ((database, language) -> bool) returns at once when the
// language is the one loaded, else reads "<root>/build/main/text1/ps4/<n>.<extension>" (n: the language table, 0x38
// bytes per language, s32 at +0x14) whole into the buffer (a file not smaller than the buffer stops the game), points
// its tables (+0x8, +0x10) into it and sets +0x28. Its unload waits for no readers and sets +0x28 to -1.
//
// The reloader runs both on the game's thread that asks for the sync's result (the Connecting page), only for the
// database that holds the changed file and only while nothing reads that bank; otherwise nothing is changed and the
// sync asks for a restart as before. A new file that does not fit the buffer gets a bigger one first: a block of the
// runtime that is never given back (the old buffer stays as it is), its size at +0x34. Text a page took from the bank
// before points into the buffer it was read from: as after the game's own language switch, pages made afterwards show
// the new text. Found by the exact bytes at each address. UNCHARTED_TEXT_BANK_RELOAD=0 leaves the banks alone.
#include "runtime_level_sync.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

namespace level_sync {

namespace {

constexpr uint64_t kExtension = 0x20, kLoaded = 0x28, kBuffer = 0x18, kBufferSize = 0x34, kReaders = 0x40, kRoot = 0x48;
constexpr uint64_t kLanguageSize = 0x38, kFileNumber = 0x14;
constexpr int32_t kMostLanguages = 21;          // the language list (+0x4a0 of the same object) ends before entry 21
constexpr uint64_t kMostBuffer = 64ull << 20;   // a bigger file than this is no text bank
constexpr char kFolder[] = "build/main/text1/ps4/";

using Load = __attribute__((sysv_abi)) bool (*)(void *, uint32_t);
using Unload = __attribute__((sysv_abi)) void (*)(void *);

struct Site {
    uint64_t at;
    const unsigned char *bytes;
    size_t length;
};
struct Layout {
    const char *title;
    uint64_t load, unload, databases[3], languages;
    const Site *sites;
    size_t site_count;
};

// The load's start: its frame, the root check, "the language loaded already" (cmp [rbx+0x28], esi), +0x28 = -1,
// +0x30 = language. The two games differ only in how the stack guard is reached.
#define TEXT_LOAD_START(g0, g1, g2, g3)                                                                                    \
    {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xe4, 0xe0, 0xff, 0xff,    \
     0xff, 0x48, 0x81, 0xec, 0xa0, 0x05, 0x00, 0x00, 0x48, 0x89, 0xfb, 0x4c, g0,   0x2d, g1,   g2,   g3,   0x00, 0x49,    \
     0x8b, 0x45, 0x00, 0x48, 0x89, 0x84, 0x24, 0x80, 0x05, 0x00, 0x00, 0x48, 0x8b, 0x4b, 0x48, 0x48, 0x85, 0xc9, 0x74,    \
     0x28, 0x89, 0x73, 0x2c, 0x41, 0xb6, 0x01, 0x39, 0x73, 0x28, 0x0f, 0x84, 0xf2, 0x01, 0x00, 0x00, 0xc7, 0x43, 0x28,    \
     0xff, 0xff, 0xff, 0xff, 0x89, 0x73, 0x30, 0x80, 0x7b, 0x60, 0x00, 0x74}
// the size check: file size against the s32 buffer size at +0x34; loaded: +0x28 = +0x30
constexpr unsigned char kLoadSize[] = {0x48, 0x63, 0x43, 0x34, 0x49, 0x39, 0xc7};
constexpr unsigned char kLoadDone[] = {0x8b, 0x43, 0x30, 0x89, 0x43, 0x28};
// the unload: wait (1 ms sleeps) while +0x40 is not 0, then +0x28 = -1 (the sleep's displacement differs)
#define TEXT_UNLOAD(s0, s1, s2)                                                                                            \
    {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb, 0xeb, 0x0f, 0x0f, 0x1f, 0x44, 0x00, 0x00,                       \
     0xbf, 0xe8, 0x03, 0x00, 0x00, 0xe8, s0,   s1,   s2,   0x00, 0x48, 0x83, 0x7b, 0x40, 0x00, 0x75,                       \
     0xef, 0xc7, 0x43, 0x28, 0xff, 0xff, 0xff, 0xff, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x5d, 0xc3}

// Uncharted 3 1.02: load 0xf32840, unload 0xf32ab0, databases 0x17026b8 / 0x16ff5a0 / 0x16ff538, languages 0x1acd198
constexpr unsigned char kU3Load[] = TEXT_LOAD_START(0x8d, 0xc3, 0x48, 0x7b);
// the path's parts: the file number [languages + language * 0x38 + 0x14], the extension [+0x20], format and folder
constexpr unsigned char kU3Path[] = {0x89, 0xf0, 0x48, 0x6b, 0xc0, 0x38, 0x48, 0x8d, 0x15, 0xda, 0xa8, 0xb9, 0x00, 0x44,
                                     0x8b, 0x4c, 0x02, 0x14, 0x48, 0x8b, 0x43, 0x20, 0x48, 0x89, 0x04, 0x24, 0x48, 0x8d,
                                     0x15, 0xe0, 0x45, 0x56, 0x00, 0x4c, 0x8d, 0x05, 0xe4, 0x45, 0x56, 0x00};
constexpr unsigned char kU3Unload[] = TEXT_UNLOAD(0x36, 0x9f, 0x46);
// the language switch loads the three databases: lea rdi, database; mov esi, r15d; call load (three times)
constexpr unsigned char kU3Switch[] = {0x48, 0x8d, 0x3d, 0x24, 0x09, 0x7d, 0x00, 0x44, 0x89, 0xfe, 0xe8, 0xa4, 0x0a, 0x00, 0x00,
                                       0x48, 0x8d, 0x3d, 0xfd, 0xd7, 0x7c, 0x00, 0x44, 0x89, 0xfe, 0xe8, 0x95, 0x0a, 0x00, 0x00,
                                       0x48, 0x8d, 0x3d, 0x86, 0xd7, 0x7c, 0x00, 0x44, 0x89, 0xfe, 0xe8, 0x86, 0x0a, 0x00, 0x00};
const Site kU3Sites[] = {
    {0xf32840, kU3Load, sizeof kU3Load},     {0xf328b1, kU3Path, sizeof kU3Path},     {0xf329a9, kLoadSize, sizeof kLoadSize},
    {0xf32a75, kLoadDone, sizeof kLoadDone}, {0xf32ab0, kU3Unload, sizeof kU3Unload}, {0xf31d8d, kU3Switch, sizeof kU3Switch},
};
// Uncharted 2: load 0xcdd960, unload 0xcddbd0, databases 0x1066660 / 0x10638b0 / 0x1063848, languages 0x1450d18
constexpr unsigned char kU2Load[] = TEXT_LOAD_START(0x8b, 0x7b, 0xd2, 0x36);
constexpr unsigned char kU2Path[] = {0x89, 0xf0, 0x48, 0x6b, 0xc0, 0x38, 0x48, 0x8d, 0x15, 0x3a, 0x33, 0x77, 0x00, 0x44,
                                     0x8b, 0x4c, 0x02, 0x14, 0x48, 0x8b, 0x43, 0x20, 0x48, 0x89, 0x04, 0x24, 0x48, 0x8d,
                                     0x15, 0x46, 0x9b, 0x1e, 0x00, 0x4c, 0x8d, 0x05, 0x4a, 0x9b, 0x1e, 0x00};
constexpr unsigned char kU2Unload[] = TEXT_UNLOAD(0x86, 0x8c, 0x10);
constexpr unsigned char kU2Switch[] = {0x48, 0x8d, 0x3d, 0x66, 0x95, 0x38, 0x00, 0x44, 0x89, 0xf6, 0xe8, 0x5e, 0x08, 0x00, 0x00,
                                       0x48, 0x8d, 0x3d, 0xa7, 0x67, 0x38, 0x00, 0x44, 0x89, 0xf6, 0xe8, 0x4f, 0x08, 0x00, 0x00,
                                       0x48, 0x8d, 0x3d, 0x30, 0x67, 0x38, 0x00, 0x44, 0x89, 0xf6, 0xe8, 0x40, 0x08, 0x00, 0x00};
const Site kU2Sites[] = {
    {0xcdd960, kU2Load, sizeof kU2Load},     {0xcdd9d1, kU2Path, sizeof kU2Path},     {0xcddac9, kLoadSize, sizeof kLoadSize},
    {0xcddb95, kLoadDone, sizeof kLoadDone}, {0xcddbd0, kU2Unload, sizeof kU2Unload}, {0xcdd0f3, kU2Switch, sizeof kU2Switch},
};

const Layout kU3 = {"Uncharted 3", 0xf32840, 0xf32ab0, {0x17026b8, 0x16ff5a0, 0x16ff538}, 0x1acd198, kU3Sites,
                    sizeof kU3Sites / sizeof kU3Sites[0]};
const Layout kU2 = {"Uncharted 2", 0xcdd960, 0xcddbd0, {0x1066660, 0x10638b0, 0x1063848}, 0x1450d18, kU2Sites,
                    sizeof kU2Sites / sizeof kU2Sites[0]};
const Layout &layout(int game) { return game == 2 ? kU2 : kU3; }

unsigned char *g_image[2] = {};   // Uncharted 2, 3: the image the reloader was offered for
int slot(int game) { return game == 2 ? 0 : 1; }

template <typename T> T &at(unsigned char *base, uint64_t offset) { return *reinterpret_cast<T *>(base + offset); }

std::string lower(std::string s) {
    for (char &c : s) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    return s;
}

// The reloader (TextReloader): every check first, then a bigger buffer when needed, the game's unload and load.
bool reload(int game, const std::string &rel, uint64_t size, std::string &why) {
    unsigned char *image = game == 2 || game == 3 ? g_image[slot(game)] : nullptr;
    if (!image) {
        why = "no text bank reloader for this game";
        return false;
    }
    const Layout &l = layout(game);
    // <...>/build/main/text1/ps4/<n>.<extension>
    const std::string k = lower(rel);
    const size_t folder = k.rfind(kFolder);
    const size_t dot = k.find_last_of('.');
    if (folder == std::string::npos || dot == std::string::npos || dot <= folder + sizeof kFolder - 1) {
        why = "not a file of the game's text folder";
        return false;
    }
    const std::string number = k.substr(folder + sizeof kFolder - 1, dot - folder - (sizeof kFolder - 1));
    const std::string extension = k.substr(dot + 1);
    if (number.empty() || number.size() > 4 || number.find_first_not_of("0123456789") != std::string::npos) {
        why = "not a language's text bank";
        return false;
    }
    const int32_t file = std::atoi(number.c_str());
    bool known = false;
    for (uint64_t d : l.databases) {
        unsigned char *db = image + d;
        const char *ext = at<const char *>(db, kExtension);
        if (!ext || lower(ext) != extension) continue;
        known = true;
        const int32_t language = at<int32_t>(db, kLoaded);
        if (language < 0) continue;   // nothing loaded: its next load reads the new file
        if (language >= kMostLanguages) {
            why = "the " + extension + " text database holds an unknown language";
            return false;
        }
        if (at<int32_t>(image, l.languages + uint64_t(language) * kLanguageSize + kFileNumber) != file) continue;   // another
        if (size == 0 || size >= kMostBuffer) {
            why = "the new bank's size (" + std::to_string(size) + " bytes) is not a text bank's";
            return false;
        }
        if (!at<void *>(db, kRoot) || !at<void *>(db, kBuffer)) {
            why = "the " + extension + " text database has no file root or buffer";
            return false;
        }
        if (at<uint64_t>(db, kReaders) != 0) {
            why = "the " + extension + " text bank is being read";
            return false;
        }
        const int32_t buffer = at<int32_t>(db, kBufferSize);
        if (buffer <= 0 || size >= uint64_t(buffer)) {
            // the game reads a file only into a buffer bigger than it: a new one with room, never given back
            const uint64_t want = (size + 0x10000) & ~uint64_t{0xffff};
            void *bigger = ::operator new(want, std::align_val_t{64}, std::nothrow);
            if (!bigger) {
                why = "no memory for a bigger text buffer (" + std::to_string(want) + " bytes)";
                return false;
            }
            std::memset(bigger, 0, want);
            at<void *>(db, kBuffer) = bigger;
            at<int32_t>(db, kBufferSize) = int32_t(want);
            std::printf("Runtime: level sync: %s text bank %s.%s: %llu bytes, more than its buffer (%d bytes): a new buffer "
                        "of %llu bytes\n",
                        l.title, number.c_str(), extension.c_str(), static_cast<unsigned long long>(size), buffer,
                        static_cast<unsigned long long>(want));
        }
        reinterpret_cast<Unload>(image + l.unload)(db);
        reinterpret_cast<Load>(image + l.load)(db, uint32_t(language));
        if (at<int32_t>(db, kLoaded) != language) {
            why = "the game's text database did not load it again";
            return false;
        }
        std::printf("Runtime: level sync: %s text bank %s.%s loaded again from the sync's new file (%llu bytes, buffer %d)\n",
                    l.title, number.c_str(), extension.c_str(), static_cast<unsigned long long>(size),
                    at<int32_t>(db, kBufferSize));
        std::fflush(stdout);
    }
    if (!known) {
        why = "no text database of the game holds ." + extension + " banks";
        return false;
    }
    return true;
}

}  // namespace

TextReloader text_banks(int game, unsigned char *image, uint64_t size, std::string &why_none) {
    if (game != 2 && game != 3) {
        why_none = "not Uncharted 2 or 3";
        return nullptr;
    }
    const Layout &l = layout(game);
    g_image[slot(game)] = nullptr;
    why_none = std::string("not the ") + l.title + " image the text bank reload was written for";
    if (!image || size < l.languages + kMostLanguages * kLanguageSize) return nullptr;
    for (size_t i = 0; i < l.site_count; ++i) {
        const Site &s = l.sites[i];
        if (s.at + s.length > size || std::memcmp(image + s.at, s.bytes, s.length) != 0) {
            char where[24];
            std::snprintf(where, sizeof where, "%#llx", static_cast<unsigned long long>(s.at));
            why_none += std::string(" (its bytes at ") + where + " differ)";
            return nullptr;
        }
    }
    if (const char *off = std::getenv("UNCHARTED_TEXT_BANK_RELOAD"); off && std::strcmp(off, "0") == 0) {
        why_none = "UNCHARTED_TEXT_BANK_RELOAD=0";
        return nullptr;
    }
    g_image[slot(game)] = image;
    why_none.clear();
    return reload;
}

void text_banks_sites(int game, void (*each)(uint64_t at, const unsigned char *bytes, size_t length)) {
    const Layout &l = layout(game);
    for (size_t i = 0; i < l.site_count; ++i) each(l.sites[i].at, l.sites[i].bytes, l.sites[i].length);
}

}  // namespace level_sync
