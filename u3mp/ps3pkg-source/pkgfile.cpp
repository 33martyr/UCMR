// pkgfile.cpp - the unsigned PS3 package file. All numbers are big-endian. Layout:
//   0x000  header, 0x80 bytes: magic, kind (0 = unsigned), platform (1 = PS3), metadata offset / count / size, item
//          count, file size, data offset, data size, content id (0x30), digest (0x10), one scrambled block (0x10)
//   0x080  0x40 bytes: 16 bytes of the header's SHA-1 and 0x30 filler bytes
//   0x0C0  metadata: records {id, size, value}: 1 licence kind, 2 content kind, 3 package flags, 4 data size,
//          5 package version
//   0x100  0x40 bytes: 16 bytes of the metadata's SHA-1 and 0x30 filler bytes
//   0x140  data: per item {name offset, name size, data offset, data size, kind, 0} (32 bytes), then the names and
//          then the items' bytes, each padded to 16 bytes; offsets count from the data area's start
//   end    0x60 zero bytes
// Key stream of the data area: block n (16 bytes) is XORed with the first 16 bytes of SHA-1 over 64 bytes made of the
// digest's two halves, each written twice, 24 zero bytes and n. The filler bytes follow what homebrew package tools
// write, which is what installers of unsigned packages are known to take.
#include "pkgfile.h"

#include <cstring>
#include <stdexcept>

#include "sha1.h"

namespace ps3pkg {

namespace {

constexpr uint32_t HEADER = 0x80, DIGEST_AREA = 0x40, META_AT = 0xC0, TAIL = 0x60, ITEM = 32, DIGEST = 16;
constexpr uint32_t KIND_FILE = 3, KIND_FOLDER = 4, KIND_OVERWRITE = 0x80000000u;
constexpr uint32_t LICENCE_FREE = 3, CONTENT_GAME_DATA = 4;
constexpr uint32_t FLAGS_GAME = 0x0E, FLAG_PATCH = 0x10;   // 0x0E: a game's package of the usual kind
constexpr size_t NAME_LIMIT = 255, CONTENT_ID = 36;

uint64_t pad16(uint64_t v) { return (v + 15) & ~uint64_t(15); }

void w16(Bytes &b, size_t o, uint16_t v) { b[o] = (uint8_t)(v >> 8), b[o + 1] = (uint8_t)v; }
void w32(Bytes &b, size_t o, uint32_t v) { w16(b, o, (uint16_t)(v >> 16)), w16(b, o + 2, (uint16_t)v); }
void w64(Bytes &b, size_t o, uint64_t v) { w32(b, o, (uint32_t)(v >> 32)), w32(b, o + 4, (uint32_t)v); }
uint32_t r32(const Bytes &b, size_t o) { return (uint32_t)b[o] << 24 | (uint32_t)b[o + 1] << 16 | (uint32_t)b[o + 2] << 8 | b[o + 3]; }
uint64_t r64(const Bytes &b, size_t o) { return (uint64_t)r32(b, o) << 32 | r32(b, o + 4); }

// XORs size bytes at p with the key stream of the 16-byte seed, starting at block first
void scramble(const uint8_t *seed, uint64_t first, uint8_t *p, size_t size) {
    uint8_t in[64] = {};
    std::memcpy(in, seed, 8), std::memcpy(in + 8, seed, 8);
    std::memcpy(in + 16, seed + 8, 8), std::memcpy(in + 24, seed + 8, 8);
    for (size_t o = 0; o < size; o += 16, ++first) {
        for (int i = 0; i < 8; ++i) in[56 + i] = (uint8_t)(first >> (56 - 8 * i));
        const auto h = sha1(in, sizeof in);
        for (size_t i = 0; i < 16 && o + i < size; ++i) p[o + i] ^= h[i];
    }
}

// the 0x40 bytes after the header or the metadata: 16 bytes out of the block's SHA-1, then 0x30 filler bytes
void digest_of(const uint8_t *block, size_t size, uint8_t out[DIGEST]) {
    const auto h = sha1(block, size);
    std::memcpy(out, h.data() + 3, DIGEST);
}

void check_name(const std::string &n) {
    if (n.empty() || n.size() > NAME_LIMIT || n.front() == '/' || n.back() == '/' || n.find('\\') != std::string::npos ||
        n.find('\0') != std::string::npos)
        throw std::runtime_error("the package cannot hold the name \"" + n + "\"");
    for (size_t a = 0; a <= n.size();) {   // no empty, "." or ".." part
        const size_t e = n.find('/', a) == std::string::npos ? n.size() : n.find('/', a);
        const std::string part = n.substr(a, e - a);
        if (part.empty() || part == "." || part == "..") throw std::runtime_error("the package cannot hold the name \"" + n + "\"");
        a = e + 1;
    }
}

}  // namespace

Bytes write_pkg(const PkgFile &pkg) {
    if (pkg.content_id.size() != CONTENT_ID) throw std::runtime_error("the content id must have 36 characters: " + pkg.content_id);
    if (pkg.items.empty()) throw std::runtime_error("a package needs at least one file");

    // the data area, plain
    const size_t count = pkg.items.size();
    uint64_t at = (uint64_t)ITEM * count;
    std::vector<uint64_t> name_at(count), data_at(count);
    for (size_t i = 0; i < count; ++i) {
        check_name(pkg.items[i].name);
        if (pkg.items[i].folder && !pkg.items[i].data.empty()) throw std::runtime_error("a folder has no bytes: " + pkg.items[i].name);
        name_at[i] = at, at += pad16(pkg.items[i].name.size());
    }
    for (size_t i = 0; i < count; ++i) data_at[i] = at, at += pad16(pkg.items[i].data.size());
    const uint64_t data_size = at;
    Bytes data(data_size);
    for (size_t i = 0; i < count; ++i) {
        const PkgItem &it = pkg.items[i];
        const size_t e = ITEM * i;
        w32(data, e, (uint32_t)name_at[i]);
        w32(data, e + 4, (uint32_t)it.name.size());
        w64(data, e + 8, data_at[i]);
        w64(data, e + 16, it.data.size());
        w32(data, e + 24, KIND_OVERWRITE | (it.folder ? KIND_FOLDER : KIND_FILE));
        std::memcpy(data.data() + name_at[i], it.name.data(), it.name.size());
        if (!it.data.empty()) std::memcpy(data.data() + data_at[i], it.data.data(), it.data.size());
    }

    // metadata
    Bytes meta(0x40);
    const auto record = [&meta](size_t o, uint32_t id, uint32_t size) { w32(meta, o, id), w32(meta, o + 4, size); };
    record(0, 1, 4), w32(meta, 8, LICENCE_FREE);
    record(12, 2, 4), w32(meta, 20, CONTENT_GAME_DATA);
    record(24, 3, 4), w32(meta, 32, FLAGS_GAME | (pkg.patch ? FLAG_PATCH : 0));
    record(36, 4, 8), w64(meta, 44, data_size);
    record(52, 5, 4), meta[62] = pkg.version[0], meta[63] = pkg.version[1];

    const uint64_t data_offset = META_AT + meta.size() + DIGEST_AREA;
    Bytes out(data_offset + data_size + TAIL);
    out[0] = 0x7F, out[1] = 'P', out[2] = 'K', out[3] = 'G';
    w16(out, 4, 0);   // the unsigned kind
    w16(out, 6, 1);   // PS3
    w32(out, 8, META_AT);
    w32(out, 12, 5);
    w32(out, 16, (uint32_t)meta.size() + DIGEST_AREA);
    w32(out, 20, (uint32_t)count);
    w64(out, 24, out.size());
    w64(out, 32, data_offset);
    w64(out, 40, data_size);
    std::memcpy(out.data() + 48, pkg.content_id.data(), CONTENT_ID);

    // the digest: over the header so far and the plain data area; it is also the key stream's seed
    Sha1 all;
    all.update(out.data(), HEADER);
    all.update(data.data(), data.size());
    const auto digest = all.finish();
    std::memcpy(out.data() + 96, digest.data(), DIGEST);
    scramble(digest.data(), ~uint64_t(0), out.data() + 112, 16);   // one block of the stream, at its last position

    uint8_t head_digest[DIGEST], meta_digest[DIGEST];
    digest_of(out.data(), HEADER, head_digest);
    digest_of(meta.data(), meta.size(), meta_digest);
    uint8_t filler[0x30] = {};
    scramble(meta_digest, 0, filler, sizeof filler);
    std::memcpy(out.data() + META_AT, meta.data(), meta.size());
    std::memcpy(out.data() + META_AT + meta.size(), meta_digest, DIGEST);
    std::memcpy(out.data() + META_AT + meta.size() + DIGEST, filler, sizeof filler);
    scramble(head_digest, 0, filler, sizeof filler);
    std::memcpy(out.data() + HEADER, head_digest, DIGEST);
    std::memcpy(out.data() + HEADER + DIGEST, filler, sizeof filler);

    scramble(digest.data(), 0, data.data(), data.size());
    std::memcpy(out.data() + data_offset, data.data(), data.size());
    return out;
}

PkgFile read_pkg(const Bytes &file) {
    const auto bad = [](const char *what) { return std::runtime_error(std::string("not an unsigned PS3 package: ") + what); };
    if (file.size() < HEADER + DIGEST_AREA || file[0] != 0x7F || file[1] != 'P' || file[2] != 'K' || file[3] != 'G') throw bad("no package header");
    if (file[4] || file[5]) throw bad("a signed (retail) package");
    if (file[6] != 0 || file[7] != 1) throw bad("not for the PS3");
    const uint32_t meta_at = r32(file, 8), meta_count = r32(file, 12), count = r32(file, 20);
    const uint64_t total = r64(file, 24), data_offset = r64(file, 32), data_size = r64(file, 40);
    if (total != file.size() || data_offset > file.size() || data_size > file.size() - data_offset) throw bad("sizes outside the file");
    if ((uint64_t)count * ITEM > data_size) throw bad("item table outside the data");

    PkgFile pkg;
    pkg.content_id.assign((const char *)file.data() + 48, CONTENT_ID);
    pkg.patch = false;
    uint64_t at = meta_at;
    for (uint32_t i = 0; i < meta_count; ++i) {
        if (at + 8 > data_offset) throw bad("metadata outside the header");
        const uint32_t id = r32(file, at), size = r32(file, at + 4);
        if (at + 8 + size > data_offset) throw bad("metadata outside the header");
        if (id == 3 && size == 4) pkg.patch = (r32(file, at + 8) & FLAG_PATCH) != 0;
        if (id == 5 && size == 4) pkg.version[0] = file[at + 10], pkg.version[1] = file[at + 11];
        at += 8 + size;
    }

    Bytes data(file.begin() + data_offset, file.begin() + data_offset + data_size);
    scramble(file.data() + 96, 0, data.data(), data.size());
    for (uint32_t i = 0; i < count; ++i) {
        const size_t e = (size_t)ITEM * i;
        const uint64_t name_at = r32(data, e), name_size = r32(data, e + 4), item_at = r64(data, e + 8), item_size = r64(data, e + 16);
        const uint32_t kind = r32(data, e + 24);
        if (name_size > NAME_LIMIT || name_at > data_size || name_size > data_size - name_at) throw bad("a name outside the data");
        if (item_at > data_size || item_size > data_size - item_at) throw bad("a file outside the data");
        PkgItem it;
        it.name.assign((const char *)data.data() + name_at, name_size);
        it.folder = (kind & 0xFF) == KIND_FOLDER;
        if (!it.folder) it.data.assign(data.begin() + item_at, data.begin() + item_at + item_size);
        pkg.items.push_back(std::move(it));
    }
    return pkg;
}

}  // namespace ps3pkg
