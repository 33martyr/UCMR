/* Unit test of the archive reader (src/tlou/psarc.h): a file is found by the MD5 of its name, also when the archive's list
 * of names is in another order than its files, and by that list when no file has the MD5. */
#include "tlou/psarc.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <utility>

namespace {

std::string number(uint64_t value, int size) {
    std::string out;
    while (size--) out += static_cast<char>(value >> 8 * size);
    return out;
}
std::string digest(const char *hex) {
    std::string out;
    for (; *hex; hex += 2) out += static_cast<char>(std::stoi(std::string(hex, 2), nullptr, 16));
    return out;
}

}  // namespace

int main() {
    const std::string long_name(80, 'x'); /* its MD5 takes a second block */
    const std::pair<std::string, std::string> files[] = {
        {std::string(16, '\0'), "abc\na\nnot-there\n" + long_name},
        {digest("0cc175b9c0f1b6a831c399e269772661"), "the file a"},     /* MD5 of "a", second in the list */
        {digest("900150983cd24fb0d6963f7d28e17f72"), "the file abc"},   /* MD5 of "abc", first in the list */
        {std::string(16, '\1'), "found by the list"},
        {digest("46b05b916d6fc15520a8defacee4a6bb"), "the long one"},
    };
    constexpr size_t kCount = std::size(files), kContents = 32 + kCount * 30 + kCount * 2;
    std::string table, blocks, data;
    for (size_t i = 0; i < kCount; ++i) {
        const auto &[name, text] = files[i];
        table += name + number(i, 4) + number(text.size(), 5) + number(kContents + data.size(), 5);
        blocks += number(text.size(), 2);
        data += text;
    }
    const auto path = std::filesystem::temp_directory_path() / "ucmr_test_psarc.psarc";
    std::ofstream(path, std::ios::binary) << "PSAR" << number(0x10004, 4) << "zlib" << number(kContents, 4) << number(30, 4)
                                          << number(kCount, 4) << number(0x10000, 4) << number(0, 4) << table << blocks << data;
    {
        tlou::Psarc archive(path, [](const std::string &, std::string &) { return false; });
        assert(archive.read("a") == "the file a");
        assert(archive.read("abc") == "the file abc");
        assert(archive.read("not-there") == "found by the list");
        assert(archive.read(long_name) == "the long one");
        assert(!archive.read("nothing"));
    }
    std::filesystem::remove(path);
    std::puts("archive reader: ok");
}
