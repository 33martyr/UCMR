// importer/u2import.cpp: u2import.exe, the Uncharted 2 multiplayer assets the PS4 Collection lacks, brought in from the
// player's own PS3 copy and converted to the PS4 format, as an overlay folder.
//
//   u2import --ps4 <PS4 game folder> --ps3 <PS3 base folder> [--ps3-dlc <PS3 DLC folder>] --out <folder>
//            [--ps3-data <PS3 game-data folder>] [--dns <IPv4>] [--ticket <file>] [--groups A,B,C,D,E] [--speech-langs english,...] [--no-dlc-ruins]
//            [--drop-navmesh] [--only REGEX] [--ps3-elf EBOOT.elf] [--objdump PATH] [--ffmpeg PATH] [--force] [--update] [--validate]
//            [--keep-ps3]
//        u2import --keep-ps3-only | --keep-ps3-off --out <folder> [--ps3 ... --ps3-dlc ... --ps3-data ... --ps3-elf ...]
//        u2import --validate-twins --ps4 <folder> --ps3 <folder> [--ps3-dlc <folder>] --work <folder>   (maintainers)
//   u2import --shipped-id          the fingerprint of the installed import (the launcher compares it with state.json)
//
//   --ps4      the Collection's game folder (holds u2data/) or u2data itself
//   --ps3      PS3 Uncharted 2 (GOTY NPUA80698): USRDIR, its parent or build/main (archives + all-patches.psarc)
//   --ps3-dlc  an install with dlc-map1/2.psarc (RPCS3 dev_hdd0/game/<id>, its USRDIR or build/main; the launcher picks
//              it); without it the map packs (groups C, D) are skipped. With it the Ruins is map pack 1's
//              (--no-dlc-ruins keeps the PS4 base Ruins). Its title updates (dlc-patch*) are read only for group F.
//   --ps3-data the PS3 game-data folder (RPCS3 dev_hdd0/game or a <id>DATA2 folder): net-patch9.bin and the server's
//              map spawn paks
//   --dns      the Uncharted 2 community server DNS: the online library (u3mp/patcher/online/u3_online.dll,
//              --fetch-game-data-u2) downloads that game data into <out>/servers/<id>/data2/NPUA80698DATA2 (one folder
//              per server, u3mp/patcher/importer/servers.hpp), read before --ps3-data
//   --ticket   a file with the player's NP ticket for that server (the launcher keeps it while the game runs): the download
//              hands it to the server's ticket check first, as PS3 Uncharted 2 does (a server may serve its game data only
//              after it); never printed
//   --server-only  the server phase, no full import: the set of the server the DNS names (its converted net-patch9,
//              spawn packages and registries, kept in <out>/servers/<id>/out) is put in place, or made first when there
//              is none or its game data changed (only the steps that read it run again); --no-check: that server's game
//              data was checked since the launcher started (nothing is asked from it)
//   --out     the "U2 Multiplayer" folder, laid out like Uncharted 3's "U3 Multiplayer":
//                <out>/state.json, <out>/import.log
//                <out>/recipe/work/u2data/build/main/...  the overlay: only converted files and the registries
//                <out>/recipe/scratch                     caches (removable)
//                <out>/recipe/_recipe                     the import list and the importer fingerprint of the last run,
//                                                         items.json: a copy of state.json's item records
//                <out>/image                              the menu overlay (u2import --overlay, made by the launcher)
//                <out>/tools                              tool files of this import
//                <out>/ps3-reads.txt, <out>/ps3-kept      the PS3 files the imports read, and the kept copy of them
//   --keep-ps3       after a full import that worked, keep only the PS3 files updates need in <out>/ps3-kept (hard links
//                    on the same drive, verified copies otherwise); --keep-ps3-only keeps them now (no import),
//                    --keep-ps3-off deletes the kept copy. state.json "ps3_kept": {complete, files, size, copied_size,
//                    folder, error}. An input (--ps3, --ps3-dlc, --ps3-elf) whose folder is gone or that is not given is
//                    read from the kept copy when it is complete; the kept game data comes after --ps3-data's.
//
// Rule: what the PS4 game has (skin, map, picture, sound ...) stays the PS4 one; only what it lacks is imported. Every
// row of u2mp/docs/import-list.tsv (group, key, PS3 source, size, SHA-1) is checked against the PS4 game first; PS3
// inputs are checked by SHA-1. Groups: A skins, B the Fort as the PS3 patch made it, C map pack 1, D map pack 2, E base
// extras (props, banks, music, DLC character voices, The Plaza), F optional (only with --groups F). A row with status
// ps3_newer is converted even though PS4 has the file: PS4's copy is an older or incomplete build of it.
//
// The steps run like Uncharted 3's recipe: a step whose fingerprint (this program, the inputs and options, and for the
// later steps what the first step made) and outputs are unchanged since its last good run is skipped (the log says why a
// step runs); within a step a converted file whose input SHA-1 and converter version are unchanged is kept (so a
// rerun after an update costs about a second). Progress: lines "@U2MP <json>".
// Nothing is written outside --out.
#include "u2conv.hpp"
#include "dcconv.hpp"        // u3mp/patcher/tools/fixes/dctools: aim_settings_convert
#include "servers.hpp"       // u3mp/patcher/importer: the server sets
#include "folder_lock.h"   // launcher-qt/native/folder_lock.h: one importer at a time
#include "log_history.h"   // launcher-qt/native/log_history.h
#include "port.h"          // launcher-qt/native/port.h: library names

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include "sha1.h"   // launcher-qt/native/sha1.h: Windows keeps bcrypt
#include <ctime>
#include <unistd.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <regex>
#include <atomic>
#include <exception>
#include <optional>
#include <thread>

using namespace u2imp;

std::string shipped_id_text();   // the fingerprint of the installed import (end of this file)

namespace u2imp {

// ------------------------------------------------------------------------------------------------ small text helpers
std::string sha1_hex(const Bytes &b);   // u2imp.cpp below

std::vector<std::string> splitlines(const std::string &t, bool keepends) {
    std::vector<std::string> out;
    size_t a = 0, i = 0;
    while (i < t.size()) {
        const uint8_t c = uint8_t(t[i]);
        size_t brk = 0;
        if (c == '\r') brk = i + 1 < t.size() && t[i + 1] == '\n' ? 2 : 1;
        else if (c == '\n' || c == '\v' || c == '\f' || c == 0x1c || c == 0x1d || c == 0x1e || c == 0x85) brk = 1;
        if (!brk) {
            i++;
            continue;
        }
        out.push_back(t.substr(a, (keepends ? i + brk : i) - a));
        i += brk;
        a = i;
    }
    if (a < t.size()) out.push_back(t.substr(a));
    return out;
}
namespace {
bool py_space(uint8_t c) { return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x1f) || c == 0x85 || c == 0xa0; }
}  // namespace
std::string pystrip(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && py_space(uint8_t(s[a]))) a++;
    while (b > a && py_space(uint8_t(s[b - 1]))) b--;
    return s.substr(a, b - a);
}
std::vector<std::string> split_ws(const std::string &s, int max) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && py_space(uint8_t(s[i]))) i++;
        if (i >= s.size()) break;
        if (max >= 0 && int(out.size()) == max) {   // the rest, with its trailing white space removed
            size_t e = s.size();
            while (e > i && py_space(uint8_t(s[e - 1]))) e--;
            out.push_back(s.substr(i, e - i));
            break;
        }
        size_t j = i;
        while (j < s.size() && !py_space(uint8_t(s[j]))) j++;
        out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}
std::string latin1_utf8(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c < 0x80) o += char(c);
        else o += char(0xc0 | c >> 6), o += char(0x80 | (c & 0x3f));
    }
    return o;
}
std::string utf8_latin1(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned char c = uint8_t(s[i]);
        if (c >= 0xc0 && c < 0xc4 && i + 1 < s.size()) o += char(((c & 3) << 6) | (uint8_t(s[++i]) & 0x3f));
        else o += char(c);
    }
    return o;
}
std::string py_repr(const std::string &s) {
    const bool dq = s.find('\'') != std::string::npos && s.find('"') == std::string::npos;
    const char q = dq ? '"' : '\'';
    std::string o(1, q);
    for (unsigned char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == uint8_t(q)) o += std::string("\\") + char(q);
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20 || (c >= 0x7f && c <= 0xa0) || c == 0xad) o += fmt("\\x%02x", c);
        else if (c >= 0x80) o += char(0xc0 | c >> 6), o += char(0x80 | (c & 0x3f));
        else o += char(c);
    }
    return o + q;
}
std::string py_list(const std::vector<std::string> &v) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) o += (i ? ", " : "") + py_repr(v[i]);
    return o + "]";
}
std::string basename(const std::string &key) {
    const size_t s = key.find_last_of("/\\");
    return s == std::string::npos ? key : key.substr(s + 1);
}

fs::path patcher_dir() { return exe_dir().parent_path() / "patcher"; }   // u2mp/bin/u2import.exe -> u2mp/patcher
fs::path launcher_root() { return exe_dir().parent_path().parent_path(); }

}  // namespace u2imp

namespace {

const char *CONV_VERSION = "8";        // bump when a converter changes its output: those files are converted again
const char *SKIN_VERSION = "twin4";    // mp-hero skins: PS4-twin build first, re-textured materials kept from PS3; older builds are redone; twin4: the donor material rules of 2026-12-18 (IMPORT.md)
const char *ACTOR_VERSION = "u2ag5";   // actor27 paks: U2 artgroup / lookup / LEVEL_PATS layout, props, anims; same-object template materials; ag4: retail textures by path; ag5: skeleton group table (two u16)
// the server's level packages (pak22): sv3 = packages that mix kinds converted into several (a stage's level data in
// its own package, art groups as actor packages its levels load), mesh triangle counts from the index data when a mesh
// gives none, empty collection slots
const char *SERVER_LEVEL_VERSION = "sv3";
// PS3 speech language -> PS4 speech archive (<name>_ps4.psarc). NPUA80698 is the North American release: its Spanish /
// Portuguese tracks are taken as the Latin American Spanish / Brazilian Portuguese the PS4 game has.
const std::map<std::string, std::string> SPEECH_LANGS = {{"english", "english"}, {"french", "french"}, {"spanish", "sam-spanish"}, {"portuguese", "brazilian"}};
const std::string OUT_MAIN = "u2data/build/main";
// PS3 sources of the GOTY release (NPUA80698 1.10: base archives + all-patches.psarc) and the map packs
bool goty(const std::string &source) { return source == "patch" || source == "base" || source == "dlc-map2" || source == "dlc-map1"; }

bool isfile(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}
bool isdir(const fs::path &p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}
long long fsize(const fs::path &p) {
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    return ec ? -1 : (long long)n;
}
double seconds_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }
std::string join_notes(const std::vector<std::string> &v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? "; " : "") + v[i];
    return s;
}
std::string cut(const std::string &s, size_t n) { return s.size() > n ? s.substr(0, n) : s; }
std::string text_of(const Value *v) { return v && v->kind == Value::String ? v->s : ""; }

// a JSON value with every object's keys sorted (json.dump(sort_keys=True))
Value sorted_keys(const Value &v) {
    Value o = v;
    if (o.kind == Value::Object) {
        std::stable_sort(o.fields.begin(), o.fields.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (auto &f : o.fields) f.second = sorted_keys(f.second);
    } else if (o.kind == Value::Array)
        for (auto &x : o.items) x = sorted_keys(x);
    return o;
}

struct Args {
    std::string ps4, ps3, ps3_dlc, ps3_data, out, groups = "A,B,C,D,E", speech_langs, list, only, ffmpeg, ps3_elf, objdump, dns, ticket, jobs;   // jobs: conversion threads (default up to 8)
    bool dlc_ruins = false, no_dlc_ruins = false, drop_navmesh = false, no_verify = false, update = false, force = false, validate = false;
    bool server_only = false, no_check = false, no_fetch = false;   // --no-fetch (with --server-only): Importer::place   // --server-only: the server phase (servers.hpp); --no-check: checked since the launcher started
    std::string server_data;                      // --server-data-from <folder> (tests): a local game-data folder instead of the download
    bool keep_ps3 = false, keep_ps3_only = false, keep_ps3_off = false;   // the kept PS3 files (<out>/ps3-kept)
};

struct Row {
    std::map<std::string, std::string> f;
    const std::string &operator[](const std::string &k) const {
        static const std::string none;
        const auto it = f.find(k);
        return it == f.end() ? none : it->second;
    }
};

std::vector<Row> read_list(const fs::path &path) {
    std::vector<Row> rows;
    const std::string t = read_text(path);
    std::vector<std::string> lines;
    size_t a = 0;
    for (size_t i = 0; i <= t.size(); i++)
        if (i == t.size() || t[i] == '\n') {
            if (i > a || i < t.size()) lines.push_back(t.substr(a, i - a));
            a = i + 1;
        }
    if (lines.empty()) return rows;
    auto cells = [](std::string l) {
        if (!l.empty() && l.back() == '\r') l.pop_back();   // a CRLF checkout
        return split(l, '\t');
    };
    const auto head = cells(lines[0]);
    for (size_t i = 1; i < lines.size(); i++) {
        const auto v = cells(lines[i]);
        if (v.size() < head.size()) continue;
        Row r;
        for (size_t k = 0; k < head.size(); k++) r.f[head[k]] = v[k];
        rows.push_back(r);
    }
    return rows;
}

std::vector<std::string> listdir_sorted(const fs::path &d) {
    std::vector<std::string> v;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(d, ec)) v.push_back(S(e.path().filename()));
    std::sort(v.begin(), v.end());
    return v;
}
std::string upper(std::string s) {
    for (char &c : s) c = char(toupper(uint8_t(c)));
    return s;
}

// ------------------------------------------------------------------------------------------------ SHA-1 memo
// The verified SHA-1 of a source, kept in <out>/work/sha1-cache.json while its container (the psarc archive holding
// the member, or the loose file) keeps the same size and write time: an update run then checks an unchanged source
// without reading and hashing it again, the way the step fingerprint trusts the archives' size and mtime.
struct Sha1MemoEntry {
    long long size = 0, mtime = 0;
    std::string sha;
};
std::map<std::string, Sha1MemoEntry> sha1_memo;
bool sha1_memo_loaded = false, sha1_memo_dirty = false;

void sha1_memo_load(const fs::path &work) {
    if (sha1_memo_loaded) return;
    sha1_memo_loaded = true;
    const auto v = try_json(work / "sha1-cache.json");
    if (!v || !v->is_object()) return;
    const Value *ver = v->get("version"), *es = v->get("entries");
    if (!ver || ver->kind != Value::Int || ver->i != 1 || !es || !es->is_object()) return;
    for (const auto &[k, e] : es->fields) {
        const Value *sz = e.get("size"), *mt = e.get("mtime"), *sh = e.get("sha1");
        if (sz && mt && sh && sz->kind == Value::Int && mt->kind == Value::Int && sh->kind == Value::String)
            sha1_memo[k] = {sz->i, mt->i, sh->s};
    }
}

void sha1_memo_save(const fs::path &work) {
    if (!sha1_memo_dirty) return;
    Value es = Value::object();
    for (const auto &[k, e] : sha1_memo)
        es.set(k, obj({{"size", num(e.size)}, {"mtime", num(e.mtime)}, {"sha1", str(e.sha)}}));
    const Value v = obj({{"version", num(1)}, {"entries", es}});
    try {
        std::error_code ec;
        fs::create_directories(work, ec);
        write_text(work / "sha1-cache.json", dumps(v));
        sha1_memo_dirty = false;
    } catch (const std::exception &) {
    }
}

bool sha1_memo_stamp(const fs::path &container, long long &size, long long &mtime) {
#ifndef _WIN32
    std::error_code ec;   // the stamp is only compared with itself, on this machine
    if (!fs::is_regular_file(container, ec)) return false;
    size = (long long)fs::file_size(container, ec);
    if (ec) return false;
    mtime = (long long)fs::last_write_time(container, ec).time_since_epoch().count();
    return !ec;
#else
    WIN32_FILE_ATTRIBUTE_DATA d = {};
    if (!GetFileAttributesExW(container.wstring().c_str(), GetFileExInfoStandard, &d)) return false;
    if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    size = (long long)((uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow);
    mtime = (long long)((uint64_t(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime);
    return true;
#endif
}
std::string sha1_memo_key(const Entry &e) { return e.path.empty() ? e.arc_path + "::" + std::to_string(e.index) : S(e.path); }
fs::path sha1_memo_container(const Entry &e) { return e.path.empty() ? P(e.arc_path) : e.path; }

bool sha1_memo_get(const Entry &e, std::string &sha) {
    long long size, mtime;
    if (!sha1_memo_stamp(sha1_memo_container(e), size, mtime)) return false;
    const auto it = sha1_memo.find(sha1_memo_key(e));
    if (it == sha1_memo.end() || it->second.size != size || it->second.mtime != mtime) return false;
    sha = it->second.sha;
    return true;
}
bool sha1_memo_get(const fs::path &p, std::string &sha) {
    long long size, mtime;
    if (!sha1_memo_stamp(p, size, mtime)) return false;
    const auto it = sha1_memo.find(S(p));
    if (it == sha1_memo.end() || it->second.size != size || it->second.mtime != mtime) return false;
    sha = it->second.sha;
    return true;
}
void sha1_memo_put(const Entry &e, const std::string &sha) {
    long long size, mtime;
    if (!sha1_memo_stamp(sha1_memo_container(e), size, mtime)) return;
    const std::string k = sha1_memo_key(e);
    const auto it = sha1_memo.find(k);
    if (it != sha1_memo.end() && it->second.size == size && it->second.mtime == mtime && it->second.sha == sha) return;
    sha1_memo[k] = {size, mtime, sha};
    sha1_memo_dirty = true;
}
void sha1_memo_put(const fs::path &p, const std::string &sha) {
    long long size, mtime;
    if (!sha1_memo_stamp(p, size, mtime)) return;
    const std::string k = S(p);
    const auto it = sha1_memo.find(k);
    if (it != sha1_memo.end() && it->second.size == size && it->second.mtime == mtime && it->second.sha == sha) return;
    sha1_memo[k] = {size, mtime, sha};
    sha1_memo_dirty = true;
}

// ------------------------------------------------------------------------------------------------ kept PS3 files
// The Multiplayer tab's opt-in "keep only the PS3 files updates need" (only to save disk space), as Uncharted 3's
// (u3mp/patcher/importer/ps3keep.cpp). <out>/ps3-kept holds just the PS3 files the import reads, in the layout of the
// player's folders:
//   ps3-kept/<id>/<folder name>/...   one per PS3 folder (id = folder name + hash of its path): the GOTY's USRDIR
//                                     (--ps3), the DLC folder (--ps3-dlc), the game-data folder (--ps3-data, or the
//                                     RPCS3 dev_hdd0/game folder the PS3 folders are in)
//   ps3-kept/elf/EBOOT.elf            the decrypted EBOOT.elf when it is not in the GOTY's USRDIR
//   ps3-kept/manifest.json            what is kept, how (hard link or verified copy), which input each folder stands
//                                     for ("inputs"), complete or not
// Which files: the ones the imports recorded (<out>/ps3-reads.txt) plus what a full import reads (every archive and
// loose file the PS3 copy mounts, the EBOOT.elf, net-patch9.bin and the spawn packages of the game data; the download in
// <out>/ps3-data2 is in <out> already). On the same drive the files are hard links; on another drive they are copied
// and compared with the source. Later imports read a kept folder only for an input whose own folder is gone (or not
// given); the kept game data comes after every game-data folder of the player's.
const char *KEPT = "ps3-kept";
const char *READS = "ps3-reads.txt";

// a path to compare: absolute, normalised, '/' separators; lower case where file names are (Windows, macOS)
std::string pkey(const fs::path &p) {
    std::error_code ec;
    std::string s = S(fs::absolute(p, ec).lexically_normal());
    std::replace(s.begin(), s.end(), '\\', '/');
    while (s.size() > 1 && s.back() == '/') s.pop_back();
#if defined(_WIN32) || defined(__APPLE__)
    s = lower(s);
#endif
    return s;
}
fs::path absn(const fs::path &p) {   // absolute, normalised, no trailing separator
    std::error_code ec;
    fs::path a = fs::absolute(p, ec).lexically_normal();
    if (a.filename().empty() && a.has_relative_path()) a = a.parent_path();
    return a;
}
bool under(const fs::path &file, const fs::path &root) { return starts(pkey(file), pkey(root) + "/"); }
std::string root_id(const fs::path &root) {
    const std::string name = S(absn(root).filename());
    return (name.empty() ? "root" : name) + "-" + sha256_hex(pkey(root)).substr(0, 8);
}
std::string rel_slash(const fs::path &file, const fs::path &root) {   // file under root (under()): its path below root
    const std::string rs = S(absn(root));
    const bool sep = !rs.empty() && (rs.back() == '/' || rs.back() == '\\');   // a drive or file system root
    std::string r = S(absn(file)).substr(rs.size() + (sep ? 0 : 1));
    std::replace(r.begin(), r.end(), '\\', '/');
    return r;
}
long long mtime_of(const fs::path &p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return ec ? 0 : (long long)t.time_since_epoch().count();
}
bool is_elf(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    char m[4] = {};
    return f.read(m, 4) && !std::memcmp(m, "\x7f" "ELF", 4);
}

// a copy compared with its source (SHA-256), with the source's time (the import's fingerprints include it)
std::string copy_verified(const fs::path &src, const fs::path &dst) {
    const fs::path tmp = P(S(dst) + ".part");
    Sha256 h;
    {
        std::ifstream fi(src, std::ios::binary);
        std::ofstream fo(tmp, std::ios::binary | std::ios::trunc);
        std::vector<char> buf(8 << 20);
        while (fi) {
            fi.read(buf.data(), std::streamsize(buf.size()));
            const std::streamsize n = fi.gcount();
            if (n <= 0) break;
            h.update(buf.data(), size_t(n));
            fo.write(buf.data(), n);
        }
        if (!fi.eof() || !fo) throw std::runtime_error("cannot copy " + S(src) + " to " + S(tmp));
    }
    const std::string want = h.hex();
    std::error_code ec;
    if (sha256_file(tmp) != want) {
        fs::remove(tmp, ec);
        throw std::runtime_error("the copy of " + S(src) + " differs from the original");
    }
    fs::rename(tmp, dst);
    fs::last_write_time(dst, fs::last_write_time(src, ec), ec);
    return want;
}

class Importer {
public:
    explicit Importer(const Args &a) : a(a) {
        out = fs::absolute(P(a.out));
        files = out / "recipe" / "work";   // the converted files (the game's overlay folder)
        main = files / P(OUT_MAIN);
        work = out / "recipe" / "scratch";
        state_file = out / "state.json";
        if (auto s = try_json(state_file); s && s->is_object()) state = *s;
        else state = Value::object();
        prev_status = text_of(state.get("status"));
        // no item records in state.json (it was lost, or the folder was copied without it): the copy kept beside the
        // converted files (save()), so those files are reused, not converted again
        if (!state.get("items") || !state.get("items")->is_object() || state.get("items")->fields.empty()) {
            if (auto r = try_json(records_file()); r && r->is_object()) state.set("items", *r);
            else state.set("items", Value::object());
        }
    }
    int run();
    int keep_command();   // --keep-ps3-only / --keep-ps3-off: only the kept PS3 files, no import

private:
    Args a;
    // the PS3 inputs this run reads: as given, or (for one whose folder is gone or that is not given) the kept copy
    std::string ps3_dir, dlc_dir, elf_arg;
    std::vector<fs::path> kept_data;   // the kept game-data folders: read after the player's own
    fs::path out, files, main, work, state_file;
    Value state;
    std::string prev_status;
    std::unique_ptr<PS3> ps3;
    std::unique_ptr<PS4> ps4;
    std::set<std::string> music_refs_, langs;
    std::multiset<std::string> later_outs_;   // step_items: the files the later rows of a conversion batch wrote
    std::string ffmpeg;
    bool dlc_ruins = false;
    std::vector<Row> rows;
    std::map<std::string, std::string> level_txt;   // level -> its PS3 .txt (latin-1)
    std::string exe_digest, base_digest;
    bool state_dirty = false;
    FILE *logf = nullptr;
    Context ctx;

    Value &items() { return *state.get("items"); }
    Value *item(const std::string &key) { return items().get(key); }

    void lg(const std::string &text) {
        log(text);
        if (logf) {
#ifdef _WIN32
            SYSTEMTIME t;
            GetLocalTime(&t);
            std::fprintf(logf, "%02d:%02d:%02d %s\n", t.wHour, t.wMinute, t.wSecond, text.c_str());
#else
            const std::time_t now = std::time(nullptr);
            std::tm t{};
            localtime_r(&now, &t);
            std::fprintf(logf, "%02d:%02d:%02d %s\n", t.tm_hour, t.tm_min, t.tm_sec, text.c_str());
#endif
            std::fflush(logf);
        }
    }

    // the item records also live in recipe/_recipe/items.json, beside the converted files they describe
    fs::path records_file() const { return out / "recipe" / "_recipe" / "items.json"; }

    void save() {
        const fs::path tmp = S(state_file) + ".tmp";
        write_text(tmp, dump_indent1(sorted_keys(state)));
        try {   // only a copy: state.json stays the record
            std::error_code ec;
            fs::create_directories(records_file().parent_path(), ec);
            write_text(records_file(), dumps(sorted_keys(items())));
        } catch (const std::exception &) {
        }
        // a sync client or a virus scanner may hold state.json for a moment: retry
        for (int i = 0; i < 40; i++) {
#ifdef _WIN32
            const bool replaced = MoveFileExW(tmp.wstring().c_str(), state_file.wstring().c_str(), MOVEFILE_REPLACE_EXISTING);
#else
            const bool replaced = std::rename(tmp.c_str(), state_file.c_str()) == 0;
#endif
            if (replaced) {
                state_dirty = false;
                return;
            }
            if (i == 39) throw std::runtime_error("PermissionError: cannot replace " + S(state_file));
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }

    fs::path out_path(const std::string &rel) {
        const fs::path p = main / P(rel);
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        return p;
    }

    // the converted file of an item that no longer has it (not imported any more, failed, or now written elsewhere):
    // deleted, so only the files of this import stay in the overlay (registries() counts every file there)
    void drop_old_out(const std::string &key, const std::string &new_out) {
        const Value *old = item(key);
        const std::string o = old ? text_of(old->get("out")) : "";
        if (o.empty() || o == new_out) return;
        // a later row of the same conversion batch wrote this file already (step_items runs them on threads): one
        // after the other it would be removed here and written again, so it stays
        if (later_outs_.count(o)) return;
        for (const auto &[k, it] : items().fields)   // another item writes the same file
            if (k != key && text_of(it.get("out")) == o && text_of(it.get("status")) == "ok") return;
        std::error_code ec;
        if (fs::remove(files / P(o), ec)) lg("removed " + o + " (" + key + " has no converted file now)");
    }

    void set_item(const std::string &key, const std::string &status, const std::string &group, std::vector<std::pair<std::string, Value>> kw) {
        std::string new_out;
        for (const auto &[k, v] : kw)
            if (k == "out") new_out = text_of(&v);
        drop_old_out(key, status == "ok" ? new_out : "");
        Value it = Value::object();
        it.set("status", str(status));
        it.set("group", str(group));
        for (auto &[k, v] : kw) it.set(k, v);
        it.set("conv", str(CONV_VERSION));
        items().set(key, it);
        state_dirty = true;
    }

    bool done_before(const std::string &key, const std::string &src_sha) {
        const Value *it = item(key);
        if (a.force || !it || text_of(it->get("conv")) != CONV_VERSION || text_of(it->get("src_sha1")) != src_sha) return false;
        const std::string k = lower(key);
        if (starts(k, "actor27/mp-hero") && text_of(it->get("skin")) != SKIN_VERSION) return false;
        if (starts(k, "actor27/") && text_of(it->get("actor")) != ACTOR_VERSION) return false;
        if (server_package(key, *it) && starts(k, "pak22/") && text_of(it->get("level")) != SERVER_LEVEL_VERSION) return false;
        if (text_of(it->get("status")) != "ok") return false;
        if (text_of(it->get("own")) == "no") return true;   // a server package of only art groups: no file of its own
        const fs::path o = files / P(text_of(it->get("out")));
        const Value *sz = it->get("size");
        return isfile(o) && sz && sz->kind == Value::Int && fsize(o) == sz->i;
    }

    // a converted file: status ok, its output and size
    void record(const std::string &key, const std::string &group, const std::string &rel, std::vector<std::pair<std::string, Value>> kw) {
        const std::string o = OUT_MAIN + "/" + rel;
        kw.insert(kw.begin(), {"out", str(o)});
        set_item(key, "ok", group, kw);
        Value &it = *item(key);
        const std::string k = lower(key);
        if (starts(k, "actor27/mp-hero")) it.set("skin", str(SKIN_VERSION));
        if (starts(k, "actor27/")) it.set("actor", str(ACTOR_VERSION));
        if (starts(k, "pak22/") && server_package(key, it)) it.set("level", str(SERVER_LEVEL_VERSION));
        it.set("size", num(fsize(files / P(o))));
    }

    // (entry, bytes) of the PS3 file of a row, checked by SHA-1; throws std::out_of_range with the reason. A row
    // already done (need_data false) is checked from the SHA-1 memo, so an unchanged source is not read again.
    std::pair<const Entry *, Bytes> source(const Row &row, bool need_data) {
        auto cands = ps3->candidates(row["key"]);
        if (cands.empty()) throw std::out_of_range("not in the given PS3 folders (needs " + row["ps3_source"] + ")");
        const std::string want = row["sha1"];
        std::vector<std::string> mism;
        // the listed source first, then the GOTY copies, the BCUS title updates (dlc-patch*) last
        std::stable_sort(cands.begin(), cands.end(), [&](const Entry *x, const Entry *y) {
            const auto kx = std::make_pair(x->source != row["ps3_source"], !goty(x->source)), ky = std::make_pair(y->source != row["ps3_source"], !goty(y->source));
            return kx < ky;
        });
        for (const Entry *e : cands) {
            if (want.empty() || a.no_verify) return {e, need_data ? e->read() : Bytes{}};
            if (need_data) {
                Bytes data = e->read();
                const std::string sha = sha1_hex(data);
                sha1_memo_put(*e, sha);
                if (sha == want) return {e, std::move(data)};
            } else {
                std::string sha;
                if (!sha1_memo_get(*e, sha)) {
                    sha = sha1_hex(e->read());
                    sha1_memo_put(*e, sha);
                }
                if (sha == want) return {e, Bytes{}};
            }
            mism.push_back(e->where());
        }
        std::string w;
        for (size_t i = 0; i < mism.size() && i < 3; i++) w += (i ? "; " : "") + mism[i];
        throw std::out_of_range("SHA-1 differs from the import list in " + w);
    }

    // "" when PS4 lacks the file, else why it stays the PS4 one
    std::string ps4_has(const Row &row) {
        const std::string k = lower(row["key"]);
        if (starts(k, "sound1/speech/")) {
            const std::string lang = split(k, '/')[2];
            const auto l4 = SPEECH_LANGS.find(lang);
            if (l4 == SPEECH_LANGS.end() || !ps4->speech.count(l4->second)) return "no PS4 speech language for " + lang;
            if (!langs.count(l4->second)) return "language not selected";
            return ps4->speech.at(l4->second).count(basename(k)) ? "PS4 " + l4->second + " speech has it" : "";
        }
        if (starts(k, "sound1/music/")) {
            if (ps4->has(k)) return "PS4 has it";
            const auto name = music_name(basename(k).substr(0, basename(k).size() - 5));
            if (!name) return "PS4 music settings do not use it";
            if (ps4->has("sound1/music/" + *name + ".xvag")) return "PS4 music settings do not use it (PS4 plays its own renumbered copy " + *name + ")";
            return "";
        }
        if ((k == "pak22/ruins-multi.pak" || k == "pak22/ruins-multi-ingame10.pak") && dlc_ruins) return "";
        // PS4 has the file, but an older or incomplete build of it: the PS3 one is converted over it (The Fort as the
        // PS3 patch remade it; The Plaza with its baked level lightmap, which the PS4 copy lacks)
        if (row["status"] == "ps3_newer") return "";
        if (ends(k, ".txt") && starts(k, "pak22/")) return "";
        return ps4->has(k) ? "PS4 has it" : "";
    }

    // the track name the PS4 music settings use for a PS3 track: the same name, else the one name with the same title
    // after the track number (PS4 renumbered the tracks)
    std::optional<std::string> music_name(const std::string &stem) {
        const std::string s = lower(stem);
        for (const std::string &r : music_refs_)
            if (lower(r) == s) return r;
        auto title = [](const std::string &x) {
            if (x.size() > 1) {
                size_t i = 0;
                while (i < x.size() && isdigit(uint8_t(x[i]))) i++;
                if (i > 0 && i < x.size() && x[i] == '_') return x.substr(i + 1);
            }
            return x;
        };
        std::vector<std::string> same;
        for (const std::string &r : music_refs_)
            if (title(lower(r)) == title(s)) same.push_back(r);
        if (same.size() == 1) return same[0];
        return std::nullopt;
    }

    // ---------------------------------------------------------------------------------------------- converters
    Converted conv_xvag(const Row &row, const Entry &entry, const Bytes &data) {
        const std::string k = row["key"];
        std::string rel;
        if (starts(lower(k), "sound1/speech/")) rel = "sound1/speech/" + SPEECH_LANGS.at(split(lower(k), '/')[2]) + "/" + basename(entry.key);
        else if (starts(lower(k), "sound1/music/")) {
            const std::string b = basename(entry.key);
            rel = "sound1/music/" + music_name(b.substr(0, b.size() - 5)).value_or("None") + ".xvag";
        } else
            rel = k.substr(0, k.rfind('/')) + "/" + basename(entry.key);
        write_bytes(out_path(rel), xvag_convert(data));
        return {rel, {}};
    }

    Converted conv_bank(const Row &, const Entry &entry, const Bytes &data) {
        std::string note;
        const Bytes o = bank_convert(data, ffmpeg, note);
        const std::string rel = "sound1/banks/ps4/" + basename(entry.key);
        write_bytes(out_path(rel), o);
        return {rel, {note}};
    }

    fs::path src_file(const Entry &entry, const Bytes &data) {
        const fs::path d = work / "src";
        std::error_code ec;
        fs::create_directories(d, ec);
        const fs::path p = d / P(basename(entry.key));
        std::lock_guard<std::mutex> l(src_files_lock());   // another conversion may write the same file
        if (!(isfile(p) && fsize(p) == (long long)data.size())) write_bytes(p, data);
        return p;
    }

    Converted conv_actor(const Row &, const Entry &entry, const Bytes &data) { return convert_actor(ctx, entry, src_file(entry, data)); }

    Converted conv_level(const Row &, const Entry &entry, const Bytes &data) {
        const fs::path src = src_file(entry, data);
        const std::string rel = "pak22/ps4/" + basename(entry.key);
        return {rel, convert_level(ctx, src, out_path(rel))};
    }

    // ---------------------------------------------------------------------------------------------- steps
    std::string step_fingerprint(const std::string &sid, bool first, Value *parts = nullptr);
    bool step_outputs_ok(const std::string &sid);
    void step_items();
    fs::path data2;   // <out>/servers/<id>/data2/NPUA80698DATA2 when it holds usable game data (downloaded): read first
    std::string data2_fail;   // why this run's game-data download gave nothing usable ("" when it did, or none ran)
    // the server set this run reads and keeps: the DNS's in the server phase; the import's own, "base" (made from the
    // player's copies alone, no server data)
    std::string set_id() const { return a.server_only ? servers::id_of(a.dns) : std::string("base"); }
    std::string fetch_data2(const std::string &elf, const fs::path &target, const fs::path &same_as, bool &same);
    void ensure_data2(const std::string &elf);
    std::string data2_digest();
    std::vector<fs::path> ps3_data_roots();
    // own: only the player's folders (not the download in <out>/ps3-data2, not the kept copy)
    std::vector<fs::path> ps3_data_candidates(bool own = false);
    std::optional<fs::path> ps3_data_pak22(bool own = false);
    std::optional<fs::path> ps3_data_file(const std::string &name, bool own = false);
    // kept PS3 files
    Value kept_manifest();
    void use_kept();
    std::string own_elf();
    std::vector<fs::path> own_data_files();
    void ps3_record(const std::string &elf);
    Value ps3_keep();
    void net_spawn_paks();
    void net_skins(const fs::path &dir, std::set<std::string> &now);
    // the game data's pak22 folder ("" none); a record of the net packages step; a pak patched with a diff of the game data
    fs::path server_pak_dir();
    fs::path server_skin_dir();
    fs::path server_text_dir();
    bool server_package(const std::string &key, const Value &it) const;
    std::optional<fs::path> patched_pak(const std::string &file, const fs::path &diff, std::string &why);
    std::optional<fs::path> server_net_pak(std::string &label);
    void net_patch();
    void audio_records();
    void aim_settings();
    void net_images();
    void particles();
    void registries();
    void texts();
    int finish(const std::string &status, std::vector<std::pair<std::string, Value>> kw = {});

    // the server sets (servers.hpp): what of this import depends on the server's game data, kept per server
    struct Part {
        std::vector<std::string> keys, files;   // item records; files relative to recipe/work
    };
    Part server_part();
    Value server_records(const Part &p);
    void put_server_records(const Value &r);
    bool server_set_fits(std::string &why);
    std::optional<servers::Build> build;   // a server phase making its set on top of the import
    Part part_before;
    std::optional<servers::Set> set_before;   // a server phase: the set in place when it started (none: no set yet)
    servers::Set keep_server_set();
    int place();                // --server-only --no-fetch
    void settle(bool force);    // a server phase that failed: this server's set or the import's own goes in place
    void tell_changed(const servers::Set &now);
};

int Importer::run() {
    std::error_code ec;
    // --server-only (the launcher: before the game starts, when the DNS changed, once per launcher start) needs a
    // finished import of this importer: else exit 3 and the launcher runs the import instead
    if (a.server_only) {
        const bool done = prev_status == "imported" || prev_status == "partial";
        if (!done || text_of(state.get("recipe_id")) != shipped_id_text()) {
            const std::string note = done ? "an update of the import is due first: the import runs it" : "no finished import yet";
            event(obj({{"phase", str("server")}, {"status", str("later")}, {"note", str(note)}}));
            log("server phase: later: " + note);
            return 3;
        }
        event(obj({{"phase", str("server")}, {"status", str("running")}, {"id", str(servers::id_of(a.dns))}, {"stage", str("check")},
                   {"note", str("Server data " + servers::id_of(a.dns) + ": checking...")}}));
    }
    // the folders of a "U2 Multiplayer" folder, named as in "U3 Multiplayer" (image: the launcher's menu overlay)
    for (const fs::path &d : {out / "image", out / "tools", out / "recipe" / "_recipe", work, files})
        fs::create_directories(d, ec);
    // a full run starts a new log (it grew with every import before), the earlier ones kept LOG_DAYS days as
    // import.<date>.log; an --only run and a server phase add to the last one
    const bool fresh_log = a.only.empty() && !a.server_only;
    if (fresh_log) keep_log_history(out / "import.log");
#ifdef _WIN32
    logf = _wfopen((out / "import.log").wstring().c_str(), fresh_log ? L"wb" : L"ab");
#else
    logf = std::fopen((out / "import.log").c_str(), fresh_log ? "wb" : "ab");
#endif
    lg("=== u2mp import " + now_text() + (a.server_only ? (a.no_fetch ? " (server set before the game starts)" : " (server phase)") : "") +
       " (converter " + CONV_VERSION + ")");
    if (a.server_only && a.no_fetch) {
        const int placed = place();
        if (placed != 4) return placed;
        a.no_fetch = false;
        a.no_check = true;   // this server's own copy, no server asked
    }
    // a server phase leaves the import's status as it is (cut off part-way, the import stays "imported"; finish() puts
    // the previous set back when it fails)
    if (!a.server_only) state.set("status", str("running"));
    state.set("started", str(now_text()));
#ifdef _WIN32
    state.set("pid", num(GetCurrentProcessId()));
#else
    state.set("pid", num((long long)getpid()));
#endif
    state.set("inputs", obj({{"ps4", str(a.ps4)}, {"ps3", str(a.ps3)}, {"ps3_dlc", str(a.ps3_dlc)}}));
    state.set("conv", str(CONV_VERSION));
    state.set("updating", Value::boolean(a.update));
    state.remove("error");
    state.remove("failed");
    save();
    use_kept();
    try {
        ps4 = std::make_unique<PS4>(a.ps4);
        // the DLC folder's title updates only for group F (its rows come from dlc-patch7): sources.cpp
        bool group_f = false;
        for (const std::string &g : split(a.groups, ','))
            if (!strip(g).empty() && toupper(uint8_t(strip(g)[0])) == 'F') group_f = true;
        ps3 = std::make_unique<PS3>(ps3_dir, dlc_dir, group_f);
    } catch (const std::runtime_error &e) {
        return finish("failed", {{"error", str(e.what())}});
    }
    std::string arcs;
    for (size_t i = 0; i < ps3->archives.size(); i++) arcs += (i ? ", " : "") + basename(ps3->archives[i]);
    lg(fmt("PS3 archives: %zu (%s)", ps3->archives.size(), arcs.c_str()));
    {
        std::string packs;
        for (const std::string &p : ps3->map_packs) packs += (packs.empty() ? "" : ", ") + p;
        lg("PS3 map packs: " + (dlc_dir.empty() ? std::string("none given (GOTY-only import)")
                                                : "from " + dlc_dir + " (" + (packs.empty() ? std::string("none found there") : packs) + ")"));
    }
    // the decrypted PS3 EBOOT.elf is required: no import without it
    const std::string elf = !elf_arg.empty() ? elf_arg : S(ps3->base_main.parent_path().parent_path() / "EBOOT.elf");
    bool ok = false;
#ifdef _WIN32
    FILE *f = _wfopen(P(elf).wstring().c_str(), L"rb");
#else
    FILE *f = std::fopen(P(elf).c_str(), "rb");
#endif
    if (f) {
        char m[4] = {};
        ok = std::fread(m, 1, 4, f) == 4 && !std::memcmp(m, "\x7f" "ELF", 4);
        std::fclose(f);
    }
    if (!ok) {
        const std::string why = "No decrypted PS3 Uncharted 2 EBOOT.elf of your own copy of the game: add it, then import again";
        if (a.update && (prev_status == "imported" || prev_status == "partial")) {
            // an automatic update of a working import: not applied, the current files stay playable
            state.set("update_failed_for", str(shipped_id_text()));
            return finish(prev_status, {{"error", str("Update not applied: " + why)}});
        }
        return finish("failed", {{"error", str(why)}});
    }
    lg("PS3 EBOOT.elf: " + elf);
    ps3_record(elf);
    // the import contacts no server and reads nothing the server gave (net-patch9.bin, the maps' spawn packages: RPCS3's
    // NPUA80698DATA2 or a download); the game downloads and converts them when the player picks Multiplayer
    // (the server phase, --server-only, gow3_pc runtime_level_sync.cpp)
    if (a.server_only) ensure_data2(elf);
    else lg("game data: none from the server (the game downloads it when you play online)");
    if (a.server_only && !strip(a.dns).empty() && data2.empty())
        return finish("failed", {{"error", str("no game data of this server on this PC" + (data2_fail.empty() ? std::string() : " (" + cut(data2_fail, 700) + ")"))}});
    if (a.server_only) {
        // the server's set in place when it fits; else it is made by the steps below, on top of the import (only the steps
        // that read the server's game data run again), and kept at the end (keep_server_set)
        const std::string id = servers::id_of(a.dns);
        const servers::Active act = servers::active(out);
        if (!act.id.empty()) set_before = servers::load(out, act.id);
        std::string why;
        if (server_set_fits(why)) {
            if (act.id != id || act.state != "active") {
                const servers::Set s = *servers::load(out, id);
                try {
                    servers::activate(out, files, s, [&](const Value &r) { put_server_records(r); });
                } catch (const std::exception &e) {
                    return finish("failed", {{"error", str(std::string("the server set could not be put in place: ") + e.what())}});
                }
                tell_changed(s);
            }
            state.set("server", str(id));
            event(obj({{"phase", str("server")}, {"status", str("ok")}, {"id", str(id)}, {"note", str("server set " + id + " is in place")}}));
            return finish(prev_status);
        }
        lg("server phase: the set of " + id + " is made now (" + why + ")");
        event(obj({{"phase", str("server")}, {"status", str("running")}, {"id", str(id)}, {"stage", str("convert")},
                   {"note", str("Server data " + id + ": converting...")}}));
        part_before = server_part();
        build = servers::build_begin(out, files, files, id, part_before.files);
    }
    music_refs_ = ps4->music_refs();
    if (!a.speech_langs.empty())
        for (const std::string &l : split(a.speech_langs, ',')) langs.insert(strip(l));
    else
        for (const auto &[k, v] : SPEECH_LANGS) langs.insert(v);
    // With the map packs the Ruins is map pack 1's (unless --no-dlc-ruins): PS3 1.10's server data (net-patch9.bin) marks
    // both Ruins map ids as map pack 1 (the disc and GOTY net.bin say 0), so PS3 only played the Ruins with players who
    // all had map pack 1, and dlc-map1.psarc, mounted over the base archives, gave every one of them its ruins-multi.
    // The runtime counts map pack 1 as present from its levels (gow3_pc/src/u2mp/dlc.cpp), so every PC with the pack
    // plays the same Ruins. --dlc-ruins is still accepted (it was the opt-in before).
    dlc_ruins = ps3->map_packs.count("dlc-map1") && !a.no_dlc_ruins;   // only with map pack 1 itself
    ffmpeg = find_ffmpeg(a.ffmpeg);
    lg("ffmpeg: " + (ffmpeg.empty() ? std::string("not found (banks with MP3 samples are skipped)") : ffmpeg));
    ctx.ps3 = ps3.get();
    ctx.ps4 = ps4.get();
    ctx.work = work;
    ctx.main = main;
    ctx.ps4_game = a.ps4;
    ctx.ps3_elf = elf;
    ctx.objdump = a.objdump;
    ctx.drop_navmesh = a.drop_navmesh;
    std::set<char> groups;
    for (const std::string &g : split(a.groups, ','))
        if (!strip(g).empty()) groups.insert(char(toupper(uint8_t(strip(g)[0]))));
    for (const Row &r : read_list(P(a.list)))
        if (!r["group"].empty() && groups.count(r["group"][0])) rows.push_back(r);
    if (!a.only.empty()) {
        const std::regex re(a.only);
        std::vector<Row> keep;
        for (const Row &r : rows)
            if (std::regex_search(r["key"], re)) keep.push_back(r);
        rows = keep;
    }
    auto order = [](const Row &r) {
        const std::string top = split(r["key"], '/')[0];
        return top == "sound1" ? 0 : top == "actor27" ? 1 : top == "pak22" ? 2 : 3;
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const Row &x, const Row &y) {
        return std::make_tuple(order(x), x["group"], x["key"]) < std::make_tuple(order(y), y["group"], y["key"]);
    });
    std::string gl;
    for (char g : groups) gl += (gl.empty() ? "" : ",") + std::string(1, g);
    lg(fmt("%zu import-list rows in groups %s", rows.size(), gl.c_str()));
    exe_digest = sha256_file(exe_dir() / port::program_name("u2import.exe"));   // Linux and macOS: "u2import"
    const auto t0 = std::chrono::steady_clock::now();
    struct Step {
        std::string id, title;
        std::function<void()> fn;
        bool first;
    };
    const std::vector<Step> steps = {
        {"import-list", fmt("Files from the PS3 copy: sounds, skins, actors and levels (%zu rows)", rows.size()), [this] { step_items(); }, true},
        {"net-images", "Menu images of the multiplayer maps, particle materials", [this] {
             net_images();
             particles();
         }, false},
        {"net-spawn-paks", "Level packages of the server's game data (spawn paks, maps)", [this] { net_spawn_paks(); }, false},
        {"net-patch", "DC modules: net-patch9 (PS3 server live data), audio.bin (PS3 foley falloff), player-aim-settings.bin (PS3 aim assist)", [this] {
             net_patch();
             audio_records();
             aim_settings();
         }, false},
        {"registries", "pak22_ps4.txt and banks.txt: the imported levels and banks", [this] { registries(); }, false},
        {"texts", "Text banks with the multiplayer strings", [this] { texts(); }, false},
    };
    if (!state.get("steps") || !state.get("steps")->is_object()) state.set("steps", Value::object());
    std::vector<std::string> failed;
    for (size_t i = 0; i < steps.size(); i++) {
        const Step &s = steps[i];
        event(obj({{"phase", str("recipe")}, {"step", num((long long)(i + 1))}, {"total", num((long long)(steps.size()))}, {"id", str(s.id)}, {"title", str(s.title)},
                   {"status", str("running")}}));
        lg(fmt("[%zu/%zu] %s - %s", i + 1, steps.size(), s.id.c_str(), s.title.c_str()));
        Value parts;
        const std::string fp = step_fingerprint(s.id, s.first, &parts);
        Value *old = state.get("steps")->get(s.id);
        // why it runs again (the log says it): what changed since its last good run
        std::string why;
        if (a.force) why = "--force";
        else if (!old) why = "it has not run in this folder before";
        else if (text_of(old->get("status")) != "ok") why = "its last run ended '" + text_of(old->get("status")) + "'";
        else if (text_of(old->get("fp")) != fp) {
            const Value *pp = old->get("parts");
            for (const auto &[k, words] : std::vector<std::pair<std::string, std::string>>{
                     {"code", "u2import.exe changed"}, {"options", "the import options or PS3 archives changed"},
                     {"upstream", s.first ? "the import list changed" : "what the first step made or the game data changed"}})
                if (!pp || text_of(pp->get(k)) != text_of(parts.get(k))) why += (why.empty() ? "" : ", ") + words;
        } else if (!step_outputs_ok(s.id))
            why = "its files are not as the last run left them";
        if (why.empty() && s.first) {   // failed and unsupported files are tried again on every run
            long long again = 0;
            for (const Row &r : rows)
                if (const Value *it = item(r["key"])) {
                    const std::string st = text_of(it->get("status"));
                    again += st == "failed" || st == "unsupported";
                }
            if (again) why = fmt("%lld files failed last time", again);
        }
        if (why.empty()) {
            lg("        no change (already applied)");
            event(obj({{"phase", str("recipe")}, {"id", str(s.id)}, {"status", str("ok")}, {"note", str("no change")}}));
            continue;
        }
        lg("        runs because " + why);
        const auto t = std::chrono::steady_clock::now();
        try {
            s.fn();
            const double sec = seconds_since(t);
            Value r = obj({{"fp", str(fp)}, {"status", str("ok")}, {"parts", parts}});
            Value secs;
            secs.kind = Value::Float;
            secs.f = std::round(sec * 10) / 10;
            r.set("seconds", secs);
            state.get("steps")->set(s.id, r);
            lg(fmt("        ok  %.1f s", sec));
            event(obj({{"phase", str("recipe")}, {"id", str(s.id)}, {"status", str("ok")}, {"note", str(fmt("ok  %.1f s", sec))}}));
        } catch (const std::exception &e) {   // one step failing does not stop the others
            failed.push_back(s.id);
            const std::string note = cut(e.what(), 400);
            state.get("steps")->set(s.id, obj({{"fp", str(fp)}, {"status", str("failed")}, {"note", str(note)}}));
            lg(fmt("        FAILED after %.1f s: %s", seconds_since(t), cut(e.what(), 300).c_str()));
            event(obj({{"phase", str("recipe")}, {"id", str(s.id)}, {"status", str("failed")}, {"note", str(note)}}));
        }
        save();
    }
    std::map<std::string, long long> counts;
    for (const auto &[k, it] : items().fields) counts[text_of(it.get("status"))]++;
    Value c = Value::object();
    std::string cl;
    for (const auto &[k, n] : counts) {
        c.set(k, num(n));
        cl += (cl.empty() ? "" : ", ") + k + " " + std::to_string(n);
    }
    state.set("counts", c);
    std::string fl;
    for (const std::string &f : failed) fl += (fl.empty() ? "" : ", ") + f;
    lg(fmt("done in %.0f s: %s; steps failed: %s", seconds_since(t0), cl.c_str(), fl.empty() ? "none" : fl.c_str()));
    if (a.validate) state.set("validation", validate(*ps3, *ps4, ctx, work / "validate", [this](const std::string &s) { lg(s); }));
    state.set("recipe_id", str(shipped_id_text()));
    Value fa = Value::object();
    fa.kind = Value::Array;
    for (const std::string &f : failed) fa.items.push_back(str(f));
    if (std::find(failed.begin(), failed.end(), "import-list") != failed.end())
        return finish("failed", {{"failed", fa}, {"error", str("step import-list failed: see the import log")}});
    // the import reads no server data: net-patch9.bin missing there is expected (the game converts it when the player
    // plays online), not a partial import
    const Value *n9 = item("dc1/net-patch9.bin");
    const bool n9_later = !a.server_only && n9 && text_of(n9->get("status")) == "missing";
    // a level package of the server the converter cannot make yet (a community map's parts) keeps its level out of the
    // registry (logged by step net-spawn-paks), not the import from being complete; the maps' spawn packages still count
    long long srv_bad = 0, srv_unsupported = 0;
    for (const auto &[k, it] : items().fields)
        if (server_package(k, it) && !ends(k, "-pak-ingame10.pak")) {
            const std::string st = text_of(it.get("status"));
            srv_bad += st == "failed" || st == "missing";
            srv_unsupported += st == "unsupported";
        }
    if (srv_bad + srv_unsupported)
        lg(fmt("server packages: %lld not converted (their levels are not registered; see net packages above)", srv_bad + srv_unsupported));
    const long long bad = counts["failed"] + counts["missing"] - srv_bad - (n9_later ? 1 : 0);
    return finish(bad || counts["unsupported"] - srv_unsupported || !failed.empty() ? "partial" : "imported", {{"failed", fa}});
}

// sha256 over the step id, this program, the inputs and options, and (first step) the import list or (later steps) what
// the first step made: its item records and the level lists, taken once right after it. parts: the hashes of those
// three (code, options, upstream), so the log can say which one changed.
std::string Importer::step_fingerprint(const std::string &sid, bool first, Value *parts) {
    Sha256 h;
    h.update(sid.data(), sid.size());
    h.update("\0", 1);
    h.update(exe_digest.data(), exe_digest.size());
    Value arcs = Value::object();
    arcs.kind = Value::Array;
    for (const std::string &p : ps3->archives) {
        std::error_code ec;
        const auto t = fs::last_write_time(P(p), ec);
        arcs.items.push_back(obj({{"name", str(basename(p))}, {"size", num(fsize(P(p)))}, {"mtime", num(ec ? 0 : (long long)t.time_since_epoch().count())}}));
    }
    const Value opts = obj({{"conv", str(CONV_VERSION)}, {"skin", str(SKIN_VERSION)}, {"actor", str(ACTOR_VERSION)}, {"ps4", str(a.ps4)}, {"ps3", str(a.ps3)},
                            {"dlc", str(a.ps3_dlc)}, {"data", str(a.ps3_data)}, {"elf", str(a.ps3_elf)}, {"groups", str(a.groups)},
                            {"langs", str(a.speech_langs)}, {"dlc_ruins", Value::boolean(a.dlc_ruins)}, {"no_dlc_ruins", Value::boolean(a.no_dlc_ruins)},
                            {"navmesh", Value::boolean(a.drop_navmesh)}, {"only", str(a.only)}, {"no_verify", Value::boolean(a.no_verify)}, {"archives", arcs}});
    const std::string o = dumps(opts, true);
    h.update(o.data(), o.size());
    std::string up;   // what the step builds on
    if (first) {
        std::string t = read_text(P(a.list));
        t.erase(std::remove(t.begin(), t.end(), '\r'), t.end());
        const std::string d = sha256_hex(t);
        h.update(d.data(), d.size());
        up = d;
    } else {
        if (base_digest.empty()) {
            Value its = Value::object();
            for (const Row &r : rows)
                if (const Value *it = item(r["key"])) its.set(r["key"], *it);
            Value lt = Value::object();
            for (const auto &[k, v] : level_txt) lt.set(k, str(latin1_utf8(v)));
            Value both = Value::object();
            both.kind = Value::Array;
            both.items = {its, lt};
            base_digest = sha256_hex(dumps(both, true));
        }
        h.update(base_digest.data(), base_digest.size());
        // the game data, for the steps that read it (a download or an RPCS3 folder may change under the same path; the
        // same data in another server's folder changes nothing)
        const std::string d = sid == "net-images" || sid == "net-spawn-paks" || sid == "net-patch" || sid == "registries" || sid == "texts" ? data2_digest() : "";
        h.update(d.data(), d.size());
        up = base_digest + d;
    }
    if (parts) *parts = obj({{"code", str(exe_digest)}, {"options", str(sha256_hex(o))}, {"upstream", str(sha256_hex(up))}});
    return h.hex();
}

// sha256 over the game-data files the net steps read: net-patch9.bin, the packages and pak diffs of its pak22 folder
// and the networking texts of its text1 folder (name and SHA-1, through the SHA-1 memo), wherever the folder is
std::string Importer::data2_digest() {
    sha1_memo_load(work);
    Value l = Value::object();
    l.kind = Value::Array;
    auto add = [&](const fs::path &p) {
        std::string sha;
        if (!sha1_memo_get(p, sha)) {
            sha = sha1_hex(read_bytes(p));
            sha1_memo_put(p, sha);
        }
        l.items.push_back(obj({{"name", str(S(p.filename()))}, {"sha1", str(sha)}}));
    };
    if (const auto f = ps3_data_file("net-patch9.bin")) add(*f);
    if (const fs::path d = server_pak_dir(); !d.empty())
        for (const std::string &f : listdir_sorted(d))
            if (isfile(d / P(f))) add(d / P(f));
    if (const fs::path d = server_text_dir(); !d.empty())
        for (const std::string &f : listdir_sorted(d))
            if (ends(f, ".networking") && isfile(d / P(f))) add(d / P(f));
    if (const fs::path d = server_skin_dir(); !d.empty())   // the server's skins (net_skins)
        for (const std::string &f : listdir_sorted(d))
            if (isfile(d / P(f))) add(d / P(f));
    return sha256_hex(dumps(l, true));
}

// the game data's actor27 folder, next to its net-patch9.bin ("" none): the skins the server's actor list marks
fs::path Importer::server_skin_dir() {
    if (const auto n9 = ps3_data_file("net-patch9.bin"))
        if (const fs::path d = n9->parent_path() / "build" / "main" / "actor27"; isdir(d)) return d;
    return {};
}

// the pak22 folder next to the game data's net-patch9.bin, else the first game-data folder with spawn packages
fs::path Importer::server_pak_dir() {
    if (const auto n9 = ps3_data_file("net-patch9.bin"))
        if (const fs::path d = n9->parent_path() / "build" / "main" / "pak22"; isdir(d)) return d;
    return ps3_data_pak22().value_or(fs::path());
}

// the game data's text1 folder, next to its net-patch9.bin ("" none): the networking texts the server gives
fs::path Importer::server_text_dir() {
    if (const auto n9 = ps3_data_file("net-patch9.bin"))
        if (const fs::path d = n9->parent_path() / "build" / "main" / "text1"; isdir(d)) return d;
    return {};
}

// a record of the net packages step (net_spawn_paks): its own source, or a spawn package of an older import; the
// actor packages it converted from the server's art groups too
bool Importer::server_package(const std::string &k, const Value &it) const {
    const std::string s = text_of(it.get("src"));
    if (starts(k, "actor27/")) return s == "ps3-data" || s == "server diff";
    if (!starts(k, "pak22/") || k == "pak22/" + std::string(NETIMG_OUT_NAME)) return false;
    return s == "ps3-data" || s == "server diff" || ends(k, "-pak-ingame10.pak");
}

// ------------------------------------------------------------------------------------------------ server sets
// The import's server part: the records of net-patch9 and audio.bin (step net-patch), of the menu images (step
// net-images: the server's own net.pak adds some) and of the level packages (step net-spawn-paks), their files,
// and the registries (pak22_ps4.txt and banks.txt: step registries names the server's levels)
Importer::Part Importer::server_part() {
    Part p;
    for (const auto &[k, it] : items().fields)
        if (k == "dc1/net-patch9.bin" || k == "dc1/audio.bin" || k == "pak22/" + std::string(NETIMG_OUT_NAME) || server_package(k, it)) {
            p.keys.push_back(k);
            if (const std::string o = text_of(it.get("out")); !o.empty()) p.files.push_back(o);
        }
    p.files.push_back(OUT_MAIN + "/pak22_ps4.txt");
    p.files.push_back(OUT_MAIN + "/sound1/config/ps4/banks.txt");
    if (const Value *tx = state.get("text_sources"); tx && tx->is_object())   // step texts: the server's networking texts
        for (const auto &[rel, c] : tx->fields)
            if (ends(rel, ".networking")) p.files.push_back(OUT_MAIN + "/" + rel);
    return p;
}
Value Importer::server_records(const Part &p) {
    Value its = Value::object(), steps = Value::object();
    for (const std::string &k : p.keys) its.set(k, item(k) ? *item(k) : Value::null());
    for (const char *s : {"net-images", "net-spawn-paks", "net-patch", "registries", "texts"})
        steps.set(s, state.get("steps") && state.get("steps")->get(s) ? *state.get("steps")->get(s) : Value::null());
    Value r = obj({{"items", its}, {"steps", steps}});
    for (const char *k : {"registry", "banks_txt", "server_levels", "text", "text_sources"}) r.set(k, state.get(k) ? *state.get(k) : Value::null());
    return r;
}
void Importer::put_server_records(const Value &r) {
    for (const std::string &k : server_part().keys) items().remove(k);   // another server's spawn packages go
    if (const Value *its = r.get("items"))
        for (const auto &[k, v] : its->fields)
            if (v.kind != Value::Null) items().set(k, v);
    if (!state.get("steps") || !state.get("steps")->is_object()) state.set("steps", Value::object());
    if (const Value *st = r.get("steps"))
        for (const auto &[k, v] : st->fields) {
            if (v.kind == Value::Null) state.get("steps")->remove(k);
            else state.get("steps")->set(k, v);
        }
    for (const char *k : {"registry", "banks_txt", "server_levels", "text", "text_sources"})
        if (const Value *v = r.get(k); v && v->kind != Value::Null) state.set(k, *v);
        else state.remove(k);
    save();
}
bool Importer::server_set_fits(std::string &why) {
    const std::optional<servers::Set> s = servers::load(out, set_id());
    if (!s) why = "no set yet";
    else if (s->recipe != shipped_id_text()) why = "made for another import version";
    else if (s->data != data2_digest()) why = "the server's game data changed";
    else
        for (const std::string &f : server_part().files)
            if (!s->has(f)) {
                why = "it lacks " + f;
                break;
            }
    return why.empty();
}
// at the end of a good run: the set of the server whose game data it read
servers::Set Importer::keep_server_set() {
    const std::string id = set_id(), recipe = text_of(state.get("recipe_id")), digest = data2_digest();
    Part p = server_part();
    if (build) {
        for (const auto &k : part_before.keys)
            if (std::find(p.keys.begin(), p.keys.end(), k) == p.keys.end()) p.keys.push_back(k);
        std::vector<std::string> f = p.files;
        f.insert(f.end(), part_before.files.begin(), part_before.files.end());
        servers::Set s = servers::build_end(out, files, id, *build, f, recipe, digest, server_records(p));
        state.set("server", str(id));
        return s;
    }
    servers::Set s = servers::capture(out, id, files, p.files, recipe, digest, server_records(p));
    servers::set_active(out, id, "active");
    lg(fmt("server set %s kept: %zu files", id.c_str(), s.files.size()));
    state.set("server", str(id));
    return s;
}

// The files (relative to recipe/work) whose content differs between the set that was in place and the one in place now,
// as the event {"phase": "server", "changed": [...]}: Uncharted 2 runs the server phase itself when the player picks
// Multiplayer (gow3_pc runtime_level_sync.cpp) and asks for a restart only when it has already read one of them.
void Importer::tell_changed(const servers::Set &now) {
    Value list;
    list.kind = Value::Array;
    for (const std::string &f : servers::changed(set_before, now)) list.items.push_back(str(f));
    event(obj({{"phase", str("server")}, {"changed", list}}));
}

// a skipped step must still have its files: the import-list step's converted files and its level lists (the later
// steps write few files and are cheap to redo)
bool Importer::step_outputs_ok(const std::string &sid) {
    if (sid != "import-list") return true;
    for (const auto &[k, it] : items().fields)
        if (text_of(it.get("status")) == "ok" && !text_of(it.get("out")).empty()) {
            const fs::path p = files / P(text_of(it.get("out")));
            const Value *sz = it.get("size");
            if (!isfile(p) || !sz || fsize(p) != sz->i) return false;
        }
    const auto lt = try_json(work / "level-txt.json");
    if (!lt || !lt->is_object()) return false;
    level_txt.clear();
    for (const auto &[k, v] : lt->fields) level_txt[k] = utf8_latin1(v.s);
    return true;
}

// step import-list: every import-list row the PS4 game lacks, converted (unchanged inputs keep their files)
// The actors and levels (minutes each) are converted on up to 8 threads, the other rows one after the other. Every
// record, log line and state save still happens in list order: a row's result waits until the rows before it are
// recorded, so state.json and the converted files are the same as with --jobs 1.
void Importer::step_items() {
    level_txt.clear();
    sha1_memo_load(work);
    struct Job {
        size_t n = 0;
        std::function<void()> apply;   // a row without a conversion: its record
        // a conversion on a thread
        const Row *row = nullptr;
        const Entry *entry = nullptr;
        Bytes data;
        std::string src_sha;
        std::function<Converted(const Row &, const Entry &, const Bytes &)> fn;
        std::optional<Converted> got;
        std::exception_ptr error;
        double secs = 0;
    };
    std::vector<Job> jobs;
    size_t job_bytes = 0;
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const unsigned threads = a.jobs.empty() ? std::min(8u, hw) : (unsigned)std::max(1, std::atoi(a.jobs.c_str()));
    // the result of a conversion: recorded as before
    const auto finish = [this](const Row &row, const Entry &entry, const std::string &src_sha, const std::optional<Converted> &got,
                               std::exception_ptr error, double secs) {
        const std::string key = row["key"], kl = lower(key), group = row["group"];
        try {
            if (error) std::rethrow_exception(error);
            const Converted &c = *got;
            const std::string notes = join_notes(c.notes);
            record(key, group, c.rel, {{"src", str(entry.source)}, {"src_sha1", str(src_sha)}, {"note", str(cut(notes, 400))}});
            if (!starts(kl, "sound1/speech/")) lg(fmt("ok      %s <- %s (%.1fs) %s", key.c_str(), entry.source.c_str(), secs, cut(notes, 200).c_str()));
        } catch (const Unsupported &e) {
            set_item(key, "unsupported", group, {{"note", str(cut(e.what(), 400))}, {"src", str(entry.source)}});
            lg("UNSUPPORTED " + key + ": " + e.what());
        } catch (const std::exception &e) {
            set_item(key, "failed", group, {{"src", str(entry.source)}, {"note", str(cut(e.what(), 400))}});
            lg("FAILED " + key + ": " + cut(e.what(), 300));
        }
    };
    const auto convert = [](Job &j) {
        const auto t = std::chrono::steady_clock::now();
        try {
            j.got = j.fn(*j.row, *j.entry, j.data);
        } catch (...) {
            j.error = std::current_exception();
        }
        j.secs = seconds_since(t);
        Bytes().swap(j.data);
    };
    // the waiting conversions on the threads (largest first), then every waiting row recorded in list order
    const auto flush = [&] {
        std::vector<Job *> todo;
        for (Job &j : jobs)
            if (j.fn) todo.push_back(&j);
        std::stable_sort(todo.begin(), todo.end(), [](const Job *x, const Job *y) { return x->data.size() > y->data.size(); });
        std::atomic<size_t> next{0};
        const auto work_on = [&] {
            for (size_t i; (i = next++) < todo.size();) convert(*todo[i]);
        };
        std::vector<std::thread> pool;
        for (unsigned i = 1; i < std::min<size_t>(threads, todo.size()); i++) pool.emplace_back(work_on);
        work_on();
        for (std::thread &t : pool) t.join();
        for (const Job *j : todo)
            if (j->got) later_outs_.insert(OUT_MAIN + "/" + j->got->rel);
        for (Job &j : jobs) {
            if (!j.fn) {
                j.apply();
                continue;
            }
            if (j.got) later_outs_.erase(later_outs_.find(OUT_MAIN + "/" + j.got->rel));
            finish(*j.row, *j.entry, j.src_sha, j.got, j.error, j.secs);
            if (j.n % 20 == 0 && state_dirty) save();
        }
        later_outs_.clear();
        jobs.clear();
        job_bytes = 0;
    };
    // a row's record: now, or after the conversions still waiting before it
    const auto in_order = [&](size_t n, std::function<void()> f) {
        if (jobs.empty()) f();
        else {
            Job j;
            j.n = n;
            j.apply = std::move(f);
            jobs.push_back(std::move(j));
        }
    };
    for (size_t n = 0; n < rows.size(); n++) {
        const Row &row = rows[n];
        const std::string key = row["key"], kl = lower(key), group = row["group"];
        if (n % 50 == 0 || !starts(kl, "sound1/speech/"))
            event(obj({{"phase", str("item")}, {"n", num((long long)(n + 1))}, {"total", num((long long)(rows.size()))}, {"key", str(key)}}));
        const std::string have = ps4_has(row);
        if (!have.empty()) {
            const std::string st = starts(have, "PS4 ") && have.find("do not use") == std::string::npos ? "ps4" : "skipped";
            in_order(n, [this, key, st, group, have] { set_item(key, st, group, {{"note", str(have)}}); });
            continue;
        }
        const bool txt_input = ends(kl, ".txt") && starts(kl, "pak22/");
        const bool done = !txt_input && !row["sha1"].empty() && done_before(key, row["sha1"]);
        const Entry *entry = nullptr;
        Bytes data;
        try {
            std::tie(entry, data) = source(row, !done);
        } catch (const std::out_of_range &e) {
            if ((group[0] == 'C' || group[0] == 'D') && ps3->candidates(key).empty() &&
                (dlc_dir.empty() || ps3->map_packs.size() < 2)) {
                // map pack rows without --ps3-dlc (the launcher's GOTY-only import), or with a DLC folder that lacks one
                // of the two packs: not part of this import (the game shows only the packs whose levels are there)
                std::string note = dlc_dir.empty() ? std::string("map pack ") + group[0] + " not given (--ps3-dlc): GOTY-only import"
                                                     : std::string("map pack ") + group[0] + ": its archive is not in " + dlc_dir;
                in_order(n, [this, key, group, note] { set_item(key, "skipped", group, {{"note", str(note)}}); });
                continue;
            }
            const std::string why = e.what();
            in_order(n, [this, key, group, why] {
                set_item(key, "missing", group, {{"note", str(why)}});
                lg("MISSING " + key + ": " + why);
            });
            continue;
        }
        const std::string src_sha = !row["sha1"].empty() ? row["sha1"] : sha1_hex(data);
        if (txt_input) {
            const std::string b = basename(key);
            level_txt[b.substr(0, b.size() - 4)] = std::string(data.begin(), data.end());
            in_order(n, [this, key, group, entry, src_sha] {
                set_item(key, "ok", group, {{"note", str("registry input")}, {"src", str(entry->source)}, {"src_sha1", str(src_sha)}});
            });
            continue;
        }
        if (done || done_before(key, src_sha)) {
            in_order(n, [this, key, entry] {
                Value *it = item(key);
                if (text_of(it->get("src")) != entry->source) {   // same bytes; the archive they are read from now
                    it->set("src", str(entry->source));
                    state_dirty = true;
                }
            });
            continue;
        }
        std::function<Converted(const Row &, const Entry &, const Bytes &)> fn;
        bool threaded = false;   // the sounds stay on this thread (quick; the bank envelope table is not shared safely)
        if (ends(kl, ".xvag")) fn = [this](const Row &r, const Entry &e, const Bytes &d) { return conv_xvag(r, e, d); };
        else if (ends(kl, ".bnk")) fn = [this](const Row &r, const Entry &e, const Bytes &d) { return conv_bank(r, e, d); };
        else if (starts(kl, "actor27/") && ends(kl, ".pak")) {
            fn = [this](const Row &r, const Entry &e, const Bytes &d) { return conv_actor(r, e, d); };
            threaded = true;
        } else if (starts(kl, "pak22/") && ends(kl, ".pak")) {
            fn = [this](const Row &r, const Entry &e, const Bytes &d) { return conv_level(r, e, d); };
            threaded = true;
        } else {
            in_order(n, [this, key, group] {
                set_item(key, "skipped", group, {{"note", str("optional (" + split(key, '/')[0] + "): not referenced by the PS4 game")}});
            });
            continue;
        }
        Job j;
        j.n = n;
        j.row = &row;
        j.entry = entry;
        j.data = std::move(data);
        j.src_sha = src_sha;
        j.fn = std::move(fn);
        if (threaded && threads > 1) {
            job_bytes += j.data.size();
            jobs.push_back(std::move(j));
            if (job_bytes > (1500u << 20)) flush();   // at most about 1.5 GB of PS3 files waiting
            continue;
        }
        if (!jobs.empty()) flush();
        convert(j);
        finish(row, *entry, src_sha, j.got, j.error, j.secs);
        if (n % 20 == 0 && state_dirty) save();
    }
    flush();
    // rows that left the import list (a newer list, or the PS4 game has them now): their records and converted files
    // go, so an update keeps only what this import makes. Only on a full run of the groups this run imports; the items
    // of the net steps (net spawn paks, net-patch9, net images) are not import-list rows and stay.
    if (a.only.empty()) {
        std::set<std::string> listed;
        std::set<char> run_groups;
        for (const Row &row : rows) {
            listed.insert(row["key"]);
            if (!row["group"].empty()) run_groups.insert(row["group"][0]);
        }
        std::vector<std::string> gone;
        for (const auto &[k, it] : items().fields) {
            const std::string g = text_of(it.get("group"));
            const bool net_item = k == "dc1/net-patch9.bin" || k == "pak22/" + std::string(NETIMG_OUT_NAME) || server_package(k, it);
            if (!listed.count(k) && !net_item && !g.empty() && run_groups.count(g[0])) gone.push_back(k);
        }
        for (const std::string &k : gone) {
            drop_old_out(k, "");
            items().remove(k);
            lg("removed record " + k + ": not in the import list any more");
        }
        if (!gone.empty()) state_dirty = true;
    }
    std::error_code ec;
    fs::create_directories(work, ec);
    Value lt = Value::object();
    for (const auto &[k, v] : level_txt) lt.set(k, str(latin1_utf8(v)));
    write_text(work / "level-txt.json", dumps(lt));
    save();
    sha1_memo_save(work);
    // The PS3 level and actor paks copied to work/src for their conversions (about 1 GB) are only this step's working
    // files: a later run copies the ones it converts again (src_file), so they are not left in the import folder.
    if (fs::is_directory(work / "src", ec)) rmtree(work / "src");
}

namespace {
const char *DATA2_ID = "NPUA80698DATA2";   // <out>/servers/<id>/data2/NPUA80698DATA2/USRDIR

// a game-data USRDIR the net steps can use: net-patch9.bin and at least one spawn package
// a server's game data: its net-patch9.bin (what it lists and does not have is left out: the server has no such file)
bool data2_usable(const fs::path &usrdir) { return isfile(usrdir / "net-patch9.bin"); }
}  // namespace

// The online library's game-data download (online/u3_online.dll: `--fetch-game-data-u2 <dns> <target> <EBOOT.elf>
// [--same-as <USRDIR>]`) writes <target>/USRDIR/... as Uncharted 2 would when it goes online (net-patch9.bin and what
// its lists name: level packages, pak diffs, skins, the networking text; where the files come from is the online
// library's business). Its progress lines: start, get <path> <got> <total>, file <path> <bytes>, keep <path> (the
// --same-as copy is the server's current file: copied, not downloaded), note <path> <text>, fail <path> <text>, missing
// <path> (a listed file the server does not have: it does not exist there, left out), error
// <text>, same net-patch9.bin (the --same-as copy is the server's current game data: nothing written), done <files>
// <bytes> <failed>; exit 0 = complete. Returns
// "" or what went wrong (no addresses: the program prints none, and the DNS value is not logged).
std::string Importer::fetch_data2(const std::string &elf, const fs::path &target, const fs::path &same_as, bool &same) {
    const fs::path lib = launcher_root() / "u3mp" / "patcher" / "online" / port::library_name("u3_online");
    if (!isfile(lib)) return "the online library is missing (" + S(lib) + ")";
    std::vector<std::string> fails, cmd = {"--fetch-game-data-u2", strip(a.dns), S(target), elf};
    if (!same_as.empty()) {
        cmd.push_back("--same-as");
        cmd.push_back(S(same_as));
    }
    if (!a.ticket.empty() && isfile(P(a.ticket))) {   // after --same-as: an online library of before reads only that
        cmd.push_back("--ticket");
        cmd.push_back(a.ticket);
    }
    long long files = 0, done = 0, kept = 0, missing = 0;
    int rc;
    std::string why;
    try {
        rc = u3imp::online_fetch(lib, cmd, [&](const std::string &raw) {
            const std::string line = strip(raw);
            const size_t sp = line.find(' ');
            const std::string kind = line.substr(0, sp), rest = sp == std::string::npos ? "" : line.substr(sp + 1);
            auto digits = [](const std::string &s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); };
            if (kind == "get") {   // <path> <got> <total>: Uncharted 2's own sync (gow3_pc runtime_level_sync.cpp) moves its bar by these
                const std::vector<std::string> parts = split(rest, ' ');
                if (parts.size() == 3 && digits(parts[1]) && digits(parts[2])) {
                    const std::string nm = parts[0].substr(parts[0].rfind('/') == std::string::npos ? 0 : parts[0].rfind('/') + 1);
                    event(obj({{"phase", str("data2")}, {"status", str("running")},
                               {"note", str(fmt("Downloading the game data: %s, %lld of %lld KB", nm.c_str(), std::stoll(parts[1]) >> 10, std::stoll(parts[2]) >> 10))},
                               {"file", str(nm)}, {"got", num(std::stoll(parts[1]))}, {"total", num(std::stoll(parts[2]))}}));
                }
            } else if (kind == "file") {
                const size_t k = rest.rfind(' ');
                const std::string size = k == std::string::npos ? "0" : rest.substr(k + 1);
                files++;
                done += digits(size) ? std::stoll(size) : 0;
                lg("game data: downloaded " + (k == std::string::npos ? rest : rest.substr(0, k)) + " (" + size + " bytes)");
                event(obj({{"phase", str("data2")}, {"status", str("running")},
                           {"note", str(fmt("Downloading the game data: %lld files, %lld KB", files, done >> 10))}}));
            } else if (kind == "fail" || kind == "error") {
                fails.push_back(rest);
                lg("game data: " + line);
            } else if (kind == "same") {
                same = true;
            } else if (kind == "keep") {
                kept++;
            } else if (kind == "missing") {
                missing++;
                lg("game data: the server does not have " + rest + ": left out");
            } else if (kind == "note" || kind == "start" || kind == "done" || kind == "ticket") {   // ticket <answered|unanswered|none|unusable>
                lg("game data: " + line);
            }
        }, why);
    } catch (const std::exception &e) {
        return std::string("the game-data download failed (") + e.what() + ")";
    }
    if (kept) lg(fmt("game data: %lld files unchanged on the server (the earlier copy kept)", kept));
    if (missing) lg(fmt("game data: %lld listed files are not on this server (left out, what needs them too)", missing));
    if (rc == 0) return "";
    if (rc < 0) return why;
    const std::string f = u3imp::explain_fetch_fails(fails);
    return f.empty() ? fmt("the game-data download ended with code %d", rc) : cut(f, 600);
}

// The game data the net steps read (net-patch9.bin and the maps' spawn packages: what Uncharted 2 GOTY writes to
// dev_hdd0/game/NPUA80698DATA2 when it goes online). The import never downloads it; in the server phase (--server-only,
// run by the game when the player picks Multiplayer) with the Uncharted 2 community server DNS (--dns) the online library
// downloads the server's current copy into its own folder, as the game does each time it
// goes online: first only net-patch9.bin, compared with the copy the import would read; the rest only when it differs.
// The download goes to a new folder that replaces the old copy only when it is usable. Without a DNS, or when the
// download fails, an earlier download or the --ps3-data folder (RPCS3's) is used as before.
// Each server has its own folder, <out>/servers/<id>/data2 (servers.hpp): another DNS never replaces the previous
// one's data. The one folder of earlier launchers, <out>/ps3-data2, becomes the folder of the DNS set now. --no-check:
// checked since the launcher started (nothing asked); --server-data-from (tests): a local folder instead of the download.
void Importer::ensure_data2(const std::string &elf) {
    const std::string dns = strip(a.dns), id = set_id();
    const fs::path own = servers::folder(out, id) / "data2" / DATA2_ID, usrdir = own / "USRDIR";
    std::error_code ec;
    // an earlier launcher's single folder: which server it came from is not known, so the download checks every file of
    // it against this server (--same-as) before it counts as this server's
    bool migrated = false;
    if (const fs::path old = out / "ps3-data2" / DATA2_ID; isdir(old) && !isdir(own)) {
        fs::create_directories(own.parent_path(), ec);
        fs::rename(old, own, ec);
        if (!ec) {
            migrated = true;
            fs::remove(out / "ps3-data2", ec);   // only when empty
            lg("game data: the earlier game data of this import is checked against server " + id + " (" + S(own) + ")");
        }
        ec.clear();
    }
    const bool own_ok = data2_usable(usrdir);
    if (own_ok) data2 = own;
    // an import of an earlier launcher has no set yet: its files are the set of the game data it was made from
    if (a.server_only && servers::active(out).id.empty() && ((own_ok && !migrated) || strip(a.dns).empty())) {
        keep_server_set();
        save();
    }
    // only the server phase (the game, when the player picks Multiplayer) runs this and downloads
    if (!a.server_only || dns.empty() || !a.only.empty() || (a.no_check && own_ok)) {
        if (own_ok) lg(a.no_check && !dns.empty() ? "game data: this server's copy was checked since the launcher started: nothing asked"
                                                  : "game data: using the copy downloaded earlier (" + S(own) + ")");
        return;
    }
    lg("game data: downloading the server's current game data through the Uncharted 2 community server DNS, as "
       "Uncharted 2 does when it goes online");
    event(obj({{"phase", str("data2")}, {"status", str("running")}, {"note", str("Downloading the game data...")}}));
    // the copy the import would read without a download: kept as it is when the server's net-patch9.bin is the same
    // this server's own earlier download only: never another server's or the player's RPCS3 copy (a file there with the
    // same time is not proof of the same bytes, and that folder may hold files this server does not list)
    const fs::path have = own_ok ? usrdir : fs::path();
    const fs::path fresh = servers::folder(out, id) / "data2-new";
    fs::remove_all(fresh, ec);
    bool same = false;
    std::string why;
    if (!a.server_data.empty()) {   // tests: a game-data folder on this PC (holding USRDIR) as the server's download
        const fs::path from = P(a.server_data), n9 = from / "USRDIR" / "net-patch9.bin";
        if (!isfile(n9)) why = "the test game data has no USRDIR/net-patch9.bin";
        else if (!have.empty() && isfile(have / "net-patch9.bin") && read_bytes(have / "net-patch9.bin") == read_bytes(n9)) {
            lg("game data: (test copy) same net-patch9.bin");
            same = true;
        } else {
            lg("game data: (test copy) copying the test game data instead of a download");
            fs::create_directories(fresh, ec);
            fs::copy(from, fresh / DATA2_ID, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (ec) why = "the test copy failed (" + ec.message() + ")";
        }
    } else
        why = fetch_data2(elf, fresh / DATA2_ID, have, same);
    if (same && why.empty()) {
        fs::remove_all(fresh, ec);
        event(obj({{"phase", str("data2")}, {"status", str("ok")}, {"note", str("Game data is current.")}}));
        lg("game data: " + S(have) + " is the server's current game data (same net-patch9.bin): nothing downloaded");
        return;
    }
    std::string failed = why;
    if (data2_usable(fresh / DATA2_ID / "USRDIR")) {
        ec.clear();
        fs::remove_all(own, ec);
        fs::create_directories(own.parent_path(), ec);
        ec.clear();
        fs::rename(fresh / DATA2_ID, own, ec);
        if (!ec && data2_usable(usrdir)) {
            fs::remove_all(fresh, ec);
            data2 = own;
            event(obj({{"phase", str("data2")}, {"status", str("ok")}, {"note", str("Game data downloaded.")}}));
            lg("game data: downloaded to " + S(usrdir) + (why.empty() ? "" : " (but: " + why + ")"));
            return;
        }
        failed = "the download could not replace " + S(own) + (ec ? " (" + ec.message() + ")" : "");
        data2 = data2_usable(usrdir) ? own : fs::path();
    } else if (failed.empty()) {
        failed = "the download has no net-patch9.bin";
    }
    data2_fail = failed;
    fs::remove_all(fresh, ec);
    event(obj({{"phase", str("data2")}, {"status", str("failed")}, {"note", str(cut(failed, 300))}}));
    lg("game data: the download gave no usable folder (" + cut(failed, 700) + "); " + (data2.empty() ? "this server has no game data on this PC yet" : "using this server's earlier copy"));
}

// The DATA2 folders in `base`: the GOTY's NPUA80698DATA2 first, then every other title's (other regions) sorted.
// net-patch9.bin defines the skin table every PC of a match must share, so the GOTY's copy wins whenever it is
// there; the folder name order (BCES... before NPUA...) never decides.
std::vector<fs::path> data2_folders(const fs::path &base) {
    std::vector<fs::path> v;
    if (!isdir(base)) return v;
    if (isdir(base / DATA2_ID)) v.push_back(base / DATA2_ID);
    for (const std::string &x : listdir_sorted(base))
        if (ends(upper(x), "DATA2") && upper(x) != DATA2_ID && isdir(base / P(x))) v.push_back(base / P(x));
    return v;
}

// a game-data folder as given, plus (when it is RPCS3's dev_hdd0/game or holds <id>DATA2 folders) its DATA2 folders,
// GOTY first
std::vector<fs::path> data_roots_in(const fs::path &d) {
    std::vector<fs::path> roots{d};
    for (const fs::path &base : {d, d / "game", d / "dev_hdd0" / "game"})
        for (const fs::path &x : data2_folders(base)) roots.push_back(x);
    return roots;
}

// --ps3-data as given, plus its DATA2 folders (data_roots_in)
std::vector<fs::path> Importer::ps3_data_roots() {
    const fs::path d = P(a.ps3_data);
    if (a.ps3_data.empty() || !isdir(d)) return {};
    return data_roots_in(d);
}

// the downloaded game data (ensure_data2), the data roots, then (from the PS3 folders up to dev_hdd0/game) its DATA2
// folders, GOTY first; last the kept game data (<out>/ps3-kept), when the player's folders have none
std::vector<fs::path> Importer::ps3_data_candidates(bool own) {
    std::vector<fs::path> cands;
    if (!a.server_only) return cands;   // the import reads no game data the server gave (the server phase does)
    if (!data2.empty() && !own) cands.push_back(data2);
    // a server phase with a DNS reads that server's own game data only (servers.hpp: one server's content is never used
    // for another); the player's RPCS3 folders and the kept copy are "local" game data (no DNS)
    if (!strip(a.dns).empty()) return cands;
    for (const fs::path &r : ps3_data_roots()) cands.push_back(r);
    for (const std::string &root : {a.ps3_dlc, a.ps3}) {
        if (root.empty()) continue;
        fs::path p = fs::absolute(P(root));
        for (int i = 0; i < 6; i++) {
            if (lower(S(p.filename())) == "game") {
                for (const fs::path &x : data2_folders(p)) cands.push_back(x);
                break;
            }
            p = p.parent_path();
        }
    }
    if (own) {   // the player's folders only: none inside the kept copy (an earlier fallback's input)
        std::vector<fs::path> mine;
        for (const fs::path &c : cands)
            if (!under(c, out / KEPT)) mine.push_back(c);
        return mine;
    }
    for (const fs::path &k : kept_data)
        for (const fs::path &r : data_roots_in(k)) cands.push_back(r);
    return cands;
}

// Names where a game-data file came from, for the log: the GOTY's data, another title's (region's) data or a folder
// given as is. Every PC of a match must use the same net-patch9.bin, so a non-GOTY source is called out.
std::string data2_source(const fs::path &file) {
    for (fs::path p = file.parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path()) {
        const std::string n = upper(S(p.filename()));
        if (n == DATA2_ID) return n + " (the GOTY's game data)";
        if (ends(n, "DATA2"))
            return n + " (another release's game data: " + DATA2_ID +
                   " has none; other PCs of a match may have different data)";
    }
    return S(file.parent_path()) + " (as given)";
}

// pak22 of the PS3 game-data folder: the maps' spawn packages the game downloads when it goes online (the import's own
// download in <out>/servers/<id>/data2, else RPCS3's NPUA80698DATA2 after going online there once; the packages are the server's
// map data, byte-identical in BCUS98123DATA2 and BCES00757DATA2).
std::optional<fs::path> Importer::ps3_data_pak22(bool own) {
    for (const fs::path &c : ps3_data_candidates(own))
        for (const std::string sub : {"", "USRDIR", "USRDIR/build/main", "build/main"}) {
            const fs::path d = !sub.empty() || !ends(lower(S(c)), "pak22") ? (sub.empty() ? c / "pak22" : c / P(sub) / "pak22") : c;
            if (!isdir(d)) continue;
            for (const std::string &f : listdir_sorted(d))
                if (ends(f, "-pak-ingame10.pak")) return d;
        }
    return std::nullopt;
}

std::optional<fs::path> Importer::ps3_data_file(const std::string &name, bool own) {
    for (const fs::path &c : ps3_data_candidates(own))
        for (const fs::path &f : {c / P(name), c / "USRDIR" / P(name)})
            if (isfile(f)) return f;
    return std::nullopt;
}

// The level packages of the server's game data, as Uncharted 2 GOTY loads them when it goes online. net-patch9.bin
// lists them (net_patch_lists): {level, package} pairs, each package loaded from the game data's pak22 (an '-ingame'
// package as <package>10.pak) and its level registered with it, then {level, base, diff} pak diffs: the game's own
// pak22/<base>.pak patched with the downloaded diff and registered the same way (after the packages: a patched pak
// replaces a package of the same name). PS3 1.10's list held each map's spawn package (1-<map>-pak-ingame10.pak:
// spawners, CTF flags, territories); a server can list whole maps and their parts too. Each package is converted like
// any PS3 level pak (convert_level) to pak22/ps4/<package>, named without the '<digits>-' in front; its level is
// registered with its packages in list order (registries: a level the PS4 registry defines keeps the PS4 entry, and
// one whose package was not converted or is missing gets none). A package the PS4 game ships is the PS4 game's.
// Game data without the lists (older downloads): its spawn packages, as before.
void Importer::net_spawn_paks() {
    sha1_memo_load(work);
    const fs::path dir = server_pak_dir();
    std::vector<ServerPackage> pkgs;
    std::vector<ServerDiff> diffs;
    const auto n9 = ps3_data_file("net-patch9.bin");
    const bool listed = n9 && net_patch_lists(read_bytes(*n9), pkgs, diffs) && !pkgs.empty();
    auto ps4_name = [](std::string p) {   // without the "<digits>-" in front
        size_t i = 0;
        while (i < p.size() && isdigit(uint8_t(p[i]))) i++;
        if (i > 0 && i < p.size() && p[i] == '-') p = p.substr(i + 1);
        return p;
    };
    struct Src {
        fs::path path;
        std::string from, why;   // from: "ps3-data" or "server diff"; why: why there is no path
    };
    std::vector<std::string> files;          // the PS4 file names, first use first
    std::map<std::string, Src> src;          // file -> where it comes from (a diff replaces a package)
    std::map<std::string, std::string> lv;   // level -> its registry text
    std::map<std::string, std::vector<std::string>> extra_pkgs;   // a package file -> the packages made with it
    std::map<std::string, std::vector<std::string>> pkg_actors;   // a package file -> the actor packages of its art groups
    std::set<std::string> actor_only;                             // package files that were only art groups (no file)
    auto use = [&](const std::string &level, const std::string &file, const Src &s) {
        if (!src.count(file)) files.push_back(file);
        src[file] = s;
        std::string pkg = file.substr(0, file.size() - 4);
        if (ends(pkg, "-ingame10")) pkg.resize(pkg.size() - 2);
        std::string &t = lv[level];
        if (t.empty()) t = "level-id " + level + "\n";
        if (t.find("\npackage " + pkg + "\n") == std::string::npos) t += "package " + pkg + "\n";
    };
    if (listed) {
        for (const ServerPackage &p : pkgs) {
            const std::string f = p.package + (p.package.find("ingame") != std::string::npos ? "10.pak" : ".pak");
            use(p.level, ps4_name(f), {dir / P(f), "ps3-data", ""});
        }
        for (const ServerDiff &d : diffs) {
            const std::string f = d.base + ".pak";
            if (const Value *it = item("pak22/" + f); it && !server_package("pak22/" + f, *it)) {
                use(d.level, f, {fs::path(), "ps3-data", ""});
                continue;
            }
            if (ps4->has("pak22/" + f)) {   // the PS4 game's (PS4 first): the server's changes stay out
                use(d.level, f, {fs::path(), "ps3-data", ""});
                lg("net packages: pak diff " + d.diff + " for " + f + ": the PS4 game ships " + f + ", which is kept" +
                   (d.base == "net" ? " (its menu images: step net-images)" : ""));
                continue;
            }
            std::string why;
            const auto p = isfile(dir / P(d.diff)) ? patched_pak(f, dir / P(d.diff), why) : std::nullopt;
            use(d.level, f, {p.value_or(fs::path()), "server diff", p ? "" : why.empty() ? "the game data has no " + d.diff : why});
        }
    } else if (!dir.empty())
        for (const std::string &f : listdir_sorted(dir))
            if (ends(f, "-pak-ingame10.pak") && ps4_name(f).size() > 13 + 4)
                use(ps4_name(f).substr(0, ps4_name(f).size() - 13), ps4_name(f), {dir / P(f), "ps3-data", ""});
    if (!dir.empty()) lg("net packages: from " + S(dir) + ", " + data2_source(dir / "pak") + (listed ? "" : " (no package list: its spawn packages)"));
    else lg(a.server_only ? "net packages: no PS3 game-data folder with the server's packages: multiplayer maps have no player spawners"
                          : "net packages: none in the import (the server's game data: the game downloads and converts them when you "
                            "play online, u2import --server-only); until then multiplayer maps have no player spawners");
    std::set<std::string> now;
    size_t converted = 0, shipped = 0, bad = 0;
    for (const std::string &f : files) {
        const Src &s = src[f];
        const std::string key = "pak22/" + f, rel = "pak22/ps4/" + f;
        if (const Value *it = item(key); it && !server_package(key, *it)) {   // the import list's (a map pack level)
            lg("net packages: " + key + " is the import's own (" + text_of(it->get("src")) + "): the server's is not used");
            continue;
        }
        now.insert(key);
        if (ps4->has(key)) {
            set_item(key, "ps4", "A", {{"src", str(s.from)}, {"note", str("PS4 has it")}});
            shipped++;
            continue;
        }
        if (s.path.empty() || !isfile(s.path)) {
            set_item(key, "missing", "A", {{"src", str(s.from)}, {"note", str(s.why.empty() ? "not in the game data" : cut(s.why, 300))}});
            lg("MISSING " + key + ": " + (s.why.empty() ? "not in the game data" : cut(s.why, 300)));
            bad++;
            continue;
        }
        std::string src_sha;
        if (!sha1_memo_get(s.path, src_sha)) {
            src_sha = sha1_hex(read_bytes(s.path));
            sha1_memo_put(s.path, src_sha);
        }
        // a community-made package that mixes kinds (a stage with level data, art groups) is converted into several
        // package files and actor packages (convert_level's parts), each recorded, registered with it in its levels
        auto list_of = [&](const std::string &k, const char *field) {
            const Value *it = item(k);
            return it && !text_of(it->get(field)).empty() ? split(text_of(it->get(field)), ',') : std::vector<std::string>();
        };
        bool parts_done = true;
        for (const std::string &pf : list_of(key, "packages")) parts_done = parts_done && done_before("pak22/" + pf, src_sha);
        for (const std::string &a : list_of(key, "converted")) parts_done = parts_done && done_before("actor27/" + a + ".pak", src_sha);
        if (!done_before(key, src_sha) || !parts_done) {
            const auto t = std::chrono::steady_clock::now();
            std::vector<std::string> notes;
            LevelParts parts;
            // an actor package the PS4 game ships, the import made (the base import's, or another package's art group
            // of the same name converted before): its levels load that one
            parts.have_actor = [&](const std::string &art) {
                const Value *it = item("actor27/" + art + ".pak");
                return it && text_of(it->get("status")) == "ok" && isfile(this->files / P(text_of(it->get("out"))));
            };
            try {
                // (not when the server lists a data pak of the split's name itself: then such a package is unsupported)
                const bool own = src.count(f.substr(0, f.size() - 4) + "-ingame10.pak") != 0;
                Context sctx = ctx;   // a server's own package: its materials may take retail texture twins
                sctx.server = true;
                notes = convert_level(sctx, s.path, out_path(rel), own ? nullptr : &parts);
            } catch (const Unsupported &e) {
                set_item(key, "unsupported", "A", {{"src", str(s.from)}, {"src_sha1", str(src_sha)}, {"note", str(cut(e.what(), 400))}});
                lg("UNSUPPORTED " + key + ": " + cut(e.what(), 300));
                bad++;
                continue;
            } catch (const std::exception &e) {
                set_item(key, "failed", "A", {{"src", str(s.from)}, {"note", str(cut(e.what(), 400))}});
                lg("FAILED " + key + ": " + cut(e.what(), 300));
                bad++;
                continue;
            }
            auto joined = [](const std::vector<std::string> &v) {
                std::string o;
                for (const std::string &x : v) o += (o.empty() ? "" : ",") + x;
                return o;
            };
            std::vector<std::pair<std::string, Value>> kw = {{"src", str(s.from)}, {"src_sha1", str(src_sha)},
                {"note", str(cut(join_notes(notes), 400))}, {"packages", str(joined(parts.files))},
                {"actors", str(joined(parts.actors))}, {"converted", str(joined(parts.converted))}};
            if (parts.own_file)
                record(key, "A", rel, kw);
            else {   // only art groups: no file of its own (its levels load the actor packages)
                kw.push_back({"own", str("no")});
                set_item(key, "ok", "A", kw);
                item(key)->set("level", str(SERVER_LEVEL_VERSION));
            }
            for (const std::string &pf : parts.files)
                record("pak22/" + pf, "A", "pak22/ps4/" + pf, {{"src", str(s.from)}, {"src_sha1", str(src_sha)}, {"note", str("part of " + key)}});
            for (const std::string &a : parts.converted)
                record("actor27/" + a + ".pak", "A", "actor27/ps4/" + a + ".pak",
                       {{"src", str(s.from)}, {"src_sha1", str(src_sha)}, {"note", str("art group of " + key)}});
            lg(fmt("ok      %s <- %s %s (%.1fs) %s", key.c_str(), s.from.c_str(), S(s.path.filename()).c_str(), seconds_since(t),
                   notes.empty() ? "" : notes[0].c_str()));
        } else if (text_of(item(key)->get("status")) != "ok") {
            bad++;
            continue;
        }
        for (const std::string &pf : list_of(key, "packages")) {
            now.insert("pak22/" + pf);
            std::string pkg = pf.substr(0, pf.size() - 4);
            if (ends(pkg, "-ingame10")) pkg.resize(pkg.size() - 2);
            extra_pkgs[f].push_back(pkg);
        }
        for (const std::string &a : list_of(key, "actors")) {
            now.insert("actor27/" + a + ".pak");   // (only a record of the server's is ever removed)
            pkg_actors[f].push_back(a);
        }
        if (text_of(item(key)->get("own")) == "no") actor_only.insert(f);
        converted++;
    }
    net_skins(server_skin_dir(), now);
    // a package or skin the game data no longer has (another server's, or one the server dropped) goes with its record,
    // as an import made from this game data never had it
    std::vector<std::string> gone;
    for (const auto &[k, it] : items().fields)
        if (server_package(k, it) && !now.count(k)) gone.push_back(k);
    for (const std::string &k : gone) {
        set_item(k, "missing", "A", {{"note", str("not in the game data any more")}});   // deletes its converted file
        items().remove(k);
        lg("net packages: " + k + " is not in the game data any more: removed");
    }
    // the parts of a package, right after it (a package of only art groups: its line gives way to them), and the
    // 'actor' lines of its art groups after its level's packages (the game reads them into a list of their own)
    for (auto &[k, v] : lv) {
        std::vector<std::string> actors;
        for (const std::string &f : files) {
            std::string at = "\npackage " + f.substr(0, f.size() - 4) + "\n";
            if (ends(at, "-ingame10\n")) at.erase(at.size() - 3, 2);
            size_t i = v.find(at);
            if (i == std::string::npos) continue;
            if (actor_only.count(f)) {
                v.erase(i + 1, at.size() - 1);
                i += 1;
            } else
                i += at.size();
            if (const auto e = extra_pkgs.find(f); e != extra_pkgs.end())
                for (const std::string &pkg : e->second)
                    if (v.find("\npackage " + pkg + "\n") == std::string::npos) {
                        v.insert(i, "package " + pkg + "\n");
                        i += pkg.size() + 9;
                    }
            if (const auto a = pkg_actors.find(f); a != pkg_actors.end())
                for (const std::string &x : a->second)
                    if (std::find(actors.begin(), actors.end(), x) == actors.end()) actors.push_back(x);
        }
        for (const std::string &x : actors)
            if (v.find("\nactor " + x + "\n") == std::string::npos) v += "actor " + x + "\n";
    }
    Value levels = Value::object();
    for (const auto &[k, v] : lv) {
        if (level_txt.count(k)) {   // a level the import made from the PS3 game (its own .txt) stays as it is
            lg("net packages: level " + k + " is the import's own: its entry is kept");
            continue;
        }
        level_txt[k] = v;
        levels.set(k, str(latin1_utf8(v)));
    }
    state.set("server_levels", levels);
    lg(fmt("net packages: %zu levels, %zu packages converted, %zu the PS4 game ships, %zu not converted", lv.size(), converted,
           shipped, bad));
    save();
}

// The server's skins: the actor list entries of net-patch9.bin the game downloads (actor27/<name>.pak of the game data,
// fetch_data_u2), which PS3 GOTY loads instead of its own copy once online. A skin the PS4 game ships is the PS4 game's
// (PS4 first); one the import converted from a PS3 copy with the same bytes is that conversion; one the import does not
// have is converted like the import's skins (convert_actor) and recorded as the server's (src "ps3-data", so it goes
// with the server's set). A skin whose bytes differ from the import's own PS3 copy keeps the import's conversion (the
// server sets keep the import's own records only for the server's keys): reported, none of the known servers has one.
void Importer::net_skins(const fs::path &dir, std::set<std::string> &now) {
    if (dir.empty()) return;   // no skins in the game data
    // the names the actor list marks (the files of the folder when net-patch9.bin's list is not readable)
    std::vector<std::string> names;
    const auto n9 = ps3_data_file("net-patch9.bin");
    const auto marked = n9 ? net_patch_skins(read_bytes(*n9)) : std::nullopt;
    if (marked)
        for (const std::string &n : *marked) names.push_back(n + ".pak");
    else if (!dir.empty() && isdir(dir))
        for (const std::string &f : listdir_sorted(dir))
            if (ends(lower(f), ".pak")) names.push_back(f);
    if (names.empty()) return;
    size_t absent = 0, shipped = 0, same = 0, converted = 0, kept = 0, bad = 0;
    for (const std::string &f : names) {
        if (!isfile(dir / P(f))) {   // listed, not served: the game has no such download either
            absent++;
            continue;
        }
        const std::string key = "actor27/" + f;
        if (ps4->has(key)) {
            shipped++;
            continue;
        }
        const fs::path p = dir / P(f);
        std::string sha;
        if (!sha1_memo_get(p, sha)) {
            sha = sha1_hex(read_bytes(p));
            sha1_memo_put(p, sha);
        }
        const Value *it = item(key);
        if (it && !server_package(key, *it)) {   // the import's own skin
            bool eq = text_of(it->get("src_sha1")) == sha;
            for (const Entry *e : ps3->candidates(key)) {
                std::string s;
                if (!sha1_memo_get(*e, s)) {
                    s = sha1_hex(e->read());
                    sha1_memo_put(*e, s);
                }
                eq = eq || s == sha;
            }
            if (eq) same++;
            else {
                kept++;
                lg("net skins: " + key + " differs from the import's own PS3 copy: the import's conversion is kept");
            }
            continue;
        }
        now.insert(key);
        if (done_before(key, sha)) {
            converted++;
            continue;
        }
        Entry e;
        e.key = key;
        e.name = f;
        e.source = "ps3-data";
        e.path = p;
        try {
            const Converted c = convert_actor(ctx, e, p);
            record(key, "A-skins", c.rel, {{"src", str("ps3-data")}, {"src_sha1", str(sha)}, {"note", str(cut(join_notes(c.notes), 400))}});
            lg("ok      " + key + " <- ps3-data " + f);
            converted++;
        } catch (const Unsupported &x) {
            set_item(key, "unsupported", "A-skins", {{"src", str("ps3-data")}, {"src_sha1", str(sha)}, {"note", str(cut(x.what(), 400))}});
            lg("UNSUPPORTED " + key + ": " + cut(x.what(), 300));
            bad++;
        } catch (const std::exception &x) {
            set_item(key, "failed", "A-skins", {{"src", str("ps3-data")}, {"note", str(cut(x.what(), 400))}});
            lg("FAILED " + key + ": " + cut(x.what(), 300));
            bad++;
        }
    }
    lg(fmt("net skins: %zu listed%s, %zu not served, %zu the PS4 game ships, %zu the import's own (same bytes), %zu converted from "
           "the server's, %zu differ from the import's own (kept), %zu not converted", names.size(), marked ? "" : " (the folder's files)",
           absent, shipped, same, converted, kept, bad));
}

// <work>/server-diffs/<file>: the PS3 game's own pak22/<file> (GOTY's first) patched with a pak diff of the game data,
// made again only when either changes. Never in the game-data folder: that one is the download's record.
std::optional<fs::path> Importer::patched_pak(const std::string &file, const fs::path &diff, std::string &why) {
    auto c = ps3->candidates("pak22/" + file);
    std::stable_sort(c.begin(), c.end(), [](const Entry *x, const Entry *y) { return goty(x->source) > goty(y->source); });
    if (c.empty()) {
        why = "the PS3 game has no pak22/" + file + " for the diff " + S(diff.filename());
        return std::nullopt;
    }
    std::string bs, ds;
    if (!sha1_memo_get(*c[0], bs)) {
        bs = sha1_hex(c[0]->read());
        sha1_memo_put(*c[0], bs);
    }
    if (!sha1_memo_get(diff, ds)) {
        ds = sha1_hex(read_bytes(diff));
        sha1_memo_put(diff, ds);
    }
    const fs::path o = work / "server-diffs" / P(file), from = S(o) + ".from";
    const std::string want = bs + "+" + ds;
    if (isfile(o) && isfile(from) && read_text(from) == want) return o;
    try {
        const Bytes p = apply_pak_diff(c[0]->read(), read_bytes(diff));
        std::error_code ec;
        fs::create_directories(o.parent_path(), ec);
        write_bytes(S(o) + ".tmp", p);
        fs::rename(S(o) + ".tmp", o, ec);
        if (ec) throw std::runtime_error("cannot write " + S(o) + ": " + ec.message());
        write_text(from, want);
        lg(fmt("net packages: %s patched with %s (%zu bytes)", file.c_str(), S(diff.filename()).c_str(), p.size()));
    } catch (const std::exception &e) {
        why = std::string("pak diff ") + S(diff.filename()) + ": " + e.what();
        return std::nullopt;
    }
    return o;
}

// dc1/ps4/net-patch9.bin: the PS3 server live-data DC module (weapon sets the PS4 net.bin names but does not define,
// playlists ...). PS3 1.10 downloaded it into the game-data folder and bound its symbols at NetInit; the runtime
// (netpatch.cpp) loads the converted file the same way.
void Importer::net_patch() {
    sha1_memo_load(work);
    const std::string key = "dc1/net-patch9.bin", rel = "dc1/ps4/net-patch9.bin";
    const auto src = ps3_data_file("net-patch9.bin");
    // For the launcher's warning: without the online game data the multiplayer has no skins, boosters or co-op upgrades
    // to choose (their tables are in net-patch9) and its maps have no spawn packages. "download" says why the community
    // server DNS gave none this run (empty when it did, or when no DNS is set).
    state.set("game_data", obj({{"status", str(src ? "ok" : "missing")}, {"download", str(cut(data2_fail, 300))}}));
    if (!src) {
        set_item(key, "missing", "A", {{"note", str("no PS3 game-data folder with net-patch9.bin (NPUA80698DATA2): the game downloads it when you play online")}});
        lg("MISSING " + key + ": no PS3 game-data folder with net-patch9.bin (the server's game data: the game downloads and converts it "
           "when you play online, u2import --server-only); until then a match start asserts on weapon set 0x8cf8e1cc");
        return;
    }
    lg("net-patch9: from " + S(*src) + ", " + data2_source(*src));
    std::string src_sha;
    if (sha1_memo_get(*src, src_sha) && done_before(key, src_sha) && text_of(item(key)->get("dc")) == NETPATCH_VERSION) return;
    const Bytes data = read_bytes(*src);
    src_sha = sha1_hex(data);
    sha1_memo_put(*src, src_sha);
    if (done_before(key, src_sha) && text_of(item(key)->get("dc")) == NETPATCH_VERSION) return;
    const auto t = std::chrono::steady_clock::now();
    Bytes conv;
    std::string note;
    try {
        conv = convert_net_patch(ctx, data, note);
    } catch (const std::exception &e) {
        set_item(key, "failed", "A", {{"src", str("ps3-data")}, {"note", str(cut(e.what(), 400))}});
        lg("FAILED " + key + ": " + cut(e.what(), 300));
        return;
    }
    write_bytes(out_path(rel), conv);
    record(key, "A", rel, {{"src", str("ps3-data")}, {"src_sha1", str(src_sha)}, {"note", str(note)}, {"dc", str(NETPATCH_VERSION)}});
    lg(fmt("ok      %s <- %s (%.1fs) %s", key.c_str(), S(*src).c_str(), seconds_since(t), note.c_str()));
    save();
}

// dc1/ps4/audio.bin: the game's own PS4 sound records, the multiplayer characters' foley with the falloff end PS3 1.10
// gives it (sound.cpp audio_records_convert). PS3: the newest dc1/audio.bin of the given copy.
void Importer::audio_records() {
    sha1_memo_load(work);
    const std::string key = "dc1/audio.bin", rel = "dc1/ps4/audio.bin";
    const fs::path ps4_audio = ps4->main / "dc1" / "ps4" / "audio.bin";
    const auto cands = ps3->candidates("dc1/audio.bin");
    if (cands.empty() || !isfile(ps4_audio)) {
        set_item(key, "missing", "A", {{"note", str("no PS3 dc1/audio.bin or no PS4 dc1/ps4/audio.bin")}});
        lg("MISSING " + key + ": no PS3 dc1/audio.bin or no PS4 dc1/ps4/audio.bin: remote players' foley keeps the PS4 falloff");
        return;
    }
    const auto t = std::chrono::steady_clock::now();
    const Bytes d3 = cands[0]->read(), d4 = read_bytes(ps4_audio);
    const std::string src_sha = sha1_hex(d3) + "+" + sha1_hex(d4);
    if (done_before(key, src_sha) && text_of(item(key)->get("audio")) == AUDIO_VERSION) return;
    Bytes conv;
    std::string note;
    try {
        conv = audio_records_convert(d4, d3, note);
    } catch (const std::exception &e) {
        set_item(key, "failed", "A", {{"src", str(cands[0]->source)}, {"note", str(cut(e.what(), 400))}});
        lg("FAILED " + key + ": " + cut(e.what(), 300));
        return;
    }
    write_bytes(out_path(rel), conv);
    record(key, "A", rel, {{"src", str(cands[0]->source)}, {"src_sha1", str(src_sha)}, {"note", str(note)}, {"audio", str(AUDIO_VERSION)}});
    lg(fmt("ok      %s <- %s (%.1fs) %s", key.c_str(), cands[0]->where().c_str(), seconds_since(t), note.c_str()));
    save();
}

// dc1/ps4/player-aim-settings.bin: the game's own PS4 module with the aim-assist presets of PS3 1.10 (the cone around the
// sight, stick dead zones, top turn speed, distance weights, release rate: dctools/dcconv.cpp aim_settings_convert).
// PS3: the newest dc1/player-aim-settings.bin of the given copy.
static const char *const AIM_SETTINGS_VERSION = "u2aim1";

void Importer::aim_settings() {
    sha1_memo_load(work);
    const std::string key = "dc1/player-aim-settings.bin", rel = "dc1/ps4/player-aim-settings.bin";
    const fs::path ps4_aim = ps4->main / "dc1" / "ps4" / "player-aim-settings.bin";
    const auto cands = ps3->candidates("dc1/player-aim-settings.bin");
    if (cands.empty() || !isfile(ps4_aim)) {
        set_item(key, "missing", "A", {{"note", str("no PS3 dc1/player-aim-settings.bin or no PS4 dc1/ps4/player-aim-settings.bin")}});
        lg("MISSING " + key + ": no PS3 dc1/player-aim-settings.bin or no PS4 dc1/ps4/player-aim-settings.bin: aim assist keeps "
           "the remaster's presets");
        return;
    }
    const auto t = std::chrono::steady_clock::now();
    const Bytes d3 = cands[0]->read(), d4 = read_bytes(ps4_aim);
    const std::string src_sha = sha1_hex(d3) + "+" + sha1_hex(d4);
    if (done_before(key, src_sha) && text_of(item(key)->get("aim")) == AIM_SETTINGS_VERSION) return;
    Bytes conv;
    std::string note;
    try {
        conv = u3::dcconv::aim_settings_convert(d4, d3, note);
    } catch (const std::exception &e) {
        set_item(key, "failed", "A", {{"src", str(cands[0]->source)}, {"note", str(cut(e.what(), 400))}});
        lg("FAILED " + key + ": " + cut(e.what(), 300));
        return;
    }
    write_bytes(out_path(rel), conv);
    record(key, "A", rel, {{"src", str(cands[0]->source)}, {"src_sha1", str(src_sha)}, {"note", str(note)}, {"aim", str(AIM_SETTINGS_VERSION)}});
    lg(fmt("ok      %s <- %s (%.1fs) %s", key.c_str(), cands[0]->where().c_str(), seconds_since(t), note.c_str()));
    save();
}

// The server's net.pak in the server phase: the whole net.pak in the game data's pak22 folder, which the PS3 game loads
// in place of its own (a server adds the menu images of its maps that way). None: the game's own.
// The pak diffs of level 'net' a server lists are not used here: their copy records point into a net.pak none of the
// player's copies is (not the GOTY one, the disc one or the game data's), so a patched copy keeps the menu images'
// layout but fills them with the wrong bytes (striped carousel pictures, transparency maps worst).
std::optional<fs::path> Importer::server_net_pak(std::string &label) {
    const fs::path dir = server_pak_dir();
    if (dir.empty() || !isfile(dir / "net.pak")) return std::nullopt;
    label = "server net.pak";
    return dir / "net.pak";
}

// pak22/ps4/particle.pak: the retail particle package with the particle materials PS4 effects name but it lacks (the
// game loads it in place of the retail one; the registry's 'particle' level is unchanged). The item key is no pak22/
// path: registries() leaves out the level of a failed pak22/ item, and a failure here must not cost the retail one.
void Importer::particles() {
    const std::string key = "particle-aliases";
    const fs::path src = ps4->pak_dir / "particle.pak";
    if (!isfile(src)) {
        set_item(key, "missing", "A", {{"note", str("no PS4 particle.pak")}});
        return;
    }
    std::string src_sha;
    if (!sha1_memo_get(src, src_sha)) {
        src_sha = sha1_hex(read_bytes(src));
        sha1_memo_put(src, src_sha);
    }
    const Value *pv = item(key) ? item(key)->get("aliases") : nullptr;
    if (done_before(key, src_sha) && pv && pv->kind == Value::Int && pv->i == PARTICLE_ALIASES_VERSION) return;
    const auto t = std::chrono::steady_clock::now();
    size_t added = 0;
    try {
        added = particle_aliases(src, out_path("pak22/ps4/particle.pak"));
    } catch (const std::exception &e) {
        set_item(key, "failed", "A", {{"src", str("PS4 particle.pak")}, {"note", str(cut(e.what(), 400))}});
        lg("FAILED " + key + ": " + cut(e.what(), 300));
        return;
    }
    if (!added) {   // the retail package has them all: it is used as it is
        set_item(key, "ps4", "A", {{"note", str("the PS4 particle.pak has every material")}});
        return;
    }
    record(key, "A", "pak22/ps4/particle.pak",
           {{"src", str("PS4 particle.pak")}, {"src_sha1", str(src_sha)}, {"note", str(fmt("%zu particle materials added", added))},
            {"aliases", num(PARTICLE_ALIASES_VERSION)}});
    lg(fmt("ok      %s (%.1fs) %zu particle materials added", key.c_str(), seconds_since(t), added));
}

// pak22/ps4/net-u2mp.pak: the PS3 net.pak menu images the PS4 net.pak lacks, registered as its own level / package
void Importer::net_images() {
    sha1_memo_load(work);
    const std::string out_name = NETIMG_OUT_NAME, key = "pak22/" + out_name;
    // the GOTY all-patches net.pak first (the newer BCUS dlc-patch7 one adds only images nothing names)
    auto c = ps3->candidates("pak22/net.pak");
    std::stable_sort(c.begin(), c.end(), [](const Entry *x, const Entry *y) { return goty(x->source) > goty(y->source); });
    const fs::path ps4_net = ps4->pak_dir / "net.pak";
    if (c.empty() || !isfile(ps4_net)) {
        set_item(key, "missing", "A", {{"note", str("no PS3 or PS4 net.pak")}});
        return;
    }
    std::string label;
    const auto sv = server_net_pak(label);   // the server's (server phase), else the game's own
    const std::string source = sv ? label : c[0]->source;
    std::string src_sha;
    const bool memo = sv ? sha1_memo_get(*sv, src_sha) : sha1_memo_get(*c[0], src_sha);
    const fs::path o = out_path("pak22/ps4/" + out_name);
    auto needs_conversion = [&] {
        const Value *ni = item(key) ? item(key)->get("netimg") : nullptr;
        return !done_before(key, src_sha) || !ni || ni->kind != Value::Int || ni->i != NETIMG_VERSION;
    };
    if (!memo || needs_conversion()) {
        const Bytes data = sv ? read_bytes(*sv) : c[0]->read();
        src_sha = sha1_hex(data);
        if (sv) sha1_memo_put(*sv, src_sha);
        else sha1_memo_put(*c[0], src_sha);
        if (needs_conversion()) {
            const fs::path src = sv ? *sv : work / "ps3-net.pak";
            std::error_code ec;
            fs::create_directories(work, ec);
            if (!sv) write_bytes(src, data);
            const auto t = std::chrono::steady_clock::now();
            std::vector<std::string> names;
            try {
                names = convert_net_images(src, ps4_net, o);
            } catch (const std::exception &e) {
                if (!sv) fs::remove(src, ec);
                set_item(key, "failed", "A", {{"src", str(source)}, {"note", str(cut(e.what(), 400))}});
                lg("FAILED " + key + ": " + cut(e.what(), 300));
                return;
            }
            if (!sv) fs::remove(src, ec);
            if (names.empty()) return;
            record(key, "A", "pak22/ps4/" + out_name,
                   {{"src", str(source)}, {"src_sha1", str(src_sha)}, {"note", str(fmt("%zu menu images", names.size()))}, {"netimg", num(NETIMG_VERSION)}});
            lg(fmt("ok      %s <- %s (%.1fs) %zu menu images", key.c_str(), source.c_str(), seconds_since(t), names.size()));
        }
    }
    if (isfile(o)) {
        const std::string lv = out_name.substr(0, out_name.size() - 4);
        level_txt[lv] = "level-id " + lv + "\npackage " + lv + "\n";
    }
}

// pak22_ps4.txt and banks.txt of the overlay (from the PS4 files + what was converted)
void Importer::registries() {
    // the levels of the net-images / net-spawn-paks steps: a resumed import skips those steps when nothing changed, so
    // they come back from the state (the server's levels) and the item records here
    std::map<std::string, std::string> lt = level_txt;
    const Value *sl = state.get("server_levels");
    const bool listed = sl && sl->is_object();
    if (listed)
        for (const auto &[k, v] : sl->fields) lt.emplace(k, utf8_latin1(v.s));
    for (const auto &[k, it] : items().fields) {   // an import before the server's level lists: its spawn packages
        if (listed || !starts(k, "pak22/") || !ends(k, "-pak-ingame10.pak")) continue;
        const std::string level = k.substr(6, k.size() - 6 - std::string("-ingame10.pak").size());
        const std::string st = text_of(it.get("status"));
        if ((st == "ok" || st == "ps4") && (st == "ps4" || isfile(files / P(text_of(it.get("out"))))))
            lt.emplace(level, "level-id " + level + "\npackage " + level + "-ingame\n");
    }
    const std::string net_u2mp = std::string(NETIMG_OUT_NAME).substr(0, std::string(NETIMG_OUT_NAME).size() - 4);
    if (isfile(main / "pak22" / "ps4" / NETIMG_OUT_NAME)) lt.emplace(net_u2mp, "level-id " + net_u2mp + "\npackage " + net_u2mp + "\n");
    auto in_overlay = [this](const std::string &rel) { return isfile(main / P(rel)); };
    auto have_pak = [&](const std::string &name) {
        for (const std::string &n : package_file_names(name))
            if (ps4->has("pak22/" + n + ".pak") || in_overlay("pak22/ps4/" + n + ".pak")) return true;
        return false;
    };
    auto have_actor = [&](const std::string &name) { return ps4->has("actor27/" + name + ".pak") || in_overlay("actor27/ps4/" + name + ".pak"); };
    auto have_bank = [&](const std::string &name) { return ps4->has("sound1/banks/" + name + ".bnk") || in_overlay("sound1/banks/ps4/" + name + ".bnk"); };
    const std::string text = read_text(ps4->registry_path);
    std::set<std::string> failed;
    for (const auto &[k, it] : items().fields) {
        const std::string st = text_of(it.get("status"));
        if (starts(k, "pak22/") && ends(k, ".pak") && (st == "unsupported" || st == "failed" || st == "missing")) {
            const std::string b = basename(k);
            failed.insert(b.substr(0, b.size() - 4));
        }
    }
    RegistryResult r = build_registry(text, lt, have_pak, have_actor, have_bank, failed);
    for (const Entry *e : ps3->candidates("pak22.txt")) {   // the newest PS3 pak22.txt
        const Bytes b = e->read();
        std::set<std::string> known;
        for (const auto &[k, v] : lt) known.insert(k);
        add_shipped_levels(r, std::string(b.begin(), b.end()), known, have_pak, have_actor, have_bank);
        break;
    }
    enforce_limits(r);   // the room the game's registry reader has
    {
        const RegistryCounts n = registry_counts(r.text);
        lg(fmt("pak22_ps4.txt: %zu levels, at most %zu packages, %zu actors, %zu caches, %zu modules, %zu sound banks in a "
               "level, %zu names of %zu bytes", n.levels, n.packages, n.actors, n.caches, n.modules, n.sound_banks, n.names,
               n.name_bytes));
    }
    const fs::path p = out_path("pak22_ps4.txt");
    if (!a.only.empty() && lt.empty())
        lg("pak22_ps4.txt: unchanged (--only run without level rows)");
    else {
        std::error_code ec;
        if (!r.added.empty()) write_text(p, r.text);
        else if (isfile(p)) fs::remove(p, ec);
        Value added = Value::object(), skipped = Value::object(), dropped = Value::object();
        added.kind = Value::Array;
        for (const std::string &n : r.added) added.items.push_back(str(latin1_utf8(n)));
        for (const auto &[n, why] : r.skipped) skipped.set(latin1_utf8(n), str(latin1_utf8(why)));
        for (const auto &[n, lines] : r.dropped) {
            Value l = Value::object();
            l.kind = Value::Array;
            for (const auto &[k, v] : lines) l.items.push_back(str(latin1_utf8(k + " " + v)));
            dropped.set(latin1_utf8(n), l);
        }
        state.set("registry", obj({{"added", added}, {"skipped", skipped}, {"dropped", dropped}}));
        lg(latin1_utf8(fmt("pak22_ps4.txt: %zu levels added %s; %zu not added", r.added.size(), py_list(r.added).c_str(), r.skipped.size())));
        for (const auto &[n, why] : r.skipped) lg(latin1_utf8("        not added " + n + ": " + why));
        for (const auto &[n, lines] : r.dropped) {
            std::string s;
            for (size_t i = 0; i < lines.size(); i++) s += (i ? ", " : "") + lines[i].first + " " + lines[i].second;
            lg(latin1_utf8("        dropped from " + n + " (no such file): " + s));
        }
    }
    const fs::path bank_dir = main / "sound1" / "banks" / "ps4";
    std::vector<std::string> new_banks;
    if (isdir(bank_dir))
        for (const std::string &f : listdir_sorted(bank_dir))
            if (ends(f, ".bnk")) new_banks.push_back(f);
    bool banks_written = false;
    if (!new_banks.empty() && isfile(ps4->banks_txt)) {
        const auto [btxt, add] = build_banks_txt(read_text(ps4->banks_txt), new_banks);
        if (!add.empty()) write_text(out_path("sound1/config/ps4/banks.txt"), btxt);
        banks_written = !add.empty();
        Value av = Value::object();
        av.kind = Value::Array;
        for (const std::string &b : add) av.items.push_back(str(b));
        state.set("banks_txt", av);
        lg(fmt("banks.txt: %zu banks added %s", add.size(), py_list(add).c_str()));
    }
    const fs::path banks_txt = main / "sound1" / "config" / "ps4" / "banks.txt";
    if (!banks_written && isfile(banks_txt)) {   // no bank to add now: the one of an earlier import goes
        std::error_code ec;
        fs::remove(banks_txt, ec);
    }
    save();
}

// text1/ps4/<lang>.<category> (common, networking) for every PS4 language: the PS4 bank completed with the GOTY texts
// it lacks (texts.cpp); the game reads its banks from core.psarc and the runtime answers misses from these files. No
// GOTY archive has networking texts: the GOTY loads text1/<lang>.networking from the server's game data when it goes
// online (its map, playlist, skin and message texts), so the server phase takes those first.
void Importer::texts() {
    const fs::path core = ps4->main / "core.psarc";
    if (!isfile(core)) return;
    Psarc arc(core);
    std::map<std::string, std::vector<std::pair<int, Bytes>>> banks;   // category -> (language, PS4 bank), archive order
    for (size_t i = 0; i < arc.names.size(); i++) {
        const std::string &n = arc.names[i];
        if (!starts(n, "text1/ps4/")) continue;
        const std::string rest = n.substr(10);
        const size_t dot = rest.find('.');
        if (dot == std::string::npos || dot == 0) continue;
        const std::string num_s = rest.substr(0, dot), cat = rest.substr(dot + 1);
        if (!std::all_of(num_s.begin(), num_s.end(), [](char c) { return c >= '0' && c <= '9'; }) || (cat != "networking" && cat != "common")) continue;
        const int lang = std::stoi(num_s);
        auto &v = banks[cat];
        const Bytes b = arc.read(i + 1);
        auto it = std::find_if(v.begin(), v.end(), [&](const auto &x) { return x.first == lang; });
        if (it != v.end()) it->second = b;
        else v.push_back({lang, b});
    }
    Value added = Value::object(), counts = Value::object();
    long long n_goty = 0, n_related = 0;
    std::vector<std::string> left;
    for (const auto &[category, ps4b] : banks) {
        std::map<int, std::vector<Bytes>> gb;
        const fs::path sd = category == "networking" ? server_text_dir() : fs::path();
        for (const auto &[lang, _] : ps4b) {
            auto &list = gb[lang];
            if (const fs::path f = sd / (std::to_string(lang) + "." + category); !sd.empty() && isfile(f)) list.push_back(read_bytes(f));
            for (const Entry *e : ps3->candidates("text1/" + std::to_string(lang) + "." + category))
                if (goty(e->source)) list.push_back(e->read());
        }
        for (const auto &[lang, res] : texts_complete(ps4b, gb)) {
            const std::string rel = "text1/ps4/" + std::to_string(lang) + "." + category;
            const fs::path o = main / P(rel);
            const TextCounts &n = res.second;
            counts.set(rel, obj({{"goty", num(n.goty)}, {"related", num(n.related)}, {"left", num(n.left)}}));
            n_goty += n.goty;
            n_related += n.related;
            if (!res.first) {
                std::error_code ec;
                if (isfile(o)) fs::remove(o, ec);
                continue;
            }
            write_bytes(out_path(rel), *res.first);
            added.set(rel, num(n.goty + n.related));
        }
    }
    std::vector<std::pair<std::string, long long>> lefts;
    for (const auto &[rel, c] : counts.fields)
        if (c.get("left")->i) lefts.push_back({rel, c.get("left")->i});
    std::sort(lefts.begin(), lefts.end());
    std::string ls;
    for (const auto &[rel, n] : lefts) ls += (ls.empty() ? "" : ", ") + basename(rel) + " " + std::to_string(n);
    state.set("text", added);
    state.set("text_sources", counts);
    state.remove("text_title_update");
    lg(fmt("text banks: %zu written (%lld texts from GOTY, %lld from the related language; still English: %s)", added.fields.size(), n_goty, n_related,
           ls.empty() ? "none" : ls.c_str()));
    save();
}

// ------------------------------------------------------------------------------------------------ kept PS3 files
Value Importer::kept_manifest() {
    if (auto v = try_json(out / KEPT / "manifest.json"); v && v->is_object()) return *v;
    return Value::object();
}

// The PS3 inputs of this run: as given; for an input whose folder is gone (or that is not given) the kept copy, when it
// is complete. The kept game data is read after the player's own game-data folders (ps3_data_candidates).
void Importer::use_kept() {
    ps3_dir = a.ps3;
    dlc_dir = a.ps3_dlc;
    elf_arg = a.ps3_elf;
    const Value m = kept_manifest();
    const Value *in = m.get("inputs");
    if (!(m.get("complete") && m.get("complete")->truthy()) || !in || !in->is_object()) return;
    const fs::path kept = out / KEPT;
    std::vector<std::string> used;
    auto gone = [](const std::string &d) { return d.empty() || !isdir(P(d)); };
    if (const std::string k = text_of(in->get("ps3")); gone(a.ps3) && !k.empty() && isdir(kept / P(k))) {
        ps3_dir = S(kept / P(k));
        used.push_back("--ps3");
    }
    if (const std::string k = text_of(in->get("ps3_dlc")); gone(a.ps3_dlc) && !k.empty() && isdir(kept / P(k))) {
        dlc_dir = S(kept / P(k));
        used.push_back("--ps3-dlc");
    }
    // the EBOOT.elf: as given, else the one in the GOTY's USRDIR read
    std::string elf = a.ps3_elf;
    if (elf.empty() && !ps3_dir.empty())
        if (const auto bm = build_main(P(ps3_dir))) elf = S(bm->parent_path().parent_path() / "EBOOT.elf");
    if (const std::string k = text_of(in->get("ps3_elf")); (elf.empty() || !isfile(P(elf))) && !k.empty() && isfile(kept / P(k))) {
        elf_arg = S(kept / P(k));
        used.push_back("--ps3-elf");
    }
    if (const Value *d = in->get("ps3_data"); d && d->kind == Value::Array)
        for (const Value &x : d->items)
            if (x.kind == Value::String && isdir(kept / P(x.s))) kept_data.push_back(kept / P(x.s));
    if (!kept_data.empty() && !ps3_data_file("net-patch9.bin", true)) used.push_back("the game data (--ps3-data)");
    std::string u;
    for (const std::string &x : used) u += (u.empty() ? "" : ", ") + x;
    if (!u.empty()) lg("PS3 files: reading the kept copy in " + S(kept) + " for " + u + " (your folders are gone or not given)");
}

// the player's own EBOOT.elf: as given, else the one in the GOTY's USRDIR; "" when there is none
std::string Importer::own_elf() {
    std::string e = a.ps3_elf;
    if (e.empty() && !a.ps3.empty())
        if (const auto bm = build_main(P(a.ps3))) e = S(bm->parent_path().parent_path() / "EBOOT.elf");
    return !e.empty() && isfile(P(e)) && !under(P(e), out / KEPT) ? e : "";
}

// the game-data files the net steps read from the player's folders: net-patch9.bin and the spawn packages
std::vector<fs::path> Importer::own_data_files() {
    std::vector<fs::path> v;
    if (const auto f = ps3_data_file("net-patch9.bin", true)) v.push_back(*f);
    if (const auto d = ps3_data_pak22(true))
        for (const std::string &f : listdir_sorted(*d))
            if (ends(f, "-pak-ingame10.pak")) v.push_back(*d / P(f));
    return v;
}

// <out>/ps3-reads.txt: the PS3 files this run reads (the archives and loose files the PS3 copy mounted, the EBOOT.elf,
// the game data), added to what earlier runs recorded; none in <out> (the download, the kept copy)
void Importer::ps3_record(const std::string &elf) {
    try {
        std::vector<fs::path> v = ps3->files();
        v.push_back(P(elf));
        for (const fs::path &f : own_data_files()) v.push_back(f);
        const fs::path rf = out / READS;
        std::set<std::string> seen;
        std::string t;
        bool changed = false;
        if (isfile(rf))
            for (std::string l : split(read_text(rf), '\n')) {
                l = strip(l);
                if (l.empty()) continue;
                if (seen.insert(pkey(P(l))).second) t += l + "\n";
                else changed = true;
            }
        for (const fs::path &f : v)
            if (!under(f, out) && isfile(f) && seen.insert(pkey(f)).second) {
                t += S(absn(f)) + "\n";
                changed = true;
            }
        if (changed) write_text(rf, t);
    } catch (const std::exception &e) {
        lg(std::string("PS3 files: the files read were not recorded: ") + e.what());
    }
}

// Keeps the PS3 files the imports read in <out>/ps3-kept (see KEPT); the state.json "ps3_kept" record:
// {complete, files, size, copied_size, folder, error}, as Uncharted 3's
Value Importer::ps3_keep() {
    const fs::path kept = out / KEPT;
    std::error_code ec;
    Value m = kept_manifest();
    auto part = [&](const char *k) { return m.get(k) && m.get(k)->is_object() ? *m.get(k) : Value::object(); };
    Value files = part("files"), inputs = part("inputs");
    const bool was_complete = m.get("complete") && m.get("complete")->truthy();
    // the player's own folders (none inside the kept copy), by input
    struct Root {
        std::string role;
        fs::path dir;
        std::string rid, name;
    };
    std::vector<Root> roots;
    auto add_root = [&](const std::string &role, const fs::path &d) {
        if (!isdir(d) || pkey(d) == pkey(kept) || under(d, kept)) return;
        for (const Root &r : roots)
            if (r.role == role && pkey(r.dir) == pkey(d)) return;
        const std::string name = S(absn(d).filename());
        roots.push_back({role, absn(d), root_id(d), name.empty() ? "root" : name});
    };
    if (!a.ps3.empty())
        if (const auto bm = build_main(P(a.ps3))) add_root("ps3", bm->parent_path().parent_path());   // the GOTY's USRDIR
    if (!a.ps3_dlc.empty()) add_root("ps3_dlc", P(a.ps3_dlc));
    // the game data: --ps3-data, and the dev_hdd0/game folder the PS3 folders are in (ps3_data_candidates)
    if (!a.ps3_data.empty()) add_root("ps3_data", P(a.ps3_data));
    for (const std::string &root : {a.ps3_dlc, a.ps3}) {
        if (root.empty()) continue;
        fs::path p = fs::absolute(P(root));
        for (int i = 0; i < 6; i++) {
            if (lower(S(p.filename())) == "game") {
                add_root("ps3_data", p);
                break;
            }
            p = p.parent_path();
        }
    }
    const bool own_ps3 = std::any_of(roots.begin(), roots.end(), [](const Root &r) { return r.role == "ps3"; });
    const std::string elf = own_elf();
    // what to keep: the files the imports recorded, plus what a full import reads
    std::map<std::string, fs::path> want;   // pkey -> file
    if (isfile(out / READS))
        for (std::string l : split(read_text(out / READS), '\n')) {
            l = strip(l);
            if (!l.empty()) want[pkey(P(l))] = P(l);
        }
    std::unique_ptr<PS3> own;
    if (own_ps3) try {
            own = std::make_unique<PS3>(a.ps3, a.ps3_dlc, false);
            for (const fs::path &f : own->files()) want[pkey(f)] = f;
        } catch (const std::exception &) {
        }
    if (!elf.empty()) want[pkey(P(elf))] = P(elf);
    const std::vector<fs::path> data_files = own_data_files();
    for (const fs::path &f : data_files) want[pkey(f)] = f;
    // where each file goes under ps3-kept (relative), and the folder it is in
    auto place = [&](const fs::path &f) -> std::pair<std::string, const Root *> {
        for (const Root &r : roots)
            if (under(f, r.dir)) return {r.rid + "/" + r.name + "/" + rel_slash(f, r.dir), &r};
        if (!elf.empty() && pkey(f) == pkey(P(elf))) return {"elf/" + S(P(elf).filename()), nullptr};
        return {"", nullptr};
    };
    struct Item {
        fs::path src;
        std::string rel;
        const Root *root;
    };
    std::vector<Item> plan;
    for (const auto &[k, f] : want) {
        if (!isfile(f)) continue;
        auto [rel, r] = place(f);
        if (!rel.empty()) plan.push_back({f, rel, r});
    }
    if (plan.empty() && !was_complete)
        return obj({{"complete", Value::boolean(false)}, {"error", str("no PS3 folder found to keep files from")}});
    fs::create_directories(kept);
    // space for the files that cannot be hard links (another drive)
    uint64_t need = 0;
    const std::string kd = lower(S(absn(kept).root_name()));
    for (const Item &it : plan)
        if (lower(S(absn(it.src).root_name())) != kd && !fs::exists(kept / P(it.rel), ec)) need += uint64_t(std::max(0LL, fsize(it.src)));
    const auto sp = fs::space(kept, ec);
    if (!ec && double(need) > double(sp.available) - 1e9) {
        Value st = m.get("state") ? *m.get("state") : Value::object();
        st.set("complete", Value::boolean(was_complete));
        st.set("error", str(fmt("%.1f GB to copy, %.1f GB free on %s", need / 1e9, sp.available / 1e9, S(absn(kept).root_path()).c_str())));
        return st;
    }
    event(obj({{"phase", str("ps3keep")}, {"status", str("running")}, {"note", str(fmt("Keeping the PS3 files the import needs (%zu files)...", plan.size()))}}));
    lg(fmt("PS3 files: keeping %zu file(s) in %s", plan.size(), S(kept).c_str()));
    int linked = 0, copied = 0, same = 0;
    for (const Item &it : plan) {
        const fs::path dst = kept / P(it.rel);
        const long long size = fsize(it.src);
        const Value *rec = files.get(it.rel);
        if (fs::exists(dst, ec)) {
            if (fs::equivalent(it.src, dst, ec)) {
                same++;
                files.set(it.rel, obj({{"size", num(size)}, {"how", str("link")}}));
                continue;
            }
            if (fsize(dst) == size && rec && rec->get("mtime") && rec->get("mtime")->i == mtime_of(it.src) && rec->get("sha256") &&
                rec->get("sha256")->truthy()) {
                same++;
                continue;
            }
            fs::remove(dst, ec);
        }
        fs::create_directories(dst.parent_path(), ec);
        ec.clear();
        fs::create_hard_link(it.src, dst, ec);
        if (!ec) {
            files.set(it.rel, obj({{"size", num(size)}, {"how", str("link")}}));
            linked++;
        } else {
            const std::string h = copy_verified(it.src, dst);
            files.set(it.rel, obj({{"size", num(size)}, {"how", str("copy")}, {"mtime", num(mtime_of(it.src))}, {"sha256", str(h)}}));
            copied++;
        }
    }
    // which input each kept folder stands for: the player's folders this run kept files from; an input whose folder is
    // gone keeps its kept folder
    Value data_list = Value::object();
    data_list.kind = Value::Array;
    for (const Root &r : roots) {
        if (r.role == "ps3_dlc" || std::none_of(plan.begin(), plan.end(), [&](const Item &it) { return it.root == &r; })) continue;
        if (r.role == "ps3_data") data_list.items.push_back(str(r.rid + "/" + r.name));
        else inputs.set(r.role, str(r.rid + "/" + r.name));
    }
    // the DLC: the kept place of the folder the import mounts it from (its build/main), which may be inside the GOTY's
    // USRDIR (an install of the GOTY with its own DLC)
    if (!a.ps3_dlc.empty() && isdir(P(a.ps3_dlc))) {
        const fs::path dm = absn(build_main(P(a.ps3_dlc)).value_or(P(a.ps3_dlc)));
        if (std::any_of(plan.begin(), plan.end(), [&](const Item &it) { return under(it.src, dm); }))
            for (const Root &r : roots)
                if (pkey(dm) == pkey(r.dir) || under(dm, r.dir)) {
                    inputs.set("ps3_dlc", str(r.rid + "/" + r.name + (pkey(dm) == pkey(r.dir) ? "" : "/" + rel_slash(dm, r.dir))));
                    break;
                }
    }
    if (!data_list.items.empty()) inputs.set("ps3_data", data_list);
    for (const Item &it : plan)
        if (!elf.empty() && pkey(it.src) == pkey(P(elf))) inputs.set("ps3_elf", str(it.rel));
    std::set<std::string> referenced;   // the top folders (<id> or "elf") the inputs name
    for (const auto &[k, v] : inputs.fields) {
        if (v.kind == Value::String) referenced.insert(split(v.s, '/')[0]);
        for (const Value &x : v.items) referenced.insert(split(x.s, '/')[0]);
    }
    // Kept files nothing needs any more: their PS3 original is still in one of the player's folders but no import read
    // it and a full import does not need it, or no input names their folder any more (the player's folder moved).
    // Deleted; the original stays where it is.
    {
        std::set<std::string> planned;
        for (const Item &it : plan) planned.insert(it.rel);
        auto original_of = [&](const std::string &rel) -> fs::path {
            const std::vector<std::string> segs = split(rel, '/');
            if (segs.size() < 2) return {};
            if (segs[0] == "elf") return segs.size() == 2 && !elf.empty() && S(P(elf).filename()) == segs[1] ? P(elf) : fs::path();
            for (const Root &r : roots)
                if (r.rid == segs[0] && segs.size() > 2 && r.name == segs[1]) {
                    fs::path o = r.dir;
                    for (size_t k = 2; k < segs.size(); k++) o /= P(segs[k]);
                    return o;
                }
            return {};
        };
        std::vector<std::string> unused;
        for (const auto &[rel, f] : files.fields) {
            if (planned.count(rel)) continue;
            const fs::path o = original_of(rel);
            if (!referenced.count(split(rel, '/')[0]) || (!o.empty() && !want.count(pkey(o)) && isfile(o))) unused.push_back(rel);
        }
        for (const std::string &rel : unused) {
            const fs::path p = kept / P(rel);
            std::error_code e2;
            if (fs::exists(p, e2) && !fs::remove(p, e2)) continue;
            files.remove(rel);
            for (fs::path d = p.parent_path(); S(d).size() > S(kept).size() && fs::is_empty(d, e2); d = d.parent_path())
                if (!fs::remove(d, e2)) break;
        }
        if (!unused.empty()) lg(fmt("PS3 files: %zu kept file(s) no import needs any more were removed from the kept copy", unused.size()));
    }
    // files kept earlier whose PS3 original is gone stay (they are then the only copy)
    std::vector<std::string> gone;
    for (const auto &[rel, f] : files.fields)
        if (!isfile(kept / P(rel))) gone.push_back(rel);
    for (const std::string &rel : gone) files.remove(rel);
    Value mroots = Value::object();   // <id> -> folder name, of the folders the inputs name
    for (const auto &[rel, f] : files.fields) {
        const std::vector<std::string> segs = split(rel, '/');
        if (segs.size() > 2 && referenced.count(segs[0])) mroots.set(segs[0], str(segs[1]));
    }
    // the kept folders alone must be found as the same PS3 inputs
    std::vector<std::string> lost;
    const std::string kp = text_of(inputs.get("ps3")), kdl = text_of(inputs.get("ps3_dlc")), ke = text_of(inputs.get("ps3_elf"));
    std::unique_ptr<PS3> alone;
    if (!kp.empty() && build_main(kept / P(kp))) try {
            alone = std::make_unique<PS3>(S(kept / P(kp)), kdl.empty() ? std::string() : S(kept / P(kdl)), false);
        } catch (const std::exception &) {
        }
    if (!alone) lost.push_back("the PS3 game (--ps3)");
    else if (own) {   // everything the player's copy mounts, the kept copy mounts too
        std::set<std::string> have;
        for (const fs::path &f : alone->files()) have.insert(lower(rel_slash(f, kept)));
        for (const fs::path &f : own->files())
            if (!have.count(lower(place(f).first))) {
                lost.push_back("the PS3 archives (--ps3, --ps3-dlc)");
                break;
            }
    }
    if (ke.empty() || !is_elf(kept / P(ke))) lost.push_back("EBOOT.elf (--ps3-elf)");
    if (!data_files.empty()) {   // the player's game data: the kept one has net-patch9.bin too
        bool found = false;
        if (const Value *d = inputs.get("ps3_data"))
            for (const Value &x : d->items)
                for (const fs::path &r : data_roots_in(kept / P(x.s)))
                    found = found || isfile(r / "net-patch9.bin") || isfile(r / "USRDIR" / "net-patch9.bin");
        if (!found) lost.push_back("the game data (--ps3-data)");
    }
    long long size = 0, extra = 0;
    for (const auto &[rel, f] : files.fields) {
        const Value *s = f.get("size");
        size += s ? s->i : 0;
        if (s && text_of(f.get("how")) == "copy") extra += s->i;
    }
    std::string lost_s;
    for (const std::string &l : lost) lost_s += (lost_s.empty() ? "" : ", ") + l;
    const long long n_files = (long long)files.fields.size();
    const Value st = obj({{"complete", Value::boolean(lost.empty())},
                          {"files", num(n_files)},
                          {"size", num(size)},
                          {"copied_size", num(extra)},
                          {"folder", str(S(kept))},
                          {"error", str(lost.empty() ? "" : "the kept files are not found as: " + lost_s)}});
    m.set("roots", mroots);
    m.set("files", files);
    m.set("inputs", inputs);
    m.set("complete", Value::boolean(lost.empty()));
    m.set("state", st);
    write_text(kept / "manifest.json", dump_indent1(m));
    lg(fmt("PS3 files: %lld kept (%.1f GB; %d new hard links, %d verified copies, %d unchanged)", n_files, size / 1e9, linked, copied, same) +
       (lost.empty() ? "" : "; NOT complete: " + text_of(st.get("error"))));
    event(obj({{"phase", str("ps3keep")},
               {"status", str(lost.empty() ? "ok" : "failed")},
               {"note", str(lost.empty() ? fmt("PS3 files kept: %.1f GB. Your PS3 Uncharted 2 folders are no longer needed.", size / 1e9)
                                         : "PS3 files: " + text_of(st.get("error")))}}));
    return st;
}

// --keep-ps3-only (keep the PS3 files now, no import) and --keep-ps3-off (delete the kept copy); state.json "ps3_kept"
int Importer::keep_command() {
    std::error_code ec;
    fs::create_directories(out, ec);
    if (a.keep_ps3_off) {
        if (fs::exists(out / KEPT, ec)) {
            rmtree(out / KEPT);
            lg("PS3 files: the kept copy was removed (" + S(out / KEPT) + ")");
        }
        state.remove("ps3_kept");
        save();
        return 0;
    }
    Value st;
    try {
        st = ps3_keep();
    } catch (const std::exception &e) {
        const Value m = kept_manifest();
        st = m.get("state") ? *m.get("state") : Value::object();
        st.set("error", str(std::string("Error: ") + e.what()));
        lg("PS3 files: could not keep them: Error: " + std::string(e.what()));
    }
    state.set("ps3_kept", st);
    save();
    return st.get("complete") && st.get("complete")->truthy() ? 0 : 1;
}

void Importer::settle(bool force) {
    const std::string id = servers::id_of(a.dns);
    const servers::Active now = servers::active(out);
    if (!force && now.state == "active" && (now.id == id || now.id == servers::BASE)) return;
    const std::string to = servers::fallback_id(out, id, shipped_id_text());
    const std::optional<servers::Set> s = to.empty() ? std::nullopt : servers::load(out, to);
    if (!s) {
        lg("server phase: no set of this server or of the import to put in place");
        return;
    }
    try {
        servers::activate(out, files, *s, [&](const Value &r) { put_server_records(r); });
        tell_changed(*s);
    } catch (const std::exception &e) {
        lg("server phase: set " + to + " could not be put in place: " + e.what());
    }
}

// u2import --server-only --no-fetch: run by the launcher before the game starts, so the game never starts with the files
// of a server other than the one its DNS names (as u3import place_main). That server's set when this PC has it. When it
// has none for this import (a new server, or an update of the import made the old one stale) but this server's own game
// data is on this PC from an earlier Multiplayer, the set is made now from that copy (exit 4: the server phase runs with
// --no-check, which asks no server), so the game starts with this server's files and needs no restart at Multiplayer.
// Only without such a copy does the import's own set ("base") go in place and the set get made at Multiplayer. Asks no
// server. Exit 0: in place; 1: no set fits (the import is not changed); 4: make this server's set from its own copy now.
int Importer::place() {
    const std::string id = servers::id_of(a.dns), to = servers::fallback_id(out, id, shipped_id_text());
    if (to != id && !strip(a.dns).empty() && data2_usable(servers::folder(out, id) / "data2" / DATA2_ID / "USRDIR") &&
        servers::first_try(out, id, shipped_id_text())) {
        lg("server sets: server " + id + " has no set for this import: made now from its own game data on this PC");
        return 4;
    }
    const servers::Active act = servers::active(out);
    if (to.empty()) {
        lg("server sets: none of server " + id + " or of the import to put in place");
        return 1;
    }
    if (act.state == "active" && act.id == to) {
        lg("server sets: " + to + " is in place" + (to == id ? "" : " (server " + id + " has no set yet: made at Multiplayer)"));
        return 0;
    }
    try {
        servers::activate(out, files, *servers::load(out, to), [&](const Value &r) { put_server_records(r); });
    } catch (const std::exception &e) {
        lg("server sets: " + to + " could not be put in place: " + e.what());
        return 1;
    }
    lg("server sets: " + to + " put in place for server " + id + " (was " + (act.id.empty() ? std::string("none") : act.id) + ")");
    return 0;
}

int Importer::finish(const std::string &status_in, std::vector<std::pair<std::string, Value>> kw) {
    std::string status = status_in;
    if (a.server_only) {
        // a server phase never changes what the import is: what went wrong is its note, and the set in place stays
        const bool ok = status == "imported" || status == "partial";
        for (auto &[k, v] : kw)
            if (k == "error") state.set("server_note", v);
        if (!ok) {
            kw.clear();
            // never another server's files: this server's earlier set, else the import's own (also over a set this run
            // left half made)
            settle(bool(build));
            build.reset();
            event(obj({{"phase", str("server")}, {"status", str("failed")}, {"note", str(text_of(state.get("server_note")))}}));
            status = prev_status;
        }
    }
    // --keep-ps3: after a full import that worked, keep the PS3 files updates need (<out>/ps3-kept)
    if (a.keep_ps3 && (status == "imported" || status == "partial") && a.only.empty()) {
        try {
            state.set("ps3_kept", ps3_keep());
        } catch (const std::exception &e) {   // the import itself is done; reported
            const Value m = kept_manifest();
            Value st = m.get("state") ? *m.get("state") : Value::object();
            st.set("error", str(std::string("Error: ") + e.what()));
            state.set("ps3_kept", st);
            lg("PS3 files: could not keep them: Error: " + std::string(e.what()));
        }
    }
    if ((status == "imported" || status == "partial") && a.only.empty() && (!a.server_only || build)) {
        try {
            const servers::Set now = keep_server_set();
            if (a.server_only) tell_changed(now);
            if (a.server_only)
                event(obj({{"phase", str("server")}, {"status", str("ok")}, {"id", str(servers::id_of(a.dns))}, {"note", str("server set made")}}));
        } catch (const std::exception &e) {
            lg(std::string("server set: not kept: ") + e.what());
        }
    }
    for (auto &[k, v] : kw) state.set(k, v);
    state.set("status", str(status));
    state.set("finished", str(now_text()));
    state.remove("pid");
    state.remove("updating");
    // an automatic update (--update) that failed is not started again at every launcher start for the same import version
    if (status == "failed" && a.update) state.set("update_failed_for", str(shipped_id_text()));
    else if (status == "imported" || status == "partial") state.remove("update_failed_for");
    // recipe/_recipe: the import list this import used and the importer's fingerprint (state.json recipe_id)
    if (status == "imported" || status == "partial") {
        try {
            const fs::path r = out / "recipe" / "_recipe";
            std::error_code ec;
            fs::create_directories(r, ec);
            write_text(r / "import-list.tsv", read_text(P(a.list)));
            write_text(r / "recipe-id.txt", text_of(state.get("recipe_id")) + "\n");
        } catch (const std::exception &e) {
            lg(std::string("recipe/_recipe not written: ") + e.what());
        }
    }
    sha1_memo_save(work);
    save();
    event(obj({{"phase", str("done")}, {"status", str(status)}, {"error", str(text_of(state.get("error")))}}));
    lg("status: " + status + " " + text_of(state.get("error")));
    if (logf) std::fclose(logf);
    logf = nullptr;
    return status == "imported" || status == "partial" ? 0 : 1;
}

}  // namespace

namespace u2imp {

std::string sha1_hex(const Bytes &b) {
#ifndef _WIN32
    sha1::Hash h;
    h.update(b.data(), b.size());
    return h.hex();
#else
    static BCRYPT_ALG_HANDLE provider = [] {
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0);
        return alg;
    }();
    BCRYPT_HASH_HANDLE h = nullptr;
    uint8_t d[20];
    BCryptCreateHash(provider, &h, nullptr, 0, nullptr, 0, 0);
    for (size_t o = 0; o < b.size(); o += 1u << 30)
        BCryptHashData(h, const_cast<PUCHAR>(b.data() + o), ULONG(std::min<size_t>(b.size() - o, 1u << 30)), 0);
    BCryptFinishHash(h, d, sizeof d, 0);
    BCryptDestroyHash(h);
    std::string s;
    for (uint8_t x : d) s += fmt("%02x", x);
    return s;
#endif
}

}  // namespace u2imp

// the fingerprint of the installed import: this program, the import list and the bank envelope table it reads
std::string shipped_id_text() {
    Sha256 h;
    auto add = [&](const std::string &name, const fs::path &p, bool text) {
        if (!fs::is_regular_file(p)) return;
        std::string t = read_text(p);
        if (text) t.erase(std::remove(t.begin(), t.end(), '\r'), t.end());   // a CRLF checkout gives the release zip's value
        const std::string d = sha256_hex(t);
        h.update(name.data(), name.size());
        h.update("\0", 1);
        h.update(d.data(), d.size());
    };
#ifdef _WIN32
    add("u2import.exe", exe_dir() / "u2import.exe", false);
#else
    add("u2import.exe", exe_dir() / "u2import", false);   // the same name in the fingerprint, the Linux file name
#endif
    add("import-list.tsv", patcher_dir().parent_path() / "docs" / "import-list.tsv", true);
    add("adsr_env.json", launcher_root() / "u3mp" / "patcher" / "tools" / "fixes" / "sound-banks" / "adsr_env.json", true);
    return h.hex();
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {   // Linux: the arguments are UTF-8 already
#endif
    g_event_prefix = "@U2MP ";
    u3::g_u2 = true;   // the Uncharted 3 converters write for Uncharted 2 (set before any thread starts)
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> v;
    for (int i = 1; i < argc; i++) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
        v.push_back(s);
    }
#else
    std::vector<std::string> v(argv + 1, argv + argc);
#endif
    try {
        if (!v.empty() && v[0] == "--shipped-id") {
            log(shipped_id_text());
            return 0;
        }
        if (const auto r = dev_command(v)) return *r;   // the maintainers' converter commands (devtools.cpp)
        // the launcher: u2import --overlay <game folder> <overlay folder> [--update <update folder>]; prints the overlay folder
        if (!v.empty() && v[0] == "--overlay") {
            if (v.size() < 3) {
                std::fputs("usage: u2import --overlay <game folder> <overlay folder> [--update <folder>]\n", stderr);
                return 2;
            }
            std::optional<fs::path> upd;
            if (v.size() >= 5 && v[3] == "--update" && !v[4].empty()) upd = P(v[4]);
            log(S(build_overlay(P(v[1]), P(v[2]), upd)));
            return 0;
        }
        // maintainers: u2import --validate-twins --ps4 <folder> --ps3 <folder> [--ps3-dlc <folder>] --work <folder>
        if (!v.empty() && v[0] == "--validate-twins") {
            std::map<std::string, std::string> o;
            for (size_t i = 1; i + 1 < v.size(); i += 2) o[v[i]] = v[i + 1];
            if (o["--ps4"].empty() || o["--ps3"].empty() || o["--work"].empty()) {
                std::fputs("usage: u2import --validate-twins --ps4 <folder> --ps3 <folder> [--ps3-dlc <folder>] --work <folder>\n", stderr);
                return 2;
            }
            const PS3 ps3(o["--ps3"], o["--ps3-dlc"], true);
            const PS4 ps4(o["--ps4"]);
            twin_validate(ps3, ps4, P(o["--work"]));
            return 0;
        }
        Args a;
        a.list = S(patcher_dir().parent_path() / "docs" / "import-list.tsv");
        const std::map<std::string, std::string *> vals = {{"--ps4", &a.ps4},         {"--ps3", &a.ps3},       {"--ps3-dlc", &a.ps3_dlc}, {"--ps3-data", &a.ps3_data},
                                                           {"--out", &a.out},         {"--groups", &a.groups}, {"--speech-langs", &a.speech_langs},
                                                           {"--list", &a.list},       {"--only", &a.only},     {"--ffmpeg", &a.ffmpeg},
                                                           {"--ps3-elf", &a.ps3_elf}, {"--objdump", &a.objdump},  {"--dns", &a.dns}, {"--ticket", &a.ticket}, {"--jobs", &a.jobs}, {"--server-data-from", &a.server_data}};
        const std::map<std::string, bool *> flags = {{"--dlc-ruins", &a.dlc_ruins}, {"--no-dlc-ruins", &a.no_dlc_ruins}, {"--drop-navmesh", &a.drop_navmesh},
                                                     {"--no-verify", &a.no_verify}, {"--update", &a.update},             {"--force", &a.force},
                                                     {"--validate", &a.validate},   {"--keep-ps3", &a.keep_ps3},           {"--keep-ps3-only", &a.keep_ps3_only},
                                                     {"--keep-ps3-off", &a.keep_ps3_off}, {"--server-only", &a.server_only}, {"--no-check", &a.no_check},
                                                     {"--no-fetch", &a.no_fetch}};
        for (size_t i = 0; i < v.size(); i++) {
            if (flags.count(v[i])) *flags.at(v[i]) = true;
            else if (vals.count(v[i]) && i + 1 < v.size()) {
                std::string *target = vals.at(v[i]);
                *target = v[++i];
            }
            else {
                std::fprintf(stderr, "u2import: unknown argument %s\n", v[i].c_str());
                return 2;
            }
        }
        // before the Importer reads state.json: a second run sees what the first one made
        std::optional<port::FolderLock> alone;
        if (!a.out.empty()) alone.emplace(P(a.out));
        if ((a.keep_ps3_only || a.keep_ps3_off) && !a.out.empty()) return Importer(a).keep_command();   // no import
        // without --ps3 the import reads the kept PS3 files, when they are complete
        const auto kept = a.out.empty() ? std::nullopt : try_json(P(a.out) / KEPT / "manifest.json");
        const bool kept_ok = kept && kept->is_object() && kept->get("complete") && kept->get("complete")->truthy();
        if (a.ps4.empty() || (a.ps3.empty() && !kept_ok) || a.out.empty()) {
            std::fprintf(stderr, "usage: u2import --ps4 <folder> --ps3 <folder> --out <folder> [options] | --shipped-id\n");
            return 2;
        }
        const std::string server = a.server_only || !a.only.empty() ? std::string() : servers::last_used(P(a.out));
        const int done = Importer(a).run();
        // then the files of the server the player had last, from its game data on this PC (no server asked): PLAY finds
        // them ready (Importer::place) and does not make them while the player waits for the game
        if (done == 0 && !server.empty()) {
            Args s = a;
            s.dns = server;
            s.server_only = s.no_fetch = true;
            s.update = s.keep_ps3 = false;
            Importer(s).run();
        }
        return done;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "u2import: %s\n", e.what());
        return 1;
    }
}
