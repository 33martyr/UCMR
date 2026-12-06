// u2mp PS3 animation data: game-free conversion of the type 12 (CharacterMove) animation blob between the PC form and
// the form a PS3 (Uncharted 2 1.10) sends and reads (u2mp/docs/spec/crossplay-ps3-events.md section 4).
//
// The PC form stays what PCs use between themselves (netanim.cpp): every leaf carries a 10-bit phase, the blob is held
// as little-endian 32-bit words (so its wire bytes are each 4-byte group reversed) and the bit count is rounded up to
// whole words. The PS3 form: logical bit order, the exact count, a leaf's phase 4 / 8 / 16 bits by its animation's frame
// count, and only list entries the PS3's tables hold. The conversion walks the blob grammar (header, anim list, node
// stream up to the end code) and rewrites the list and the leaves; every other bit is copied.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "ps3_events.h"

namespace u2mp::ps3_anim {

using ps3_events::Bits;
using ps3_events::Cursor;
using ps3_events::get_bits;

constexpr unsigned kPcPhaseBits = 10;
constexpr uint32_t kPcPhaseMax = 1023;
constexpr uint32_t kMaxBlobBits = 1360;     // what one blob may hold (F2.4)
constexpr size_t kEventBlobBytes = 172;     // event memory reserved for the blob (F2.4)
constexpr uint32_t kPcNoAnim = 0x7ff;       // an index no PC group holds: the PC reader then shows the bind pose
constexpr uint32_t kBindPosePlayer = 0xc45cf708u, kBindPoseObject = 0x1a1c52d3u;   // name ids (F12.5)

// One anim list entry: group code 0..6 (a slot of the character's anim control) or 7 (art group by name id), and the
// anim's position in that group (its table sorted by name id).
struct Entry {
    uint32_t code = 0;
    uint32_t index = 0;
    uint32_t group = 0;   // code 7 only
};

// PS3 phase width by frame count (F11.1).
struct PhaseWidth {
    unsigned bits;
    uint32_t max;
};
inline PhaseWidth ps3_width(uint32_t frames) {
    if (frames <= 8) return {4, 15};
    if (frames <= 64) return {8, 255};
    return {16, 65535};
}

// Phase values between the PC's 10 bits and a PS3 width, rounded to the nearest step. Both ends stay exact (0 and the
// top value). A PS3 value goes to 10 bits and back unchanged for widths 4 and 8; a PC value goes to 16 bits and back
// unchanged.
inline uint32_t phase_to_ps3(uint32_t q10, uint32_t max) {
    if (q10 > kPcPhaseMax) q10 = kPcPhaseMax;
    return (q10 * max + kPcPhaseMax / 2) / kPcPhaseMax;
}
inline uint32_t phase_to_pc(uint32_t q, uint32_t max) {
    if (q > max) q = max;
    return (q * kPcPhaseMax + max / 2) / max;
}

// What is known about list entries; ps3_convert.cpp answers from the PC's own guarded tables (ps3_anim_groups.h), tests from
// fixtures. `player`: the blob of a player (true) or of another character such as a co-op enemy (false).
struct Tables {
    virtual ~Tables() = default;
    // A PC entry the PS3 holds as the same animation: its PS3 entry and PS3 frame count. False: not proven.
    virtual bool to_ps3(bool player, const Entry &pc, Entry &ps3, uint32_t &ps3_frames) const = 0;
    // A PS3 entry: its PS3 frame count (false: unknown, a leaf naming it cannot be read), and its PC twin (on_pc).
    virtual bool from_ps3(bool player, const Entry &ps3, uint32_t &ps3_frames, Entry &pc, bool &on_pc) const = 0;
    // The PS3 bind-pose entry of the form and its frame count. False: unknown.
    virtual bool ps3_bind_pose(bool player, Entry &ps3, uint32_t &ps3_frames) const = 0;
};

// ---- the blob grammar (F10) -----------------------------------------------------------------------------------------

struct Node {
    uint32_t kind = 0;      // 0, 1 blends; 2 leaf; 3 with a sub type
    uint32_t sub = 0;       // kind 3: 0 back reference, 1 end, 2 / 3 no arguments
    uint32_t arg = 0;       // kinds 0 / 1 and back reference: the argument bits, copied as they are
    unsigned arg_bits = 0;
    uint32_t list = 0;      // leaf: list entry it uses
    uint32_t phase = 0;     // leaf: phase value
};

struct Tree {
    Bits header;            // root locator; player form: a second locator and an 8-bit value
    bool sequential = true; // S: the k-th leaf uses list entry k
    bool one_group = true;  // G: one group code for the whole list
    Entry common;           // G = 1: the code (also when the list is empty)
    std::vector<Entry> entries;
    std::vector<Node> nodes;   // up to and including the end code
};

inline unsigned position_bits(size_t n) { return n <= 2 ? 1 : n <= 4 ? 2 : n <= 8 ? 3 : n <= 16 ? 4 : 5; }

// Header and list. header_ok tells whether the locators (and the player form's 8-bit value) were complete.
inline bool parse_head(Cursor &c, bool player, Tree &t, bool &header_ok) {
    const uint32_t from = c.pos;
    ps3_events::skip_locator(c);
    if (player) ps3_events::skip_locator(c), c.take(8);
    header_ok = c.ok;
    if (!c.ok) return false;
    t.header = Bits();
    t.header.copy(c.w, from, c.pos - from);
    const uint32_t n = c.take(5);
    t.sequential = c.take(1) != 0;
    t.entries.assign(n, Entry{});
    for (Entry &e : t.entries) e.index = c.take(11);
    t.one_group = c.take(1) != 0;
    auto code = [&](Entry &e) {
        e.code = c.take(3);
        e.group = e.code == 7 ? c.take(32) : 0;
    };
    if (t.one_group) {
        code(t.common);
        for (Entry &e : t.entries) e.code = t.common.code, e.group = t.common.group;
    } else {
        for (Entry &e : t.entries) code(e);
    }
    return c.ok;
}

// The node stream up to the end code. width[i] = phase bits of a leaf naming entry i; 0 = unknown (fails).
inline bool parse_nodes(Cursor &c, Tree &t, const std::vector<unsigned> &width) {
    t.nodes.clear();
    uint32_t leaves = 0;
    while (c.ok) {
        Node nd;
        nd.kind = c.take(2);
        if (nd.kind == 2) {
            nd.list = t.sequential ? leaves : c.take(position_bits(t.entries.size()));
            if (!c.ok || nd.list >= t.entries.size() || width[nd.list] == 0) return false;
            nd.phase = c.take(width[nd.list]);
            ++leaves;
        } else if (nd.kind == 3) {
            nd.sub = c.take(2);
            if (nd.sub == 0) nd.arg_bits = 2, nd.arg = c.take(2);
        } else {
            nd.arg_bits = nd.kind == 0 ? 11 : 3;   // bool, bool, 1 bit (+ the 8-bit weight for kind 0)
            nd.arg = c.take(nd.arg_bits);
        }
        if (!c.ok) return false;
        t.nodes.push_back(nd);
        if (nd.kind == 3 && nd.sub == 1) return true;
    }
    return false;
}

inline bool same_code(const Entry &a, const Entry &b) { return a.code == b.code && (a.code != 7 || a.group == b.group); }

inline Bits emit(const Tree &t, const std::vector<unsigned> &width) {
    Bits b;
    b.append(t.header);
    b.push(uint32_t(t.entries.size()), 5);
    b.push(t.sequential ? 1 : 0, 1);
    for (const Entry &e : t.entries) b.push(e.index, 11);
    bool uniform = true;
    for (const Entry &e : t.entries) uniform = uniform && same_code(e, t.entries[0]);
    const bool one = t.one_group && uniform;
    b.push(one ? 1 : 0, 1);
    auto code = [&](const Entry &e) {
        b.push(e.code, 3);
        if (e.code == 7) b.push(e.group, 32);
    };
    if (one) code(t.entries.empty() ? t.common : t.entries[0]);
    else for (const Entry &e : t.entries) code(e);
    for (const Node &nd : t.nodes) {
        b.push(nd.kind, 2);
        if (nd.kind == 2) {
            if (!t.sequential) b.push(nd.list, position_bits(t.entries.size()));
            b.push(nd.phase, width[nd.list]);
        } else if (nd.kind == 3) {
            b.push(nd.sub, 2);
            if (nd.sub == 0) b.push(nd.arg, 2);
        } else {
            b.push(nd.arg, nd.arg_bits);
        }
    }
    return b;
}

// A header with the character at the origin, unrotated (only when even the sender's header is unreadable).
inline Bits zero_header(bool player) {
    Bits h;
    for (int k = 0; k < (player ? 2 : 1); ++k) {
        h.push(0, 18), h.push(0, 18), h.push(0, 18);
        h.push(0, 1), h.push(0, 1), h.push(0, 1);
        h.push(1, 1), h.push(8190, 13);   // w = 1.0
    }
    if (player) h.push(0, 8);
    return h;
}

// One leaf showing entry e at phase 0.
inline Bits one_leaf_tree(const Bits &header, const Entry &e, unsigned width) {
    Tree t;
    t.header = header;
    t.entries = {e};
    t.common = e;
    Node leaf, end;
    leaf.kind = 2;
    end.kind = 3, end.sub = 1;
    t.nodes = {leaf, end};
    return emit(t, {width});
}

// No list and no leaf: nothing for the reader to look up.
inline Bits no_leaf_tree(const Bits &header) {
    Tree t;
    t.header = header;
    t.one_group = false;
    Node end;
    end.kind = 3, end.sub = 1;
    t.nodes = {end};
    return emit(t, {});
}

// How a blob crossed.
enum class Outcome {
    same_tree,     // every list entry has its twin on the other side
    bind_leaves,   // some entries had none: their leaves show the bind pose
    bind_only,     // the tree could not be read: one bind-pose leaf with the sender's header
    no_leaves,     // nothing the receiver can look up was known: header only (PC -> PS3 without the bind-pose entry)
};

inline const char *outcome_name(Outcome o) {
    switch (o) {
    case Outcome::same_tree: return "same tree";
    case Outcome::bind_leaves: return "unknown anims as bind pose";
    case Outcome::bind_only: return "unreadable tree, bind pose only";
    case Outcome::no_leaves: return "no PS3 bind-pose entry, no leaves";
    }
    return "?";
}

// PC form (logical bits, 10-bit phases) -> PS3 form (exact count). Never puts an entry the tables do not prove.
// pc_form false: the leaves' phase widths are not known (netanim not installed): only the header crosses.
inline Outcome pc_to_ps3(const Bits &pc, bool player, const Tables &tab, Bits &out, bool pc_form = true) {
    Entry bind;
    uint32_t bind_frames = 0;
    const bool have_bind = tab.ps3_bind_pose(player, bind, bind_frames);
    auto fallback = [&](const Bits &header) {
        if (have_bind) {
            out = one_leaf_tree(header, bind, ps3_width(bind_frames).bits);
            return Outcome::bind_only;
        }
        out = no_leaf_tree(header);
        return Outcome::no_leaves;
    };
    Tree t;
    Cursor c{pc.w.data(), 0, pc.n};
    bool header_ok = false;
    const bool head = parse_head(c, player, t, header_ok);
    if (!head || !pc_form || !parse_nodes(c, t, std::vector<unsigned>(t.entries.size(), kPcPhaseBits)))
        return fallback(header_ok ? t.header : zero_header(player));

    std::vector<unsigned> width(t.entries.size());
    std::vector<uint32_t> top(t.entries.size());
    std::vector<bool> as_bind(t.entries.size(), false);
    bool replaced = false;
    for (size_t i = 0; i < t.entries.size(); ++i) {
        Entry o;
        uint32_t frames = 0;
        if (tab.to_ps3(player, t.entries[i], o, frames)) {
            t.entries[i] = o;
        } else if (have_bind) {
            t.entries[i] = bind;
            frames = bind_frames;
            as_bind[i] = replaced = true;
        } else {
            out = no_leaf_tree(t.header);
            return Outcome::no_leaves;
        }
        width[i] = ps3_width(frames).bits;
        top[i] = ps3_width(frames).max;
    }
    if (t.one_group && !t.entries.empty()) t.common = t.entries[0];
    for (Node &nd : t.nodes)
        if (nd.kind == 2) nd.phase = as_bind[nd.list] ? 0 : phase_to_ps3(nd.phase, top[nd.list]);
    out = emit(t, width);
    if (out.n > kMaxBlobBits) return fallback(t.header);
    return replaced ? Outcome::bind_leaves : Outcome::same_tree;
}

// Rounds a PC-form blob up to whole 32-bit words with zero bits (F9.4).
inline void pad_to_words(Bits &b) {
    while (b.n % 32) b.push(0, 1);
}

// The PC-form blob that shows the bind pose: `header` and one leaf naming no PC animation, padded to whole words.
inline Bits pc_bind_leaf(const Bits &header) {
    Bits out = one_leaf_tree(header, Entry{0, kPcNoAnim, 0}, kPcPhaseBits);
    pad_to_words(out);
    return out;
}

// The same from a PS3 blob that is not converted (crossplay-ps3-events.md section 4): its header when that can be
// read, else the character at the origin. Never any of its PS3 list entries.
inline Bits pc_bind_pose(const Bits &ps3, bool player) {
    Tree t;
    Cursor c{ps3.w.data(), 0, ps3.n};
    bool header_ok = false;
    parse_head(c, player, t, header_ok);
    return pc_bind_leaf(header_ok ? t.header : zero_header(player));
}

// PS3 form -> PC form (10-bit phases, padded to whole words). A tree that cannot be read (a leaf naming an entry of
// unknown frame count, a stream that ends early) is not passed on: the PC gets the sender's header and one leaf the
// PC reader shows as the bind pose. A list entry the tables do not know and no leaf names becomes "no PC animation"
// too: no PS3 code or index ever reaches the PC blob.
inline Outcome ps3_to_pc(const Bits &ps3, bool player, const Tables &tab, Bits &out) {
    const Entry none{0, kPcNoAnim, 0};
    auto fallback = [&](const Bits &header) {
        out = pc_bind_leaf(header);
        return Outcome::bind_only;
    };
    Tree t;
    Cursor c{ps3.w.data(), 0, ps3.n};
    bool header_ok = false;
    if (!parse_head(c, player, t, header_ok)) return fallback(header_ok ? t.header : zero_header(player));
    std::vector<unsigned> width(t.entries.size(), 0);
    std::vector<uint32_t> top(t.entries.size(), 1);
    std::vector<bool> absent(t.entries.size(), false);
    bool replaced = false;
    for (size_t i = 0; i < t.entries.size(); ++i) {
        uint32_t frames = 0;
        Entry pc;
        bool on_pc = false;
        if (!tab.from_ps3(player, t.entries[i], frames, pc, on_pc)) {   // width stays unknown: a leaf naming it fails
            t.entries[i] = none;
            absent[i] = replaced = true;
            continue;
        }
        width[i] = ps3_width(frames).bits;
        top[i] = ps3_width(frames).max;
        if (on_pc) {
            t.entries[i] = pc;
        } else {
            t.entries[i] = none;
            absent[i] = replaced = true;
        }
    }
    if (!parse_nodes(c, t, width)) return fallback(t.header);
    if (t.one_group && !t.entries.empty()) t.common = t.entries[0];
    for (Node &nd : t.nodes)
        if (nd.kind == 2) nd.phase = absent[nd.list] ? 0 : phase_to_pc(nd.phase, top[nd.list]);
    out = emit(t, std::vector<unsigned>(t.entries.size(), kPcPhaseBits));
    pad_to_words(out);
    if (out.n > kEventBlobBytes * 8) return fallback(t.header);
    return replaced ? Outcome::bind_leaves : Outcome::same_tree;
}

// ---- byte orders of the blob ----------------------------------------------------------------------------------------

// The PC blob's wire bits are its memory bytes in order, the memory holding little-endian words of the logical bits
// (F8.2): logical bit i travels at 8 * (4 * (i / 32) + 3 - (i % 32) / 8) + i % 8. The map is its own inverse, so this
// turns n PC wire bits at pos into logical bits and logical bits into PC wire bits. Bits whose place lies at or past
// n (the last, partly used word of an unpadded count) are lost on the wire and come out as 0.
inline Bits swap_groups(const uint32_t *w, uint32_t pos, uint32_t n) {
    Bits b;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t o = 8 * (4 * (i / 32) + 3 - (i % 32) / 8) + i % 8;
        b.push(o < n ? get_bits(w, pos + o, 1) : 0, 1);
    }
    return b;
}

// The PC event memory of a blob: little-endian words of the logical bits, zero after them, `bytes` bytes in all.
inline void blob_to_memory(const Bits &b, uint8_t *mem, size_t bytes) {
    std::memset(mem, 0, bytes);
    for (size_t k = 0; k < b.w.size() && 4 * k + 4 <= bytes; ++k)
        for (unsigned j = 0; j < 4; ++j) mem[4 * k + j] = uint8_t(b.w[k] >> (8 * j));
}

// ---- the type 12 body (F3): stamp 11, blob count 11, blob, flags 3 (bit 0 = player form), the rest ----------------

struct BodyBlob {
    uint32_t n = 0;         // blob bits
    uint32_t blob_at = 0;   // first blob bit in the stream
    uint32_t rest_at = 0;   // the flags
    bool player = false;
};

inline bool find_blob(const uint32_t *w, uint32_t start, uint32_t limit, BodyBlob &b) {
    if (start > limit || limit - start < 22) return false;
    b.n = get_bits(w, start + 11, 11);
    b.blob_at = start + 22;
    b.rest_at = b.blob_at + b.n;
    if (b.rest_at > limit || limit - b.rest_at < 3) return false;
    b.player = (get_bits(w, b.rest_at, 3) & 1u) != 0;
    return true;
}

// After the game's Write of a type 12 body at `start`: its PC-form blob replaced by the PS3 form, count and all; the
// rest of the body moves along. ok = false (stream unchanged) when the body does not fit in the stream.
inline Outcome body_to_ps3(BitStream &bs, uint32_t start, const Tables &tab, bool &ok, bool pc_form = true) {
    BodyBlob b;
    ok = false;
    if (!find_blob(bs.data, start, bs.bits, b)) return Outcome::bind_only;
    const Bits pc = swap_groups(bs.data, b.blob_at, b.n);
    Bits ps3;
    const Outcome o = pc_to_ps3(pc, b.player, tab, ps3, pc_form);
    Bits with;
    with.push(ps3.n, 11);
    with.append(ps3);
    ok = ps3_events::replace(bs, start + 11, b.rest_at, with);
    return o;
}

// ---- tables as data rows (tests; a run-time remap (crossplay-ps3-events.md section 3) if the table rules differ) -------

constexpr uint8_t kFormPlayer = 1, kFormObject = 2;
constexpr uint16_t kNoTwin = 0xffff;

// One animation the PS3 holds: where it sits on both sides (by name id: same id, same group), the PS3 frame count
// (the phase width both ends use), and whether it is the form's bind pose.
struct Row {
    uint8_t forms;        // kFormPlayer | kFormObject
    uint8_t code;         // group code 0..7
    uint32_t group;       // art group name id (code 7 only)
    uint16_t pc_index;    // kNoTwin: the PC lacks it
    uint16_t ps3_index;
    uint16_t ps3_frames;
    uint8_t bind_pose;
};

// Tables over rows (a data table, or rows built by name from both sides' group lists).
struct RowTables : Tables {
    const Row *rows = nullptr;
    size_t count = 0;

    RowTables() = default;
    RowTables(const Row *r, size_t n) : rows(r), count(n) {}

    static bool fits(const Row &r, bool player, const Entry &e) {
        return (r.forms & (player ? kFormPlayer : kFormObject)) && r.code == e.code && (e.code != 7 || r.group == e.group);
    }
    bool to_ps3(bool player, const Entry &pc, Entry &ps3, uint32_t &frames) const override {
        for (size_t i = 0; i < count; ++i) {
            const Row &r = rows[i];
            if (r.pc_index != kNoTwin && r.pc_index == pc.index && fits(r, player, pc)) {
                ps3 = Entry{r.code, r.ps3_index, r.group};
                frames = r.ps3_frames;
                return true;
            }
        }
        return false;
    }
    bool from_ps3(bool player, const Entry &ps3, uint32_t &frames, Entry &pc, bool &on_pc) const override {
        for (size_t i = 0; i < count; ++i) {
            const Row &r = rows[i];
            if (r.ps3_index == ps3.index && fits(r, player, ps3)) {
                frames = r.ps3_frames;
                on_pc = r.pc_index != kNoTwin;
                pc = Entry{r.code, on_pc ? r.pc_index : kPcNoAnim, r.group};
                return true;
            }
        }
        return false;
    }
    bool ps3_bind_pose(bool player, Entry &ps3, uint32_t &frames) const override {
        for (size_t i = 0; i < count; ++i) {
            const Row &r = rows[i];
            if (r.bind_pose && (r.forms & (player ? kFormPlayer : kFormObject))) {
                ps3 = Entry{r.code, r.ps3_index, r.group};
                frames = r.ps3_frames;
                return true;
            }
        }
        return false;
    }
};

// Rows of one group from both sides' anim name ids, each list in its table order (rising name id), by name: an anim
// on both sides gets both positions, a PS3-only anim kNoTwin on the PC side, a PC-only anim no row (never sent).
inline void add_group_rows(std::vector<Row> &rows, uint8_t forms, uint8_t code, uint32_t group,
                           const std::vector<uint32_t> &pc_ids, const std::vector<uint32_t> &ps3_ids,
                           const std::vector<uint16_t> &ps3_frames, uint32_t bind_id) {
    for (size_t j = 0; j < ps3_ids.size(); ++j) {
        uint16_t pc = kNoTwin;
        for (size_t i = 0; i < pc_ids.size(); ++i)
            if (pc_ids[i] == ps3_ids[j]) pc = uint16_t(i);
        rows.push_back(Row{forms, code, group, pc, uint16_t(j), j < ps3_frames.size() ? ps3_frames[j] : uint16_t(1),
                           uint8_t(bind_id != 0 && ps3_ids[j] == bind_id ? 1 : 0)});
    }
}

// ---- types 7 and 64: one (group slot, index) of the player (crossplay-ps3-events.md sections 2 and 3) ----------------

// The index a PS3 gets for the PC's (slot, index); -1 = none (has-anim 0).
inline int32_t event_anim_to_ps3(const Tables &tab, int32_t slot, int32_t index) {
    if (index < 0 || slot < 0 || slot > 6) return -1;
    Entry o;
    uint32_t frames = 0;
    if (!tab.to_ps3(true, Entry{uint32_t(slot), uint32_t(index), 0}, o, frames) || o.code != uint32_t(slot)) return -1;
    return int32_t(o.index);
}

// The PC index for a PS3's (slot, index); -1 = none.
inline int32_t event_anim_to_pc(const Tables &tab, int32_t slot, int32_t index) {
    if (index < 0 || slot < 0 || slot > 6) return -1;
    uint32_t frames = 0;
    Entry pc;
    bool on_pc = false;
    if (!tab.from_ps3(true, Entry{uint32_t(slot), uint32_t(index), 0}, frames, pc, on_pc) || !on_pc ||
        pc.code != uint32_t(slot))
        return -1;
    return int32_t(pc.index);
}

}  // namespace u2mp::ps3_anim
