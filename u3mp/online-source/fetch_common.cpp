// fetch_common.cpp - part of u3_online.dll (private source): what the game-data downloads of Uncharted 3
// (fetch_data.cpp) and Uncharted 2 (fetch_data_u2.cpp) share; see fetch_common.h. Moved here unchanged from fetch_data.cpp
// (only the seal keys' place in the EBOOT became a parameter: KeySpec).
#include "fetch_common.h"

#ifdef _WIN32
#include <ws2tcpip.h>
#include <bcrypt.h>
#else
#include "online_port.h"
#endif
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace fetchc {

namespace {
const uint32_t PROGRESS_STEP = 8u << 20;
Sink g_sink = nullptr;
void *g_ctx = nullptr;
}  // namespace

void set_sink(Sink sink, void *ctx) {
    g_sink = sink;
    g_ctx = ctx;
}

void say(const std::string &line) {
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    if (g_sink) g_sink(line.c_str(), g_ctx);
}

void for_each_parallel(size_t n, unsigned threads, const std::function<void(size_t)> &job) {
    std::atomic<size_t> next{0};
    auto run = [&] {
        for (size_t i; (i = next++) < n;) job(i);
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads && t < n; t++) pool.emplace_back(run);
    run();
    for (std::thread &t : pool) t.join();
}

std::string num(unsigned long long v) { return std::to_string(v); }

uint32_t be32(const std::string &d, size_t o) {
    return (uint32_t)(uint8_t)d[o] << 24 | (uint32_t)(uint8_t)d[o + 1] << 16 | (uint32_t)(uint8_t)d[o + 2] << 8 | (uint8_t)d[o + 3];
}
uint64_t be40(const std::string &d, size_t o) {
    uint64_t v = 0;
    for (int i = 0; i < 5; i++) v = v << 8 | (uint8_t)d[o + i];
    return v;
}

#ifdef _WIN32
// ---- hashes (CNG) ----
std::string bhash(LPCWSTR alg, const std::string *key, const void *data, size_t n) {
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    std::string out;
    if (BCryptOpenAlgorithmProvider(&a, alg, nullptr, key ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0) != 0) return out;
    DWORD len = 0, got = 0;
    BCryptGetProperty(a, BCRYPT_HASH_LENGTH, (PUCHAR)&len, sizeof len, &got, 0);
    if (BCryptCreateHash(a, &h, nullptr, 0, key ? (PUCHAR)key->data() : nullptr, key ? (ULONG)key->size() : 0, 0) == 0) {
        const uint8_t *p = (const uint8_t *)data;
        bool ok = true;
        while (n) {
            ULONG c = (ULONG)std::min<size_t>(n, 1u << 30);
            if (BCryptHashData(h, (PUCHAR)p, c, 0) != 0) { ok = false; break; }
            p += c; n -= c;
        }
        out.resize(len);
        if (!ok || BCryptFinishHash(h, (PUCHAR)&out[0], len, 0) != 0) out.clear();
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(a, 0);
    return out;
}
#else
// ---- hashes (own MD5 / SHA-1 / SHA-256 / HMAC, online_port.h) ----
std::string bhash(LPCWSTR alg, const std::string *key, const void *data, size_t n) {
    const std::wstring a(alg);
    const int kind = a == BCRYPT_MD5_ALGORITHM ? ob_hash::md5 : a == BCRYPT_SHA1_ALGORITHM ? ob_hash::sha1
                     : a == BCRYPT_SHA256_ALGORITHM ? ob_hash::sha256 : -1;
    if (kind < 0) return std::string();
    return key ? ob_hash::hmac((ob_hash::Kind)kind, *key, data, n) : ob_hash::digest((ob_hash::Kind)kind, data, n);
}
#endif
std::string hex(const std::string &b) {
    static const char d[] = "0123456789abcdef";
    std::string s;
    for (unsigned char c : b) { s += d[c >> 4]; s += d[c & 15]; }
    return s;
}

// ---- files (UTF-16 paths) ----
std::string narrow(const std::wstring &w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
bool read_file(const std::wstring &path, std::string &out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart < (1ll << 31);
    if (ok) {
        out.resize((size_t)size.QuadPart);
        size_t got = 0;
        while (ok && got < out.size()) {
            DWORD n = 0;
            ok = ReadFile(f, &out[got], (DWORD)std::min<size_t>(out.size() - got, 1u << 24), &n, nullptr) && n > 0;
            got += n;
        }
    }
    CloseHandle(f);
    return ok;
}
void make_dirs(const std::wstring &dir) {
    for (size_t i = 0; i <= dir.size(); i++) {
        if (i == dir.size() || dir[i] == L'\\' || dir[i] == L'/') {
            std::wstring part = dir.substr(0, i);
            if (part.size() > 2 || (part.size() == 2 && part[1] != L':')) CreateDirectoryW(part.c_str(), nullptr);
        }
    }
}
// writes <path>.dl, then renames it to <path> (like the game)
bool write_file(const std::wstring &root, const std::string &rel, const std::string &data) {
    std::wstring path = root;
    for (char c : rel) path += c == '/' ? L'\\' : (wchar_t)(unsigned char)c;
    make_dirs(path.substr(0, path.find_last_of(L'\\')));
    const std::wstring tmp = path + L".dl";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    size_t done = 0;
    while (ok && done < data.size()) {
        DWORD n = 0;
        ok = WriteFile(f, data.data() + done, (DWORD)std::min<size_t>(data.size() - done, 1u << 24), &n, nullptr) && n > 0;
        done += n;
    }
    ok = CloseHandle(f) && ok;
    if (ok) ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

// ---- the keys from the player's EBOOT ----
bool load_keys(const std::wstring &elf_path, const KeySpec &spec, Keys &k, std::string &err) {
    std::string e;
    if (!read_file(elf_path, e)) { err = "the EBOOT.elf can't be read"; return false; }
    if (e.size() < spec.min_size || e.compare(0, 4, "\x7f" "ELF") != 0) { err = "the EBOOT.elf is not a prepared PS3 ELF"; return false; }
    auto key_at = [&](size_t off, size_t len, const char *want) -> std::string {
        if (off + len >= e.size() || e[off + len] != '\0') return std::string();
        std::string v = e.substr(off, len);
        if (v.find('\0') != std::string::npos || hex(bhash(BCRYPT_SHA256_ALGORITHM, nullptr, v.data(), v.size())).compare(0, 16, want) != 0)
            return std::string();
        return v;
    };
    // Another build of the same game holds the same key strings at other places (Uncharted 2: the disc release's
    // update 1.09 beside Game of the Year 1.10, both read the same live data). So a key that is not at the spec's
    // offset is looked for: every string of printable characters in the file, its last `len` characters against the
    // key's hash. A file without the key gives the empty string, as before.
    auto key_in_file = [&](size_t len, const char *want) -> std::string {
        size_t start = 0;   // where the run of printable characters that holds e[i - 1] began
        for (size_t i = 0; i < e.size(); i++) {
            const unsigned char c = (unsigned char)e[i];
            if (c >= 0x20 && c < 0x7f) continue;
            if (c == 0 && i - start >= len) {
                const std::string v = e.substr(i - len, len);
                if (hex(bhash(BCRYPT_SHA256_ALGORITHM, nullptr, v.data(), v.size())).compare(0, 16, want) == 0) return v;
            }
            start = i + 1;
        }
        return std::string();
    };
    std::string bfk = key_at(spec.off_bf, spec.len_bf, spec.sha_bf);
    k.hmac = key_at(spec.off_hmac, spec.len_hmac, spec.sha_hmac);
    if (bfk.empty()) bfk = key_in_file(spec.len_bf, spec.sha_bf);
    if (k.hmac.empty()) k.hmac = key_in_file(spec.len_hmac, spec.sha_hmac);
    if (bfk.empty() || k.hmac.empty()) { err = spec.wrong_eboot; return false; }
    const char p0[] = "\x24\x3f\x6a\x88\x85\xa3\x08\xd3", s0[] = "\xd1\x31\x0b\xa6\x98\xdf\xb5\xac";
    const size_t p = e.find(std::string(p0, 8)), s = e.find(std::string(s0, 8));
    if (p == std::string::npos || s == std::string::npos || p + 72 > e.size() || s + 4096 > e.size()) {
        err = "the Blowfish tables are not in this EBOOT.elf";
        return false;
    }
    for (int i = 0; i < 18; i++) k.bf.P[i] = be32(e, p + 4 * i);
    for (int b = 0; b < 4; b++)
        for (int i = 0; i < 256; i++) k.bf.S[b][i] = be32(e, s + 1024 * b + 4 * i);
    k.bf.init(bfk);
    return true;
}

// the ND seal: a downloaded *.crypt body -> its plaintext
bool unseal(std::string &raw, const Keys &k, std::string &err) {
    if (raw.size() < 24) { err = "short sealed body (" + num(raw.size()) + " bytes)"; return false; }
    const uint32_t len = be32(raw, 0);
    const std::string mac = raw.substr(4, 20);
    k.bf.decrypt(raw, 24);
    const std::string got = bhash(BCRYPT_SHA1_ALGORITHM, &k.hmac, raw.data() + 24, raw.size() - 24);
    if (got.size() != 20 || got != mac) { err = "seal check failed (corrupt download or another file)"; return false; }
    if (len > raw.size() - 24) { err = "sealed length is past the body"; return false; }
    raw = raw.substr(24, len);
    return true;
}

// ---- network ----
size_t skip_name(const uint8_t *d, size_t n, size_t o) {
    while (o < n) {
        uint8_t l = d[o];
        if ((l & 0xc0) == 0xc0) return o + 2;
        if (l == 0) return o + 1;
        o += l + 1u;
    }
    return n + 1;
}
// A record of name from the DNS server (UDP 53): 3 tries of 3 s
bool dns_a(uint32_t server_be, const std::string &name, uint32_t *ip_be) {
    for (int attempt = 0; attempt < 3; attempt++) {
        uint8_t q[300];
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        const uint16_t id = (uint16_t)(t.QuadPart ^ (t.QuadPart >> 16) ^ attempt);
        size_t n = 0;
        const uint8_t hdr[12] = {(uint8_t)(id >> 8), (uint8_t)id, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0};
        memcpy(q, hdr, 12); n = 12;
        for (size_t start = 0; start <= name.size();) {
            size_t dot = name.find('.', start);
            if (dot == std::string::npos) dot = name.size();
            const size_t l = dot - start;
            if (l == 0 || l > 63 || n + l + 6 > sizeof q) return false;
            q[n++] = (uint8_t)l;
            memcpy(q + n, name.data() + start, l); n += l;
            start = dot + 1;
        }
        q[n++] = 0; q[n++] = 0; q[n++] = 1; q[n++] = 0; q[n++] = 1;
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET; a.sin_port = htons(53); a.sin_addr.s_addr = server_be;
        bool found = false, refused = false;
        if (sendto(s, (const char *)q, (int)n, 0, (sockaddr *)&a, sizeof a) == (int)n) {
            const ULONGLONG end = GetTickCount64() + 3000;
            for (;;) {
                const ULONGLONG now = GetTickCount64();
                if (now >= end) break;
                const long left = (long)(end - now);
                fd_set r; FD_ZERO(&r); FD_SET(s, &r);
                timeval tv{}; tv.tv_sec = left / 1000; tv.tv_usec = (left % 1000) * 1000;   // (assigned: tv_usec is an int on macOS)
                if (select(0, &r, nullptr, nullptr, &tv) <= 0) break;
                uint8_t d[1500];
                const int got = recvfrom(s, (char *)d, sizeof d, 0, nullptr, nullptr);
                if (got < 0) break;
                if (got < 12 || d[0] != (uint8_t)(id >> 8) || d[1] != (uint8_t)id || !(d[2] & 0x80)) continue;
                if (d[3] & 0x0f) { refused = true; break; }
                const size_t len = (size_t)got;
                size_t o = 12;
                const int qd = d[4] << 8 | d[5], an = d[6] << 8 | d[7];
                for (int i = 0; i < qd && o <= len; i++) o = skip_name(d, len, o) + 4;
                for (int i = 0; i < an && o + 10 <= len; i++) {
                    o = skip_name(d, len, o);
                    if (o + 10 > len) break;
                    const int type = d[o] << 8 | d[o + 1], size = d[o + 8] << 8 | d[o + 9];
                    o += 10;
                    if (type == 1 && size == 4 && o + 4 <= len) { memcpy(ip_be, d + o, 4); found = true; break; }
                    o += size;
                }
                refused = !found;
                break;
            }
        }
        closesocket(s);
        if (found) return true;
        if (refused) return false;   // the server answered: no address for this name
    }
    return false;
}

SOCKET connect_to(uint32_t ip_be, int port, int timeout_ms) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = ip_be;
    if (connect(s, (sockaddr *)&a, sizeof a) != 0 && WSAGetLastError() != WSAEWOULDBLOCK) { closesocket(s); return INVALID_SOCKET; }
    fd_set w, e;
    FD_ZERO(&w); FD_ZERO(&e); FD_SET(s, &w); FD_SET(s, &e);
    timeval tv{}; tv.tv_sec = timeout_ms / 1000; tv.tv_usec = (timeout_ms % 1000) * 1000;   // (assigned: tv_usec is an int on macOS)
    int err = 0, len = sizeof err;
    if (select(0, nullptr, &w, &e, &tv) <= 0 || FD_ISSET(s, &e) ||
        getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0 || err) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    DWORD rcv = 60000, snd = 30000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rcv, sizeof rcv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&snd, sizeof snd);
    return s;
}

std::string http_date() {
    static const char *wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *mo[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    SYSTEMTIME t;
    GetSystemTime(&t);
    char b[64];
    snprintf(b, sizeof b, "%s, %02u %s %04u %02u:%02u:%02u GMT", wd[t.wDayOfWeek % 7], t.wDay, mo[(t.wMonth + 11) % 12], t.wYear,
             t.wHour, t.wMinute, t.wSecond);
    return b;
}

std::string lower(std::string s) {
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// "Tue, 08 Dec 2026 09:47:03 GMT" (RFC 1123, the form the servers send) -> Unix seconds; 0 when it is not that form
int64_t http_time(const std::string &s) {
    static const char *mo = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char m[4] = {};
    int d = 0, y = 0, hh = 0, mm = 0, ss = 0;
    const size_t c = s.find(", ");
    if (c == std::string::npos || sscanf(s.c_str() + c + 2, "%d %3s %d %d:%d:%d", &d, m, &y, &hh, &mm, &ss) != 6) return 0;
    const char *f = strstr(mo, m);
    if (!f || strlen(m) != 3 || y < 1970) return 0;
    const int mon = (int)(f - mo) / 3 + 1;
    // days from 1970-01-01 to y-mon-d (proleptic Gregorian)
    const int yy = y - (mon <= 2), era = yy / 400, yoe = yy - era * 400;
    const int doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = (int64_t)era * 146097 + doe - 719468;
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

// one GET; true with status and body when an HTTP reply came (any status). err: why not (no address in it)
// (agent: the User-Agent line's value; empty = none). reply: the reply's file facts; have (may be null): a 200 reply whose
// Last-Modified is that file's modification time ends here, without the body (reply->kept)
bool http_get_once(uint32_t ip_be, const std::string &agent, const std::string &host, const std::string &path,
                   const std::string &rel, int &status, std::string &body, std::string &err, std::string &location,
                   Reply *reply = nullptr, const std::wstring *have = nullptr) {
    SOCKET s = connect_to(ip_be, 80, 10000);
    if (s == INVALID_SOCKET) { err = "the server does not answer (connect failed)"; return false; }
    const std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nDate: " + http_date() +
                            (agent.empty() ? std::string() : "\r\nUser-Agent: " + agent) +
                            "\r\nAccept: */*\r\nConnection: close\r\n\r\n";
    if (send(s, req.data(), (int)req.size(), 0) != (int)req.size()) { closesocket(s); err = "request not sent"; return false; }
    std::string buf;
    size_t head_end = std::string::npos;
    unsigned long long total = 0, next_note = PROGRESS_STEP;
    std::map<std::string, std::string> hdr;
    std::vector<char> chunk(1 << 16);
    bool closed = false;
    for (;;) {
        const int n = recv(s, chunk.data(), (int)chunk.size(), 0);
        if (n == 0) { closed = true; break; }
        if (n < 0) break;
        buf.append(chunk.data(), (size_t)n);
        if (head_end == std::string::npos && (head_end = buf.find("\r\n\r\n")) != std::string::npos) {
            size_t ls = buf.find("\r\n");
            const std::string first = buf.substr(0, ls);
            const size_t sp = first.find(' ');
            status = sp == std::string::npos ? 0 : atoi(first.c_str() + sp + 1);
            while (ls < head_end) {
                const size_t le = buf.find("\r\n", ls + 2);
                const std::string line = buf.substr(ls + 2, le - ls - 2);
                const size_t c = line.find(':');
                if (c != std::string::npos) {
                    size_t v = c + 1;
                    while (v < line.size() && line[v] == ' ') v++;
                    hdr[lower(line.substr(0, c))] = line.substr(v);
                }
                ls = le;
            }
            if (reply) {
                *reply = Reply{};
                reply->modified = hdr.count("last-modified") ? http_time(hdr["last-modified"]) : 0;
                reply->etag = hdr.count("etag") ? hdr["etag"] : std::string();
                reply->length = hdr.count("content-length") ? (long long)strtoull(hdr["content-length"].c_str(), nullptr, 10) : -1;
                int64_t t = 0;
                if (have && status == 200 && reply->modified && file_mtime(*have, t) && t == reply->modified) {
                    reply->kept = true;
                    closesocket(s);
                    body.clear();
                    location.clear();
                    return true;
                }
            }
            if (hdr.count("content-length")) {
                total = strtoull(hdr["content-length"].c_str(), nullptr, 10);
                if (total < (1ull << 31)) buf.reserve(head_end + 4 + (size_t)total);
            }
        }
        if (head_end != std::string::npos) {
            const unsigned long long got = buf.size() - head_end - 4;
            if (total && got >= total) break;
            if (got >= next_note) { say("get " + rel + " " + num(got) + " " + num(total)); next_note += PROGRESS_STEP; }
        }
    }
    closesocket(s);
    if (head_end == std::string::npos) { err = closed ? "the server closed the connection without a reply" : "no reply (timeout)"; return false; }
    location = hdr.count("location") ? hdr["location"] : std::string();
    body = buf.substr(head_end + 4);
    if (lower(hdr["transfer-encoding"]).find("chunked") != std::string::npos) {
        std::string out;
        size_t p = 0;
        for (;;) {
            const size_t e = body.find("\r\n", p);
            if (e == std::string::npos) { err = "cut-off chunked reply"; return false; }
            const unsigned long n = strtoul(body.substr(p, e - p).c_str(), nullptr, 16);
            p = e + 2;
            if (n == 0) break;
            if (p + n > body.size()) { err = "cut-off chunked reply"; return false; }
            out.append(body, p, n);
            p += n + 2;
        }
        body.swap(out);
    } else if (hdr.count("content-length")) {
        if (body.size() < total) { err = "the reply ended early (" + num(body.size()) + " of " + num(total) + " bytes)"; return false; }
        body.resize((size_t)total);
    } else if (!closed) {
        err = "no reply (timeout)";
        return false;
    }
    return true;
}

// GET http://<host><path> with the host resolved through the DNS; 3 tries on network errors. true = HTTP 200.
// With net.follow_redirects a redirect to "http://<host>/<path>" or "/<path>" is followed (its host resolved through
// the same DNS), at most 5 times; errors name no host or address.
bool http_get_any(Net &net, const std::string &host_in, const std::string &path_in, const std::string &rel, std::string &body,
                  std::string &err, Reply *reply, const std::wstring *have) {
    std::string host = host_in, path = path_in;
    for (int hop = 0;; hop++) {
        auto it = net.ips.find(host);
        if (it == net.ips.end()) {
            uint32_t ip = 0;
            if (!dns_a(net.dns, host, &ip)) {
                err = hop ? "the DNS server gives no address for the host a redirect named"
                          : "the DNS server gives no address for this file's host";
                return false;
            }
            it = net.ips.emplace(host, ip).first;
        }
        int status = 0;
        std::string location;
        bool replied = false;
        for (int attempt = 0; attempt < net.tries && !replied; attempt++) {
            err.clear();
            replied = http_get_once(it->second, net.agent, host, path, rel, status, body, err, location, reply, have);
            if (!replied) Sleep(1000 * (attempt + 1));
        }
        if (!replied) return false;
        if (status == 200) return true;
        err = "HTTP " + num((unsigned)status);
        const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (!redirect || !net.follow_redirects) return false;
        if (hop >= 5) { err += " (more than 5 redirects)"; return false; }
        if (location.rfind("/", 0) == 0) {
            path = location;   // same host
        } else if (lower(location.substr(0, 7)) == "http://") {
            const size_t sl = location.find('/', 7);
            host = location.substr(7, sl == std::string::npos ? std::string::npos : sl - 7);
            path = sl == std::string::npos ? "/" : location.substr(sl);
            if (host.empty() || host.find(':') != std::string::npos) { err += " (to an address with a port: not followed)"; return false; }
        } else {
            err += location.empty() ? " (no address to follow)"
                                    : lower(location.substr(0, 8)) == "https://" ? " (to an https address: not followed)"
                                                                                  : " (to an address that is not followed)";
            return false;
        }
        say("note " + rel + " redirected (HTTP " + num((unsigned)status) + ")");
    }
}

bool http_get(Net &net, const std::string &host, const std::string &path, const std::string &rel, std::string &body,
              std::string &err) {
    return http_get_any(net, host, path, rel, body, err, nullptr, nullptr);
}

bool http_get_kept(Net &net, const std::string &host, const std::string &path, const std::string &rel, const std::wstring &have,
                   std::string &body, Reply &reply, std::string &err) {
    reply = Reply{};
    return http_get_any(net, host, path, rel, body, err, &reply, have.empty() ? nullptr : &have);
}

// ---- file times (the one platform part here: Win32 / POSIX) ----
std::wstring under(const std::wstring &root, const std::string &rel) {
    std::wstring p = root;
    for (char c : rel) p += c == '/' ? L'\\' : (wchar_t)(unsigned char)c;
    return p;
}
#ifdef _WIN32
const int64_t FT_UNIX = 116444736000000000ll;   // 1970-01-01 in 100 ns steps since 1601-01-01
bool file_mtime(const std::wstring &path, int64_t &t) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const int64_t ft = (int64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    t = (ft - FT_UNIX) / 10000000;
    return true;
}
bool set_file_mtime(const std::wstring &path, int64_t t) {
    HANDLE f = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const int64_t ft = t * 10000000 + FT_UNIX;
    FILETIME w{(DWORD)ft, (DWORD)(ft >> 32)};
    const bool ok = SetFileTime(f, nullptr, nullptr, &w) != 0;
    CloseHandle(f);
    return ok;
}
#else
bool file_mtime(const std::wstring &path, int64_t &t) {
    struct stat st;
    if (::stat(ob_path(path.c_str()).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    t = (int64_t)st.st_mtime;
    return true;
}
bool set_file_mtime(const std::wstring &path, int64_t t) {
    struct timeval tv[2] = {{(time_t)t, 0}, {(time_t)t, 0}};
    return ::utimes(ob_path(path.c_str()).c_str(), tv) == 0;
}
#endif
bool copy_file_with_time(const std::wstring &from, const std::wstring &to) {
    std::string d;
    int64_t t = 0;
    if (!file_mtime(from, t) || !read_file(from, d)) return false;
    const size_t cut = to.find_last_of(L"\\/");
    if (cut == std::wstring::npos) return false;
    const std::wstring dir = to.substr(0, cut + 1);
    std::string name;
    for (wchar_t c : to.substr(cut + 1)) name += (char)c;   // the names here are ASCII
    return write_file(dir, name, d) && set_file_mtime(to, t);
}

// ---- PSARC (the net18.bin wrapper) ----
bool psarc_member(const std::string &d, const std::string &name, std::string &out, std::string &err) {
    if (d.size() < 32 || d.compare(0, 4, "PSAR") != 0) { err = "not a PSARC"; return false; }
    const std::string comp = d.substr(8, 4);
    const uint32_t toc_len = be32(d, 12), ent_sz = be32(d, 16), n = be32(d, 20), block = be32(d, 24);
    if (toc_len > d.size() || ent_sz < 30 || block == 0 || 32ull + (uint64_t)n * ent_sz > toc_len) { err = "bad PSARC header"; return false; }
    struct Ent { uint32_t bi; uint64_t size, off; };
    std::vector<Ent> ents;
    size_t o = 32;
    for (uint32_t i = 0; i < n; i++, o += ent_sz) ents.push_back({be32(d, o + 16), be40(d, o + 20), be40(d, o + 25)});
    int bw = 1;
    while (bw < 4 && (1ull << (8 * bw)) < block) bw++;
    std::vector<uint32_t> zs;
    for (size_t p = o; p + bw <= toc_len; p += bw) {
        uint32_t v = 0;
        for (int i = 0; i < bw; i++) v = v << 8 | (uint8_t)d[p + i];
        zs.push_back(v);
    }
    auto read = [&](size_t idx, std::string &res) -> bool {
        uint32_t bi = ents[idx].bi;
        uint64_t off = ents[idx].off;
        const uint64_t size = ents[idx].size;
        res.clear();
        while (res.size() < size) {
            const uint32_t want = (uint32_t)std::min<uint64_t>(block, size - res.size());
            if (bi >= zs.size()) return false;
            const uint32_t z = zs[bi] ? zs[bi] : block;
            if (off + z > d.size()) return false;
            if (z == want) {
                res.append(d, (size_t)off, z);
            } else if (comp == "zlib" || (uint8_t)d[(size_t)off] == 0x78) {
                std::string plain(want, '\0');
                uLongf got = want;
                if (uncompress((Bytef *)&plain[0], &got, (const Bytef *)d.data() + off, z) != Z_OK) return false;
                res.append(plain, 0, got);
            } else {
                return false;   // lzma: not used by the game's net18 wrapper
            }
            off += z;
            bi++;
        }
        res.resize((size_t)size);
        return true;
    };
    std::string manifest;
    if (n == 0 || !read(0, manifest)) { err = "PSARC manifest unreadable"; return false; }
    std::vector<std::string> names;
    for (size_t p = 0; p <= manifest.size();) {
        size_t e = manifest.find('\n', p);
        if (e == std::string::npos) e = manifest.size();
        names.push_back(manifest.substr(p, e - p));
        p = e + 1;
    }
    const std::string want = lower(name);
    size_t pick = 0, named = 0;
    for (size_t i = 0; i < names.size() && i + 1 < n; i++) {
        if (names[i].empty()) continue;
        named++;
        const std::string nm = lower(names[i]);
        if (nm == want || (nm.size() > want.size() && nm.compare(nm.size() - want.size() - 1, std::string::npos, "/" + want) == 0)) {
            pick = i + 1;
            break;
        }
    }
    if (!pick && named == 1 && n == 2) pick = 1;
    if (!pick) { err = "no " + name + " in the PSARC"; return false; }
    if (!read(pick, out)) { err = "PSARC member unreadable"; return false; }
    return true;
}

}  // namespace fetchc
