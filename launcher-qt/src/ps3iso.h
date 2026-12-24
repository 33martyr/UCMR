// ps3iso.h - a PS3 disc image (.iso) as the PS3 folder the multiplayer imports read. Plain C++, no Qt.
//
// The image is an ISO 9660 volume: its file table is read (the Joliet one, which has the names as the game uses them)
// and the game's PS3_GAME folder is written out once; from then on it is a disc dump like any other. An image that
// is not encrypted needs no key, as in RPCS3. A disc copied sector by sector is still encrypted: it is read with the
// disc's key file beside it (<image>.dkey or .key, as RPCS3 takes it). No key is part of this source.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ps3iso {

struct Extent { uint64_t at, size; };   // bytes in the image
struct File {
    std::string path;                   // UTF-8, with '/', e.g. PS3_GAME/USRDIR/EBOOT.BIN
    uint64_t size = 0;
    std::vector<Extent> extents;        // a file of 4 GB or more has several
};

enum class Game { U2, U3 };

struct Disc {
    std::filesystem::path image;
    std::vector<File> files;            // every file of the image
    std::vector<File> wanted;           // those the import may read (no videos)
    uint64_t bytes = 0;                 // the size of `wanted`
    std::vector<uint32_t> plain;        // first and last sector of each region that is not encrypted
    std::string key;                    // 16 bytes; empty: the image is not encrypted
};

// Reads the image's file table, finds its key when it is encrypted, and checks that it holds the game.
// false: `error` says why, as a sentence for the player.
bool open(const std::filesystem::path &image, Game game, Disc &disc, std::string &error);

// Where the disc is unpacked to in `parent`: "<image's name> (unpacked)". `done`: it is there already, complete.
std::filesystem::path place(const Disc &disc, const std::filesystem::path &parent, bool &done);

// Writes the wanted files to `to`: into "<to>.part" first, renamed when all of it is written, so a folder that exists
// is complete. progress(bytes written) returning false stops it (then `error` is empty). Nothing is left behind when
// it does not finish.
bool unpack(const Disc &disc, const std::filesystem::path &to, const std::function<bool(uint64_t)> &progress,
            std::string &error);

}  // namespace ps3iso
