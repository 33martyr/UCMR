// fetch_common.h - the parts u3_online.dll's game-data downloads share (fetch_common.cpp): Uncharted 3's
// (fetch_data.cpp, --fetch-game-data) and Uncharted 2's (fetch_data_u2.cpp, --fetch-game-data-u2). Both games fetch
// their online "live data" the same way: the game's host resolved through the player's DNS server, plain HTTP GETs,
// ND-sealed bodies (the keys read from the player's own decrypted EBOOT), some of them a PSARC around the stored file.
#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#else
#include "online_port.h"
#endif

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace fetchc {

using Sink = void (*)(const char *line, void *ctx);
void set_sink(Sink sink, void *ctx);      // where say() goes (the importer's line callback)
void say(const std::string &line);        // one progress line (from any thread: one at a time)
// job(0) .. job(n - 1) on up to "threads" threads at once (each file check costs round trips to the server)
void for_each_parallel(size_t n, unsigned threads, const std::function<void(size_t)> &job);
std::string num(unsigned long long v);
uint32_t be32(const std::string &d, size_t o);
std::string lower(std::string s);
std::string narrow(const std::wstring &w);

// hashes (CNG): alg = BCRYPT_*_ALGORITHM; key set = HMAC
std::string bhash(LPCWSTR alg, const std::string *key, const void *data, size_t n);
std::string hex(const std::string &b);

// ---- Blowfish, big-endian words, ECB (PS3 f_947fd8 / f_9480b4) ----
struct Blowfish {
    uint32_t P[18];
    uint32_t S[4][256];
    uint32_t F(uint32_t x) const { return ((S[0][x >> 24] + S[1][(x >> 16) & 255]) ^ S[2][(x >> 8) & 255]) + S[3][x & 255]; }
    void enc(uint32_t &l, uint32_t &r) const {
        for (int i = 0; i < 16; i++) { l ^= P[i]; r ^= F(l); std::swap(l, r); }
        std::swap(l, r);
        r ^= P[16]; l ^= P[17];
    }
    void dec(uint32_t &l, uint32_t &r) const {
        for (int i = 17; i > 1; i--) { l ^= P[i]; r ^= F(l); std::swap(l, r); }
        std::swap(l, r);
        r ^= P[1]; l ^= P[0];
    }
    // P / S: the standard start tables (as the EBOOT carries them); key: the EBOOT's Blowfish key string
    void init(const std::string &key) {
        size_t k = 0;
        for (int i = 0; i < 18; i++) {
            uint32_t w = 0;
            for (int j = 0; j < 4; j++) w = w << 8 | (uint8_t)key[k++ % key.size()];
            P[i] ^= w;
        }
        uint32_t l = 0, r = 0;
        for (int i = 0; i < 18; i += 2) { enc(l, r); P[i] = l; P[i + 1] = r; }
        for (int b = 0; b < 4; b++)
            for (int i = 0; i < 256; i += 2) { enc(l, r); S[b][i] = l; S[b][i + 1] = r; }
    }
    void decrypt(std::string &d, size_t from) const {   // whole 8-byte blocks; a trailing partial block stays as is
        size_t n = (d.size() - from) & ~(size_t)7;
        for (size_t o = from; o < from + n; o += 8) {
            uint32_t l = be32(d, o), r = be32(d, o + 4);
            dec(l, r);
            for (int i = 0; i < 4; i++) { d[o + i] = (char)(l >> (24 - 8 * i)); d[o + 4 + i] = (char)(r >> (24 - 8 * i)); }
        }
    }
};

struct Keys {
    Blowfish bf;
    std::string hmac;
};
// where a game's EBOOT keeps the seal keys: file offsets, lengths and the first 16 hex digits of each key's sha256
struct KeySpec {
    size_t off_bf, len_bf, off_hmac, len_hmac;
    const char *sha_bf, *sha_hmac;
    size_t min_size;           // an EBOOT.elf smaller than this is not the game's
    const char *wrong_eboot;   // the error when the keys are not where they should be
};
bool load_keys(const std::wstring &elf_path, const KeySpec &spec, Keys &k, std::string &err);
// the ND seal: a downloaded *.crypt body -> its plaintext
bool unseal(std::string &raw, const Keys &k, std::string &err);

// files (UTF-16 paths); write_file writes <root><rel>.dl, then renames it (like the games)
bool read_file(const std::wstring &path, std::string &out);
bool write_file(const std::wstring &root, const std::string &rel, const std::string &data);

// network: A record of name from the DNS server (UDP 53); GET http://<host><path>, the host resolved through the DNS
bool dns_a(uint32_t server_be, const std::string &name, uint32_t *ip_be);
struct Net {
    uint32_t dns = 0;
    std::string agent;   // the User-Agent the game sends (empty: none)
    std::map<std::string, uint32_t> ips;
    // follow HTTP redirects (301/302/303/307/308 to an http:// address or a path), up to 5: a server may move a
    // file for a while; off: such a reply is an error, as before (Uncharted 2's fetch)
    bool follow_redirects = false;
    int tries = 3;   // attempts on network errors (1 for an optional file a server may not have: it can close without a reply)
};
bool http_get(Net &net, const std::string &host, const std::string &path, const std::string &rel, std::string &body, std::string &err);

// What the reply said about a file: its Last-Modified time (Unix seconds, 0 = none), ETag, Content-Length (-1 = none).
struct Reply {
    int64_t modified = 0;
    std::string etag;
    long long length = -1;
    bool kept = false;   // http_get_kept: the copy on this PC is current, no body was read
};
// The games' re-download rule (PS3 Uncharted 2 0x4e7e58, Uncharted 3 0x2bb774): a file whose copy has the server's
// Last-Modified time as its modification time is current ("Getting '%s' from cache"); any other is downloaded again and
// gets that time. The community servers answer If-Modified-Since with the whole file and Uncharted 3's refuses HEAD,
// so this asks with a GET and closes the connection after the reply's headers when `have` (a file, may be missing) is
// current: one small request per file. kept: `have` is current (body empty). Otherwise as http_get.
bool http_get_kept(Net &net, const std::string &host, const std::string &path, const std::string &rel, const std::wstring &have,
                   std::string &body, Reply &reply, std::string &err);

// file times (Unix seconds) and copies: what the rule above reads and writes
bool file_mtime(const std::wstring &path, int64_t &t);        // false: no such file
bool set_file_mtime(const std::wstring &path, int64_t t);
bool copy_file_with_time(const std::wstring &from, const std::wstring &to);   // creates the folders, keeps the time
std::wstring under(const std::wstring &root, const std::string &rel);         // <root><rel>, '/' -> '\'

// the member `name` of a PSARC (zlib or stored blocks)
bool psarc_member(const std::string &d, const std::string &name, std::string &out, std::string &err);

}  // namespace fetchc
