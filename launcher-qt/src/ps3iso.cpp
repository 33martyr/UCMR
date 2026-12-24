// ps3iso.cpp - see ps3iso.h. Written from the public descriptions of ISO 9660 (ECMA-119), its Joliet names and the
// layout of a PS3 disc: its first sector lists the regions that are not encrypted, every other sector is AES-128-CBC
// with the sector's number as the start value.
//
// Credits: which key files are looked for, and telling a readable disc by the first bytes of its own files, follow RPCS3
// (https://github.com/RPCS3/rpcs3, GPL v2, by the RPCS3 team). This project is not endorsed by RPCS3.
#include "ps3iso.h"

#include "aes.h"   // launcher-qt/native

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <set>
#include <system_error>
#include <thread>

namespace ps3iso {
namespace fs = std::filesystem;

namespace {

constexpr uint64_t SECTOR = 2048;
constexpr size_t CHUNK = size_t(8) << 20;   // read, decrypted and written at a time

uint32_t le32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint32_t be32(const uint8_t *p) { return uint32_t(p[3]) | uint32_t(p[2]) << 8 | uint32_t(p[1]) << 16 | uint32_t(p[0]) << 24; }

std::string lower(std::string s) {
    for (char &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string utf8(const fs::path &p) {   // C++17 and C++20 alike
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
fs::path path_of(const std::string &s) {
#ifdef __cpp_char8_t
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

// the image, read with its encrypted sectors decrypted (disc.key set)
class Reader {
public:
    explicit Reader(const Disc &disc) : disc_(disc), in_(disc.image, std::ios::binary) {
        if (!in_) return;
        in_.seekg(0, std::ios::end);
        size_ = uint64_t(in_.tellg());
    }
    bool ok() const { return bool(in_); }
    uint64_t size() const { return size_; }

    bool read(uint64_t at, uint8_t *to, size_t n) {
        if (at > size_ || n > size_ - at) return false;
        if (disc_.key.empty()) return raw(at, to, n);
        const uint64_t first = at / SECTOR, last = (at + n + SECTOR - 1) / SECTOR;   // whole sectors, then the part asked for
        const size_t bytes = size_t((last - first) * SECTOR);
        if (at % SECTOR == 0 && n == bytes) return raw(at, to, n) && (decrypt(first, to, n), true);
        std::vector<uint8_t> sectors(bytes);
        if (first * SECTOR + bytes > size_ || !raw(first * SECTOR, sectors.data(), bytes)) return false;
        decrypt(first, sectors.data(), bytes);
        std::memcpy(to, sectors.data() + at % SECTOR, n);
        return true;
    }

private:
    bool raw(uint64_t at, uint8_t *to, size_t n) {
        in_.clear();
        in_.seekg(std::streamoff(at));
        in_.read(reinterpret_cast<char *>(to), std::streamsize(n));
        return size_t(in_.gcount()) == n;
    }
    bool encrypted(uint64_t sector) const {
        for (size_t i = 0; i + 1 < disc_.plain.size(); i += 2)
            if (sector >= disc_.plain[i] && sector <= disc_.plain[i + 1]) return false;
        return true;
    }
    void decrypt(uint64_t first, uint8_t *data, size_t n) const {
        const aes::Aes key(reinterpret_cast<const uint8_t *>(disc_.key.data()), 128);
        const size_t sectors = n / size_t(SECTOR);
        const auto part = [&](size_t from, size_t to) {
            for (size_t i = from; i < to; ++i) {
                const uint64_t sector = first + i;
                if (!encrypted(sector)) continue;
                uint8_t iv[16] = {};
                for (int k = 0; k < 4; ++k) iv[15 - k] = uint8_t(sector >> (8 * k));
                aes::cbc_decrypt(key, iv, data + i * SECTOR, size_t(SECTOR));
            }
        };
        const size_t workers = sectors < 256 ? 1 : std::clamp<size_t>(std::thread::hardware_concurrency(), 1, 4);
        std::vector<std::thread> threads;
        for (size_t w = 1; w < workers; ++w) threads.emplace_back(part, sectors * w / workers, sectors * (w + 1) / workers);
        part(0, sectors / workers);
        for (std::thread &t : threads) t.join();
    }

    const Disc &disc_;
    std::ifstream in_;
    uint64_t size_ = 0;
};

// A record's name as UTF-8 without its version (";1"); "" for one that must not become a file name on this computer.
std::string name_of(const uint8_t *p, size_t n, bool joliet) {
    std::string s;
    if (joliet) {
        for (size_t i = 0; i + 1 < n; i += 2) {
            uint32_t c = uint32_t(p[i]) << 8 | p[i + 1];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {   // a pair of code units
                c = 0x10000 + ((c - 0xD800) << 10) + ((uint32_t(p[i + 2]) << 8 | p[i + 3]) - 0xDC00);
                i += 2;
            }
            if (c < 0x80) s += char(c);
            else if (c < 0x800) (s += char(0xC0 | c >> 6)) += char(0x80 | (c & 63));
            else if (c < 0x10000) ((s += char(0xE0 | c >> 12)) += char(0x80 | (c >> 6 & 63))) += char(0x80 | (c & 63));
            else (((s += char(0xF0 | (c >> 18 & 7))) += char(0x80 | (c >> 12 & 63))) += char(0x80 | (c >> 6 & 63))) += char(0x80 | (c & 63));
        }
    } else s.assign(reinterpret_cast<const char *>(p), n);
    if (const size_t v = s.rfind(';'); v != std::string::npos) s.resize(v);
    if (!joliet && !s.empty() && s.back() == '.') s.pop_back();
    if (s == "." || s == "..") return "";
    for (const char c : s)
        if (static_cast<unsigned char>(c) < 0x20 || std::strchr("/\\:*?\"<>|", c)) return "";
    return s;
}

// The files below a folder of the table. false: the table is damaged.
bool list(Reader &in, uint64_t at, uint32_t size, const std::string &folder, bool joliet, int depth, std::set<uint64_t> &seen,
          std::vector<File> &out) {
    if (depth > 24 || size > (64u << 20) || !seen.insert(at).second) return false;
    std::vector<uint8_t> table(size);
    if (!in.read(at, table.data(), table.size())) return false;
    bool more = false;   // the last file goes on in the next record (4 GB and larger)
    for (size_t p = 0; p < table.size();) {
        const uint8_t *r = table.data() + p;
        const size_t length = r[0];
        if (length == 0) {   // the rest of this sector is unused
            p = (p / SECTOR + 1) * SECTOR;
            continue;
        }
        if (length < 34 || p + length > table.size() || 33u + r[32] > length) return false;
        p += length;
        if (r[32] == 1 && r[33] <= 1) continue;   // this folder and the one above it
        const std::string name = name_of(r + 33, r[32], joliet);
        if (name.empty()) return false;
        const uint64_t data = (uint64_t(le32(r + 2)) + r[1]) * SECTOR;
        const uint32_t bytes = le32(r + 10);
        const std::string path = folder + name;
        if (r[25] & 2) {
            if (!list(in, data, bytes, path + "/", joliet, depth + 1, seen, out)) return false;
            continue;
        }
        if (more && out.back().path != path) return false;
        if (!more) out.push_back({path, 0, {}});
        out.back().size += bytes;
        if (bytes) out.back().extents.push_back({data, bytes});
        more = r[25] & 0x80;
    }
    return !more;
}

const File *find(const Disc &disc, const std::string &path) {
    for (const File &f : disc.files)
        if (lower(f.path) == lower(path)) return &f;
    return nullptr;
}

// Files whose first bytes are known: read as they should, the image is not encrypted, or the key is its key. The
// program may also be a decrypted one (an ELF), which some copies hold.
bool readable(const Disc &disc) {
    const std::string sce("SCE\0", 4), elf("\x7f" "ELF"), psarc("PSAR");
    Reader in(disc);
    for (const auto &[path, magics] : std::initializer_list<std::pair<const char *, std::vector<std::string>>>{
             {"PS3_GAME/USRDIR/EBOOT.BIN", {sce, elf}},
             {"PS3_GAME/USRDIR/build/main/pak22.psarc", {psarc}},
             {"PS3_GAME/USRDIR/build/main/pak23.psarc", {psarc}}}) {
        const File *f = find(disc, path);
        if (!f || f->size < 16) continue;
        char head[4];
        if (!in.read(f->extents[0].at, reinterpret_cast<uint8_t *>(head), sizeof head)) return false;
        if (std::find(magics.begin(), magics.end(), std::string(head, sizeof head)) == magics.end()) return false;
    }
    return true;
}

// a key file's 16 bytes: written as 32 hexadecimal digits (.dkey) or as they are (.key)
std::string key_in(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    std::string s(64, '\0');
    in.read(&s[0], std::streamsize(s.size()));
    s.resize(size_t(in.gcount()));
    if (s.size() == 16) return s;
    std::string digits, key;
    for (const char c : s) {
        if (std::isxdigit(static_cast<unsigned char>(c))) digits += c;
        else if (!std::isspace(static_cast<unsigned char>(c))) return "";
    }
    if (digits.size() != 32) return "";
    for (size_t i = 0; i < 32; i += 2) key += char(std::stoi(digits.substr(i, 2), nullptr, 16));
    return key;
}

bool find_key(Disc &disc, std::string &error) {
    std::vector<fs::path> files;
    for (const char *ext : {".dkey", ".key"}) {
        files.push_back(fs::path(disc.image).replace_extension(ext));
        files.push_back(fs::path(disc.image) += ext);
    }
    std::string wrong;
    for (const fs::path &f : files) {
        std::error_code ec;
        if (!fs::is_regular_file(f, ec)) continue;
        disc.key = key_in(f);
        if (!disc.key.empty() && readable(disc)) return true;
        disc.key.clear();
        wrong = utf8(f.filename());
    }
    error = wrong.empty() ? "This disc image is encrypted. Put the disc's key file beside it, named like the image (" +
                                utf8(files[0].filename()) + "), or choose a decrypted image."
                          : "This disc image is encrypted and the key file beside it (" + wrong + ") is not its key.";
    return false;
}

// the campaign's videos (the imports never look in these folders: u3mp/patcher/importer/recipe.cpp scan_dirs)
bool video(const std::string &path) {
    const std::string p = lower(path);
    for (const char *folder : {"/movie1/", "/gallery1/", "/cinema23/", "/cinema5/"})
        if (p.find(folder) != std::string::npos) return true;
    return false;
}

bool complete(const Disc &disc, const fs::path &folder) {
    for (const File &f : disc.wanted) {
        std::error_code ec;
        if (fs::file_size(folder / path_of(f.path), ec) != f.size || ec) return false;
    }
    return true;
}

}  // namespace

bool open(const fs::path &image, Game game, Disc &disc, std::string &error) {
    disc = Disc();
    disc.image = image;
    Reader in(disc);
    if (!in.ok()) {
        error = "The disc image can't be opened.";
        return false;
    }
    // the volume descriptors: the Joliet table when there is one, else the plain one
    uint8_t root[34] = {};
    bool found = false, joliet = false;
    std::array<uint8_t, SECTOR> d;
    for (uint64_t sector = 16; sector < 64 && !joliet && in.read(sector * SECTOR, d.data(), d.size()); ++sector) {
        if (std::memcmp(d.data() + 1, "CD001", 5) != 0 || d[0] == 255) break;
        const bool names = d[0] == 2 && d[88] == '%' && d[89] == '/' && (d[90] == '@' || d[90] == 'C' || d[90] == 'E');
        if ((d[0] == 1 && !found) || names) {
            std::memcpy(root, d.data() + 156, sizeof root);
            found = true;
            joliet = names;
        }
    }
    if (!found) {
        error = "This file is not a disc image (.iso).";
        return false;
    }
    std::set<uint64_t> seen;
    if (!list(in, (uint64_t(le32(root + 2)) + root[1]) * SECTOR, le32(root + 10), "", joliet, 0, seen, disc.files)) {
        error = "The disc image is damaged: its list of files can't be read.";
        return false;
    }
    if (!find(disc, "PS3_GAME/PARAM.SFO")) {
        error = "This is not the image of a PS3 game disc.";
        return false;
    }
    if (!find(disc, std::string("PS3_GAME/USRDIR/build/main/") + (game == Game::U3 ? "pak23.psarc" : "pak22.psarc"))) {
        error = std::string("This is not an Uncharted ") + (game == Game::U3 ? "3" : "2") + " disc.";
        return false;
    }
    for (const File &f : disc.files) {
        if (lower(f.path).compare(0, 9, "ps3_game/") != 0 || video(f.path)) continue;
        for (const Extent &e : f.extents)
            if (e.at > in.size() || e.size > in.size() - e.at) {
                error = "The disc image is incomplete: it ends before " + f.path + " does. Copy it again.";
                return false;
            }
        disc.wanted.push_back(f);
        disc.bytes += f.size;
    }
    if (readable(disc)) return true;
    // the regions that are not encrypted: their number, then each one's first and last sector from byte 8 on
    if (in.read(0, d.data(), d.size())) {
        const uint32_t regions = be32(d.data());
        for (uint32_t i = 0; regions <= 127 && i < regions * 2; ++i) disc.plain.push_back(be32(d.data() + 8 + i * 4));
    }
    // as RPCS3 has it: only what lies between two such regions can be encrypted, so with one region nothing is
    if (disc.plain.size() <= 2) return true;
    return find_key(disc, error);
}

fs::path place(const Disc &disc, const fs::path &parent, bool &done) {
    for (int n = 1;; ++n) {
        fs::path folder = parent / disc.image.stem();
        folder += n == 1 ? std::string(" (unpacked)") : " (unpacked " + std::to_string(n) + ")";
        std::error_code ec;
        const bool there = fs::exists(folder, ec);
        done = there && complete(disc, folder);
        if (done || !there) return folder;
    }
}

bool unpack(const Disc &disc, const fs::path &to, const std::function<bool(uint64_t)> &progress, std::string &error) {
    error.clear();
    fs::path part = to;
    part += ".part";
    std::error_code ec;
    fs::remove_all(part, ec);   // from a run that was ended
    bool done = false;
    {
        Reader in(disc);
        std::vector<uint8_t> buffer(CHUNK);
        uint64_t written = 0;
        const auto write_all = [&] {
            for (const File &f : disc.wanted) {
                const fs::path file = part / path_of(f.path);
                fs::create_directories(file.parent_path(), ec);
                std::ofstream out(file, std::ios::binary);
                for (const Extent &e : f.extents)
                    for (uint64_t at = 0; at < e.size && out;) {
                        const size_t n = size_t(std::min<uint64_t>(CHUNK, e.size - at));
                        if (!in.read(e.at + at, buffer.data(), n)) {
                            error = "The disc image can't be read (" + f.path + ").";
                            return false;
                        }
                        out.write(reinterpret_cast<const char *>(buffer.data()), std::streamsize(n));
                        at += n;
                        written += n;
                        if (!progress(written)) return false;
                    }
                out.close();
                if (!out) {
                    error = "The disc's files can't be written to " + utf8(to.parent_path()) + " (is the drive full?).";
                    return false;
                }
            }
            return true;
        };
        done = write_all();
    }
    if (done) {
        fs::rename(part, to, ec);
        if (!ec) return true;
        error = "The unpacked folder can't be named " + utf8(to) + ".";
    }
    fs::remove_all(part, ec);
    return false;
}

}  // namespace ps3iso
