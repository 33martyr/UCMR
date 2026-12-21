// sfo.h - read and write PS4 param.sfo files (the "\0PSF" key/value table in sce_sys/).
//
// Layout (all little endian):
//   0x00  magic "\0PSF", u32 version, u32 key table offset, u32 data table offset, u32 entry count
//   0x14  entry count x 16-byte index entries:
//           u16 key offset (into the key table), u16 format, u32 length, u32 max length, u32 data offset
//   key table: NUL-terminated key names in index order, padded with zeros to a multiple of 4
//   data table: every entry owns `max length` bytes, in index order
// Formats: 0x0404 int32 (length 4), 0x0204 utf-8 string with its NUL counted in the length,
//          0x0004 utf-8 "special" (no NUL, used for binary-ish values).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "le.h"

namespace ps4pkg {

enum : uint16_t { SFO_UTF8_SPECIAL = 0x0004, SFO_UTF8 = 0x0204, SFO_INT32 = 0x0404 };

struct SfoEntry {
    std::string key;
    uint16_t fmt = SFO_UTF8;
    uint32_t len = 0;      // bytes in use
    uint32_t max_len = 0;  // bytes reserved in the data table
    Bytes data;            // exactly max_len bytes (the reserved area, unused tail kept as found)
};

class Sfo {
public:
    uint32_t version = 0x101;
    std::vector<SfoEntry> entries;  // in index order (keys sorted for files written by Sony tools)

    // Parses a param.sfo image; throws std::runtime_error on a malformed file.
    static Sfo load(const Bytes& file);
    // Writes the table back in the standard layout described above.
    Bytes save() const;

    // Returns the entry with this key, or nullptr.
    const SfoEntry* find(const std::string& key) const;
    // Returns a string value (0x0204 or 0x0004) without trailing NULs, or nothing if missing / not a string.
    std::optional<std::string> get_string(const std::string& key) const;
    // Returns an int32 value, or nothing if missing / not an int.
    std::optional<uint32_t> get_int(const std::string& key) const;
    // Sets a string. An existing key keeps its format and max length (throws if the value does not fit);
    // a new key gets format `fmt` and max length `max_len` (0 = the value length rounded up to 4) and is
    // inserted in sorted key order.
    void set_string(const std::string& key, const std::string& value, uint32_t max_len = 0, uint16_t fmt = SFO_UTF8);
    // Sets an int32 (format 0x0404, length 4); new keys are inserted in sorted key order.
    void set_int(const std::string& key, uint32_t value);
    // Returns a printable form of an entry's value ("0x..." for ints, the text for strings).
    static std::string value_text(const SfoEntry& e);

private:
    SfoEntry* find_mut(const std::string& key);
    SfoEntry& insert_sorted(SfoEntry e);
};

}  // namespace ps4pkg
