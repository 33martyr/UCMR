// ps3.cpp - see ps3.h. Written in C++ from the public descriptions of the PS3 file formats (SELF, NPDRM, RAP, PKG,
// EDAT) and following RPCS3's handling of them (https://github.com/RPCS3/rpcs3, GPL v2; credits in ps3.h). The keys
// are read from RPCS3's key files (or the player's keys.txt); none is part of this source.
#include "ps3.h"

#include "inflate.h"
#include "sha1.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <system_error>
#include <vector>

namespace ps3 {
namespace fs = std::filesystem;

namespace {

// a path as UTF-8 text (C++17 and C++20 alike)
std::string utf8(const fs::path &p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

// ---- AES (FIPS-197): 128- and 256-bit keys, one block at a time ----

uint8_t times2(uint8_t a) { return uint8_t((a << 1) ^ ((a & 0x80) ? 0x1b : 0)); }
uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1, a = times2(a))
        if (b & 1) r ^= a;
    return r;
}

// the substitution box and its inverse, made from their definition (the inverse in GF(2^8), then the affine map)
struct Boxes {
    uint8_t s[256], inv[256];
    Boxes() {
        for (int x = 0; x < 256; ++x) {
            uint8_t y = 0;   // x's inverse (0 for 0)
            for (int c = 1; c < 256 && x; ++c)
                if (gf_mul(uint8_t(x), uint8_t(c)) == 1) { y = uint8_t(c); break; }
            uint8_t v = 0x63;
            for (int k = 0; k < 5; ++k) v ^= uint8_t((y << k) | (y >> (8 - k)));
            s[x] = v;
        }
        for (int x = 0; x < 256; ++x) inv[s[x]] = uint8_t(x);
    }
};
const Boxes &boxes() {
    static const Boxes b;
    return b;
}

class Aes {
public:
    Aes(const uint8_t *key, int bits) {
        const Boxes &b = boxes();
        const int nk = bits / 32;
        rounds_ = nk + 6;
        const int words = 4 * (rounds_ + 1);
        std::memcpy(w_, key, size_t(nk) * 4);
        uint8_t rcon = 1;
        for (int i = nk; i < words; ++i) {
            uint8_t t[4];
            std::memcpy(t, w_ + (i - 1) * 4, 4);
            if (i % nk == 0) {
                const uint8_t first = t[0];
                t[0] = uint8_t(b.s[t[1]] ^ rcon);
                t[1] = b.s[t[2]];
                t[2] = b.s[t[3]];
                t[3] = b.s[first];
                rcon = times2(rcon);
            } else if (nk > 6 && i % nk == 4) {
                for (uint8_t &v : t) v = b.s[v];
            }
            for (int k = 0; k < 4; ++k) w_[i * 4 + k] = uint8_t(w_[(i - nk) * 4 + k] ^ t[k]);
        }
    }

    void encrypt(const uint8_t *in, uint8_t *out) const {
        const Boxes &b = boxes();
        uint8_t s[16];
        add_key(in, s, 0);
        for (int r = 1; r <= rounds_; ++r) {
            uint8_t t[16];
            for (int c = 0; c < 4; ++c)        // substitute and shift row i left by i
                for (int i = 0; i < 4; ++i) t[c * 4 + i] = b.s[s[((c + i) & 3) * 4 + i]];
            if (r != rounds_)
                for (int c = 0; c < 4; ++c) {   // mix each column
                    uint8_t *a = t + c * 4;
                    const uint8_t all = uint8_t(a[0] ^ a[1] ^ a[2] ^ a[3]), first = a[0];
                    for (int i = 0; i < 4; ++i)
                        a[i] = uint8_t(a[i] ^ all ^ times2(uint8_t(a[i] ^ (i == 3 ? first : a[i + 1]))));
                }
            add_key(t, s, r);
        }
        std::memcpy(out, s, 16);
    }

    void decrypt(const uint8_t *in, uint8_t *out) const {
        const Boxes &b = boxes();
        uint8_t s[16];
        add_key(in, s, rounds_);
        for (int r = rounds_ - 1; r >= 0; --r) {
            uint8_t t[16];
            for (int c = 0; c < 4; ++c)        // shift row i right by i and substitute back
                for (int i = 0; i < 4; ++i) t[((c + i) & 3) * 4 + i] = b.inv[s[c * 4 + i]];
            add_key(t, s, r);
            if (r != 0)
                for (int c = 0; c < 4; ++c) {   // undo the column mix
                    uint8_t *a = s + c * 4;
                    const uint8_t v[4] = {a[0], a[1], a[2], a[3]};
                    for (int i = 0; i < 4; ++i)
                        a[i] = uint8_t(gf_mul(v[i], 14) ^ gf_mul(v[(i + 1) & 3], 11) ^ gf_mul(v[(i + 2) & 3], 13) ^
                                       gf_mul(v[(i + 3) & 3], 9));
                }
        }
        std::memcpy(out, s, 16);
    }

private:
    void add_key(const uint8_t *in, uint8_t *out, int round) const {
        for (int k = 0; k < 16; ++k) out[k] = uint8_t(in[k] ^ w_[round * 16 + k]);
    }
    int rounds_;
    uint8_t w_[240];
};

// AES-CBC decryption in place (n: a multiple of 16)
void cbc_decrypt(const Aes &aes, const uint8_t *iv_in, uint8_t *data, size_t n) {
    uint8_t iv[16], next[16];
    std::memcpy(iv, iv_in, 16);
    for (size_t at = 0; at + 16 <= n; at += 16) {
        std::memcpy(next, data + at, 16);
        aes.decrypt(data + at, data + at);
        for (int k = 0; k < 16; ++k) data[at + k] ^= iv[k];
        std::memcpy(iv, next, 16);
    }
}

// the 128-bit big-endian counter plus n
void counter_add(uint8_t *ctr, uint64_t n) {
    for (int k = 15; k >= 0 && n; --k) {
        const uint64_t sum = uint64_t(ctr[k]) + (n & 0xff);
        ctr[k] = uint8_t(sum);
        n = (n >> 8) + (sum >> 8);
    }
}

// AES-CTR in place: block i of data is XORed with the encrypted counter (start + first_block + i)
void ctr_xor(const Aes &aes, const uint8_t *start, uint64_t first_block, uint8_t *data, size_t n) {
    uint8_t ctr[16], pad[16];
    std::memcpy(ctr, start, 16);
    counter_add(ctr, first_block);
    for (size_t at = 0; at < n; at += 16) {
        aes.encrypt(ctr, pad);
        for (size_t k = 0; k < 16 && at + k < n; ++k) data[at + k] ^= pad[k];
        counter_add(ctr, 1);
    }
}

// ---- reading ----

// big-endian fields of a byte string, with every read checked against its end
struct Bytes {
    const std::string &d;
    bool ok = true;
    bool has(uint64_t at, uint64_t n) {
        if (at > d.size() || n > d.size() - at) ok = false;
        return ok;
    }
    uint64_t be(uint64_t at, int n) {
        if (!has(at, uint64_t(n))) return 0;
        uint64_t v = 0;
        for (int k = 0; k < n; ++k) v = v << 8 | uint8_t(d[size_t(at) + size_t(k)]);
        return v;
    }
    const uint8_t *ptr(uint64_t at, uint64_t n) {
        return has(at, n) ? reinterpret_cast<const uint8_t *>(d.data()) + at : nullptr;
    }
};

bool hex_bytes(const std::string &hex, uint8_t *out, size_t n) {
    if (hex.size() != n * 2) return false;
    for (size_t k = 0; k < n; ++k) {
        int v = 0;
        for (int h = 0; h < 2; ++h) {
            const char c = hex[k * 2 + size_t(h)];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                        : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + d;
        }
        out[k] = uint8_t(v);
    }
    return true;
}

bool read_file(const fs::path &p, std::string &out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff n = in.tellg();
    if (n < 0) return false;
    out.assign(size_t(n), '\0');
    in.seekg(0);
    return n == 0 || bool(in.read(&out[0], n));
}

void put(std::string &out, uint64_t at, const void *data, size_t n) {
    if (out.size() < at + n) out.resize(size_t(at + n), '\0');
    std::memcpy(&out[size_t(at)], data, n);
}

// the SELF program types the keys are kept for
constexpr uint32_t TYPE_APP = 4, TYPE_NPDRM = 8;

}  // namespace

bool load_keys(const fs::path &file, Keys &keys, std::string &error) {
    std::ifstream in(file);
    if (!in) {
        error = "The PS3 key file cannot be read: " + utf8(file);
        return false;
    }
    keys = Keys{};
    std::string line;
    for (int number = 1; std::getline(in, line); ++number) {
        if (const size_t hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        std::vector<std::string> w;
        for (size_t at = 0; at < line.size();) {
            const size_t start = line.find_first_not_of(" \t\r", at);
            if (start == std::string::npos) break;
            const size_t end = line.find_first_of(" \t\r", start);
            w.push_back(line.substr(start, end == std::string::npos ? std::string::npos : end - start));
            at = end == std::string::npos ? line.size() : end;
        }
        if (w.empty()) continue;
        bool ok = false;
        if (w[0] == "self" && w.size() == 5 && (w[1] == "app" || w[1] == "npdrm")) {
            uint8_t rev[2];
            std::string r = w[2];
            while (r.size() < 4) r = "0" + r;
            Keys::Self k;
            ok = hex_bytes(r, rev, 2) && hex_bytes(w[3], k.erk.data(), 32) && hex_bytes(w[4], k.riv.data(), 16);
            if (ok) keys.self[{w[1] == "app" ? TYPE_APP : TYPE_NPDRM, uint32_t(rev[0] << 8 | rev[1])}] = k;
        } else if (w.size() == 2) {
            const std::pair<const char *, Key16 *> named[] = {
                {"klic-free", &keys.klic_free}, {"klic-key", &keys.klic_key}, {"rap-key", &keys.rap_key},
                {"rap-pbox", &keys.rap_pbox}, {"rap-e1", &keys.rap_e1}, {"rap-e2", &keys.rap_e2},
                {"pkg-key", &keys.pkg_key}, {"edat-key-0", &keys.edat_key0}, {"edat-key-1", &keys.edat_key1},
                {"edat-iv", &keys.edat_iv}};
            for (auto &n : named)
                if (w[0] == n.first) ok = hex_bytes(w[1], n.second->data(), 16);
            if (ok && w[0] == "klic-free") keys.has_klic_free = true;
            if (ok && w[0] == "klic-key") keys.has_klic_key = true;
            if (ok && w[0] == "pkg-key") keys.has_pkg_key = true;
            if (ok && w[0].compare(0, 4, "rap-") == 0) keys.has_rap = true;   // checked as a set in rap_licence
            if (ok && w[0].compare(0, 5, "edat-") == 0) keys.has_edat = true;
        }
        if (!ok) {
            error = "Line " + std::to_string(number) + " of the PS3 key file is not understood: " + utf8(file);
            return false;
        }
    }
    return true;
}

// PARAM.SFO: "\0PSF", the key table's and the data table's offsets at 8 and 12, the entry count at 16, then 16 bytes per
// entry: key offset (2), format (2), length (4), maximum length (4), data offset (4); all little-endian
std::string sfo_value(const fs::path &file, const std::string &key) {
    std::string d;
    if (!read_file(file, d) || d.size() < 20 || d.compare(0, 4, std::string("\0PSF", 4)) != 0) return "";
    const auto le = [&](size_t at, int n) {
        uint32_t v = 0;
        for (int i = n - 1; i >= 0; --i) v = v << 8 | uint8_t(d[at + i]);
        return v;
    };
    const uint32_t keys_at = le(8, 4), data_at = le(12, 4), count = le(16, 4);
    for (uint32_t i = 0; i < count && 20 + i * 16 + 16 <= d.size(); ++i) {
        const size_t e = 20 + size_t(i) * 16;
        const size_t name_at = size_t(keys_at) + le(e, 2), value_at = size_t(data_at) + le(e + 12, 4), length = le(e + 4, 4);
        if (name_at >= d.size() || value_at + length > d.size()) return "";
        if (std::string(d.c_str() + name_at) != key) continue;
        std::string value = d.substr(value_at, length);
        return value.substr(0, value.find('\0'));
    }
    return "";
}

bool keys_from_rpcs3(const std::string &header, const std::string &source, Keys &keys, std::string &error) {
    keys = Keys{};
    error = "RPCS3's key files are not laid out as expected";
    // key_vault.cpp: sk_APP_arr / sk_NPDRM_arr.emplace_back(version, version, revision, type, "erk", "riv", ...);
    for (const auto &[list, type] : {std::pair<const char *, uint32_t>{"sk_APP_arr.emplace_back(", TYPE_APP},
                                     std::pair<const char *, uint32_t>{"sk_NPDRM_arr.emplace_back(", TYPE_NPDRM}}) {
        size_t found = 0;
        for (size_t at = source.find(list); at != std::string::npos; at = source.find(list, at + 1)) {
            const size_t start = at + std::strlen(list), end = source.find(");", start);
            if (end == std::string::npos) return false;
            std::vector<std::string> args;
            std::string a;
            for (char c : source.substr(start, end - start)) {
                if (c == ',') {
                    args.push_back(a);
                    a.clear();
                } else if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '"')
                    a += c;
            }
            args.push_back(a);
            if (args.size() < 6 || args[2].compare(0, 2, "0x") != 0 || args[2].size() > 6) return false;
            std::string r = args[2].substr(2);
            while (r.size() < 4) r = "0" + r;
            uint8_t rev[2];
            Keys::Self k;
            if (!hex_bytes(r, rev, 2) || !hex_bytes(args[4], k.erk.data(), 32) || !hex_bytes(args[5], k.riv.data(), 16))
                return false;
            keys.self[{type, uint32_t(rev[0] << 8 | rev[1])}] = k;
            ++found;
        }
        if (!found) return false;
    }
    // key_vault.h: constexpr u8 NAME[0x10] = { 0x.., ... };
    const std::pair<const char *, Key16 *> named[] = {
        {"PKG_AES_KEY", &keys.pkg_key}, {"NP_KLIC_FREE", &keys.klic_free}, {"NP_KLIC_KEY", &keys.klic_key},
        {"RAP_KEY", &keys.rap_key},     {"RAP_PBOX", &keys.rap_pbox},      {"RAP_E1", &keys.rap_e1},
        {"RAP_E2", &keys.rap_e2},       {"EDAT_KEY_0", &keys.edat_key0},   {"EDAT_KEY_1", &keys.edat_key1},
        {"EDAT_IV", &keys.edat_iv}};
    for (const auto &[name, key] : named) {
        const std::string head = std::string("constexpr u8 ") + name + "[";
        const size_t at = header.find(head);
        const size_t open = at == std::string::npos ? at : header.find('{', at), close = open == std::string::npos ? open : header.find('}', open);
        if (close == std::string::npos) return false;
        std::string hex;
        const std::string body = header.substr(open + 1, close - open - 1);
        for (size_t p = body.find("0x"); p != std::string::npos; p = body.find("0x", p + 2)) hex += body.substr(p + 2, 2);
        if (hex.size() != 32 || !hex_bytes(hex, key->data(), 16)) return false;
    }
    keys.has_klic_free = keys.has_klic_key = keys.has_rap = keys.has_pkg_key = keys.has_edat = true;
    error.clear();
    return true;
}

bool rap_licence(const fs::path &rap, const Keys &keys, Key16 &licence, std::string &error) {
    std::string data;
    if (!read_file(rap, data) || data.size() != 16) {
        error = "This is not a RAP licence file (16 bytes): " + utf8(rap);
        return false;
    }
    if (!keys.has_rap) {
        error = "The PS3 key file has no RAP keys (rap-key, rap-pbox, rap-e1, rap-e2).";
        return false;
    }
    // first an AES-128-CBC decryption with a zero IV
    uint8_t k[16];
    std::memcpy(k, data.data(), 16);
    const uint8_t zero[16] = {};
    cbc_decrypt(Aes(keys.rap_key.data(), 128), zero, k, 16);
    // then five rounds over the bytes in the order the permutation gives: mix in e1, chain each byte into the next in
    // reverse order, then subtract e2 as one multi-byte number (the borrow carried along the same order)
    const Key16 &order = keys.rap_pbox;
    for (int round = 0; round < 5; ++round) {
        for (int i = 0; i < 16; ++i) k[order[size_t(i)] & 15] ^= keys.rap_e1[order[size_t(i)] & 15];
        for (int i = 15; i >= 1; --i) k[order[size_t(i)] & 15] ^= k[order[size_t(i - 1)] & 15];
        int borrow = 0;
        for (int i = 0; i < 16; ++i) {
            const int p = order[size_t(i)] & 15;
            const uint8_t v = uint8_t(k[p] - borrow), sub = keys.rap_e2[size_t(p)];
            const bool wrapped = borrow && v == 0xff;   // subtracting the borrow already went below zero
            k[p] = uint8_t(v - sub);
            borrow = (wrapped || v < sub) ? 1 : 0;
        }
    }
    std::memcpy(licence.data(), k, 16);
    return true;
}

bool self_info(const std::string &self, SelfInfo &info) {
    info = SelfInfo{};
    Bytes b{self};
    if (self.compare(0, 4, std::string("SCE\0", 4)) != 0) return false;
    const uint64_t supp = b.be(0x58, 8), supp_size = b.be(0x60, 8);
    for (uint64_t at = supp; b.ok && at + 0x10 <= supp + supp_size;) {
        const uint64_t type = b.be(at, 4), size = b.be(at + 4, 4);
        if (!b.ok || size < 0x10) break;
        if (type == 3 && b.has(at + 0x10, 0x40) && self.compare(size_t(at + 0x10), 4, std::string("NPD\0", 4)) == 0) {
            info.npdrm = true;
            info.licence = int(b.be(at + 0x18, 4));
            const std::string id = self.substr(size_t(at + 0x20), 0x30);
            info.content_id = id.substr(0, id.find('\0'));
        }
        at += size;
    }
    return b.ok;
}

bool decrypt_self(const std::string &self, const Keys &keys, const Key16 *licence, std::string &elf, std::string &error) {
    Bytes b{self};
    SelfInfo info;
    if (!self_info(self, info)) {
        error = "This is not a PS3 executable (no SCE header).";
        return false;
    }
    // SCE header, then the extended header with the offsets of everything else
    const uint32_t revision = uint32_t(b.be(0x08, 2));
    const uint64_t meta = b.be(0x0c, 4), header_size = b.be(0x10, 8);
    const uint64_t prog = b.be(0x28, 8), ehdr = b.be(0x30, 8), phdr = b.be(0x38, 8), shdr = b.be(0x40, 8);
    const uint32_t type = uint32_t(b.be(prog + 0x0c, 4));
    if (revision & 0x8000) {
        error = "This is a debug executable, not a retail one.";
        return false;
    }
    const auto set = keys.self.find({type, revision});
    if (set == keys.self.end()) {
        error = "The PS3 key file has no key for this executable (program type " + std::to_string(type) +
                ", key revision " + std::to_string(revision) + ").";
        return false;
    }

    // the metadata info: 0x40 bytes after the SCE header, under the NPDRM layer (if any) and the program's keys
    const uint64_t info_at = meta + 0x20;
    const uint8_t *info_src = b.ptr(info_at, 0x40);
    if (!info_src || header_size > self.size() || header_size < info_at + 0x40 + 0x20) {
        error = "This executable's header is damaged.";
        return false;
    }
    uint8_t mi[0x40];
    std::memcpy(mi, info_src, 0x40);
    const uint8_t zero[16] = {};
    if (info.npdrm) {
        uint8_t klic[16];
        if (info.licence == 3) {
            if (!keys.has_klic_free) { error = "The PS3 key file has no klic-free key."; return false; }
            std::memcpy(klic, keys.klic_free.data(), 16);
        } else if (info.licence == 1 || info.licence == 2) {
            if (!licence) { error = "This executable needs its licence: " + info.content_id + ".rap"; return false; }
            std::memcpy(klic, licence->data(), 16);
        } else {
            error = "This executable has an unknown licence type (" + std::to_string(info.licence) + ").";
            return false;
        }
        if (!keys.has_klic_key) { error = "The PS3 key file has no klic-key key."; return false; }
        Aes(keys.klic_key.data(), 128).decrypt(klic, klic);
        cbc_decrypt(Aes(klic, 128), zero, mi, 0x40);
    }
    cbc_decrypt(Aes(set->second.erk.data(), 256), set->second.riv.data(), mi, 0x40);
    // key, 16 zero bytes, iv, 16 zero bytes: anything else means a wrong key (or a RAP of another game)
    for (int k = 0; k < 16; ++k)
        if (mi[0x10 + k] || mi[0x30 + k]) {
            error = info.npdrm && info.licence != 3 ? "This RAP licence does not unlock this executable."
                                                    : "This executable cannot be decrypted with the PS3 key file.";
            return false;
        }

    // the metadata header, section headers and section keys, under AES-CTR with the key and counter found above
    std::string mh = self.substr(size_t(info_at + 0x40), size_t(header_size - info_at - 0x40));
    ctr_xor(Aes(mi, 128), mi + 0x20, 0, reinterpret_cast<uint8_t *>(&mh[0]), mh.size());
    Bytes m{mh};
    const uint64_t sections = m.be(0x0c, 4), key_count = m.be(0x10, 4);
    const uint64_t keys_at = 0x20 + sections * 0x30;
    if (!m.ok || sections > 4096 || key_count > 4096 || !m.has(keys_at, key_count * 16)) {
        error = "This executable's metadata is damaged.";
        return false;
    }

    // the ELF: its header, then every program segment (decrypted, inflated), then the section and program headers
    const bool elf64 = b.be(ehdr + 4, 1) == 2;
    const uint64_t ehdr_size = elf64 ? 0x40 : 0x34;
    const uint64_t e_phoff = elf64 ? b.be(ehdr + 0x20, 8) : b.be(ehdr + 0x1c, 4);
    const uint64_t e_shoff = elf64 ? b.be(ehdr + 0x28, 8) : b.be(ehdr + 0x20, 4);
    const uint64_t phentsize = b.be(ehdr + (elf64 ? 0x36 : 0x2a), 2), phnum = b.be(ehdr + (elf64 ? 0x38 : 0x2c), 2);
    const uint64_t shentsize = b.be(ehdr + (elf64 ? 0x3a : 0x2e), 2), shnum = b.be(ehdr + (elf64 ? 0x3c : 0x30), 2);
    elf.clear();
    if (const uint8_t *h = b.ptr(ehdr, ehdr_size)) put(elf, 0, h, size_t(ehdr_size));
    for (uint64_t s = 0; b.ok && s < sections; ++s) {
        const uint64_t at = 0x20 + s * 0x30;
        const uint64_t offset = m.be(at, 8), size = m.be(at + 8, 8);
        const uint64_t kind = m.be(at + 0x10, 4), segment = m.be(at + 0x14, 4), encrypted = m.be(at + 0x20, 4);
        const uint64_t key_index = m.be(at + 0x24, 4), iv_index = m.be(at + 0x28, 4), compressed = m.be(at + 0x2c, 4);
        if (kind != 2) continue;   // only program segments make the ELF
        if (segment >= phnum || !b.has(offset, size)) {
            error = "This executable's segment table is damaged.";
            return false;
        }
        const uint64_t ph = phdr + segment * phentsize;
        const uint64_t p_offset = elf64 ? b.be(ph + 0x08, 8) : b.be(ph + 0x04, 4);
        const uint64_t p_filesz = elf64 ? b.be(ph + 0x20, 8) : b.be(ph + 0x10, 4);
        std::string data = self.substr(size_t(offset), size_t(size));
        if (encrypted == 3) {
            if (key_index >= key_count || iv_index >= key_count) {
                error = "This executable's segment keys are damaged.";
                return false;
            }
            const uint8_t *k = m.ptr(keys_at + key_index * 16, 16), *iv = m.ptr(keys_at + iv_index * 16, 16);
            ctr_xor(Aes(k, 128), iv, 0, reinterpret_cast<uint8_t *>(&data[0]), data.size());
        }
        if (compressed == 2) {   // zlib: a 2-byte header, then raw deflate
            std::string out;
            out.reserve(size_t(p_filesz));
            try {
                if (data.size() < 2) throw inflate::InflateError{"short"};
                inflate::Inflater(reinterpret_cast<const unsigned char *>(data.data()) + 2, data.size() - 2, out).run();
            } catch (const inflate::InflateError &) {
                error = "A segment of this executable does not unpack (wrong key?).";
                return false;
            }
            data.swap(out);
        }
        if (!data.empty()) put(elf, p_offset, data.data(), data.size());
    }
    if (shdr && shnum)
        if (const uint8_t *h = b.ptr(shdr, shnum * shentsize)) put(elf, e_shoff, h, size_t(shnum * shentsize));
    // the program headers last: a segment's data cannot overwrite them
    if (phnum)
        if (const uint8_t *h = b.ptr(phdr, phnum * phentsize)) put(elf, e_phoff, h, size_t(phnum * phentsize));
    if (!b.ok) {
        error = "This executable is cut short or damaged.";
        return false;
    }
    return true;
}

namespace {

// A retail PS3 package: its header, and its data area read through the package's AES-CTR stream.
class Package {
public:
    bool open(const fs::path &file, const Keys &keys, std::string &error) {
        in_.open(file, std::ios::binary);
        std::string h(0x80, '\0');
        if (!in_ || !in_.read(&h[0], 0x80) || h.compare(0, 4, "\x7fPKG") != 0) {
            error = "This is not a PS3 package: " + utf8(file);
            return false;
        }
        Bytes b{h};
        if (b.be(4, 2) != 0x8000 || b.be(6, 2) != 1) {
            error = "Only retail PS3 packages can be installed.";
            return false;
        }
        if (!keys.has_pkg_key) {
            error = "The PS3 key file has no pkg-key key.";
            return false;
        }
        files_ = b.be(0x14, 4);
        data_at_ = b.be(0x20, 8);
        data_size_ = b.be(0x28, 8);
        content_id_ = h.substr(0x30, 0x30);
        content_id_ = content_id_.substr(0, content_id_.find('\0'));
        std::memcpy(iv_, h.data() + 0x70, 16);
        std::error_code ec;
        const uint64_t size = fs::file_size(file, ec);
        if (ec || data_at_ > size || data_size_ > size - data_at_ || files_ > 1000000 || files_ * 32 > data_size_) {
            error = "This PS3 package is cut short or damaged.";
            return false;
        }
        aes_.emplace_back(keys.pkg_key.data(), 128);
        return true;
    }

    // n bytes at `at` in the data area, decrypted
    bool read(uint64_t at, uint64_t n, std::string &out) {
        if (at > data_size_ || n > data_size_ - at) return false;
        const uint64_t first = at & ~uint64_t(15);
        std::string buf(size_t(at + n - first), '\0');
        in_.clear();
        in_.seekg(std::streamoff(data_at_ + first));
        if (!buf.empty() && !in_.read(&buf[0], std::streamsize(buf.size()))) return false;
        ctr_xor(aes_[0], iv_, first / 16, reinterpret_cast<uint8_t *>(&buf[0]), buf.size());
        out = buf.substr(size_t(at - first));
        return true;
    }

    uint64_t files() const { return files_; }
    const std::string &content_id() const { return content_id_; }

private:
    std::ifstream in_;
    std::vector<Aes> aes_;
    uint64_t files_ = 0, data_at_ = 0, data_size_ = 0;
    uint8_t iv_[16] = {};
    std::string content_id_;
};

struct Entry {
    std::string name;
    uint64_t offset = 0, size = 0;
    bool folder = false;
};

// a name inside the package that stays inside the title folder: relative, "/"-separated, no "." or ".." parts
bool safe_name(const std::string &name) {
    if (name.empty() || name.size() > 1024 || name[0] == '/' || name.find('\\') != std::string::npos ||
        name.find(':') != std::string::npos)
        return false;
    for (size_t at = 0; at <= name.size();) {
        size_t end = name.find('/', at);
        if (end == std::string::npos) end = name.size();
        const std::string part = name.substr(at, end - at);
        if (part.empty() || part == "." || part == "..") return false;
        at = end + 1;
    }
    return true;
}

// AES-CMAC (RFC 4493) of data under a 16-byte key
Key16 aes_cmac(const uint8_t *key, const uint8_t *data, size_t n) {
    const Aes aes(key, 128);
    uint8_t l[16] = {}, k1[16], k2[16];
    aes.encrypt(l, l);
    const auto twice = [](const uint8_t *in, uint8_t *out) {   // doubling in GF(2^128)
        for (int i = 0; i < 16; ++i) out[i] = uint8_t(in[i] << 1 | (i < 15 ? in[i + 1] >> 7 : 0));
        if (in[0] & 0x80) out[15] ^= 0x87;
    };
    twice(l, k1);
    twice(k1, k2);
    const size_t blocks = n ? (n + 15) / 16 : 1;
    uint8_t x[16] = {};
    for (size_t b = 0; b < blocks; ++b) {
        uint8_t m[16] = {};
        const size_t take = std::min<size_t>(16, n - std::min(n, b * 16));
        if (take) std::memcpy(m, data + b * 16, take);
        if (b + 1 == blocks) {
            if (take < 16) m[take] = 0x80;
            for (int i = 0; i < 16; ++i) m[i] ^= take == 16 ? k1[i] : k2[i];
        }
        for (int i = 0; i < 16; ++i) x[i] ^= m[i];
        aes.encrypt(x, x);
    }
    Key16 out;
    std::memcpy(out.data(), x, 16);
    return out;
}

// HMAC-SHA1 (RFC 2104) of data under a key of key_n bytes (at most 64)
std::array<uint8_t, 20> hmac_sha1(const uint8_t *key, size_t key_n, const uint8_t *data, size_t n) {
    uint8_t pad[64] = {};
    std::memcpy(pad, key, std::min<size_t>(key_n, 64));
    sha1::Hash h;
    std::array<uint8_t, 20> inner, out;
    for (uint8_t &c : pad) c ^= 0x36;
    h.update(pad, 64);
    h.update(data, n);
    h.finish(inner.data());
    for (uint8_t &c : pad) c ^= 0x36 ^ 0x5c;
    h.update(pad, 64);
    h.update(inner.data(), 20);
    h.finish(out.data());
    return out;
}

// Whether the licence key `rif` (from the RAP: rap_licence) opens an NPDRM data file (EDAT): its first data block's
// keyed hash must match, the check RPCS3 makes when it opens such a file with a RAP. The file layout: an 0x80-byte NPD
// header (version at 4, digest at 0x40, dev hash at 0x60), then flags, block size and file size, then the blocks'
// metadata from 0x100 (per block a hash; with flag 0x20 it precedes each block, with flag 1 (compressed) it also names
// where the block is). The block's hash key is the block's own key (the dev hash's first 12 bytes, zero in NPD version 0
// and 1, then the block number) encrypted under the licence key, once more with flag 0x10; with flag 8 it is decrypted
// with the EDAT key (the second one for NPD version 4). The hash is AES-CMAC, or HMAC-SHA1 with flag 0x10 (the full 20
// bytes with flag 0x20 as well), over the block as stored, padded to 16 bytes.
bool edat_opens(const std::string &edat, const Key16 &rif, const Keys &keys, std::string &error) {
    Bytes b{edat};
    const uint64_t version = b.be(4, 4), flags = b.be(0x80, 4), block_size = b.be(0x84, 4), file_size = b.be(0x88, 8);
    if (!b.ok || block_size == 0 || block_size > (64u << 20)) {
        error = "The package's licence file is damaged.";
        return false;
    }
    if (flags & 0x80000000u) {
        error = "The package's licence file is a debug one, not a retail licence.";
        return false;
    }
    if (file_size == 0) return true;   // nothing to decrypt (RPCS3 accepts it as well)
    const uint64_t blocks = (file_size + block_size - 1) / block_size;
    const bool compressed = flags & 1, inline_meta = flags & 0x20, twice = flags & 0x10;
    uint8_t want[20] = {};
    uint64_t at = 0, length = 0;
    if (compressed) {
        const uint8_t *m = b.ptr(0x100, 0x20);
        if (!m) { error = "The package's licence file is damaged."; return false; }
        uint8_t place[16];   // where the block is: plain in NPD version 0 and 1, else mixed with the metadata's other bytes
        for (int i = 0; i < 16; ++i) {
            const int g = i / 4, j = i % 4;
            const int first[4] = {0x0c, 0x04, 0x0c, 0x04}, second[4] = {0x08, 0x08, 0x00, 0x00};
            place[i] = version <= 1 ? m[0x10 + i] : uint8_t(m[first[g] + j] ^ m[second[g] + j] ^ m[0x10 + i]);
        }
        Bytes p{std::string(reinterpret_cast<const char *>(place), 16)};
        at = p.be(0, 8);
        length = p.be(8, 4);
        std::memcpy(want, m, 16);
    } else if (inline_meta) {
        const uint8_t *m = b.ptr(0x100, 0x20);
        if (!m) { error = "The package's licence file is damaged."; return false; }
        for (int i = 0; i < 20; ++i) want[i] = i < 16 ? uint8_t(m[i] ^ m[i + 16]) : m[i];
        at = 0x100 + 0x20;
        length = blocks == 1 && file_size % block_size ? file_size % block_size : block_size;
    } else {
        const uint8_t *m = b.ptr(0x100, 0x10);
        if (!m) { error = "The package's licence file is damaged."; return false; }
        std::memcpy(want, m, 16);
        at = 0x100 + blocks * 0x10;
        length = blocks == 1 && file_size % block_size ? file_size % block_size : block_size;
    }
    if (length > (64u << 20)) { error = "The package's licence file is damaged."; return false; }
    std::string block(size_t((length + 15) & ~uint64_t(15)), '\0');   // padded to 16 bytes with zeros past the file's end
    if (at < edat.size()) edat.copy(&block[0], std::min<size_t>(block.size(), edat.size() - size_t(at)), size_t(at));

    // the block's hash key
    uint8_t key[16] = {}, hash_key[20] = {};
    if (version > 1)
        if (const uint8_t *dev = b.ptr(0x60, 12)) std::memcpy(key, dev, 12);
    key[15] = 0;   // block 0
    const Aes lic(rif.data(), 128);
    lic.encrypt(key, key);
    if (twice) lic.encrypt(key, key);
    std::memcpy(hash_key, key, 16);
    if (flags & 8) {   // the hash key is stored encrypted under the EDAT key
        if (!keys.has_edat) { error = "RPCS3's key files have no EDAT keys."; return false; }
        cbc_decrypt(Aes((version == 4 ? keys.edat_key1 : keys.edat_key0).data(), 128), keys.edat_iv.data(), hash_key, 16);
    }
    const auto *data = reinterpret_cast<const uint8_t *>(block.data());
    bool ok;
    if (!twice) ok = std::memcmp(aes_cmac(hash_key, data, block.size()).data(), want, 16) == 0;
    else if (!inline_meta) ok = std::memcmp(hmac_sha1(hash_key, 16, data, block.size()).data(), want, 16) == 0;
    else ok = std::memcmp(hmac_sha1(hash_key, 20, data, block.size()).data(), want, 20) == 0;
    if (!ok) error = "This RAP licence does not open the package's licence file.";
    return ok;
}

bool title_id_ok(const std::string &id) {
    if (id.size() != 9) return false;
    for (size_t k = 0; k < 9; ++k)
        if (k < 4 ? !(id[k] >= 'A' && id[k] <= 'Z') : !(id[k] >= '0' && id[k] <= '9')) return false;
    return true;
}

}  // namespace

bool install_pkg(const fs::path &pkg, const fs::path &rap, const fs::path &games, const Keys &keys,
                 const std::function<bool(const std::string &elf)> &free_ok, std::string &title_id, bool &update,
                 bool &dlc, std::string &error) {
    update = dlc = false;
    Package p;
    if (!p.open(pkg, keys, error)) return false;
    const std::string &cid = p.content_id();
    title_id = cid.size() >= 16 ? cid.substr(7, 9) : std::string();
    if (!title_id_ok(title_id)) {
        error = "This PS3 package has no valid content id.";
        return false;
    }

    // the file table
    std::string table;
    if (!p.read(0, p.files() * 32, table)) {
        error = "This PS3 package's file table cannot be read.";
        return false;
    }
    std::vector<Entry> entries;
    Bytes t{table};
    for (uint64_t i = 0; i < p.files(); ++i) {
        const uint64_t at = i * 32;
        Entry e;
        const uint64_t name_at = t.be(at, 4), name_size = t.be(at + 4, 4);
        e.offset = t.be(at + 8, 8);
        e.size = t.be(at + 16, 8);
        e.folder = (t.be(at + 24, 4) & 0xff) == 4;
        if (name_size > 1024 || !p.read(name_at, name_size, e.name)) {
            error = "This PS3 package's file names cannot be read.";
            return false;
        }
        e.name = e.name.substr(0, e.name.find('\0'));
        if (!safe_name(e.name)) {
            error = "This PS3 package has a file outside its own folder: " + e.name;
            return false;
        }
        entries.push_back(e);
    }

    // the licence first: the package's own USRDIR/EBOOT.BIN must be unlocked by the RAP named after its content id, or
    // be a free update that free_ok accepts
    const auto eboot = std::find_if(entries.begin(), entries.end(), [](const Entry &e) {
        return !e.folder && e.name == "USRDIR/EBOOT.BIN";
    });
    const auto rap_named = [&] {   // the RAP chosen is <content id>.rap
        std::string ext = utf8(rap.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return char(std::tolower((unsigned char)c)); });
        if (!rap.empty() && ext == ".rap" && utf8(rap.stem()) == cid) return true;
        error = "A PS3 package is installed only with its licence: choose " + cid + ".rap" +
                (rap.empty() ? std::string() : " (the chosen file is " + utf8(rap.filename()) + ")");
        return false;
    };
    std::string self, elf;
    if (eboot == entries.end()) {   // DLC: the RAP of its content id must open its paid licence files (EDAT)
        std::vector<const Entry *> licences;
        for (const Entry &e : entries) {
            std::string npd;
            if (e.folder || e.size < 0x90 || !p.read(e.offset, 0x40, npd) || npd.compare(0, 4, std::string("NPD\0", 4)) != 0)
                continue;
            Bytes n{npd};
            const std::string id = npd.substr(0x10, 0x30);
            const uint64_t licence = n.be(8, 4) & 3;
            if (id.substr(0, id.find('\0')) == cid && (licence == 1 || licence == 2)) licences.push_back(&e);
        }
        if (licences.empty()) {
            error = "This PS3 package has no EBOOT and no licence file of its own (" + cid + "), so it is not installed.";
            return false;
        }
        Key16 licence;
        if (!rap_named() || !rap_licence(rap, keys, licence, error)) return false;
        for (const Entry *e : licences) {
            std::string edat;
            if (!p.read(e->offset, std::min<uint64_t>(e->size, 64u << 20), edat)) {
                error = "This PS3 package's licence file cannot be read: " + e->name;
                return false;
            }
            if (!edat_opens(edat, licence, keys, error)) {
                error += " (" + e->name + ")";
                return false;
            }
        }
        dlc = true;
    } else if (!p.read(eboot->offset, eboot->size, self)) {
        error = "This PS3 package's EBOOT.BIN cannot be read.";
        return false;
    }
    SelfInfo info;
    const bool known = !dlc && self_info(self, info) && info.npdrm && info.content_id == cid;
    if (dlc) {
    } else if (known && info.licence == 3) {   // free: only the updates the caller accepts
        if (!decrypt_self(self, keys, nullptr, elf, error)) return false;
        if (!free_ok || !free_ok(elf)) {
            error = "Only the game's own update packages (Uncharted 3 1.19, Uncharted 2 1.09 or 1.10) are installed "
                    "without a RAP licence, and this package is not one of them.";
            return false;
        }
        update = true;
    } else {
        if (!rap_named()) return false;
        Key16 licence;
        if (!rap_licence(rap, keys, licence, error)) return false;
        if (!known || (info.licence != 1 && info.licence != 2)) {
            error = "This PS3 package's EBOOT.BIN is not licensed by a RAP for " + cid + ".";
            return false;
        }
        if (!decrypt_self(self, keys, &licence, elf, error)) return false;
    }

    // then the files, into games/<title id>
    const fs::path root = games / title_id;
    std::error_code ec;
    fs::create_directories(root, ec);
    for (const Entry &e : entries) {
        const fs::path out = root / fs::u8path(e.name);
        if (e.folder) {
            fs::create_directories(out, ec);
            continue;
        }
        if (dlc && e.name.find('/') == std::string::npos && fs::exists(out, ec)) continue;   // the title's own
        fs::create_directories(out.parent_path(), ec);
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        std::string chunk;
        for (uint64_t at = 0; o && at < e.size; at += chunk.size()) {
            if (!p.read(e.offset + at, std::min<uint64_t>(e.size - at, 8u << 20), chunk) || chunk.empty()) {
                error = "This PS3 package is cut short: " + e.name;
                return false;
            }
            o.write(chunk.data(), std::streamsize(chunk.size()));
        }
        if (!o) {
            error = "This file cannot be written: " + utf8(out);
            return false;
        }
    }
    if (dlc) return true;
    std::ofstream o(root / "USRDIR" / "EBOOT.elf", std::ios::binary | std::ios::trunc);
    if (!o.write(elf.data(), std::streamsize(elf.size()))) {
        error = "The decrypted EBOOT cannot be written into " + utf8(root);
        return false;
    }
    return true;
}

}  // namespace ps3
