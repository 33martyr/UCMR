// gamefiles.cpp (in uncharted_native.dll) tells whether a folder is a complete copy of the Collection: SETUP's game step
// and the "Check game files" button under Advanced -> FOLDERS. No file is compared by its size: dumps of the same game
// differ there by region and by the program that made them. A copy is good when
//   - every file of tools/game_files_102.json.gz is there (the relative paths of the base game's files, without
//     sce_sys; names only, never game data). Some 15,000 names of all three games: no other game has them;
//   - none of them is empty, as a copy that stopped or a full disk leaves them;
//   - the archives (.psarc: levels, menus, speech) hold everything their own table of contents names;
//   - the game's own programs can be read (parse_self, the reader the game's preparation uses).
// Background: players whose dump was short one script file got stuck in chapter 8 of Uncharted 3 (#247, #296).
#include "native.h"
#include "json.h"
#include "inflate.h"
#include "port.h"
#include "self_reader.h"   // parse_self

#include <cstdint>
#include <cstring>
#include <fstream>

#include <string>
#include <vector>

namespace {

using json::Value;
namespace fs = port::fs;

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

bool read_file(const fs::path &path, std::string &data) { return port::read(path, data, ~(uint64_t)0); }

// Size of the file behind `path`, following links like Path.stat. Returns false if it can't be opened (e.g. absent).
bool size_of(const fs::path &path, long long &size) {
    std::error_code ec;
    const fs::file_status st = fs::status(path, ec);   // follows links
    if (ec || st.type() == fs::file_type::not_found) return false;
    if (fs::is_directory(st)) {
        size = 0;
        return true;
    }
    const uintmax_t n = fs::file_size(path, ec);
    if (ec) return false;
    size = (long long)n;
    return true;
}

// the programs the port runs or links: the three games and the two libraries that came with them
bool is_program(const std::string &rel) {
    for (const char *p : {"eboot.bin", "big2-ps4_Shipping.elf", "big3-ps4_Shipping.elf", "sce_module/libc.prx", "sce_module/libSceFios2.prx"})
        if (rel == p) return true;
    return false;
}
bool is_archive(const std::string &rel) { return rel.size() > 6 && rel.compare(rel.size() - 6, 6, ".psarc") == 0; }
// the first n bytes of a file, fewer when it is shorter
std::string first_bytes(const fs::path &path, uint64_t n) {
    std::string d((size_t)n, '\0');
    std::ifstream in(path, std::ios::binary);
    in.read(&d[0], (std::streamsize)n);
    d.resize((size_t)in.gcount());
    return d;
}
// Whether a PSARC of `size` bytes reaches to the end of every file its table of contents lists (big-endian; an entry
// gives its first block, its length and where it starts; a block length of 0 is a whole block stored as it is).
bool whole_archive(const fs::path &path, long long size) {
    std::string d = first_bytes(path, 32);
    const auto be = [&](size_t at, int n) {
        uint64_t v = 0;
        for (int i = 0; i < n; ++i) v = v << 8 | (uint8_t)d[at + i];
        return v;
    };
    if (d.size() < 32 || d.compare(0, 4, "PSAR") != 0) return false;
    const uint64_t toc = be(12, 4), entry_size = be(16, 4), count = be(20, 4), block = be(24, 4);
    const uint64_t lengths = 32 + count * entry_size;
    if (!count || entry_size < 30 || !block || toc < lengths || toc > (uint64_t)size) return false;
    d = first_bytes(path, toc);
    if (d.size() < toc) return false;
    const int width = block <= 0x10000 ? 2 : block <= 0x1000000 ? 3 : 4;
    for (uint64_t i = 0; i < count; ++i) {
        const size_t entry = (size_t)(32 + i * entry_size);
        uint64_t at = lengths + be(entry + 16, 4) * width, end = be(entry + 25, 5);
        for (uint64_t left = be(entry + 20, 5); left; at += width) {
            if (at + width > toc) return false;
            const uint64_t plain = left < block ? left : block, stored = be((size_t)at, width);
            end += stored ? stored : plain;
            left -= plain;
        }
        if (end > (uint64_t)size) return false;
    }
    return true;
}
bool readable_program(const fs::path &path) {
    std::string data;
    if (!read_file(path, data)) return false;
    try {
        selfread::parse_self(data);
        return true;
    } catch (const selfread::Failure &) {
        return false;
    }
}

// Runs the check with a list in tools/ and writes a report to out. Its first line reads "<folder>: N files checked, M not
// found, K empty, P unreadable"; after it come one "missing <file>", "empty   <file>" or "unread  <file>" line for each.
// If the game folder has a uroot subfolder, that subfolder is what gets checked. Returns 0 when everything is there, 1 when
// something is absent, empty or unreadable, 3 when most of the files are absent (another game's folder), and 2 when the
// listing itself is unusable (out says why).
int check_files(const char *list_name, const un_path_char *root, const un_path_char *game, char *out, int cap) {
    const fs::path list_path = port::path(port::wtext(root, L".")) / "tools" / list_name;
    std::string gz, text;
    Value wanted;
    if (!read_file(list_path, gz))
        return give("The game file list is missing: " + port::utf8(list_path), out, cap) < 0 ? -1 : 2;
    try {
        text = inflate::gunzip(gz);
    } catch (const inflate::InflateError &e) {
        return give("The game file list can't be read: " + e.message, out, cap) < 0 ? -1 : 2;
    }
    if (!json::parse(text, wanted) || wanted.kind != Value::Object)
        return give("The game file list can't be read.", out, cap) < 0 ? -1 : 2;
    fs::path folder = port::path(port::wtext(game, L""));
    long long ignored = 0;
    if (size_of(folder / "uroot" / "eboot.bin", ignored)) folder /= "uroot";
    std::string missing, wrong;
    size_t missing_count = 0, empty_count = 0, unread_count = 0;
    for (const auto &entry : wanted.fields) {
        long long actual = 0;
        if (!size_of(folder / port::path_utf8(entry.first), actual)) {
            missing += "missing " + entry.first + "\n";
            ++missing_count;
            continue;
        }
        if (actual == 0) {
            wrong += "empty   " + entry.first + "\n";
            ++empty_count;
        } else if (const fs::path file = folder / port::path_utf8(entry.first);
                   (is_program(entry.first) && !readable_program(file)) || (is_archive(entry.first) && !whole_archive(file, actual))) {
            wrong += "unread  " + entry.first + "\n";
            ++unread_count;
        }
    }
    const std::string report = port::utf8(folder) + ": " + std::to_string(wanted.fields.size()) + " files checked, " +
                               std::to_string(missing_count) + " not found, " + std::to_string(empty_count) + " empty, " +
                               std::to_string(unread_count) + " unreadable\n" + missing + wrong;
    const int status = give(report, out, cap);
    if (status < 0) return status;
    if (missing_count * 2 > wanted.fields.size()) return 3;
    return missing_count || empty_count || unread_count ? 1 : 0;
}

}  // namespace

extern "C" {

UN_API int un_check_game_files(const un_path_char *root, const un_path_char *game, char *out, int cap) {
    return check_files("game_files_102.json.gz", root, game, out, cap);
}
// The Last of Us Remastered: its own list, without the speech archives (each region has its own languages)
UN_API int un_check_tlou_files(const un_path_char *root, const un_path_char *game, char *out, int cap) {
    return check_files("game_files_tlou.json.gz", root, game, out, cap);
}

}  // extern "C"
