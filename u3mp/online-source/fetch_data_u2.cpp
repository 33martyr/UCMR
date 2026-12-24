// fetch_data_u2.cpp - part of u3_online.dll (private source): `u3_online.dll --fetch-game-data-u2 <dns ipv4>
// <out folder> <EBOOT.elf> [--same-as <USRDIR>] [--ticket <file>]` downloads Uncharted 2's PS3 "live data" the way PS3 Game of the Year
// (NPUA80698) does when it goes online, into <out folder>/USRDIR in the layout of RPCS3's
// dev_hdd0/game/NPUA80698DATA2/USRDIR. The U2 import (u2import.exe --server-only, the game's sync on Multiplayer) runs it.
//
// What the PS3 game does (research of the GOTY EBOOT, NetInit 0x447a5c / net-livedata 0x4aba88, 2026-11-21 and
// 2026-12-11; behaviour only):
//  - the live-data bucket is picked from the NP ticket's issuer: the retail one (S3_HOST) for retail tickets; the host is
//    resolved through the player's DNS server; every file is a plain HTTP/1.1 GET on port 80 (USER_AGENT below);
//  - net-patch9.bin: GET /./net-patch9.bin.psarc.crypt -> ND seal -> a PSARC whose member is stored as
//    USRDIR/net-patch9.bin (the same scheme as Uncharted 3's net18.bin); fetched every time;
//  - the level packages: the list in net-patch9.bin (DC symbol 0xa76c8a22, entries {char *level, char *package}); a
//    package whose name holds "ingame" gets "10" after it, then ".pak": build/main/pak22/<file>; the game registers
//    the level as that package (new community maps, the maps' spawn packages, server copies of retail levels);
//  - the actor list (DC symbol 0x5a4731d2, 0x24-byte entries, name at +8): an entry whose word at +0x1c is set is
//    downloaded as build/main/actor27/<name>.pak (the server's skins); the others are the game's own;
//  - the pak diffs (DC symbol 0x3d2405ac, entries {char *level, char *base, char *diff}): build/main/pak22/<diff>; the
//    game applies it to its own build/main/pak22/<base>.pak and registers the level as the result (u2import does that);
//  - build/main/text1/<language>.networking: GET <that>.crypt -> ND seal (the console's language; here every language
//    the server has, 0..23);
//  - a file of the three lists above is GET <path>.psarc.crypt -> ND seal -> PSARC -> its member stored. Re-download
//    rule (0x4e7e58): the game asks the server for the file's time (Last-Modified); a copy whose modification time
//    is that time is used as it is ("Getting '%s' from cache"), else it is downloaded and gets that time. Here the same
//    with a GET closed after the headers (fetch_common.h http_get_kept), against the --same-as copy;
//  - the ticket check (NetInit, after net-patch9.bin and before the files of its lists): net-patch9.bin's server list
//    (DC symbol 0x1d38f2f9, the one a ticket from RPCN selects; {char *host, u32 port} pairs, the third at +0x10 the
//    ticket check's) names a UDP address; the game sends it its NP ticket (as sceNpManagerGetTicket gives it) as one
//    datagram, up to 6 times until it answers. A community server answers and then serves the files of the lists to that
//    address for about 5 minutes (2026-12-16, the .74 server; without it every file but net-patch9.bin is "404"); the
//    game's heartbeat to the list's first address keeps it longer. Here: the ticket the caller passes (--ticket <file>,
//    the raw ticket bytes from the player's RPCN session), sent once from any local port before the files are fetched.
//    A server that serves without it (the .241 server) does not need it;
//  - not fetched: the Message of the Day picture and the Twitter page (dead services), the speech pack of a non-English
//    console (PS4 has the speech languages; the server serves none).
// ND seal: the one fetch_common.cpp unseals; the U2 GOTY EBOOT holds the same seal keys as Uncharted 3 1.19 (other
// file offsets), read here from the player's own decrypted EBOOT.elf; none is stored in this program.
//
// stdout: the lines of fetch_data.cpp (start, get, file, keep, note, fail, missing, error, done), "same net-patch9.bin"
// (with --same-as <USRDIR>: that copy's net-patch9.bin is the server's and every file it lists is current: nothing is
// written) and "ticket <answered|unanswered|none|unusable>" (the ticket check). A listed file the server answers with
// 404 while the server serves none of the listed level files may only be closed to this address: an earlier copy of it is kept ("keep"),
// not dropped. Exit code: 0 every needed file, 1 some needed file failed, 2 error.
#include "fetch_common.h"

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include "online_port.h"
#endif

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "fetch_data.h"
#include "u3_online.h"

namespace {

using namespace fetchc;

const char S3_HOST[] = "u2livedata.final1.prod.s3.amazonaws.com";   // also the DNS check's name (u2_live_host)
// U2 fetches through the PS3 system HTTP library (cellHttp), not ND's own client (U3's DNTG-HTTPC): the library's
// agent, "PS3Application libhttp/<firmware>-000 (CellOS)" (firmware 4.93 here). The community server answers only a PS3
// agent (2026-11-21: requests without one, or with a browser's, are closed without a reply).
const char USER_AGENT[] = "PS3Application libhttp/4.93-000 (CellOS)";
const char NETPATCH[] = "net-patch9.bin";
const char PAK_DIR[] = "build/main/pak22";
const char ACTOR_DIR[] = "build/main/actor27";
const uint32_t PACKAGE_LIST_SID = 0xA76C8A22, ACTOR_LIST_SID = 0x5A4731D2, DIFF_LIST_SID = 0x3D2405AC;
const uint32_t SERVER_LIST_SID = 0x1D38F2F9;   // the server list a ticket from RPCN selects (see the ticket check above)
// the ticket check: tries (each waits this long for the answer)
const int TICKET_TRIES = 6, TICKET_WAIT_MS = 1000;
// the PS3 game's languages (2 English ... 18 Polish; the ids PS4 added, 19 to 23, have no PS3 text); the server answers
// an id it lacks by closing the connection, which costs a wait each
const uint32_t TEXT_FIRST = 2, TEXT_LAST = 18;
// requests at once: each waits about 0.5-1 s for the server before its first byte (2026-12-11), and the server's
// bandwidth is shared by them (a big pak is held about twice while it is unpacked)
const unsigned FETCH_THREADS = 8;
// the seal keys in the decrypted GOTY EBOOT.elf (file offsets; another build, such as the disc release's update 1.09, is
// searched for them: fetch_common.cpp load_keys) and the first 16 hex digits of their sha256 (the same
// key strings as Uncharted 3 1.19's)
const KeySpec U2_KEYS = {0xb2c558, 20, 0xb2c510, 64, "9ad07ad07564fdef", "8ed14a1765bb9307", 0x800000,
                         "the EBOOT.elf is not a prepared Uncharted 2 EBOOT, 1.09 or 1.10 (seal keys not found)"};

bool dc_cstr(const std::string &dc, uint32_t off, std::string &s) {
    if (off >= dc.size()) return false;
    const size_t e = dc.find('\0', off);
    if (e == std::string::npos) return false;
    s = dc.substr(off, e - off);
    return true;
}
bool plain_name(const std::string &s) { return !s.empty() && s.find_first_of("/\\") == std::string::npos && s.find("..") == std::string::npos; }

// Uncharted 2's DC module: root at the word at 0x10, {?, u32 count, {u32 sid, u32 value}...}; a list's value is
// {u32 count, u32 entries}. found: the module has the symbol (a missing list is empty)
bool dc_list(const std::string &dc, uint32_t sid, uint32_t stride, uint32_t &cnt, uint32_t &arr, bool &found) {
    found = false;
    if (dc.size() < 0x20 || dc.compare(0, 4, "DC00") != 0) return false;
    const uint32_t root = be32(dc, 0x10);
    if ((size_t)root + 8 > dc.size()) return false;
    const uint32_t n = be32(dc, root + 4);
    for (uint32_t i = 0; i < n && (size_t)root + 8 + (size_t)i * 8 + 8 <= dc.size(); i++) {
        if (be32(dc, root + 8 + i * 8) != sid) continue;
        const uint32_t o = be32(dc, root + 8 + i * 8 + 4);
        if ((size_t)o + 8 > dc.size()) return false;
        cnt = be32(dc, o);
        arr = be32(dc, o + 4);
        found = true;
        return cnt <= 1000 && (size_t)arr + (size_t)cnt * stride <= dc.size();
    }
    return true;
}
// the package files of the level list, named as the game names them
bool package_files(const std::string &dc, std::vector<std::string> &out) {
    uint32_t cnt = 0, arr = 0;
    bool found = false;
    if (!dc_list(dc, PACKAGE_LIST_SID, 8, cnt, arr, found) || !found) return false;
    for (uint32_t k = 0; k < cnt; k++) {
        std::string pkg;
        if (!dc_cstr(dc, be32(dc, arr + k * 8 + 4), pkg) || !plain_name(pkg)) return false;
        const std::string f = pkg + (pkg.find("ingame") != std::string::npos ? "10" : "") + ".pak";
        bool dup = false;
        for (const std::string &x : out) dup = dup || x == f;
        if (!dup) out.push_back(f);   // a package two levels name is one file
    }
    return !out.empty();
}
// the actor paks the game downloads (word at +0x1c set) and the pak diff files
bool actor_files(const std::string &dc, std::vector<std::string> &out) {
    uint32_t cnt = 0, arr = 0;
    bool found = false;
    if (!dc_list(dc, ACTOR_LIST_SID, 0x24, cnt, arr, found)) return false;
    for (uint32_t k = 0; found && k < cnt; k++) {
        if (be32(dc, arr + k * 0x24 + 0x1c) == 0) continue;
        std::string name;
        if (!dc_cstr(dc, be32(dc, arr + k * 0x24 + 8), name) || !plain_name(name)) return false;
        out.push_back(name + ".pak");
    }
    return true;
}
bool diff_files(const std::string &dc, std::vector<std::string> &out) {
    uint32_t cnt = 0, arr = 0;
    bool found = false;
    if (!dc_list(dc, DIFF_LIST_SID, 12, cnt, arr, found)) return false;
    for (uint32_t k = 0; found && k < cnt; k++) {
        std::string diff;
        if (!dc_cstr(dc, be32(dc, arr + k * 12 + 8), diff) || !plain_name(diff)) return false;
        out.push_back(diff);
    }
    return true;
}

// the ticket check's address in net-patch9.bin's server list: host (an IPv4 address or a name) and UDP port
bool ticket_address(const std::string &dc, std::string &host, uint16_t &port) {
    if (dc.size() < 0x20 || dc.compare(0, 4, "DC00") != 0) return false;
    const uint32_t root = be32(dc, 0x10);
    if ((size_t)root + 8 > dc.size()) return false;
    const uint32_t n = be32(dc, root + 4);
    for (uint32_t i = 0; i < n && (size_t)root + 8 + (size_t)i * 8 + 8 <= dc.size(); i++) {
        if (be32(dc, root + 8 + i * 8) != SERVER_LIST_SID) continue;
        const uint32_t o = be32(dc, root + 8 + i * 8 + 4);
        if ((size_t)o + 0x18 > dc.size()) return false;
        const uint32_t p = be32(dc, o + 0x14);
        if (!dc_cstr(dc, be32(dc, o + 0x10), host) || host.empty() || p == 0 || p > 0xffff) return false;
        port = (uint16_t)p;
        return true;
    }
    return false;
}

// The ticket check: the ticket as one UDP datagram from any local port, again after each wait without an answer.
// true: the server answered
bool send_ticket(uint32_t ip_be, uint16_t port, const std::string &ticket) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = ip_be;
    bool answered = false;
    for (int t = 0; t < TICKET_TRIES && !answered; t++) {
        if (sendto(s, ticket.data(), (int)ticket.size(), 0, (sockaddr *)&to, sizeof to) != (int)ticket.size()) break;
        fd_set r;
        FD_ZERO(&r);
        FD_SET(s, &r);
        timeval tv{};
        tv.tv_sec = TICKET_WAIT_MS / 1000;
        tv.tv_usec = (TICKET_WAIT_MS % 1000) * 1000;
        if (select(0, &r, nullptr, nullptr, &tv) <= 0) continue;
        char d[1024];
        answered = recvfrom(s, d, sizeof d, 0, nullptr, nullptr) > 0;
    }
    closesocket(s);
    return answered;
}

}  // namespace

int fetch_game_data_u2(int argc, wchar_t **argv, fetchc::Sink sink, void *ctx) {
    set_sink(sink, ctx);
    if (argc < 4) {
        say("error usage: --fetch-game-data-u2 <DNS server IPv4> <output folder> <prepared PS3 Uncharted 2 EBOOT.elf, 1.09 or 1.10> [--same-as <USRDIR>] [--ticket <file>]");
        return 2;
    }
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) { say("error no network (Winsock)"); return 2; }
    Net net;
    in_addr a{};
    if (inet_pton(AF_INET, narrow(argv[1]).c_str(), &a) != 1) { say("error the DNS server is not an IPv4 address"); return 2; }
    net.dns = a.s_addr;
    net.agent = USER_AGENT;
    // a server may answer with a redirect (one answers net-patch9.bin with "HTTP 307"): followed, as for Uncharted 3
    net.follow_redirects = true;
    std::wstring root = argv[2];
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) root.pop_back();
    root += L"\\USRDIR\\";
    Keys keys;
    std::string err;
    if (!load_keys(argv[3], U2_KEYS, keys, err)) { say("error " + err); return 2; }
    uint32_t ip = 0;
    if (!dns_a(net.dns, S3_HOST, &ip)) { say("error the DNS server does not answer the game's online host"); return 2; }
    net.ips[S3_HOST] = ip;
    say("start");
    std::wstring have;   // --same-as <USRDIR>: the copy this one replaces
    std::string ticket;  // --ticket <file>: the player's NP ticket (never printed)
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::wstring opt = argv[i];
        if (opt == L"--same-as") {
            have = argv[i + 1];
            while (!have.empty() && (have.back() == L'\\' || have.back() == L'/')) have.pop_back();
            have += L"\\";
        } else if (opt == L"--ticket" && !read_file(argv[i + 1], ticket)) {
            ticket.clear();
        }
    }

    unsigned long long files = 0, bytes = 0, failed = 0;
    auto store = [&](const std::string &rel, const std::string &data, int64_t modified) {
        if (!write_file(root, rel, data)) { say("fail " + rel + " can't write the file"); failed++; return; }
        if (modified) set_file_mtime(under(root, rel), modified);   // the server's time, as the game keeps it
        say("file " + rel + " " + num(data.size()));
        files++;
        bytes += data.size();
    };

    // 1. net-patch9.bin, every time
    std::string patch, body;
    Reply rp;
    if (!http_get_kept(net, S3_HOST, std::string("/./") + NETPATCH + ".psarc.crypt", NETPATCH, L"", body, rp, err) ||
        !unseal(body, keys, err) || !psarc_member(body, NETPATCH, patch, err)) {
        say(std::string("fail ") + NETPATCH + " " + err);
        say("done 0 0 1");
        return 1;
    }
    std::string old;
    const bool same_patch = !have.empty() && read_file(have + std::wstring(NETPATCH, NETPATCH + sizeof NETPATCH - 1), old) && old == patch;

    // the ticket check: what net-patch9.bin's server list names (its address is not printed)
    // (the ticket is kept until the downloads end: the check may be needed again, see below)
    bool gate = false;
    uint16_t tp = 0;
    uint32_t tip = 0;
    {
        std::string th;
        in_addr lit{};
        if (ticket.empty()) {
            say("ticket none");
        } else if (!ticket_address(patch, th, tp) ||
                   !(inet_pton(AF_INET, th.c_str(), &lit) == 1 ? (tip = lit.s_addr, true) : dns_a(net.dns, th, &tip))) {
            say("ticket unusable");
        } else {
            gate = send_ticket(tip, tp, ticket);
            say(gate ? "ticket answered" : "ticket unanswered");
        }
    }

    // 2. what net-patch9.bin lists: every level package, the server's actor paks, the pak diffs, the networking text
    struct Want {
        std::string rel, url, member;   // member: the PSARC member stored (empty: the unsealed body is the file)
        bool needed;
    };
    std::vector<Want> want;
    std::vector<std::string> pkgs, actors, diffs;
    if (!package_files(patch, pkgs)) {
        say(std::string("fail ") + PAK_DIR + " net-patch9.bin has no package list");
        failed++;
    }
    if (!actor_files(patch, actors) || !diff_files(patch, diffs)) {
        say("fail net-patch9.bin's actor or pak diff list is not readable");
        failed++;
    }
    for (const std::string &f : pkgs) want.push_back({std::string(PAK_DIR) + "/" + f, "", f, true});
    for (const std::string &f : diffs) want.push_back({std::string(PAK_DIR) + "/" + f, "", f, true});
    for (const std::string &f : actors) want.push_back({std::string(ACTOR_DIR) + "/" + f, "", f, true});
    for (Want &w : want) w.url = "/" + w.rel + ".psarc.crypt";
    for (uint32_t lang = TEXT_FIRST; lang <= TEXT_LAST; lang++) {
        const std::string rel = "build/main/text1/" + std::to_string(lang) + ".networking";
        want.push_back({rel, "/" + rel + ".crypt", "", false});
    }
    // a few files at once: each check of a file costs round trips to the server, and a sync checks every listed file
    std::vector<std::string> kept;
    unsigned long long changed = 0;
    std::mutex mu;   // the counters, the lists and the writes
    std::vector<size_t> not_found;   // listed files the server answered with 404
    unsigned long long served = 0;   // listed level files the server served (or confirmed unchanged)
    auto get = [&](size_t i) {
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
            not_found.push_back(i);   // decided below, once it is known whether the server served any listed file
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
    for_each_parallel(want.size(), FETCH_THREADS, get);
    // the server's check opens this address for a few minutes only: when it was answered and files were not served,
    // the check again and those files once more (a long download can outlast it)
    if (gate && !not_found.empty()) {
        std::vector<size_t> again;
        again.swap(not_found);
        const bool answered = send_ticket(tip, tp, ticket);
        say(answered ? "ticket answered" : "ticket unanswered");
        if (answered) for_each_parallel(again.size(), FETCH_THREADS, [&](size_t k) { get(again[k]); });
        else not_found.swap(again);
    }
    if (!ticket.empty()) SecureZeroMemory(&ticket[0], ticket.size());
    // A 404 means the server has no such file only when it served other listed files: a server that serves its live
    // data only after a ticket check (see above) answers 404 for every file until then, and then the earlier copies stay.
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
    if (same_patch && !changed && !failed) {
        say(std::string("same ") + NETPATCH);
        say("done 0 0 0");
        WSACleanup();
        return 0;
    }
    store(NETPATCH, patch, rp.modified);
    for (const std::string &rel : kept) {
        if (copy_file_with_time(under(have, rel), under(root, rel))) continue;
        say("fail " + rel + " can't copy the current file from the earlier copy");
        failed++;
    }
    say("done " + num(files) + " " + num(bytes) + " " + num(failed));
    WSACleanup();
    return failed ? 1 : 0;
}

const char *u2_live_host() { return S3_HOST; }
