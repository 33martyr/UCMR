// fetch_data.cpp - part of u3_online.dll (private source): `u3_online.dll --fetch-game-data <dns ipv4>
// <out folder> <EBOOT.elf>` downloads Uncharted 3's PS3 "game data" the way PS3 1.19 does when it goes online, into
// <out folder>/USRDIR in the layout of RPCS3's dev_hdd0/game/BCES01670DATA2/USRDIR. The multiplayer import
// (u3mp_import.py) runs it when the player has no such folder of their own.
//
// What PS3 1.19 does (u3mp-project/scratch/data2-fetch/REPORT.md; this is the 0.9.4 .. 0.10.42 Python downloader that
// ran against the community server, now here so the public launcher holds no server knowledge):
//  - the game's S3 host name (S3_HOST; the same name u3_online.cpp checks) is resolved through the player's DNS
//    server; every file is a plain HTTP/1.1 GET on port 80 with Host, Date, User-Agent DNTG-HTTPC/1.1,
//    Accept */* and Connection: close (NetInit f_2966f0 -> f_2bb774 / f_2bb3c0 -> the s3-download task);
//  - net18.bin: GET /./net18.bin.psarc.crypt -> ND seal -> a PSARC whose member net18.bin is stored;
//  - the level / actor packs: the list in net18.bin (DC symbol 0x4e45f19f, {char *dir; char *name}, f_32a7b0);
//    GET /<dir>/<name>-7.psarc.crypt -> ND seal -> stored as <dir>/<name>-7.psarc (not unpacked);
//  - the actor list (DC symbol 0x5a4731d2, 0x20-byte entries, name at +8): an entry whose word at +0x1c is set is
//    downloaded as build/main/actor33/<name>.pak (GET <that>.psarc.crypt -> ND seal -> PSARC member <name>.pak;
//    f_32a7b0 -> f_2bb774); the others are the game's own. No server sets one today (2026-12-11);
//  - build/main/text1/<language>.networking: GET of the same path + .crypt -> ND seal (f_32a7b0, the console's
//    language); here every language the server has (0..23: a player's language can be any);
//  - upgrades.txt.crypt: GET /upgrades/upgrades.txt.crypt (f_9433e4), stored under the same name; the community server
//    serves it as plain text, which is what RPCS3 keeps (a sealed reply is unsealed first). The import does not read it:
//    a note, not a failure;
//  - http-cache: the EULA pages of set BCUS-EN (the URL format and page count come from net18.bin's EULA table; their
//    host is resolved through the same DNS), stored unchanged as http-cache/<md5(url) in hex, leading zeros dropped>,
//    plus the index http-cache/toc1 ({md5, u32 size, u32 0, u64 CellRtcTick} per page, big endian). Only pages 1..7 are
//    needed (the import's EULA step); a later page that is not served is a note.
// Verified 2026-11-11 against the community server: every file the import reads is byte-identical to RPCS3's copy.
// Every file gets the server's Last-Modified time as its modification time, as PS3 does (RPCS3's copies carry exactly
// those times). Re-download rule (2026-12-11): the game asks the server every time it goes online; net18.bin is always
// fetched, and a listed file whose copy in the --same-as folder has the server's Last-Modified time is current (PS3
// f_2bb774 compares CellFsStat st_mtime with the server's time and keeps such a file). The request is a GET closed after
// the headers (fetch_common.h http_get_kept: the server refuses HEAD and ignores If-Modified-Since).
// ND seal (f_93ea58 / f_93f570): u32 BE plaintext length, 20-byte HMAC-SHA1, then Blowfish-ECB (big-endian words) of the
// plaintext padded to 8; the HMAC covers the whole decrypted body. The keys are the profile seal's (eboot_keys.py file
// offsets), read here from the player's own decrypted 1.19 EBOOT.elf; none is stored in this program.
//
// stdout, one line each (no addresses, no URLs; paths relative to USRDIR, '/' separated):
//   start                                    the EBOOT keys are read and the DNS server answered the game's host
//   get <path> <received> <total>            during a large download (total 0 = not known yet)
//   file <path> <bytes>                      a file is written (to <path>.dl first, then renamed)
//   note <path> <text>                       an optional file was not fetched
//   fail <path> <text>                       a needed file could not be fetched
//   missing <path>                           a listed file the server does not have (HTTP 404 while it serves other
//                                            listed files; when it serves none, an earlier copy is kept): it does not exist on
//                                            that server, so the download goes on without it (never a failure)
//   error <text>                             nothing could be fetched (arguments, EBOOT, DNS)
//   same net18.bin                           (with --same-as <USRDIR>) that copy is the server's: its net18.bin and every
//                                            file the server lists are current; nothing written
//   keep <path>                              (with --same-as) that copy's file is current: copied, not downloaded
//   done <files> <bytes> <failed>            the end
// Exit code: 0 every needed file, 1 some needed file failed, 2 error.
#include "fetch_common.h"

#ifdef _WIN32
#include <ws2tcpip.h>
#include <bcrypt.h>
#else
#include "online_port.h"
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "fetch_data.h"
#include "u3_online.h"

namespace {

using namespace fetchc;

const char S3_HOST[] = "u3.final.prod.s3.amazonaws.com";
const char USER_AGENT[] = "DNTG-HTTPC/1.1";
const uint32_t DOWNLOAD_LIST_SID = 0x4E45F19F;
const uint32_t ACTOR_LIST_SID = 0x5A4731D2;
const char TEXT_FORMAT[] = "build/main/text1/%u.networking";
const uint32_t TEXT_LANGUAGES = 24;   // language ids asked for (the server has 0..20)
// requests at once: each waits about 0.5-1 s for the server before its first byte (2026-12-11), and the server's
// bandwidth is shared by them (a big pak is held about twice while it is unpacked)
const unsigned FETCH_THREADS = 8;
const char EULA_SET[] = "BCUS-EN";
const uint32_t EULA_NEEDED = 7;   // the pages the import's EULA step reads (eula-batch/make_eula.py: pages 1..7)
const char TEXT_FILE[] = "build/main/text1/7.networking";
const char UPGRADES_FILE[] = "upgrades.txt.crypt";
// the seal keys in the decrypted 1.19 EBOOT.elf (file offsets, eboot_keys.py) and the first 16 hex digits of their sha256
const KeySpec U3_KEYS = {0xdde3d0, 20, 0xdde388, 64, "9ad07ad07564fdef", "8ed14a1765bb9307", 0x1000000,
                         "the EBOOT.elf is not the prepared Uncharted 3 1.19 EBOOT (seal keys not found)"};

// ---- net18.bin (DC00) ----
bool dc_cstr(const std::string &dc, uint32_t off, std::string &s) {
    if (off >= dc.size()) return false;
    const size_t e = dc.find('\0', off);
    if (e == std::string::npos) return false;
    s = dc.substr(off, e - off);
    return true;
}
// [(dir, name)] of the packs the game fetches as <dir>/<name>-7.psarc (f_32a7b0)
bool download_list(const std::string &dc, std::vector<std::pair<std::string, std::string>> &out) {
    if (dc.size() < 0x18 || dc.compare(0, 4, "DC00") != 0) return false;
    const uint32_t n = be32(dc, 0x14);
    for (uint32_t i = 0; i < n && 0x24 + (size_t)i * 12 <= dc.size(); i++) {
        if (be32(dc, 0x18 + i * 12) != DOWNLOAD_LIST_SID) continue;
        const uint32_t o = be32(dc, 0x18 + i * 12 + 8);
        if (o + 8 > dc.size()) return false;
        const uint32_t cnt = be32(dc, o), arr = be32(dc, o + 4);
        if (cnt > 1000 || arr + (size_t)cnt * 8 > dc.size()) return false;
        for (uint32_t k = 0; k < cnt; k++) {
            std::string dir, name;
            if (!dc_cstr(dc, be32(dc, arr + k * 8), dir) || !dc_cstr(dc, be32(dc, arr + k * 8 + 4), name)) return false;
            if (dir.find("..") != std::string::npos || name.find_first_of("/\\") != std::string::npos || name.empty()) return false;
            out.emplace_back(dir, name);
        }
        return !out.empty();
    }
    return false;
}
// the actor list's entries the game downloads (word at +0x1c set): their names (f_32a7b0, 0x20-byte entries, name at +8)
bool actor_downloads(const std::string &dc, std::vector<std::string> &out) {
    if (dc.size() < 0x18 || dc.compare(0, 4, "DC00") != 0) return false;
    const uint32_t n = be32(dc, 0x14);
    for (uint32_t i = 0; i < n && 0x24 + (size_t)i * 12 <= dc.size(); i++) {
        if (be32(dc, 0x18 + i * 12) != ACTOR_LIST_SID) continue;
        const uint32_t o = be32(dc, 0x18 + i * 12 + 8);
        if ((size_t)o + 8 > dc.size()) return false;
        const uint32_t cnt = be32(dc, o), arr = be32(dc, o + 4);
        if (cnt > 1000 || arr + (size_t)cnt * 0x20 > dc.size()) return false;
        for (uint32_t k = 0; k < cnt; k++) {
            if (be32(dc, arr + k * 0x20 + 0x1c) == 0) continue;
            std::string name;
            if (!dc_cstr(dc, be32(dc, arr + k * 0x20 + 8), name) || name.empty() || name.find_first_of("/\\") != std::string::npos ||
                name.find("..") != std::string::npos)
                return false;
            out.push_back(name);
        }
        return true;
    }
    return true;   // no actor list: nothing to download
}
// the EULA set's URL format ("http://<host>/<set>-%i.jpg") and page count from net18.bin's EULA table
// (entries {country *, ?, ?, u32 pages, char *url_format}: the page count is the word before the pointer)
bool eula_set(const std::string &dc, const std::string &set, std::string &fmt, uint32_t &pages) {
    for (size_t p = dc.find("http://"); p != std::string::npos; p = dc.find("http://", p + 1)) {
        const size_t e = dc.find('\0', p);
        if (e == std::string::npos) break;
        const std::string s = dc.substr(p, e - p);
        if (s.size() < 6 || s.compare(s.size() - 6, 6, "%i.jpg") != 0 || s.find("eula") == std::string::npos) continue;
        std::string nm = s.substr(s.rfind('/') + 1);
        nm = nm.substr(0, nm.size() - 6);
        while (!nm.empty() && (nm.back() == '-' || nm.back() == '_')) nm.pop_back();
        if (nm != set) continue;
        const char key[4] = {(char)(p >> 24), (char)(p >> 16), (char)(p >> 8), (char)p};
        for (size_t q = dc.find(std::string(key, 4)); q != std::string::npos; q = dc.find(std::string(key, 4), q + 1)) {
            if (q % 4 || q < 4) continue;
            const uint32_t n = be32(dc, q - 4);
            if (n > 0 && n < 100) { fmt = s; pages = n; return true; }
        }
    }
    return false;
}
// http-cache name: md5(url) as one hex number (leading zeros dropped)
std::string cache_name(const std::string &url) {
    std::string h = hex(bhash(BCRYPT_MD5_ALGORITHM, nullptr, url.data(), url.size()));
    const size_t nz = h.find_first_not_of('0');
    return nz == std::string::npos ? "0" : h.substr(nz);
}
uint64_t rtc_tick_now() {   // CellRtcTick: microseconds since 0001-01-01 00:00 UTC
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const uint64_t t = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;   // 100 ns since 1601-01-01
    return t / 10 + 50491123200ull * 1000000ull;
}
void put_be(std::string &b, uint64_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) b += (char)(v >> (8 * i));
}
bool split_url(const std::string &url, std::string &host, std::string &path) {
    if (url.compare(0, 7, "http://") != 0) return false;
    const size_t sl = url.find('/', 7);
    if (sl == std::string::npos) return false;
    host = url.substr(7, sl - 7);
    path = url.substr(sl);
    return !host.empty() && host.find(':') == std::string::npos;
}

}  // namespace

int fetch_game_data(int argc, wchar_t **argv, fetchc::Sink sink, void *ctx) {
    set_sink(sink, ctx);
    if (argc < 4) { say("error usage: --fetch-game-data <DNS server IPv4> <output folder> <prepared PS3 1.19 EBOOT.elf> [--same-as <USRDIR>]"); return 2; }
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) { say("error no network (Winsock)"); return 2; }
    Net net;
    in_addr a{};
    if (inet_pton(AF_INET, narrow(argv[1]).c_str(), &a) != 1) { say("error the DNS server is not an IPv4 address"); return 2; }
    net.dns = a.s_addr;
    net.agent = USER_AGENT;
    // 9 Dec 2026: a server answered net18.bin with "HTTP 307" for a while, and the import kept the old copy
    net.follow_redirects = true;
    std::wstring root = argv[2];
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) root.pop_back();
    root += L"\\USRDIR\\";
    Keys keys;
    std::string err;
    if (!load_keys(argv[3], U3_KEYS, keys, err)) { say("error " + err); return 2; }
    uint32_t ip = 0;
    if (!dns_a(net.dns, S3_HOST, &ip)) { say("error the DNS server does not answer the game's online host"); return 2; }
    net.ips[S3_HOST] = ip;
    say("start");

    unsigned long long files = 0, bytes = 0, failed = 0;
    // a file the server sent: written with the server's time (Last-Modified) as its modification time, as PS3 does
    auto store = [&](const std::string &rel, const std::string &data, int64_t modified = 0) -> bool {
        if (!write_file(root, rel, data)) { say("fail " + rel + " can't write the file"); failed++; return false; }
        if (modified) set_file_mtime(under(root, rel), modified);
        say("file " + rel + " " + num(data.size()));
        files++;
        bytes += data.size();
        return true;
    };
    // --same-as <USRDIR>: the copy this one replaces (the previous download or the player's RPCS3 folder)
    std::wstring have;
    if (argc >= 6 && std::wstring(argv[4]) == L"--same-as") {
        have = argv[5];
        while (!have.empty() && (have.back() == L'\\' || have.back() == L'/')) have.pop_back();
        have += L"\\";
    }

    // 1. net18.bin, every time (PS3 too)
    std::string net18, body;
    Reply r18;
    if (!http_get_kept(net, S3_HOST, "/./net18.bin.psarc.crypt", "net18.bin", L"", body, r18, err) || !unseal(body, keys, err) ||
        !psarc_member(body, "net18.bin", net18, err)) {
        say("fail net18.bin " + err);
        say("done " + num(files) + " " + num(bytes) + " 1");
        return 1;
    }
    std::string().swap(body);
    std::string old18;
    const bool same18 = !have.empty() && read_file(have + L"net18.bin", old18) && old18 == net18;

    // 2. what net18.bin lists: the level / actor packs, the actor paks it marks, the networking text of every language.
    //    Each is asked for; a copy in `have` with the server's time is kept (issue 50: an unchanged server costs one
    //    small request per file, not the whole game data, ~230 MB with the Lab packs)
    struct Want {
        std::string rel, url, member;   // member: the PSARC member to store (empty: the unsealed body is the file)
        bool needed;                    // a needed file that fails makes the download incomplete
    };
    std::vector<Want> want;
    std::vector<std::pair<std::string, std::string>> packs;
    if (!download_list(net18, packs)) {
        say("fail build/main net18.bin has no download list");
        failed++;
    }
    // every pack, the Lab map packs (lab-multi-01, lab-trench-v1) included: the import converts the Lab maps
    // (recipe 1.35.0). A pack that fails is reported; the import still works without the Lab packs (it leaves the Lab
    // maps out)
    for (auto &p : packs) {
        const std::string rel = p.first + "/" + p.second + "-7.psarc";
        want.push_back({rel, "/" + rel + ".crypt", "", true});
    }
    std::vector<std::string> actors;
    if (!actor_downloads(net18, actors)) {
        say("fail build/main/actor33 net18.bin's actor list is not readable");
        failed++;
    }
    for (const std::string &a : actors) {
        const std::string rel = "build/main/actor33/" + a + ".pak";
        want.push_back({rel, "/" + rel + ".psarc.crypt", a + ".pak", true});
    }
    for (uint32_t lang = 0; lang < TEXT_LANGUAGES; lang++) {
        char rel[64];
        snprintf(rel, sizeof rel, TEXT_FORMAT, lang);
        want.push_back({rel, "/" + std::string(rel) + ".crypt", "", std::string(rel) == TEXT_FILE});
    }
    // 3. the EULA pages net18.bin names, fetched before the copy counts as current (a page can change while net18.bin
    //    does not). A page this server does not have is left out; one that fails in passing keeps its earlier copy
    struct Page {
        std::string rel, url, data;
        bool ok = false;
    };
    std::vector<Page> eula;
    bool eula_changed = false;
    std::string fmt;
    uint32_t pages = 0;
    if (!eula_set(net18, EULA_SET, fmt, pages) || fmt.find("%i") == std::string::npos) {
        say("fail http-cache net18.bin has no EULA pages");
        failed++;
    } else
        eula.resize(pages);
    // the files (2.) and the pages (3.) in one pool, a few requests at once: each costs round trips to the server, and
    // a sync asks for every listed file and page
    std::vector<std::string> kept;
    unsigned long long changed = 0;
    std::mutex mu;   // the counters, the lists and the writes
    std::vector<size_t> not_found;   // listed files the server answered with 404
    unsigned long long served = 0;   // listed needed files the server served (or confirmed unchanged)
    auto get_file = [&](size_t i) {
        const Want &w = want[i];
        Net n = net;
        n.tries = w.needed ? 3 : 1;
        std::string data, e;
        Reply r;
        const bool got = http_get_kept(n, S3_HOST, w.url, w.rel, have.empty() ? L"" : under(have, w.rel), data, r, e);
        const bool ok = got && !r.kept && unseal(data, keys, e) && (w.member.empty() || psarc_member(std::string(data), w.member, data, e));
        std::lock_guard<std::mutex> lock(mu);
        if (w.needed && (ok || (got && r.kept))) served++;
        if (got && r.kept) {
            say("keep " + w.rel);
            kept.push_back(w.rel);
        } else if (ok) {
            changed++;
            store(w.rel, data, r.modified);
        } else if (e == "HTTP 404") {
            not_found.push_back(i);   // decided after the pool, once it is known whether the server served any listed file
        } else if (int64_t t = 0; !have.empty() && file_mtime(under(have, w.rel), t)) {
            // a passing failure (not "the server has no such file"): the earlier copy of it stays, the rest goes on
            say("note " + w.rel + " not fetched (" + e + "); the earlier copy kept");
            say("keep " + w.rel);
            kept.push_back(w.rel);
        } else if (w.needed) {
            say("fail " + w.rel + " " + e);
            failed++;
        } else {
            say("note " + w.rel + " not fetched (" + e + ")");
        }
    };
    auto get_page = [&](size_t k) {   // kept in page order
        const uint32_t i = (uint32_t)k + 1;
        Page &p = eula[k];
        p.url = fmt;
        p.url.replace(p.url.find("%i"), 2, std::to_string(i));
        p.rel = "http-cache/" + cache_name(p.url);
        std::string host, path, data, old, e;
        // pages past EULA_NEEDED: the game's, but the import does not read them (2026-11-11 the server answers
        // pages 15 and 16 with an empty body)
        const bool needed = i <= EULA_NEEDED;
        const bool had = !have.empty() && read_file(under(have, p.rel), old);
        Net n = net;
        bool got = split_url(p.url, host, path);
        if (!got) e = "bad page address";
        else if (!(got = http_get(n, host, path, p.rel, data, e))) {
        } else if (data.size() < 3 || data.compare(0, 3, "\xff\xd8\xff") != 0) {
            got = false;
            e = data.empty() ? "empty reply" : "not a JPEG";
        }
        std::lock_guard<std::mutex> lock(mu);
        if (got) {
            if (!had || old != data) eula_changed = true;
            p.data = std::move(data);
            p.ok = true;
        } else if (e == "HTTP 404") {   // a page this server does not have
            if (had) eula_changed = true;
            if (needed) say("missing " + p.rel);
        } else if (had) {
            say("note " + p.rel + " EULA page " + num(i) + ": " + e + "; the earlier copy kept");
            p.data = std::move(old);
            p.ok = true;
        } else {
            say((needed ? "fail " : "note ") + p.rel + " EULA page " + num(i) + ": " + e);
            if (needed) failed++;
        }
    };
    for_each_parallel(want.size() + eula.size(), FETCH_THREADS, [&](size_t i) { i < want.size() ? get_file(i) : get_page(i - want.size()); });
    // A 404 means the server has no such file only when it served other listed files: a server that serves its live data
    // only to an address it has checked answers 404 for every file until then, and then the earlier copies stay.
    for (size_t i : not_found) {
        const Want &w = want[i];
        int64_t t = 0;
        const bool had = !have.empty() && file_mtime(under(have, w.rel), t);
        if (!served && had) {
            say("note " + w.rel + " not served (HTTP 404) while no listed file is; the earlier copy kept");
            say("keep " + w.rel);
            kept.push_back(w.rel);
            continue;
        }
        if (had) changed++;   // not on this server: left out (the import leaves out what needs it); the earlier one is gone
        if (w.needed) say("missing " + w.rel);
    }
    // the copy is current: net18.bin, every listed file and the EULA pages the same (the languages the server lacks aside)
    if (same18 && !changed && !failed && !eula_changed) {
        say("same net18.bin");
        say("done 0 0 0");
        return 0;
    }
    store("net18.bin", net18, r18.modified);
    for (const std::string &rel : kept) {
        if (copy_file_with_time(under(have, rel), under(root, rel))) continue;
        say("fail " + rel + " can't copy the current file from the earlier copy");
        failed++;
    }

    // 4. the store's upgrade list, kept under its .crypt name (the import does not read it). The community server
    //    serves it as plain text (2026-11-11: no seal, byte-identical to the file RPCS3 keeps): stored as served
    //    unless it is sealed
    {
        std::string data;
        if (http_get(net, S3_HOST, "/upgrades/" + std::string(UPGRADES_FILE), UPGRADES_FILE, data, err)) {
            std::string plain = data, why;
            if (unseal(plain, keys, why)) data.swap(plain);
            if (write_file(root, UPGRADES_FILE, data)) { say("file " + std::string(UPGRADES_FILE) + " " + num(data.size())); files++; bytes += data.size(); }
        } else {
            say("note " + std::string(UPGRADES_FILE) + " not fetched (" + err + "); the import does not need it");
        }
    }

    // 5. the EULA pages into http-cache, and its index toc1 (the time of each entry is when it was stored, as the game
    //    writes it; the import's digest of the game data leaves toc1 out)
    {
        std::string toc;
        uint32_t got_pages = 0;
        for (const Page &p : eula) {
            if (!p.ok || !store(p.rel, p.data)) continue;
            toc += bhash(BCRYPT_MD5_ALGORITHM, nullptr, p.url.data(), p.url.size());
            put_be(toc, p.data.size(), 4);
            put_be(toc, 0, 4);
            put_be(toc, rtc_tick_now(), 8);
            got_pages++;
        }
        if (got_pages) store("http-cache/toc1", toc);
    }
    say("done " + num(files) + " " + num(bytes) + " " + num(failed));
    WSACleanup();
    return failed ? 1 : 0;
}
