// seal_keys_test.cpp - the seal keys read from the player's EBOOT.elf (fetch_common.cpp load_keys), with no game file:
//   seal_keys_test [Uncharted 2 EBOOT.elf]
// A small file made here stands for the EBOOT: an ELF magic, two made-up key strings and the start patterns of the
// Blowfish tables followed by made-up table words (no key and no table of a game is in this test; the key hashes are
// computed here). The keys must be read at the offsets of the KeySpec, and found by the search when they are somewhere
// else (another build of the game: Uncharted 2's disc update 1.09 beside Game of the Year 1.10), with the same result;
// a file without one of them is refused with the game's own message.
// With a prepared Uncharted 2 EBOOT.elf it also reads that file's keys: at Uncharted 2's own offsets or by the search
// (printed: which, and how long the search took), and by the search alone, which must give the same keys.
#include "../fetch_data_u2.cpp"

#ifdef _WIN32
#include <bcrypt.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace {

int failures = 0;
void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

const char BF_KEY[] = "made-up-key-of-20-ch";                                               // 20 characters
const char HMAC_KEY[] = "made-up-hmac-key-of-64-characters-for-the-seal-keys-test-0123456";   // 64 characters
const char WRONG[] = "not this game's EBOOT";
const size_t FILE_SIZE = 0x4000, AT_BF = 0x1000, AT_HMAC = 0x1100, ELSEWHERE_BF = 0x1800, ELSEWHERE_HMAC = 0x1900;
const size_t AT_P = 0x2000, AT_S = 0x2100;   // the Blowfish tables: 18 and 4 * 256 words

std::string sha16(const std::string &v) { return hex(bhash(BCRYPT_SHA256_ALGORITHM, nullptr, v.data(), v.size())).substr(0, 16); }

void put(std::string &d, size_t at, const std::string &v) { d.replace(at, v.size(), v); }

// the stand-in EBOOT without keys: the magic, some other strings, the tables
std::string blank() {
    std::string d(FILE_SIZE, '\0');
    put(d, 0, "\x7f" "ELF");
    put(d, 0x200, "another string of 20");                 // as long as the Blowfish key, not it
    put(d, 0x300, std::string(64, 'x'));                    // as long as the HMAC key, not it
    put(d, 0x400, "a long line of text that ends where no key ends, as most strings in an EBOOT do");
    put(d, AT_P, std::string("\x24\x3f\x6a\x88\x85\xa3\x08\xd3", 8));
    put(d, AT_S, std::string("\xd1\x31\x0b\xa6\x98\xdf\xb5\xac", 8));
    for (size_t i = 8; i < 72; i++) d[AT_P + i] = (char)(i * 7 + 1);
    for (size_t i = 8; i < 4096; i++) d[AT_S + i] = (char)(i * 13 + 5);
    return d;
}

std::wstring save(const std::string &d) {
    const std::filesystem::path p = std::filesystem::temp_directory_path() / "ucmr-seal-keys-test.elf";
    std::ofstream(p, std::ios::binary | std::ios::trunc).write(d.data(), (std::streamsize)d.size());
    return p.wstring();
}

bool same(const Keys &a, const Keys &b) {
    return a.hmac == b.hmac && std::memcmp(a.bf.P, b.bf.P, sizeof a.bf.P) == 0 && std::memcmp(a.bf.S, b.bf.S, sizeof a.bf.S) == 0;
}

}   // namespace

int main(int argc, char **argv) {
    const std::string sha_bf = sha16(BF_KEY), sha_hmac = sha16(HMAC_KEY);
    const KeySpec spec = {AT_BF, 20, AT_HMAC, 64, sha_bf.c_str(), sha_hmac.c_str(), FILE_SIZE, WRONG};
    std::string err;

    // the keys where the KeySpec says
    std::string d = blank();
    put(d, AT_BF, BF_KEY);
    put(d, AT_HMAC, HMAC_KEY);
    Keys at_offsets;
    check(load_keys(save(d), spec, at_offsets, err), "keys at the offsets are read");
    check(at_offsets.hmac == HMAC_KEY, "the HMAC key is the file's");

    // another build: the same keys somewhere else
    d = blank();
    put(d, ELSEWHERE_BF, BF_KEY);
    put(d, ELSEWHERE_HMAC, HMAC_KEY);
    Keys elsewhere;
    check(load_keys(save(d), spec, elsewhere, err), "keys at other places are found");
    check(same(at_offsets, elsewhere), "and they are the same keys");

    // one key at its offset, the other one moved, and text right in front of it (the key ends a longer string)
    d = blank();
    put(d, AT_BF, BF_KEY);
    put(d, ELSEWHERE_HMAC - 9, "prefixed:" + std::string(HMAC_KEY));
    Keys mixed;
    check(load_keys(save(d), spec, mixed, err) && same(at_offsets, mixed), "a key at the end of a longer string is found");

    // not this game's EBOOT: a key missing, and a key that goes on (no end after its last character)
    d = blank();
    put(d, ELSEWHERE_BF, BF_KEY);
    Keys none;
    err.clear();
    check(!load_keys(save(d), spec, none, err) && err == WRONG, "a file without the HMAC key is refused with the game's message");
    d = blank();
    put(d, ELSEWHERE_HMAC, HMAC_KEY);
    put(d, ELSEWHERE_BF, std::string(BF_KEY) + "-and-more");
    err.clear();
    check(!load_keys(save(d), spec, none, err) && err == WRONG, "a longer string that starts with the key is not the key");
    d = blank();
    put(d, AT_BF, BF_KEY);
    put(d, AT_HMAC, HMAC_KEY);
    d.resize(FILE_SIZE - 1);
    err.clear();
    check(!load_keys(save(d), spec, none, err) && err != WRONG, "a file below the game's size is refused before the keys");
    std::error_code ec;
    std::filesystem::remove(std::filesystem::temp_directory_path() / "ucmr-seal-keys-test.elf", ec);

    // a real Uncharted 2 EBOOT.elf (optional): its keys at Uncharted 2's offsets or by the search, and by the search alone
    if (argc > 1) {
        const std::wstring elf = std::filesystem::path(argv[1]).wstring();
        Keys own, searched;
        err.clear();
        check(load_keys(elf, U2_KEYS, own, err), "the EBOOT.elf's keys are read");
        if (!err.empty()) std::printf("     %s\n", err.c_str());
        KeySpec moved = U2_KEYS;
        moved.off_bf = moved.off_hmac = 0;   // nothing there but the ELF header: the search does it all
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = load_keys(elf, moved, searched, err);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        check(ok && same(own, searched), "the search alone finds the same keys");
        std::printf("     the search took %lld ms\n", (long long)ms);
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
