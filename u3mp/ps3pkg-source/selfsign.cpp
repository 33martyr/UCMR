// selfsign.cpp - see selfsign.h. All numbers in a SELF are big-endian. Layout of what is written (each part starts on
// a 16-byte boundary):
//   file header (0x20): "SCE\0", version 2, key revision, kind 1 (SELF), where the metadata starts (counted after this
//     header), header size, size of the data
//   offsets (0x50): format 3, then where the app info, ELF header, program headers, section headers' data, section
//     infos, version record and control records are, and the control records' size
//   app info (0x20), ELF header, program headers, one section info per program header, version record (0x10),
//   control records: flags, digest (SHA-1 of the ELF, firmware version), NPD record
//   metadata info (0x40: section key, IV), metadata header (0x20), one section header (0x30) per data section, the
//     keys (per section: its hash, its HMAC key, then its AES key and IV if encrypted), capability flags (0x30),
//     signature (0x30); the whole header is padded to a multiple of 0x80
//   data sections: each program header's bytes, then the ELF's section headers
//   NP signature (0x30) after the data, the file first padded to 16 bytes
// The metadata info is encrypted with the key revision's keys and then with the free licence key; everything after it
// in the header with the section key; each program header's bytes with their own key.
#include "selfsign.h"

#include "sha1.h"

#include <cstring>
#include <stdexcept>

namespace ps3pkg {

namespace {

constexpr uint16_t KEY_REVISION = 0x000A;   // the NPDRM keys of firmware 3.55
constexpr uint32_t SELF_NPDRM = 8, LICENCE_FREE = 3, NPD_MAGIC = 0x4E504400;
constexpr uint64_t FIRMWARE_355 = 35500;      // the digest record's firmware version (3.55, written in decimal)
constexpr size_t CURVE_SIZE = 121, CURVES = 64;

uint16_t r16(const Bytes &b, size_t o) { return uint16_t(b.at(o) << 8 | b.at(o + 1)); }
uint32_t r32(const Bytes &b, size_t o) { return uint32_t(r16(b, o)) << 16 | r16(b, o + 2); }
uint64_t r64(const Bytes &b, size_t o) { return uint64_t(r32(b, o)) << 32 | r32(b, o + 4); }
void w16(Bytes &b, size_t o, uint16_t v) { b.at(o) = uint8_t(v >> 8), b.at(o + 1) = uint8_t(v); }
void w32(Bytes &b, size_t o, uint32_t v) { w16(b, o, uint16_t(v >> 16)), w16(b, o + 2, uint16_t(v)); }
void w64(Bytes &b, size_t o, uint64_t v) { w32(b, o, uint32_t(v >> 32)), w32(b, o + 4, uint32_t(v)); }
size_t up(size_t v, size_t a) { return (v + a - 1) / a * a; }

// ---- RPCS3's key files ----

std::vector<uint8_t> hex(const std::string &s) {
    std::vector<uint8_t> v;
    for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back(uint8_t(std::stoul(s.substr(i, 2), nullptr, 16)));
    return v;
}

// key_vault.h: constexpr u8 NAME[0x..] = { 0x.., ... };
std::vector<uint8_t> header_array(const std::string &text, const std::string &name) {
    const size_t at = text.find("constexpr u8 " + name + "[");
    if (at == std::string::npos) return {};
    const size_t open = text.find('{', at), close = text.find('}', at);
    if (open == std::string::npos || close == std::string::npos || close < open) return {};
    std::vector<uint8_t> v;
    for (size_t i = text.find("0x", open); i != std::string::npos && i < close; i = text.find("0x", i + 2))
        v.push_back(uint8_t(std::stoul(text.substr(i + 2, 2), nullptr, 16)));
    return v;
}

// key_vault.cpp: sk_NPDRM_arr.emplace_back(version, version, revision, type, "erk", "riv", "pub", "priv", curve);
bool npdrm_entry(const std::string &text, uint16_t revision, std::vector<std::string> &fields) {
    const std::string call = "sk_NPDRM_arr.emplace_back(";
    for (size_t at = text.find(call); at != std::string::npos; at = text.find(call, at + 1)) {
        const size_t end = text.find(')', at);
        if (end == std::string::npos) return false;
        std::vector<std::string> f(1);
        for (size_t i = at + call.size(); i < end; ++i) {
            const char c = text[i];
            if (c == ',') f.emplace_back();
            else if (c != '"' && c != ' ' && c != '\t' && c != '\r' && c != '\n') f.back() += c;
        }
        if (f.size() == 9 && std::stoul(f[2], nullptr, 16) == revision) {
            fields = f;
            return true;
        }
    }
    return false;
}

Curve curve_at(const Bytes &table, size_t index) {   // the table keeps every value bit-inverted
    Curve c;
    const uint8_t *p = table.data() + index * CURVE_SIZE;
    auto take = [&](uint8_t *out, size_t n) {
        for (size_t i = 0; i < n; ++i) out[i] = uint8_t(~*p++);
    };
    take(c.p.data(), 20), take(c.a.data(), 20), take(c.b.data(), 20), take(c.n.data(), 21), take(c.gx.data(), 20), take(c.gy.data(), 20);
    return c;
}

// ---- random bytes: SHA-1 over the caller's random bytes and a counter ----

class Stream {
public:
    explicit Stream(const Bytes &seed) : seed_(seed) {}
    void fill(uint8_t *out, size_t n) {
        while (n) {
            if (used_ == block_.size()) {
                Bytes in = seed_;
                for (int i = 0; i < 8; ++i) in.push_back(uint8_t(counter_ >> (8 * i)));
                ++counter_;
                block_ = sha1(in.data(), in.size());
                used_ = 0;
            }
            *out++ = block_[used_++], --n;
        }
    }

private:
    Bytes seed_;
    uint64_t counter_ = 0;
    std::array<uint8_t, 20> block_{};
    size_t used_ = 20;
};

// the key that encrypts the metadata info of a free-licence NPDRM SELF
void licence_key(const SignKeys &k, uint8_t out[16]) {
    const Aes aes(k.klic_key, 128);
    aes.decrypt(k.klic_free, out);
}

struct Elf {
    uint64_t phoff = 0, shoff = 0;
    uint16_t phnum = 0, shnum = 0, shentsize = 0;
    struct Ph {
        uint32_t type;
        uint64_t offset, filesz;
    };
    std::vector<Ph> ph;
};
Elf parse_elf(const Bytes &elf) {
    if (elf.size() < 0x40 || r32(elf, 0) != 0x7F454C46 || elf[4] != 2) throw std::runtime_error("the patched EBOOT is not a 64-bit ELF");
    Elf e;
    e.phoff = r64(elf, 0x20), e.shoff = r64(elf, 0x28);
    e.phnum = r16(elf, 0x38), e.shentsize = r16(elf, 0x3A), e.shnum = r16(elf, 0x3C);
    if (r16(elf, 0x36) != 0x38 || e.phoff > elf.size() || e.phnum * 0x38ull > elf.size() - e.phoff)
        throw std::runtime_error("the patched EBOOT's program headers are damaged");
    if (e.shnum && (e.shoff > elf.size() || uint64_t(e.shnum) * e.shentsize > elf.size() - e.shoff))
        throw std::runtime_error("the patched EBOOT's section headers are damaged");
    for (uint16_t i = 0; i < e.phnum; ++i) {
        const size_t p = e.phoff + i * 0x38ull;
        Elf::Ph ph{r32(elf, p), r64(elf, p + 8), r64(elf, p + 0x20)};
        if (ph.offset > elf.size() || ph.filesz > elf.size() - ph.offset) throw std::runtime_error("a program header of the patched EBOOT lies outside it");
        e.ph.push_back(ph);
    }
    return e;
}
bool encrypted_kind(uint32_t type) { return type == 1 || type == 0x700000A4 || type == 0x700000A8; }   // load, PRX relocations

}  // namespace

std::string load_sign_keys(const std::string &key_vault_h, const std::string &key_vault_cpp, const Bytes &ldr_curves, SignKeys &k) {
    std::vector<std::string> f;
    if (!npdrm_entry(key_vault_cpp, KEY_REVISION, f)) return "RPCS3's key_vault.cpp has no NPDRM key of revision 0x000A";
    const auto erk = hex(f[4]), riv = hex(f[5]), pub = hex(f[6]), priv = hex(f[7]);
    if (erk.size() != 32 || riv.size() != 16 || pub.size() != 40 || priv.size() != 21) return "RPCS3's NPDRM key of revision 0x000A is not complete";
    k.revision = KEY_REVISION;
    std::memcpy(k.erk, erk.data(), 32), std::memcpy(k.riv, riv.data(), 16), std::memcpy(k.pub, pub.data(), 40), std::memcpy(k.priv, priv.data(), 21);
    const unsigned long curve = std::stoul(f[8], nullptr, 16);

    struct Named {
        const char *name;
        uint8_t *out;
        size_t size;
    } named[] = {{"NP_KLIC_FREE", k.klic_free, 16}, {"NP_KLIC_KEY", k.klic_key, 16}, {"NP_OMAC_KEY_3", k.np_tid, 16}, {"NP_OMAC_KEY_2", k.np_ci, 16},
                 {"VSH_CURVE_P", k.vsh.p.data(), 20}, {"VSH_CURVE_A", k.vsh.a.data(), 20}, {"VSH_CURVE_B", k.vsh.b.data(), 20},
                 {"VSH_CURVE_N", k.vsh.n.data(), 21}, {"VSH_CURVE_GX", k.vsh.gx.data(), 20}, {"VSH_CURVE_GY", k.vsh.gy.data(), 20}};
    for (const Named &n : named) {
        const auto v = header_array(key_vault_h, n.name);
        if (v.size() != n.size) return std::string("RPCS3's key_vault.h has no ") + n.name;
        std::memcpy(n.out, v.data(), n.size);
    }

    if (ldr_curves.size() != CURVES * CURVE_SIZE) return "data/ldr_curves is not the loader's curve table (" + std::to_string(ldr_curves.size()) + " bytes)";
    if (curve >= CURVES) return "RPCS3's NPDRM key names an unknown curve";
    k.curve = curve_at(ldr_curves, curve);
    if (std::memcmp(ec_public(k.curve, k.priv).data(), k.pub, 40) != 0) return "data/ldr_curves does not match RPCS3's keys";
    return "";
}

SelfIdentity identity_of(const Bytes &self) {
    if (self.size() < 0x80 || r32(self, 0) != 0x53434500 || r16(self, 10) != 1) throw std::runtime_error("the update's EBOOT.BIN is not a SELF");
    SelfIdentity id;
    const size_t ai = r64(self, 0x28), ci = r64(self, 0x58), cs = r64(self, 0x60);
    if (ai + 0x20 > self.size() || ci > self.size() || cs > self.size() - ci) throw std::runtime_error("the update's EBOOT.BIN has damaged headers");
    if (r32(self, ai + 12) != SELF_NPDRM) throw std::runtime_error("the update's EBOOT.BIN is not an NPDRM executable");
    id.auth_id = r64(self, ai), id.vendor_id = r32(self, ai + 8), id.app_version = r64(self, ai + 16);
    bool flags = false, digest = false, npd = false;
    for (size_t c = ci; c + 16 <= ci + cs;) {
        const uint32_t type = r32(self, c), size = r32(self, c + 4);
        if (size < 16 || c + size > ci + cs) break;
        if (type == 1 && size >= 0x30) std::memcpy(id.ctrl_flags, &self[c + 16], 0x20), flags = true;
        if (type == 2 && size >= 0x40) std::memcpy(id.digest1, &self[c + 16], 0x14), digest = true;
        if (type == 3 && size >= 0x90 && r32(self, c + 16) == NPD_MAGIC) id.np_app_type = r32(self, c + 16 + 12), npd = true;
        c += size;
    }
    if (!flags || !digest || !npd) throw std::runtime_error("the update's EBOOT.BIN lacks its control records");
    return id;
}

void npd_hashes(const uint8_t npd[0x80], const std::string &real_name, const SignKeys &k, uint8_t cid_name[16], uint8_t header[16]) {
    Bytes in(npd + 0x10, npd + 0x40);   // the content id
    in.insert(in.end(), real_name.begin(), real_name.end());
    const auto a = aes_cmac(k.np_tid, in.data(), in.size());
    std::memcpy(cid_name, a.data(), 16);
    uint8_t key[16], copy[0x60];
    for (int i = 0; i < 16; ++i) key[i] = k.np_ci[i] ^ k.klic_free[i];
    std::memcpy(copy, npd, 0x60);
    std::memcpy(copy + 0x50, cid_name, 16);   // the header check covers the first check value
    const auto b = aes_cmac(key, copy, 0x60);
    std::memcpy(header, b.data(), 16);
}

Bytes sign_self(const Bytes &elf, const SelfIdentity &id, const std::string &content_id, const SignKeys &k, const Bytes &random) {
    if (content_id.size() != 36) throw std::runtime_error("the content id must have 36 characters: " + content_id);
    const Elf e = parse_elf(elf);
    Stream rnd(random);

    // the data sections: each program header's bytes, then the section headers (not encrypted)
    struct Section {
        uint64_t from, size;   // in the ELF
        bool phdr, encrypted;
        uint32_t index;
        size_t at = 0, key = 0;   // in the file; first key's index
    };
    std::vector<Section> secs;
    for (uint32_t i = 0; i < e.phnum; ++i) secs.push_back({e.ph[i].offset, e.ph[i].filesz, true, true, i});
    if (e.shnum) secs.push_back({e.shoff, uint64_t(e.shnum) * e.shentsize, false, false, uint32_t(secs.size() + 1)});

    // where everything goes
    const size_t at_info = 0x20, at_app = 0x70, at_elf = 0x90, at_ph = up(at_elf + 0x40, 16);
    const size_t at_si = up(at_ph + e.phnum * 0x38ull, 16), at_sv = up(at_si + e.phnum * 0x20ull, 16);
    const size_t at_ci = up(at_sv + 0x10, 16), ci_size = 0x30 + 0x40 + 0x90;
    const size_t at_meta = up(at_ci + ci_size, 16), at_mh = at_meta + 0x40, at_sh = at_mh + 0x20;
    size_t keys = 0;
    for (Section &s : secs) s.key = keys, keys += s.encrypted ? 8 : 6;
    const size_t at_keys = up(at_sh + secs.size() * 0x30, 16), at_oh = up(at_keys + keys * 16, 16), at_sig = up(at_oh + 0x30, 16);
    const size_t header = up(at_sig + 0x30, 0x80);
    size_t data_end = header;
    for (Section &s : secs) s.at = data_end, data_end = up(s.at + s.size, 16);
    const size_t last_end = secs.empty() ? header : secs.back().at + secs.back().size;

    Bytes out(data_end > last_end ? data_end : last_end);
    w32(out, 0, 0x53434500);
    w32(out, 4, 2);
    w16(out, 8, k.revision);
    w16(out, 10, 1);
    w32(out, 12, uint32_t(at_meta - 0x20));
    w64(out, 16, header);
    w64(out, 24, last_end - header);
    w64(out, at_info, 3);
    w64(out, at_info + 0x08, at_app);
    w64(out, at_info + 0x10, at_elf);
    w64(out, at_info + 0x18, at_ph);
    w64(out, at_info + 0x20, e.shnum ? secs.back().at : 0);
    w64(out, at_info + 0x28, at_si);
    w64(out, at_info + 0x30, at_sv);
    w64(out, at_info + 0x38, at_ci);
    w64(out, at_info + 0x40, ci_size);
    w64(out, at_app, id.auth_id);
    w32(out, at_app + 8, id.vendor_id);
    w32(out, at_app + 12, SELF_NPDRM);
    w64(out, at_app + 16, id.app_version);
    std::memcpy(&out[at_elf], elf.data(), 0x40);
    std::memcpy(&out[at_ph], &elf[e.phoff], e.phnum * 0x38ull);
    for (uint32_t i = 0; i < e.phnum; ++i) {   // section infos: where each program header's bytes are
        const size_t p = at_si + i * 0x20ull;
        w64(out, p, secs[i].at);
        w64(out, p + 8, secs[i].size);
        w32(out, p + 16, 1);   // not compressed
        w32(out, p + 28, encrypted_kind(e.ph[i].type) ? 1 : 0);
    }
    w32(out, at_sv, 1);   // version record: kind 1, not present, size 0x10
    w32(out, at_sv + 8, 0x10);

    // control records
    size_t c = at_ci;
    w32(out, c, 1), w32(out, c + 4, 0x30), w64(out, c + 8, 1);
    std::memcpy(&out[c + 16], id.ctrl_flags, 0x20);
    c += 0x30;
    w32(out, c, 2), w32(out, c + 4, 0x40), w64(out, c + 8, 1);
    std::memcpy(&out[c + 16], id.digest1, 0x14);
    const auto elf_hash = sha1(elf.data(), elf.size());
    std::memcpy(&out[c + 16 + 0x14], elf_hash.data(), 0x14);
    w64(out, c + 16 + 0x28, FIRMWARE_355);
    c += 0x40;
    w32(out, c, 3), w32(out, c + 4, 0x90), w64(out, c + 8, 0);
    uint8_t *npd = &out[c + 16];
    w32(out, c + 16, NPD_MAGIC);
    w32(out, c + 16 + 4, 1);
    w32(out, c + 16 + 8, LICENCE_FREE);
    w32(out, c + 16 + 12, id.np_app_type);
    std::memcpy(npd + 0x10, content_id.data(), content_id.size());
    rnd.fill(npd + 0x40, 16);
    npd_hashes(npd, "EBOOT.BIN", k, npd + 0x50, npd + 0x60);

    // metadata: info, header, section headers, keys, capability flags
    uint8_t *info = &out[at_meta];
    rnd.fill(info, 16);
    rnd.fill(info + 32, 16);
    w64(out, at_mh, at_sig);
    w32(out, at_mh + 8, 1);
    w32(out, at_mh + 12, uint32_t(secs.size()));
    w32(out, at_mh + 16, uint32_t(keys));
    w32(out, at_mh + 20, 0x30);
    Bytes key_bytes(keys * 16);
    rnd.fill(key_bytes.data(), key_bytes.size());
    for (size_t i = 0; i < secs.size(); ++i) {
        const Section &s = secs[i];
        const size_t h = at_sh + i * 0x30;
        w64(out, h, s.at);
        w64(out, h + 8, s.size);
        w32(out, h + 16, s.phdr ? 2 : 1);
        w32(out, h + 20, s.index);
        w32(out, h + 24, 2);   // hashed
        w32(out, h + 28, uint32_t(s.key));
        w32(out, h + 32, s.encrypted ? 3 : 1);
        w32(out, h + 36, s.encrypted ? uint32_t(s.key + 6) : 0xFFFFFFFF);
        w32(out, h + 40, s.encrypted ? uint32_t(s.key + 7) : 0xFFFFFFFF);
        w32(out, h + 44, 1);   // not compressed
        uint8_t *hash = &key_bytes[s.key * 16];
        const auto mac = hmac_sha1(hash + 0x20, 0x40, elf.data() + s.from, s.size);
        std::memset(hash, 0, 0x20);
        std::memcpy(hash, mac.data(), 20);
        std::memcpy(&out[s.at], elf.data() + s.from, s.size);
    }
    std::memcpy(&out[at_keys], key_bytes.data(), key_bytes.size());
    w32(out, at_oh, 1), w32(out, at_oh + 4, 0x30), w64(out, at_oh + 8, 0);   // capability flags of an NPDRM executable
    w64(out, at_oh + 16 + 16, 0x3B);
    w32(out, at_oh + 16 + 24, 1);
    w32(out, at_oh + 16 + 28, 0x2000);

    // signature over the header up to it
    const auto header_hash = sha1(out.data(), at_sig);
    uint8_t nonce[21];
    rnd.fill(nonce, sizeof nonce);
    ecdsa_sign(k.curve, k.priv, header_hash.data(), nonce, &out[at_sig], &out[at_sig + 21]);

    // encryption: the sections, the header after the metadata info, the metadata info
    for (const Section &s : secs)
        if (s.encrypted) aes_ctr(Aes(&key_bytes[(s.key + 6) * 16], 128), &key_bytes[(s.key + 7) * 16], &out[s.at], s.size);
    aes_ctr(Aes(info, 128), info + 32, &out[at_mh], header - at_mh);
    aes_cbc_encrypt(Aes(k.erk, 256), k.riv, info, 0x40);
    uint8_t lk[16], zero[16] = {};
    licence_key(k, lk);
    aes_cbc_encrypt(Aes(lk, 128), zero, info, 0x40);

    // the NP signature after the data. Its key is not public; consoles with PS3HEN or custom firmware do not check it.
    out.resize(up(out.size(), 16));
    const auto file_hash = sha1(out.data(), out.size());
    uint8_t zero_key[21] = {}, r[21], s[21];
    rnd.fill(nonce, sizeof nonce);
    ecdsa_sign(k.vsh, zero_key, file_hash.data(), nonce, r, s);
    out.insert(out.end(), r + 1, r + 21);
    out.insert(out.end(), s + 1, s + 21);
    out.insert(out.end(), file_hash.begin() + 12, file_hash.end());
    return out;
}

std::string check_signed_self(const Bytes &in, const Bytes &elf, const SignKeys &k) {
    try {
        Bytes f = in;
        if (r32(f, 0) != 0x53434500 || r16(f, 8) != k.revision || r16(f, 10) != 1) return "not a SELF of key revision 0x000A";
        const size_t at_meta = 0x20 + r32(f, 12), header = r64(f, 16), at_mh = at_meta + 0x40;
        uint8_t *info = &f.at(at_meta);
        uint8_t lk[16], zero[16] = {};
        licence_key(k, lk);
        aes_cbc_decrypt(Aes(lk, 128), zero, info, 0x40);
        aes_cbc_decrypt(Aes(k.erk, 256), k.riv, info, 0x40);
        aes_ctr(Aes(info, 128), info + 32, &f.at(at_mh), header - at_mh);
        const size_t at_sig = r64(f, at_mh), sections = r32(f, at_mh + 12), keys = r32(f, at_mh + 16);
        const size_t at_keys = up(at_mh + 0x20 + sections * 0x30, 16);
        const auto hash = sha1(f.data(), at_sig);
        if (!ecdsa_verify(k.curve, k.pub, hash.data(), &f.at(at_sig), &f.at(at_sig + 21))) return "the header signature does not verify";
        const Elf e = parse_elf(elf);
        for (size_t i = 0; i < sections; ++i) {
            const size_t h = at_mh + 0x20 + i * 0x30;
            const size_t at = r64(f, h), size = r64(f, h + 8), sha = r32(f, h + 28), key = r32(f, h + 36), iv = r32(f, h + 40);
            const bool phdr = r32(f, h + 16) == 2, enc = r32(f, h + 32) == 3;
            if (sha + 6 > keys || (enc && (key >= keys || iv >= keys))) return "section " + std::to_string(i) + " names a key that is not there";
            Bytes data(f.begin() + at, f.begin() + at + size);
            if (enc) aes_ctr(Aes(&f.at(at_keys + key * 16), 128), &f.at(at_keys + iv * 16), data.data(), data.size());
            const auto mac = hmac_sha1(&f.at(at_keys + (sha + 2) * 16), 0x40, data.data(), data.size());
            if (std::memcmp(mac.data(), &f.at(at_keys + sha * 16), 20) != 0) return "section " + std::to_string(i) + "'s hash does not match";
            const uint64_t from = phdr ? e.ph.at(r32(f, h + 20)).offset : e.shoff;
            if (from + size > elf.size() || std::memcmp(data.data(), elf.data() + from, size) != 0) return "section " + std::to_string(i) + " does not hold the ELF's bytes";
        }
        const size_t ci = r64(f, 0x58);
        const uint8_t *npd = &f.at(ci + 0x30 + 0x40 + 16);
        uint8_t a[16], b[16];
        npd_hashes(npd, "EBOOT.BIN", k, a, b);
        if (std::memcmp(a, npd + 0x50, 16) || std::memcmp(b, npd + 0x60, 16)) return "the NPD record's check values do not match";
        const auto elf_hash = sha1(elf.data(), elf.size());
        if (std::memcmp(elf_hash.data(), &f.at(ci + 0x30 + 16 + 0x14), 20)) return "the digest record does not match the ELF";
        return "";
    } catch (const std::exception &x) {
        return std::string("cannot be read: ") + x.what();
    }
}

}  // namespace ps3pkg
