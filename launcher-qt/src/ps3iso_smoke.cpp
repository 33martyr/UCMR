// ps3iso_smoke.cpp - checks ps3iso.h on small disc images it writes itself (made-up contents): a plain image, a file in
// several extents, an encrypted image with the right, a wrong and no key file, other discs, damaged and cut off images,
// and names that must not leave the folder. One "ok"/"FAIL" line per check, exit code 1 when one failed.
//   ps3iso_smoke                                    the checks
//   ps3iso_smoke <image.iso> u2|u3 [folder]         reads an image; with a folder: unpacks it there
#include "ps3iso.h"

#include "aes.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>

namespace fs = std::filesystem;
namespace {

int failed = 0;
void check(bool ok, const std::string &what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++failed;
}

using Bytes = std::vector<uint8_t>;
constexpr uint32_t SECTOR = 2048;

void put32(uint8_t *p, uint32_t v, bool little) {
    for (int k = 0; k < 4; ++k) p[little ? k : 3 - k] = uint8_t(v >> (8 * k));
}

struct Piece { uint32_t sector, size; };
Bytes record(const std::string &name, Piece data, bool folder, bool more) {
    Bytes id;
    if (name.size() == 1 && name[0] <= 1) id.push_back(uint8_t(name[0]));
    else
        for (const char c : name) { id.push_back(0); id.push_back(uint8_t(c)); }   // Joliet: 16 bits, big-endian
    Bytes r((33 + id.size() + 1) & ~size_t(1));
    r[0] = uint8_t(r.size());
    put32(&r[2], data.sector, true);
    put32(&r[6], data.sector, false);
    put32(&r[10], data.size, true);
    put32(&r[14], data.size, false);
    r[25] = uint8_t((folder ? 2 : 0) | (more ? 0x80 : 0));
    r[28] = 1;
    r[32] = uint8_t(id.size());
    std::copy(id.begin(), id.end(), r.begin() + 33);
    return r;
}

// an image with these files; one larger than `extent` bytes is written as several extents, not one after the other
class Writer {
public:
    std::map<std::string, Bytes> files;
    uint32_t extent = 0xFFFFF800;
    std::string key;   // encrypt every sector from the first file's data on

    Bytes make() {
        out_.assign(20 * SECTOR, 0);
        const uint32_t first = 400;   // the folders lie before it, in the part that is never encrypted
        next_ = first;
        std::map<std::string, std::vector<Piece>> pieces;
        for (const auto &[path, data] : files)
            for (size_t at = 0; at < data.size() || at == 0; at += extent) {
                const uint32_t n = uint32_t(std::min<size_t>(extent, data.size() - at));
                pieces[path].push_back({next_, n});
                sector(next_ + n / SECTOR + 1);
                std::copy_n(data.begin() + std::ptrdiff_t(at), n, out_.begin() + std::ptrdiff_t(next_) * SECTOR);
                next_ += n / SECTOR + 2;   // a free sector between two pieces
            }
        next_ = 24;
        const Piece root = folder("", pieces);
        for (const uint32_t s : {16u, 17u}) {
            uint8_t *d = &out_[s * SECTOR];
            d[0] = s == 16 ? 1 : 2;
            std::memcpy(d + 1, "CD001\1", 6);
            if (s == 17) std::memcpy(d + 88, "%/E", 3);
            const Bytes r = record(std::string(1, '\0'), root, true, false);
            std::copy(r.begin(), r.end(), d + 156);
        }
        out_[18 * SECTOR] = 255;
        std::memcpy(&out_[18 * SECTOR + 1], "CD001\1", 6);
        const uint32_t end = uint32_t(out_.size() / SECTOR);
        put32(&out_[0], 2, false);   // two regions that are not encrypted: the folders, and the last sector
        put32(&out_[8], 0, false);
        put32(&out_[12], first - 1, false);
        put32(&out_[16], end - 1, false);
        put32(&out_[20], end - 1, false);
        if (!key.empty())
            for (uint32_t s = first; s + 1 < end; ++s) encrypt(s);
        return out_;
    }

private:
    void sector(uint32_t end) {
        if (out_.size() < size_t(end) * SECTOR) out_.resize(size_t(end) * SECTOR);
    }
    Piece folder(const std::string &at, const std::map<std::string, std::vector<Piece>> &pieces) {
        const Piece here = {next_, 2 * SECTOR};
        next_ += 2;
        Bytes table;
        const auto add = [&](const Bytes &r) {
            if (table.size() % SECTOR + r.size() > SECTOR) table.resize((table.size() / SECTOR + 1) * SECTOR);
            table.insert(table.end(), r.begin(), r.end());
        };
        add(record(std::string(1, '\0'), here, true, false));
        add(record(std::string(1, '\1'), here, true, false));
        std::string before;
        for (const auto &[path, list] : pieces) {
            if (path.compare(0, at.size(), at) != 0) continue;
            const std::string rest = path.substr(at.size()), name = rest.substr(0, rest.find('/'));
            if (name == before) continue;
            before = name;
            if (name.size() < rest.size()) add(record(name, folder(at + name + "/", pieces), true, false));
            else
                for (size_t i = 0; i < list.size(); ++i) add(record(name + ";1", list[i], false, i + 1 < list.size()));
        }
        std::copy(table.begin(), table.end(), out_.begin() + std::ptrdiff_t(here.sector) * SECTOR);
        return here;
    }
    void encrypt(uint32_t s) {
        const aes::Aes a(reinterpret_cast<const uint8_t *>(key.data()), 128);
        uint8_t iv[16] = {};
        put32(iv + 12, s, false);
        for (uint8_t *p = &out_[size_t(s) * SECTOR], *end = p + SECTOR; p < end; p += 16) {
            for (int k = 0; k < 16; ++k) p[k] ^= iv[k];
            a.encrypt(p, p);
            std::memcpy(iv, p, 16);
        }
    }
    Bytes out_;
    uint32_t next_ = 0;
};

Bytes data_of(size_t n, const std::string &head, uint32_t seed) {
    Bytes b(n);
    for (uint8_t &v : b) v = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
    std::copy(head.begin(), head.end(), b.begin());
    return b;
}
void save(const fs::path &file, const Bytes &b) {
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
}
void save(const fs::path &file, const std::string &s) { save(file, Bytes(s.begin(), s.end())); }
Bytes load(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

int read_one(const fs::path &image, const std::string &game, const char *to) {
    ps3iso::Disc disc;
    std::string error;
    if (!ps3iso::open(image, game == "u2" ? ps3iso::Game::U2 : ps3iso::Game::U3, disc, error)) {
        std::printf("not read: %s (%zu files listed)\n", error.c_str(), disc.files.size());
        return 1;
    }
    std::printf("%zu files, %zu wanted, %.2f GB, %s\n", disc.files.size(), disc.wanted.size(), double(disc.bytes) / 1e9,
                disc.key.empty() ? "not encrypted" : "encrypted, key found");
    if (to && !ps3iso::unpack(disc, to, [](uint64_t) { return true; }, error)) {
        std::printf("not unpacked: %s\n", error.c_str());
        return 1;
    }
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc > 2) return read_one(argv[1], argv[2], argc > 3 ? argv[3] : nullptr);

    // AES-128 and AES-256 as FIPS-197 gives them (appendix C)
    for (const int bits : {128, 256}) {
        uint8_t key[32], plain[16], block[16], back[16];
        for (int i = 0; i < 32; ++i) key[i] = uint8_t(i);
        for (int i = 0; i < 16; ++i) plain[i] = uint8_t(i * 17);
        const uint8_t want[2][4] = {{0x69, 0xc4, 0xe0, 0xd8}, {0x8e, 0xa2, 0xb7, 0xca}};
        const aes::Aes a(key, bits);
        a.encrypt(plain, block);
        a.decrypt(block, back);
        check(!std::memcmp(block, want[bits == 256], 4) && !std::memcmp(back, plain, 16), "AES-" + std::to_string(bits));
    }

    const fs::path tmp = fs::temp_directory_path() / "ucmr-ps3iso-smoke";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const fs::path image = tmp / "Game.iso", usrdir = fs::path("PS3_GAME") / "USRDIR";
    const auto open = [&](ps3iso::Game game, std::string &error) {
        ps3iso::Disc disc;
        const bool ok = ps3iso::open(image, game, disc, error);
        return std::make_pair(ok, disc);
    };
    std::string error;
    const auto refused = [&](ps3iso::Game game, const std::string &part, const std::string &what) {
        const bool ok = open(game, error).first;
        check(!ok && error.find(part) != std::string::npos, what + ": " + error);
    };
    const auto always = [](uint64_t) { return true; };

    Writer w;
    w.files["PS3_DISC.SFB"] = data_of(1536, ".SFB", 1);
    w.files["PS3_GAME/PARAM.SFO"] = data_of(900, std::string("\0PSF", 4), 2);
    w.files["PS3_GAME/LICDIR/LIC.DAT"] = data_of(65536, "PS3LICDA", 3);
    w.files["PS3_GAME/USRDIR/EBOOT.BIN"] = data_of(70001, std::string("SCE\0", 4), 4);
    w.files["PS3_GAME/USRDIR/build/main/pak23.psarc"] = data_of(3000000, "PSAR", 5);
    w.files["PS3_GAME/USRDIR/build/main/movie1/intro.bik"] = data_of(5000, "BIK", 6);
    w.files["PS3_GAME/USRDIR/build/main/empty.txt"] = {};
    for (int i = 0; i < 60; ++i)   // a folder's table over more than one sector
        w.files["PS3_GAME/USRDIR/text/Name" + std::to_string(i) + ".txt"] = data_of(size_t(i) * 100 + 1, "", uint32_t(i));
    w.extent = 1 << 20;   // pak23.psarc in three extents
    const auto same = [&](const fs::path &folder) {
        size_t files = 0, right = 0;
        for (const auto &e : fs::recursive_directory_iterator(folder)) files += e.is_regular_file();
        for (const auto &[path, data] : w.files)
            right += path.compare(0, 9, "PS3_GAME/") == 0 && path.find("movie1") == std::string::npos && load(folder / path) == data;
        return files == right && right == w.files.size() - 2;
    };

    save(image, w.make());
    {
        auto [ok, disc] = open(ps3iso::Game::U3, error);
        check(ok && disc.files.size() == w.files.size() && disc.wanted.size() == w.files.size() - 2, "a plain image is read " + error);
        bool done = true;
        const fs::path to = ps3iso::place(disc, tmp, done);
        check(!done && to == tmp / "Game (unpacked)", "its folder is named after it");
        uint64_t last = 0;
        check(ps3iso::unpack(disc, to, [&](uint64_t n) { last = n; return true; }, error) && last == disc.bytes && same(to),
              "every file but the videos is unpacked, byte for byte " + error);
        check(ps3iso::place(disc, tmp, done) == to && done, "unpacked before: used again");
        fs::resize_file(to / usrdir / "EBOOT.BIN", 10);
        check(ps3iso::place(disc, tmp, done) == tmp / "Game (unpacked 2)" && !done, "a folder with other contents is left alone");
        int calls = 0;
        const fs::path stopped = tmp / "stopped";
        check(!ps3iso::unpack(disc, stopped, [&](uint64_t) { return ++calls < 3; }, error) && error.empty() && !fs::exists(stopped) &&
                  !fs::exists(tmp / "stopped.part"), "stopped: nothing is left");
        refused(ps3iso::Game::U2, "This is not an Uncharted 2 disc.", "another game's disc");
    }
    {   // an encrypted copy of the disc
        w.key = "0123456789abcdef";
        save(image, w.make());
        refused(ps3iso::Game::U3, "Game.dkey", "encrypted, no key");
        save(tmp / "Game.dkey", std::string("00112233445566778899aabbccddeeff"));
        refused(ps3iso::Game::U3, "not its key", "encrypted, wrong key");
        save(tmp / "Game.dkey", std::string("30313233343536373839616263646566\r\n"));
        auto [ok, disc] = open(ps3iso::Game::U3, error);
        check(ok && ps3iso::unpack(disc, tmp / "hex", always, error) && same(tmp / "hex"), "encrypted, key as text " + error);
        fs::remove(tmp / "Game.dkey");
        save(tmp / "Game.iso.key", w.key);
        auto [ok2, disc2] = open(ps3iso::Game::U3, error);
        check(ok2 && ps3iso::unpack(disc2, tmp / "bin", always, error) && same(tmp / "bin"), "encrypted, key as 16 bytes " + error);
        w.key.clear();
        save(image, w.make());
        auto [ok3, disc3] = open(ps3iso::Game::U3, error);
        check(ok3 && disc3.key.empty() && ps3iso::unpack(disc3, tmp / "plain", always, error) && same(tmp / "plain"),
              "a key file beside a decrypted image is not used " + error);
        fs::remove(tmp / "Game.iso.key");
    }
    {   // copies that need no key although not everything in them is as on the disc
        const std::string program = "PS3_GAME/USRDIR/EBOOT.BIN", licence = "PS3_GAME/LICDIR/LIC.DAT";
        const Bytes sce = w.files[program], lic = w.files[licence];
        w.files[program] = data_of(70001, "\x7f" "ELF", 4);
        w.files[licence] = data_of(65536, "", 3);
        save(image, w.make());
        auto [ok, disc] = open(ps3iso::Game::U3, error);
        check(ok && ps3iso::unpack(disc, tmp / "elf", always, error) && same(tmp / "elf"), "a decrypted program, no key needed " + error);
        w.files[program] = data_of(70001, "other", 4);
        Bytes b = w.make();
        b[3] = 1;   // one region: nothing in the image can be encrypted
        save(image, b);
        auto [ok2, disc2] = open(ps3iso::Game::U3, error);
        check(ok2 && ps3iso::unpack(disc2, tmp / "one", always, error) && same(tmp / "one"), "one region, no key needed " + error);
        w.files[program] = sce;
        w.files[licence] = lic;
    }
    {   // broken ones
        Bytes b = w.make();
        b.resize(b.size() / 2);
        save(image, b);
        refused(ps3iso::Game::U3, "incomplete", "cut off");
        save(image, data_of(300000, "", 9));
        refused(ps3iso::Game::U3, "not a disc image", "no disc image");
        save(image, Bytes());
        refused(ps3iso::Game::U3, "not a disc image", "an empty file");
        Writer other = w;
        for (const char *name : {"..", "a\\b", "C:"}) {
            other.files = w.files;
            other.files[std::string("PS3_GAME/USRDIR/") + name + "/x"] = data_of(10, "", 1);
            save(image, other.make());
            refused(ps3iso::Game::U3, "damaged", std::string("a folder named ") + name);
        }
        other.files = {{"SYSTEM.CNF", data_of(60, "BOOT2", 1)}};
        save(image, other.make());
        refused(ps3iso::Game::U3, "PS3", "another console's disc");
    }
    fs::remove_all(tmp);
    std::printf("%s\n", failed ? "FAILED" : "all passed");
    return failed != 0;
}
