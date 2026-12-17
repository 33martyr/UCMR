// Recipe step convert-banks: overlay-r3 sound1/banks/ps4, the 124 PS3 sound banks converted to the PS4 SCREAM format, and
// two PS4 banks with the PS3 sounds they lack added (bullet-impacts, phys-weldingtank).
// Replaces convert_banks.py and bnkconv.py.
//   u3fix sound-banks --project P --job J --ps3-disc D --ps3-update D [--ps4 D] [--out DIR] [--backup DIR] [--only a.bnk,b.bnk]
//                     [--ffmpeg EXE] [--jobs N] [--force] [--apply]
// banks_list.json (job folder): output name, archive (disc:build/main/sound1/banks.psarc, disc:goty-dlc.psarc,
// update:dlc-patch18.psarc), entry, reference sha256, and "ps4" in a fifth column for a bank written as the PS4 retail
// bank (--ps4) with the sounds of the converted PS3 bank that it lacks added (sound_bank_add). adsr_env.json: the
// original converter's SPU ADSR -> PS4 envelope table (142 pairs learned from retail bank pairs) with its nearest-pair
// fallback.
//
// PS3 bank (SBlk v4 / v5, big endian) -> PS4 (SBlk v13, little endian): the sound table (12 -> 0x24 bytes), the grain
// table (data grains point into the grain data, others keep three u8 params or a u24), the grain data blocks by type
// (1 sample grains with the pitch as a PS4 rate and the envelope, 0x2d stream grains, 4 / 5 / 6 / 7 / 0x2f / 0x30 /
// 0x32 records), the name table and the audio: every sample kept in its own codec with the PS4 sample header of that
// codec (see sample_header below): PS-ADPCM frames copied, MP3 kept as MP3, PCM16 byte-swapped. No re-encoding, no
// ffmpeg (--ffmpeg is accepted and ignored).
// Dry run by default; --apply backs replaced files up once to work/backup-sound-banks. Idempotent: a bank at the
// reference sha256 (banks_list.json) is left alone unless --force.
#include "json.h"
#include "proc.hpp"
#include "psarc.hpp"
#include "u3fix.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>

#ifdef _WIN32
#include <windows.h>   // nothing of it is used: kept so the Windows build stays as it was
#endif

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace u3 {
namespace {

uint32_t rbe32(const Bytes &d, size_t o) {
    if (o + 4 > d.size()) throw Stop("struct.error: unpack_from requires a buffer of at least 4 bytes");
    return be32(d, o);
}
uint16_t rbe16(const Bytes &d, size_t o) {
    if (o + 2 > d.size()) throw Stop("struct.error: unpack_from requires a buffer of at least 2 bytes");
    return uint16_t(d[o] << 8 | d[o + 1]);
}
uint32_t rle32(const Bytes &d, size_t o) {
    return uint32_t(d[o]) | uint32_t(d[o + 1]) << 8 | uint32_t(d[o + 2]) << 16 | uint32_t(d[o + 3]) << 24;
}
uint16_t rle16(const Bytes &d, size_t o) { return uint16_t(d[o] | d[o + 1] << 8); }
Bytes sub(const Bytes &d, size_t a, size_t b) {   // d[a:b]
    a = std::min(a, d.size());
    b = std::min(std::max(a, b), d.size());
    return Bytes(d.begin() + std::ptrdiff_t(a), d.begin() + std::ptrdiff_t(b));
}
void le32(Bytes &o, uint32_t v) { for (int k = 0; k < 4; k++) o.push_back(uint8_t(v >> (8 * k))); }
void le16(Bytes &o, uint32_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }
void set32(Bytes &o, size_t at, uint32_t v) { for (int k = 0; k < 4; k++) o.at(at + size_t(k)) = uint8_t(v >> (8 * k)); }
void app(Bytes &o, const Bytes &b) { o.insert(o.end(), b.begin(), b.end()); }
uint32_t quiet(uint32_t v) { return ((v & 0x7f800000u) == 0x7f800000u && (v & 0x7fffffu)) ? v | 0x400000u : v; }
uint32_t f32bits(double d) {   // struct.pack('<f', d)
    const float f = float(d);
    uint32_t v;
    std::memcpy(&v, &f, 4);
    return quiet(v);
}
double f32val(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return double(f);
}
Bytes sw32(const Bytes &b) {   // big-endian u32 words -> little endian (a partial word at the end kept)
    Bytes o = b;
    for (size_t i = 0; i + 4 <= o.size(); i += 4) std::reverse(o.begin() + std::ptrdiff_t(i), o.begin() + std::ptrdiff_t(i + 4));
    return o;
}

const uint32_t ONE = 0x3f800000;
const std::set<int> SWAP24 = {0x1a, 0x1c, 0x1d, 0x20, 0x25};
const std::set<int> DATA_TYPES = {1, 4, 5, 6, 7, 0x2d, 0x2f, 0x30, 0x32};

// the ADSR1:ADSR2 -> envelope table, in the file's order
std::vector<std::pair<std::pair<uint32_t, uint32_t>, std::string>> g_env;
Bytes envelope(uint32_t a1, uint32_t a2) {   // PS4 envelope words 0..13 (word 0 is always 0)
    const std::string *v = nullptr;
    for (const auto &[k, h] : g_env)
        if (k.first == a1 && k.second == a2) { v = &h; break; }
    if (!v) {   // the original converter's fallback: the nearest learned pair (same modes, closest rates)
        std::optional<int64_t> best;
        for (const auto &[k, h] : g_env) {
            const uint32_t b1 = k.first, b2 = k.second;
            auto ad = [](int64_t x) { return x < 0 ? -x : x; };
            const int64_t d = ad(int64_t((a1 >> 8) & 0x7f) - int64_t((b1 >> 8) & 0x7f)) + ad(int64_t((a1 >> 4) & 15) - int64_t((b1 >> 4) & 15)) * 2 +
                              ad(int64_t(a1 & 15) - int64_t(b1 & 15)) * 2 + ad(int64_t((a2 >> 6) & 0x7f) - int64_t((b2 >> 6) & 0x7f)) +
                              ad(int64_t(a2 & 31) - int64_t(b2 & 31)) * 2 + (((a1 ^ b1) & 0x8000) || ((a2 ^ b2) & 0xe020) ? 100 : 0);
            if (!best || d < *best) best = d, v = &h;
        }
        if (!v) throw Stop("TypeError: 'NoneType' object is not subscriptable");
    }
    Bytes o(4, 0);
    for (size_t i = 0; i + 1 < v->size(); i += 2) o.push_back(uint8_t(std::stoul(v->substr(i, 2), nullptr, 16)));
    return o;
}

// type-1 / 0x2d record list after the base words, up to the (0, 0) terminator
Bytes conv_records(const Bytes &b, size_t pos) {
    Bytes out;
    while (pos + 8 <= b.size()) {
        const uint32_t t = be32(b, pos), sz = be32(b, pos + 4);
        if (t == 0 && sz == 0) break;
        if (sz < 8 || pos + sz > b.size()) break;
        const Bytes body = sub(b, pos + 8, pos + sz);
        if (t == 1) {   // filter: u16 pair, f freq, f q / bandwidth, f gain, u32 mode
            const uint16_t x0 = rbe16(body, 0), x1 = rbe16(body, 2);
            double fa = f32val(rbe32(body, 4)), fb = f32val(rbe32(body, 8));
            const double fc = f32val(rbe32(body, 12));
            if (!std::isfinite(fa + 0.5)) throw Stop("ValueError: cannot convert float NaN to integer");
            fa = std::trunc(fa + 0.5);   // the PS4 filter frequency is a whole number of Hz
            const uint32_t mode = rbe32(body, 16);
            if (mode == 7 || mode == 8) fb = f32val(f32bits(fb)) / 12.0;
            le32(out, 1);
            le32(out, 0x1c);
            le16(out, x0);
            le16(out, x1);
            le32(out, f32bits(fa));
            le32(out, f32bits(fb));
            le32(out, f32bits(fc));
            le32(out, mode);
        } else if (t == 2) {   // -> PS4 0xb, one extra zero word
            le32(out, 0xb);
            le32(out, 0x18);
            app(out, sw32(body));
            le32(out, 0);
        } else if (t == 7) {   // dropped
        } else if (t == 3) {   // -> PS4 type 9 (0x48 bytes); the reference wrote a fixed default body
            le32(out, 9);
            le32(out, 0x48);
            for (int k = 0; k < 16; k++) le32(out, k < 8 ? 0xbf800000u : 0x3f800000u);
        } else   // an unknown record type: stop
            break;
        pos += sz;
    }
    out.resize(out.size() + 8, 0);
    return out;
}

Bytes conv_type1(const Bytes &b, uint32_t ver, uint32_t audio_off, uint32_t audio_size) {
    if (b.size() < 28) throw Stop("IndexError: grain data too short");
    const int note = b[2], fine = b[3];
    const uint16_t a1 = rbe16(b, 10), a2 = rbe16(b, 12);
    const size_t base = ver == 4 ? 7 : 9;
    const uint32_t fl = rbe32(b, 24);
    Bytes o(0x88, 0);
    set32(o, 0, 1);
    o[4] = b[0], o[5] = b[1], o[6] = b[5], o[7] = b[4];
    o[8] = 0, o[9] = 0, o[10] = b[8], o[11] = b[9];
    o[12] = uint8_t(a1), o[13] = uint8_t(a1 >> 8), o[14] = uint8_t(a2), o[15] = uint8_t(a2 >> 8);
    o[16] = 0, o[17] = 0, o[18] = uint8_t(1 | (b[15] & 0x60)), o[19] = 0xcb;
    set32(o, 20, fl == ONE ? 0 : fl);
    const uint32_t eight[8] = {0x3f800000, 0x3f800000, 0xbf800000, 0xbf800000, 0xbf800000, 0xbf800000, 0xbf800000, 0xbf800000};
    for (int k = 0; k < 8; k++) set32(o, 24 + 4 * size_t(k), eight[k]);
    set32(o, 68, audio_off);
    set32(o, 72, audio_size);
    set32(o, 76, f32bits(24000.0 * std::pow(2.0, (double(note - 184) + double(fine) / 128.0) / 12.0)));
    const Bytes env = envelope(a1, a2);
    o.resize(80);   // o[80:0x88] = the envelope
    app(o, env);
    const Bytes rec = (b[14] & 1) ? conv_records(b, base * 4) : Bytes(8, 0);
    app(o, rec);
    return o;
}

// stream grain (XVAG file reference); the params come from the fixed v5 offsets also for v4 banks, as the reference did
Bytes conv_type2d(const Bytes &b, uint32_t name_off, uint32_t x20) {
    const uint16_t a1 = rbe16(b, 10), a2 = rbe16(b, 12);
    Bytes o(0x6c, 0);
    set32(o, 0, 1);
    o[4] = b[0], o[5] = b[1], o[6] = b[5], o[7] = b[4];
    o[8] = 0, o[9] = 0, o[10] = b[8], o[11] = b[9];
    o[12] = uint8_t(a1), o[13] = uint8_t(a1 >> 8), o[14] = uint8_t(a2), o[15] = uint8_t(a2 >> 8);
    o[16] = 0, o[17] = 0, o[18] = uint8_t(1 | (b[15] & 0x60)), o[19] = 0xc3;
    const uint32_t fl = rbe32(b, 36);
    set32(o, 20, fl == ONE ? 0 : fl);
    const uint32_t eight[8] = {0x3f800000, 0x3f800000, 0xbf800000, 0xbf800000, 0xbf800000, 0xbf800000, 0xbf800000, 0xbf800000};
    for (int k = 0; k < 8; k++) set32(o, 24 + 4 * size_t(k), eight[k]);
    set32(o, 68, name_off);
    set32(o, 72, rbe32(b, 20));
    set32(o, 76, rbe32(b, 24));
    set32(o, 80, x20);
    o.resize(0x6c);
    app(o, sw32(sub(b, 48, 84)));
    const Bytes env = envelope(a1, a2);
    o.insert(o.end(), env.begin() + 4, env.end());
    app(o, (b[14] & 1) ? conv_records(b, 84) : Bytes(8, 0));
    return o;
}

Bytes conv_block(int t, const Bytes &b) {
    if (t == 5 || t == 6) {   // u32 words 0, 1, 3, 4 (word 2 is four u8 fields); 5 keeps a trailing name string, 6 drops it
        Bytes o = sw32(sub(b, 0, 8));
        app(o, sub(b, 8, 12));
        app(o, sw32(sub(b, 12, 20)));
        if (t == 5) app(o, sub(b, 20, b.size()));
        return o;
    }
    if (t == 7) {
        Bytes o = sw32(sub(b, 0, 4));
        app(o, sub(b, 4, b.size()));
        return o;
    }
    if (t == 0x30) return sub(b, 0, 24);
    if (t == 0x32) return sw32(b);
    if (t == 0x2f) {
        if (b.size() < 4) throw Stop("IndexError: index out of range");
        return Bytes{b[0], b[1], b[3], 0};
    }
    if (t == 4) {
        if (b.size() < 12) throw Stop("IndexError: index out of range");
        Bytes o = sub(b, 0, 4);
        for (size_t i : {5, 4, 7, 6, 9, 8, 11, 10}) o.push_back(b[i]);
        Bytes w = sub(b, 12, 16);
        std::reverse(w.begin(), w.end());
        app(o, w);
        o.resize(o.size() + 4, 0);
        le32(o, 0x3f800000);
        o.resize(o.size() + 8, 0);
        return o;
    }
    throw Stop(u3::fmt("KeyError: 'grain data type %#x'", t));
}

// ---- samples. A PS4 sample is a header and the data. The header's first word is the codec << 16, as the retail PS4
// banks have them (18 452 samples checked: 0 PCM16, 1 PS-ADPCM, 3 ATRAC9, 4 MP3):
//   PCM16 / PS-ADPCM: 0x20 bytes {codec << 16, 1, 0x10, 0, samples, 1, loop start, loop length}; no loop = start
//                     0xffffffff, length 0
//   MP3:              0x10 bytes {4 << 16, 1, 0x80, 0}, then the PS3 MP3 sample's 0x80-byte header as little-endian
//                     words (+0x3c, 0 on PS3, becomes the loop start: 0, or 0xffffffff for none) and its MPEG data
//                     (header +0x34 bytes) unchanged; retail facility-multi.bnk keeps its PS3 MP3 samples this way
// A sample loops when its grain has flag 0x40 (PS3 and PS4 alike): PS-ADPCM loops are in the frame flags (bit 2 loop
// start, bit 0 end), a looping PCM16 or MP3 sample loops whole.
constexpr uint32_t C_PCM16 = 0, C_ADPCM = 1, C_MP3 = 4;
Bytes sample_header(uint32_t codec, uint32_t samples, uint32_t ls, uint32_t len) {
    Bytes o;
    for (uint32_t v : {codec << 16, 1u, 0x10u, 0u, samples, 1u, ls, len}) le32(o, v);
    return o;
}
// PS3 PS-ADPCM as the PS4 sample: the PS3 leading all-zero frame and everything after the end frame (the silent loop
// frame, trailers) are left out, as retail PS4 does (the 61 retail PS-ADPCM samples equal their PS3 frames this way)
Bytes adpcm_sample(const Bytes &src) {
    size_t first = 0, nfr = src.size() / 16;
    if (nfr > 1 && std::all_of(src.begin(), src.begin() + 16, [](uint8_t c) { return c == 0; })) first = 1;
    size_t end = nfr;
    uint32_t ls = 0xffffffff;
    for (size_t i = first; i < nfr; i++) {
        const uint8_t f = src[i * 16 + 1];
        if ((f & 4) && ls == 0xffffffff) ls = uint32_t((i - first) * 28);
        if (f & 1) { end = i + 1; break; }
    }
    const uint32_t n = uint32_t((end - first) * 28);
    Bytes o = sample_header(C_ADPCM, n, ls, ls == 0xffffffff ? 0 : n - ls);
    o.insert(o.end(), src.begin() + std::ptrdiff_t(first * 16), src.begin() + std::ptrdiff_t(end * 16));
    return o;
}
bool is_mp3(const Bytes &src) { return src.size() >= 0x80 && be32(src, 0) == 1 && be32(src, 4) == 3; }
Bytes mp3_sample(const Bytes &src, bool loop) {
    Bytes o;
    for (uint32_t v : {C_MP3 << 16, 1u, 0x80u, 0u}) le32(o, v);
    for (size_t i = 0; i < 0x80; i += 4) le32(o, i == 0x3c ? (loop ? 0u : 0xffffffffu) : be32(src, i));   // +0x3c: loop start
    const size_t n = std::min<size_t>(src.size(), 0x80 + size_t(be32(src, 0x34)));   // the MPEG data size, no padding
    o.insert(o.end(), src.begin() + 0x80, src.begin() + std::ptrdiff_t(n));
    return o;
}
Bytes pcm16_sample(const Bytes &src, bool loop) {   // PS3 PCM16 big endian -> little endian
    const uint32_t n = uint32_t(src.size() / 2);
    Bytes o = sample_header(C_PCM16, n, loop ? 0 : 0xffffffff, loop ? n : 0);
    for (size_t i = 0; i + 1 < src.size(); i += 2) o.push_back(src[i + 1]), o.push_back(src[i]);
    return o;
}

Bytes convert(const Bytes &d) {
    // ---- PS3 parse
    uint32_t h[8];
    for (int k = 0; k < 8; k++) h[k] = rbe32(d, 4 * size_t(k));
    const size_t s = h[2];
    uint32_t H[16];
    for (int k = 0; k < 16; k++) H[k] = rbe32(d, s + 4 * size_t(k));
    if (H[0] != 0x6b6c4253 || (H[1] != 4 && H[1] != 5)) throw Stop("ValueError: not a PS3 SBlk v4/v5 bank");
    const uint32_t ver = H[1], flags = H[2], nsnd = H[5], ngr = H[6] >> 16, nnm = H[6] & 0xffff, so = H[7], go3 = H[8], gdo3 = H[13], no3 = H[14], ne3 = H[15];
    std::vector<Bytes> snd, gr;
    for (uint32_t i = 0; i < nsnd; i++) snd.push_back(sub(d, s + so + 12ull * i, s + so + 12ull * i + 12));
    for (uint32_t i = 0; i < ngr; i++) gr.push_back(sub(d, s + go3 + 8ull * i, s + go3 + 8ull * i + 8));
    const Bytes gd = sub(d, s + gdo3, s + no3);
    const size_t end3 = ne3 ? ne3 : h[3];
    const Bytes names = sub(d, s + no3, s + end3), tail = sub(d, s + end3, s + h[3]);
    const Bytes A = sub(d, h[4], size_t(h[4]) + h[5]);
    for (const Bytes &g : gr)
        if (g.size() < 8) throw Stop("IndexError: index out of range");
    for (const Bytes &p : snd)
        if (p.size() < 12) throw Stop("IndexError: index out of range");
    auto u24 = [](const Bytes &g) { return size_t(g[1]) << 16 | size_t(g[2]) << 8 | g[3]; };
    // grain-data blocks: offset -> end (the next referenced offset)
    std::set<size_t> offs{gd.size()};
    for (const Bytes &g : gr)
        if (DATA_TYPES.count(g[0])) offs.insert(u24(g));
    std::map<size_t, size_t> ext;
    for (auto it = offs.begin(); it != offs.end(); ++it) ext[*it] = std::next(it) != offs.end() ? *std::next(it) : *it;
    auto block = [&](const Bytes &g) {
        const size_t v = u24(g);
        return sub(gd, v, ext.at(v));
    };
    // ---- audio: unique samples (type-1 grains) and stream file names (0x2d), in first-reference order, names last
    struct K {
        char kind;
        uint32_t ao, asz;
        bool operator<(const K &o) const { return std::tie(kind, ao, asz) < std::tie(o.kind, o.ao, o.asz); }
    };
    std::vector<K> order;
    std::set<K> seen, pcm, loop;
    for (const Bytes &g : gr) {
        if (g[0] != 1 && g[0] != 0x2d) continue;
        const Bytes b = block(g);
        const K k = g[0] == 1 ? K{'s', rbe32(b, 16), rbe32(b, 20)} : K{'n', rbe32(b, 16), 0};
        if (seen.insert(k).second) order.push_back(k);
        if (g[0] == 1 && b.size() <= 15) throw Stop("IndexError: index out of range");
        if (g[0] == 1 && (b[15] & 0x80)) pcm.insert(k);
        if (g[0] == 1 && (b[15] & 0x40)) loop.insert(k);
    }
    std::stable_partition(order.begin(), order.end(), [](const K &k) { return k.kind == 's'; });
    Bytes audio4;
    std::map<K, std::pair<uint32_t, uint32_t>> amap;
    for (const K &k : order) {
        Bytes blob;
        if (k.kind == 'n') {
            size_t e = A.size();
            for (size_t i = k.ao; i < A.size(); i++)
                if (!A[i]) { e = i + 1; break; }
            blob = sub(A, k.ao, e);
        } else {
            const Bytes src = sub(A, k.ao, size_t(k.ao) + k.asz);
            blob = is_mp3(src) ? mp3_sample(src, loop.count(k) != 0) : pcm.count(k) ? pcm16_sample(src, loop.count(k) != 0) : adpcm_sample(src);
        }
        amap[k] = {uint32_t(audio4.size()), uint32_t(blob.size())};
        app(audio4, blob);
        if (k.kind == 's') audio4.resize((audio4.size() + 15) & ~size_t(15), 0);   // samples start 16-aligned, as in retail banks
    }
    const uint32_t audio_size = uint32_t(audio4.size());
    // ---- grain table and data
    Bytes gd4;
    std::vector<Bytes> gr4;
    for (const Bytes &g : gr) {
        const int t = g[0];
        const Bytes w{g[7], g[6], g[5], g[4]};
        auto entry = [&](uint32_t first) {
            Bytes e;
            le32(e, first);
            app(e, w);
            gr4.push_back(e);
        };
        if (t == 0x19) {
            const bool empty = g[1] == 0;
            entry(0x30u << 24 | uint32_t(gd4.size()));
            Bytes blk{uint8_t(empty ? 0 : g[1]), uint8_t(empty ? 0 : g[2]), uint8_t(empty ? 0 : g[3]),
                      uint8_t(empty ? 0 : (g[1] - 1)), 0};
            blk.insert(blk.end(), 16, 0xff);
            blk.insert(blk.end(), 3, 0);
            app(gd4, blk);
        } else if (t == 1) {
            const Bytes b = block(g);
            const auto [no, ns] = amap.at(K{'s', rbe32(b, 16), rbe32(b, 20)});
            entry(1u << 24 | uint32_t(gd4.size()));
            app(gd4, conv_type1(b, ver, no, ns));
        } else if (t == 0x2d) {
            const Bytes b = block(g);
            entry(uint32_t(t) << 24 | uint32_t(gd4.size()));
            app(gd4, conv_type2d(b, amap.at(K{'n', rbe32(b, 16), 0}).first, audio_size));
        } else if (DATA_TYPES.count(t)) {
            const Bytes b = block(g);
            entry(uint32_t(t) << 24 | uint32_t(gd4.size()));
            app(gd4, conv_block(t, b));
        } else {   // a u24 value vs three u8 params
            Bytes e = SWAP24.count(t) ? Bytes{g[3], g[2], g[1]} : Bytes{g[1], g[2], g[3]};
            e.push_back(uint8_t(t));
            app(e, w);
            gr4.push_back(e);
        }
    }
    // ---- SBlk
    const uint32_t go = 0x50 + ((0x24 * nsnd + 15) & ~15u);
    const uint32_t gdo = (go + 8 * ngr + 15) & ~15u;
    gd4.resize(gd4.size() + ((16 - gd4.size() % 16) % 16), 0);
    const uint32_t no = gdo + uint32_t(gd4.size());
    Bytes names4 = names;
    if (!names.empty()) {
        uint32_t nh[4];
        for (int k = 0; k < 4; k++) nh[k] = rbe32(names, 4 * size_t(k));
        for (int k = 0; k < 4; k++) set32(names4, 4 * size_t(k), nh[k]);
        for (uint32_t p = nh[2]; p < nh[3]; p += 16) {
            const uint32_t a = rbe32(names, p), b = rbe32(names, p + 4);
            uint16_t c[4];
            for (int k = 0; k < 4; k++) c[k] = rbe16(names, p + 8 + 2 * size_t(k));
            if (p + 16 > names4.size()) throw Stop("struct.error: pack_into out of range");
            set32(names4, p, a);
            set32(names4, p + 4, b);
            for (int k = 0; k < 4; k++) names4[p + 8 + 2 * size_t(k)] = uint8_t(c[k]), names4[p + 9 + 2 * size_t(k)] = uint8_t(c[k] >> 8);
        }
    }
    const uint32_t ne = no + uint32_t(names4.size()), end = ne + uint32_t(tail.size());
    Bytes sb = {'S', 'B', 'l', 'k'};
    for (uint32_t v : {13u, 5u, 0u, 0u, flags & 0xff00u, 0x50u, go, 0u, end, no, gdo, no, ne}) le32(sb, v);
    le16(sb, nsnd);
    le16(sb, ngr);
    le16(sb, nnm);
    le16(sb, 0);
    sb.resize(sb.size() + 16, 0);
    Bytes sndb;
    for (const Bytes &p : snd) {   // PS3 sound 12 bytes -> PS4 0x24 bytes
        le32(sndb, 1);
        for (uint8_t c : {p[0], p[1], p[2], p[3], p[4], p[5], p[7], uint8_t(p[6] | 1)}) sndb.push_back(c);
        for (int k = 11; k >= 8; k--) sndb.push_back(p[size_t(k)]);
        le32(sndb, ONE);
        sndb.resize(sndb.size() + 16, 0);
    }
    app(sb, sndb);
    if (go - 0x50 > sndb.size()) sb.resize(sb.size() + (go - 0x50 - sndb.size()), 0);
    for (const Bytes &e : gr4) app(sb, e);
    if (gdo - go > 8 * ngr) sb.resize(sb.size() + (gdo - go - 8 * ngr), 0);
    app(sb, gd4);
    app(sb, names4);
    app(sb, tail);
    for (uint8_t c : {0, 0, 0, 0, 1, 0, 0, 0, 0}) sb.push_back(c);
    const uint32_t sblk_size = uint32_t(sb.size()), doff = (0x20 + sblk_size + 15) & ~15u;
    Bytes out;
    for (uint32_t v : {3u, 2u, 0x20u, sblk_size, doff, audio_size, 0u, 0u}) le32(out, v);
    app(out, sb);
    out.resize(out.size() + (doff - 0x20 - sblk_size), 0);
    app(out, audio4);
    return out;
}

// U2 stream blocks set a chain marker that makes the engine walk the envelope table as links; the converted 0x2d
// blocks have no chain data there, so the marker must be cleared or the walk loops on the envelope's first float.
void clear_u2_stream_chain(Bytes &d) {
    constexpr size_t s = 0x20;
    if (d.size() < s + 0x40 || std::memcmp(d.data() + s, "SBlk", 4)) return;
    const uint32_t go = rle32(d, s + 0x1c), gdo = rle32(d, s + 0x2c);
    const uint16_t ngr = rle16(d, s + 0x3a);
    for (uint32_t i = 0; i < ngr; i++) {
        const size_t e = s + go + 8ull * i;
        if (e + 8 > d.size()) return;
        const uint32_t w = rle32(d, e);
        if ((w >> 24) != 0x2d) continue;
        const size_t b = s + size_t(gdo) + (w & 0xffffff);
        if (b + 0x4c > d.size() || !(rle32(d, b + 0x48) & 0x40)) continue;
        d[b + 0x13] &= 0xfe;
    }
}

// ---- a PS4 bank (SBlk v13) as its parts, to add sounds to it. The layout as the retail PS4 banks have it: file header
// {3, 2, 0x20, SBlk size, audio offset (16-aligned), audio size, 0, 0}; SBlk words {13, 5, 0, 0, flags, 0x50, grain
// table, 0, end, names, grain data, names, names end}, u16 sounds, grains, a bank value, 0; then the sounds (0x24 bytes:
// +8 grain count, +12 byte offset of the first grain), the grains (8 bytes), the grain data, the name table, 48 zero
// bytes per sound, and {0, 0, 0, 0, 1, 0, 0, 0, 0}. Name table: {0, 0, 0x10, 0x10 + 16 N}, N entries {name offset, id,
// u16 id % N, u16 next entry of that chain or 0xffff, u16 sound, 0}, then the names in sound order. An entry sits in
// slot id % N when that slot is free (sounds in order), else, after those, in the lowest free slot at the end of its
// chain. This rebuilds 397 retail PS4 name tables of both games byte for byte.
struct Bank13 {
    uint32_t flags = 0;
    uint16_t value = 0;
    std::vector<Bytes> snd, gr;
    Bytes gd, audio;
    std::vector<std::pair<uint32_t, std::string>> names;   // per sound: id, name
};
Bank13 parse13(const Bytes &d, const std::string &what, bool retail) {   // retail: no padding between the tables (convert pads them to 16)
    auto need = [&](bool c, const char *why) {
        if (!c) throw Stop(what + ": not a PS4 bank of the known layout (" + why + ")");
    };
    need(d.size() >= 0x70 && rle32(d, 0) == 3 && rle32(d, 4) == 2 && rle32(d, 8) == 0x20 && !std::memcmp(d.data() + 0x20, "SBlk", 4), "header");
    const size_t s = 0x20;
    uint32_t w[14];
    for (int k = 1; k < 14; k++) w[k] = rle32(d, s + 4 * size_t(k));
    const uint32_t sblk = rle32(d, 12), doff = rle32(d, 16), asz = rle32(d, 20);
    need(w[1] == 13 && w[2] == 5 && !w[3] && !w[4] && w[6] == 0x50 && !w[8] && w[10] == w[12], "SBlk words");
    Bank13 b;
    b.flags = w[5];
    const uint32_t go = w[7], end = w[9], no = w[10], gdo = w[11], ne = w[13];
    const uint16_t nsnd = rle16(d, s + 0x38), ngr = rle16(d, s + 0x3a);
    b.value = rle16(d, s + 0x3c);
    need((retail ? go == 0x50 + 0x24u * nsnd && gdo == go + 8u * ngr : go >= 0x50 + 0x24u * nsnd && gdo >= go + 8u * ngr) && no >= gdo && ne > no &&
             end == ne + 48u * nsnd && sblk == end + 9, "table offsets");
    need(doff == ((0x20 + sblk + 15) & ~15u) && size_t(doff) + asz == d.size(), "audio");
    for (uint32_t i = 0; i < nsnd; i++) b.snd.push_back(sub(d, s + 0x50 + 0x24ull * i, s + 0x50 + 0x24ull * i + 0x24));
    for (uint32_t i = 0; i < ngr; i++) b.gr.push_back(sub(d, s + go + 8ull * i, s + go + 8ull * i + 8));
    b.gd = sub(d, s + gdo, s + no);
    const Bytes nt = sub(d, s + no, s + ne), tail = sub(d, s + ne, s + end + 9);
    need(std::all_of(tail.begin(), tail.end() - 9, [](uint8_t c) { return c == 0; }) && Bytes(tail.end() - 9, tail.end()) == Bytes{0, 0, 0, 0, 1, 0, 0, 0, 0}, "tail");
    need(rle32(nt, 0) == 0 && rle32(nt, 4) == 0 && rle32(nt, 8) == 0x10 && rle32(nt, 12) == 0x10 + 16u * nsnd, "name table header");
    b.names.resize(nsnd);
    std::vector<bool> seen(nsnd);
    for (uint32_t i = 0; i < nsnd; i++) {
        const size_t p = 0x10 + 16ull * i;
        const uint16_t k = rle16(nt, p + 12);
        need(k < nsnd && !seen[k], "name table sounds");
        seen[k] = true;
        std::string n;
        for (size_t c = 0x10 + 16ull * nsnd + rle32(nt, p); c < nt.size() && nt[c]; c++) n += char(nt[c]);
        b.names[k] = {rle32(nt, p + 4), n};
    }
    b.audio = sub(d, doff, d.size());
    return b;
}
Bytes build13(const Bank13 &b) {
    const uint32_t nsnd = uint32_t(b.snd.size()), ngr = uint32_t(b.gr.size());
    // name table
    Bytes str;
    std::vector<uint32_t> soff(nsnd);
    for (uint32_t i = 0; i < nsnd; i++) {
        soff[i] = uint32_t(str.size());
        str.insert(str.end(), b.names[i].second.begin(), b.names[i].second.end());
        str.push_back(0);
    }
    std::vector<int> at(nsnd, -1), next(nsnd, -1), late;
    for (uint32_t i = 0; i < nsnd; i++) {
        const uint32_t h = b.names[i].first % nsnd;
        if (at[h] < 0) at[h] = int(i);
        else late.push_back(int(i));
    }
    uint32_t fr = 0;
    for (int i : late) {
        while (at[fr] >= 0) fr++;
        at[fr] = i;
        uint32_t c = b.names[size_t(i)].first % nsnd;
        while (next[c] >= 0) c = uint32_t(next[c]);
        next[c] = int(fr);
    }
    Bytes nt;
    for (uint32_t v : {0u, 0u, 0x10u, 0x10u + 16 * nsnd}) le32(nt, v);
    for (uint32_t k = 0; k < nsnd; k++) {
        const size_t i = size_t(at[k]);
        le32(nt, soff[i]);
        le32(nt, b.names[i].first);
        le16(nt, b.names[i].first % nsnd);
        le16(nt, next[k] < 0 ? 0xffff : uint32_t(next[k]));
        le16(nt, uint32_t(i));
        le16(nt, 0);
    }
    app(nt, str);
    nt.resize((nt.size() + 15) & ~size_t(15), 0);
    // SBlk
    const uint32_t go = 0x50 + 0x24 * nsnd, gdo = go + 8 * ngr, no = gdo + uint32_t(b.gd.size()), ne = no + uint32_t(nt.size()), end = ne + 48 * nsnd;
    Bytes sb = {'S', 'B', 'l', 'k'};
    for (uint32_t v : {13u, 5u, 0u, 0u, b.flags, 0x50u, go, 0u, end, no, gdo, no, ne}) le32(sb, v);
    le16(sb, nsnd);
    le16(sb, ngr);
    le16(sb, b.value);
    le16(sb, 0);
    sb.resize(0x50, 0);
    for (const Bytes &x : b.snd) app(sb, x);
    for (const Bytes &x : b.gr) app(sb, x);
    app(sb, b.gd);
    app(sb, nt);
    sb.resize(sb.size() + 48 * nsnd, 0);
    for (uint8_t c : {0, 0, 0, 0, 1, 0, 0, 0, 0}) sb.push_back(c);
    const uint32_t sblk = uint32_t(sb.size()), doff = (0x20 + sblk + 15) & ~15u;
    Bytes out;
    for (uint32_t v : {3u, 2u, 0x20u, sblk, doff, uint32_t(b.audio.size()), 0u, 0u}) le32(out, v);
    app(out, sb);
    out.resize(doff, 0);
    app(out, b.audio);
    return out;
}

}  // namespace

// The PS4 retail bank `ps4` with the sounds of `ps3conv` (a PS3 bank as convert writes it) whose names the PS4 bank
// lacks, added after its own sounds, as the PS3 bank has them: their grains, the grain data blocks (sample, envelope
// and start-sound records), and their samples in the PS3 codecs. A start-sound record (data type 5) that names a sound
// of the bank by its index gets the sound's index in the new bank. Stops on a grain the sounds would need that this does
// not know (stream grains and data types 6, 7, 0x2f, 0x32) and on any other bank layout.
Bytes sound_bank_add(const Bytes &ps4, const Bytes &ps3conv, const std::string &name, std::string &note) {
    Bank13 r = parse13(ps4, "PS4 " + name, true);
    const Bank13 f = parse13(ps3conv, "converted PS3 " + name, false);
    if (build13(r) != ps4) throw Stop("PS4 " + name + ": its name table or layout is not the known one");
    std::map<std::string, uint32_t> idx;   // name -> sound in the new bank
    for (uint32_t i = 0; i < r.snd.size(); i++) idx[r.names[i].second] = i;
    std::vector<uint32_t> add;   // sounds of f to add
    for (uint32_t i = 0; i < f.snd.size(); i++)
        if (!idx.count(f.names[i].second)) {
            idx[f.names[i].second] = uint32_t(r.snd.size() + add.size());
            add.push_back(i);
        }
    // grain data block extents of f
    std::set<size_t> offs{f.gd.size()};
    for (const Bytes &g : f.gr)
        if (DATA_TYPES.count(g[3])) offs.insert(rle32(g, 0) & 0xffffff);
    std::map<size_t, size_t> blocks, samples;   // f offset -> new offset
    for (uint32_t i : add) {
        Bytes so = f.snd[i];
        const uint32_t n = so[8], g0 = rle32(so, 12);
        if (g0 % 8 || g0 / 8 + n > f.gr.size()) throw Stop("converted PS3 " + name + ": sound " + f.names[i].second + " has no grains");
        set32(so, 12, uint32_t(8 * r.gr.size()));
        r.snd.push_back(so);
        r.names.push_back(f.names[i]);
        for (uint32_t k = 0; k < n; k++) {
            Bytes g = f.gr[g0 / 8 + k];
            const int t = g[3];
            if (DATA_TYPES.count(t)) {
                if (t != 1 && t != 4 && t != 5 && t != 0x30)
                    throw Stop(fmt("%s: sound %s has a grain of data type %#x, which adding sounds does not handle", name.c_str(), f.names[i].second.c_str(), t));
                const size_t o = rle32(g, 0) & 0xffffff;
                auto bl = blocks.find(o);
                if (bl == blocks.end()) {
                    Bytes blk = sub(f.gd, o, *offs.upper_bound(o));
                    if (t == 1) {   // the sample: +68 audio offset, +72 size
                        if (blk.size() < 80) throw Stop(name + ": short sample grain");
                        const size_t ao = rle32(blk, 68), as = rle32(blk, 72);
                        auto sm = samples.find(ao);
                        if (sm == samples.end()) {
                            r.audio.resize((r.audio.size() + 15) & ~size_t(15), 0);
                            sm = samples.emplace(ao, r.audio.size()).first;
                            app(r.audio, sub(f.audio, ao, ao + as));
                        }
                        set32(blk, 68, uint32_t(sm->second));
                    } else if (t == 5) {   // start sound: +12 the sound's index in this bank, or 0xffffffff (by its name)
                        if (blk.size() < 20) throw Stop(name + ": short start-sound grain");
                        const uint32_t s = rle32(blk, 12);
                        if (s != 0xffffffff) {
                            if (s >= f.snd.size()) throw Stop(name + ": a start-sound grain names no sound of the bank");
                            set32(blk, 12, idx.at(f.names[s].second));
                        }
                    }
                    bl = blocks.emplace(o, r.gd.size()).first;
                    app(r.gd, blk);
                }
                if (bl->second > 0xffffff) throw Stop(name + ": grain data too large");
                set32(g, 0, uint32_t(t) << 24 | uint32_t(bl->second));
            }
            r.gr.push_back(g);
        }
    }
    r.audio.resize((r.audio.size() + 15) & ~size_t(15), 0);
    if (r.snd.size() > 0xffff || r.gr.size() > 0xffff) throw Stop(name + ": too many sounds");
    note = fmt("PS4 bank + %zu PS3 sounds (%zu samples)", add.size(), samples.size());
    return add.empty() ? ps4 : build13(r);
}

// one PS3 bank converted (the Uncharted 2 import): the envelope table from adsr_env.json (read once). Throws Stop.
// `ffmpeg` is no longer used (MP3 samples stay MP3).
Bytes sound_bank_convert(const Bytes &ps3, const std::string &, const fs::path &adsr_env, std::string &note) {
    if (g_env.empty()) {
        json::Value e;
        if (!json::parse(text_file(adsr_env), e)) throw Stop("adsr_env.json is not JSON");
        for (const auto &[k, v] : e.fields) {
            const size_t c = k.find(':');
            g_env.push_back({{uint32_t(std::stoul(k.substr(0, c), nullptr, 16)), uint32_t(std::stoul(k.substr(c + 1), nullptr, 16))}, v.s});
        }
    }
    Bytes out = convert(ps3);
    clear_u2_stream_chain(out);
    const size_t s = be32(ps3, 8);
    note = fmt("SBlk v%u -> v13, %u sounds, %u grains", be32(ps3, s + 4), be32(ps3, s + 20), be32(ps3, s + 24) >> 16);
    return out;
}

std::string find_ffmpeg(const std::string &arg) {
    std::vector<std::string> c = {arg};
    if (const char *e = std::getenv("RECIPE_FFMPEG")) c.push_back(e);
    c.push_back(R"(C:\msys64\clang64\bin\ffmpeg.exe)");
    c.push_back(R"(C:\msys64\ucrt64\bin\ffmpeg.exe)");
    for (const std::string &x : c)
        if (!x.empty() && fs::is_regular_file(upath(x))) return x;
    if (const char *path = std::getenv("PATH")) {   // shutil.which('ffmpeg')
        const std::string p = path;
        size_t a = 0;
        for (size_t k = 0; k <= p.size(); k++)
#ifdef _WIN32
            if (k == p.size() || p[k] == ';') {
                const std::string dir = p.substr(a, k - a);
                a = k + 1;
                if (!dir.empty() && fs::is_regular_file(upath(dir) / "ffmpeg.exe")) return utf8(upath(dir) / "ffmpeg.exe");
            }
#else
            if (k == p.size() || p[k] == ':') {   // Linux: ':' between the folders, no ".exe"
                const std::string dir = p.substr(a, k - a);
                a = k + 1;
                if (!dir.empty() && fs::is_regular_file(upath(dir) / "ffmpeg")) return utf8(upath(dir) / "ffmpeg");
            }
#endif
    }
    return "";
}


int sound_banks(const std::vector<std::string> &argv) {
    const Args a(argv, {"--force", "--apply"}, {"--project", "--job", "--ps3-disc", "--ps3-update", "--ps4", "--out", "--backup", "--only", "--ffmpeg", "--jobs"});
    const std::string project = a.need("--project");
    const fs::path job = upath(a.need("--job"));
    const fs::path outd = a.val.count("--out") ? upath(a.get("--out", "")) : upath(project) / "work" / "overlay-r3" / "u3data" / "build" / "main" / "sound1" / "banks" / "ps4";
    const fs::path backup = a.val.count("--backup") ? upath(a.get("--backup", "")) : upath(project) / "work" / "backup-sound-banks";
    {
        json::Value e;
        if (!json::parse(text_file(job / "adsr_env.json"), e)) throw Stop("adsr_env.json is not JSON");
        for (const auto &[k, v] : e.fields) {
            const size_t c = k.find(':');
            g_env.push_back({{uint32_t(std::stoul(k.substr(0, c), nullptr, 16)), uint32_t(std::stoul(k.substr(c + 1), nullptr, 16))}, v.s});
        }
    }
    json::Value rows;
    if (!json::parse(text_file(job / "banks_list.json"), rows)) throw Stop("banks_list.json is not JSON");
    std::set<std::string> only;
    if (a.val.count("--only")) {
        const std::string on = a.get("--only", "");
        size_t s = 0;
        for (size_t k = 0; k <= on.size(); k++)
            if (k == on.size() || on[k] == ',') { only.insert(on.substr(s, k - s)); s = k + 1; }
    }
    const std::map<std::string, std::string> roots = {{"disc", a.get("--ps3-disc", "")}, {"update", a.get("--ps3-update", "")}};
    int identical = 0, equivalent = 0, skipped = 0, missing = 0;
    const auto t0 = std::chrono::steady_clock::now();
    struct Job {
        std::string name, path, entry, ref, ps4;   // ps4: the PS4 retail bank the PS3 sounds are added to ("" = the converted PS3 bank as it is)
    };
    std::vector<Job> jobs;
    for (const json::Value &r : rows.items) {
        const std::string &name = r.items.at(0).s, &arc = r.items.at(1).s, &entry = r.items.at(2).s, &ref = r.items.at(3).s;
        if (!only.empty() && !only.count(name)) continue;
        const fs::path dst = outd / upath(name);
        if (fs::is_regular_file(dst) && !a.has("--force")) {
            const std::string cur = sha_file(dst);
            if (cur == ref) {
                skipped++;
                continue;
            }
        }
        const size_t c = arc.find(':');
        std::string ps4;   // a fifth column "ps4": add the PS3 bank's sounds the PS4 bank lacks to the PS4 retail bank
        if (r.items.size() > 4 && r.items[4].s == "ps4") ps4 = utf8(upath(a.need("--ps4")) / "u3data" / "build" / "main" / "sound1" / "banks" / "ps4" / upath(name));
        jobs.push_back({name, utf8(upath(roots.at(arc.substr(0, c))) / upath(arc.substr(c + 1))), entry, ref, ps4});
    }
    struct Res {
        Bytes out;
        bool ok = false;
        std::string msg, fatal;
    };
    std::vector<Res> res(jobs.size());
    std::mutex lock;
    std::map<std::string, std::pair<std::unique_ptr<Psarc>, std::map<std::string, size_t>>> arcs;
    std::atomic<size_t> next{0};
    const char *rj = std::getenv("RECIPE_JOBS");
    const int nj = a.val.count("--jobs") ? std::stoi(a.get("--jobs", "1")) : rj && *rj ? std::atoi(rj) : std::max(1, std::min(6, int(std::thread::hardware_concurrency()) - 1));
    std::vector<std::thread> pool;
    for (int w = 0; w < std::max(1, std::min<int>(nj, int(jobs.size()))); w++)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < jobs.size();) {
                const Job &j = jobs[i];
                Bytes data;
                {
                    std::lock_guard<std::mutex> g(lock);
                    auto it = arcs.find(j.path);
                    if (it == arcs.end()) {
                        if (!fs::is_regular_file(upath(j.path))) {
                            res[i].msg = "missing input " + win_path(j.path);
                            continue;
                        }
                        auto p = std::make_unique<Psarc>(upath(j.path));
                        std::map<std::string, size_t> idx;
                        for (size_t k = 0; k < p->names.size(); k++) idx[p->names[k]] = k + 1;   // a later duplicate wins
                        it = arcs.emplace(j.path, std::make_pair(std::move(p), idx)).first;
                    }
                    auto e = it->second.second.find(j.entry);
                    if (e == it->second.second.end()) {
                        res[i].msg = "missing entry " + j.entry + " in " + win_path(j.path);
                        continue;
                    }
                    data = it->second.first->read(e->second);
                }
                try {
                    if (j.ps4.empty()) res[i].out = convert(data);
                    else {
                        if (!fs::is_regular_file(upath(j.ps4))) throw Stop("missing PS4 bank " + win_path(j.ps4));
                        std::string note;
                        res[i].out = sound_bank_add(read_file(upath(j.ps4)), convert(data), j.name, note);
                    }
                    res[i].ok = true;
                } catch (const std::exception &e) {
                    res[i].fatal = e.what();
                }
            }
        });
    for (auto &t : pool) t.join();
    for (size_t i = 0; i < jobs.size(); i++)
        if (!res[i].fatal.empty()) throw Stop(jobs[i].name + ": " + res[i].fatal);
    for (size_t i = 0; i < jobs.size(); i++) {
        const Job &j = jobs[i];
        const fs::path dst = outd / upath(j.name);
        if (!res[i].ok) {
            std::printf("%-40s %s\n", j.name.c_str(), res[i].msg.c_str());
            missing++;
            continue;
        }
        const std::string h = sha256_hex(res[i].out);
        const bool same = h == j.ref;
        (same ? identical : equivalent)++;
        std::printf("%-40s %s%s\n", j.name.c_str(), same ? "identical to the reference" : "differs from the reference sha256 (banks_list.json)", a.has("--apply") ? "" : " (dry run)");
        if (a.has("--apply")) {
            fs::create_directories(outd);
            if (fs::is_regular_file(dst)) {
                fs::create_directories(backup);
                const fs::path bk = backup / upath(j.name);
                if (!fs::exists(bk)) fs::copy_file(dst, bk);
            }
            write_file_replace(dst, res[i].out);
        }
    }
    if (identical + equivalent == 0 && missing == 0) std::printf("already applied: %d banks up to date\n", skipped);
    else
        std::printf("%s: %d identical, %d equivalent, %d already up to date, %d missing (%.0f s)\n", a.has("--apply") ? "written" : "dry run", identical, equivalent, skipped,
                    missing, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return 0;
}

}  // namespace u3
