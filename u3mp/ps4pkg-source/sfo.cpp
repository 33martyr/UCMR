// sfo.cpp - PS4 param.sfo reader / writer (see sfo.h for the layout).
#include "sfo.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace ps4pkg {

static const uint8_t SFO_MAGIC[4] = {0, 'P', 'S', 'F'};

Sfo Sfo::load(const Bytes& f) {
    if (f.size() < 0x14 || std::memcmp(f.data(), SFO_MAGIC, 4) != 0) throw std::runtime_error("not a param.sfo (no \\0PSF magic)");
    Sfo s;
    s.version = rd32(f, 4);
    uint32_t key_off = rd32(f, 8), data_off = rd32(f, 12), n = rd32(f, 16);
    need(f.size(), 0x14, uint64_t(n) * 16, "sfo index");
    for (uint32_t i = 0; i < n; i++) {
        uint64_t ix = 0x14 + uint64_t(i) * 16;
        SfoEntry e;
        uint32_t ko = rd16(f, ix);
        e.fmt = rd16(f, ix + 2);
        e.len = rd32(f, ix + 4);
        e.max_len = rd32(f, ix + 8);
        uint64_t dofs = uint64_t(data_off) + rd32(f, ix + 12);
        uint64_t k = uint64_t(key_off) + ko;
        while (k < f.size() && f[k]) e.key += char(f[k++]);
        if (k >= f.size()) throw std::runtime_error("sfo key not terminated");
        if (e.len > e.max_len) throw std::runtime_error("sfo entry " + e.key + ": length above max length");
        need(f.size(), dofs, e.max_len, "sfo data");
        e.data.assign(f.begin() + dofs, f.begin() + dofs + e.max_len);
        s.entries.push_back(std::move(e));
    }
    return s;
}

Bytes Sfo::save() const {
    Bytes keys;
    std::vector<uint32_t> key_ofs;
    for (const auto& e : entries) {
        key_ofs.push_back(uint32_t(keys.size()));
        keys.insert(keys.end(), e.key.begin(), e.key.end());
        keys.push_back(0);
    }
    keys.resize(align_up(keys.size(), 4), 0);
    uint32_t n = uint32_t(entries.size());
    uint32_t key_off = 0x14 + n * 16;
    uint32_t data_off = key_off + uint32_t(keys.size());
    Bytes out(SFO_MAGIC, SFO_MAGIC + 4);
    put<uint32_t>(out, version);
    put<uint32_t>(out, key_off);
    put<uint32_t>(out, data_off);
    put<uint32_t>(out, n);
    uint32_t dpos = 0;
    for (uint32_t i = 0; i < n; i++) {
        const auto& e = entries[i];
        if (key_ofs[i] > 0xffff) throw std::runtime_error("sfo key table too large");
        put<uint16_t>(out, uint16_t(key_ofs[i]));
        put<uint16_t>(out, e.fmt);
        put<uint32_t>(out, e.len);
        put<uint32_t>(out, e.max_len);
        put<uint32_t>(out, dpos);
        dpos += e.max_len;
    }
    out.insert(out.end(), keys.begin(), keys.end());
    for (const auto& e : entries) {
        Bytes d = e.data;
        d.resize(e.max_len, 0);
        out.insert(out.end(), d.begin(), d.end());
    }
    return out;
}

const SfoEntry* Sfo::find(const std::string& key) const {
    for (const auto& e : entries)
        if (e.key == key) return &e;
    return nullptr;
}

SfoEntry* Sfo::find_mut(const std::string& key) { return const_cast<SfoEntry*>(find(key)); }

std::optional<std::string> Sfo::get_string(const std::string& key) const {
    const SfoEntry* e = find(key);
    if (!e || e->fmt == SFO_INT32) return std::nullopt;
    std::string s(e->data.begin(), e->data.begin() + e->len);
    while (!s.empty() && s.back() == 0) s.pop_back();
    return s;
}

std::optional<uint32_t> Sfo::get_int(const std::string& key) const {
    const SfoEntry* e = find(key);
    if (!e || e->fmt != SFO_INT32 || e->max_len < 4) return std::nullopt;
    return rd32(e->data, 0);
}

SfoEntry& Sfo::insert_sorted(SfoEntry e) {
    size_t at = 0;
    while (at < entries.size() && entries[at].key < e.key) at++;
    return *entries.insert(entries.begin() + at, std::move(e));
}

void Sfo::set_string(const std::string& key, const std::string& value, uint32_t max_len, uint16_t fmt) {
    SfoEntry* e = find_mut(key);
    if (!e) {
        SfoEntry n;
        n.key = key;
        n.fmt = fmt;
        uint32_t len = uint32_t(value.size()) + (fmt == SFO_UTF8 ? 1 : 0);
        n.max_len = max_len ? max_len : uint32_t(align_up(len, 4));
        e = &insert_sorted(std::move(n));
    }
    if (e->fmt == SFO_INT32) throw std::runtime_error("sfo key " + key + " holds an int, not a string");
    uint32_t len = uint32_t(value.size()) + (e->fmt == SFO_UTF8 ? 1 : 0);
    if (len > e->max_len) throw std::runtime_error("sfo value for " + key + " longer than its max length");
    e->len = len;
    e->data.assign(e->max_len, 0);
    std::memcpy(e->data.data(), value.data(), value.size());
}

void Sfo::set_int(const std::string& key, uint32_t value) {
    SfoEntry* e = find_mut(key);
    if (!e) {
        SfoEntry n;
        n.key = key;
        n.fmt = SFO_INT32;
        n.max_len = 4;
        e = &insert_sorted(std::move(n));
    }
    if (e->fmt != SFO_INT32) throw std::runtime_error("sfo key " + key + " holds a string, not an int");
    e->len = 4;
    e->data.assign(e->max_len, 0);
    wr32(e->data, 0, value);
}

std::string Sfo::value_text(const SfoEntry& e) {
    char buf[32];
    if (e.fmt == SFO_INT32 && e.max_len >= 4) {
        std::snprintf(buf, sizeof buf, "0x%08x", unsigned(rd32(e.data, 0)));
        return buf;
    }
    std::string s(e.data.begin(), e.data.begin() + e.len);
    while (!s.empty() && s.back() == 0) s.pop_back();
    std::string out;
    for (unsigned char c : s) {
        if (c >= 0x20 && c != 0x7f) out += char(c);
        else { std::snprintf(buf, sizeof buf, "\\x%02x", c); out += buf; }
    }
    return out;
}

}  // namespace ps4pkg
