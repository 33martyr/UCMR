// ps3.h - the PS3 file formats the launcher reads by itself, so a player no longer needs RPCS3 to prepare the import:
// a SELF (EBOOT.BIN, .sprx, .self) decrypted into its ELF, a RAP licence file turned into its licence key, a PS3
// package (.pkg) installed into a folder laid out like RPCS3's dev_hdd0/game, and an EDAT licence check. Part of
// uncharted_native.dll; Windows, Linux and macOS.
//
// Credits: this follows how RPCS3 (https://github.com/RPCS3/rpcs3, GPL v2, by the RPCS3 team) handles these formats,
// and the keys come from RPCS3's key files. Thanks to the RPCS3 team; this project is not endorsed by RPCS3.
//
// No key is part of this source: the launcher reads the keys out of RPCS3's own key files, fetched from RPCS3's
// repository at a fixed version and checked by their SHA-256 (keys_from_rpcs3, core.cpp ps3_keys), or from a key file
// the player puts in place (load_keys).
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ps3 {

using Key16 = std::array<uint8_t, 16>;

// The keys from the player's key file. One line per key, "#" starts a comment, values in hex:
//   self app <revision> <erk: 32 bytes> <riv: 16 bytes>     keys of a game executable (program type APP)
//   self npdrm <revision> <erk> <riv>                       keys of an NPDRM executable (store and update builds)
//   klic-free / klic-key / rap-key / rap-pbox / rap-e1 / rap-e2 / pkg-key / edat-key-0 / edat-key-1 / edat-iv <16 bytes>
struct Keys {
    struct Self {
        std::array<uint8_t, 32> erk{};
        Key16 riv{};
    };
    std::map<std::pair<uint32_t, uint32_t>, Self> self;   // (program type: 4 APP, 8 NPDRM; key revision) -> keys
    Key16 klic_free{}, klic_key{}, rap_key{}, rap_pbox{}, rap_e1{}, rap_e2{}, pkg_key{}, edat_key0{}, edat_key1{}, edat_iv{};
    bool has_klic_free = false, has_klic_key = false, has_rap = false, has_pkg_key = false, has_edat = false;
};

// Reads a key file. False with a reason when it cannot be read or a line is not understood.
bool load_keys(const std::filesystem::path &file, Keys &keys, std::string &error);

// Reads the keys out of RPCS3's own key files (rpcs3/Crypto/key_vault.h and key_vault.cpp, as text): the APP and NPDRM
// executable keys, and the klicensee, RAP and package keys. False when they are not laid out as expected.
bool keys_from_rpcs3(const std::string &header, const std::string &source, Keys &keys, std::string &error);

// The licence key a RAP file (16 bytes, named <content id>.rap) stands for.
bool rap_licence(const std::filesystem::path &rap, const Keys &keys, Key16 &licence, std::string &error);

// What a SELF says about its licence: the content id and the licence type of its NPDRM header (1 network, 2 local:
// both need the RAP; 3 free: needs none). npdrm is false for a SELF without that header (a disc executable).
struct SelfInfo {
    bool npdrm = false;
    int licence = 0;
    std::string content_id;
};

// A text value of a PARAM.SFO file (e.g. TITLE_ID, APP_VER); empty when the file or the key is not there.
std::string sfo_value(const std::filesystem::path &file, const std::string &key);

// Reads the NPDRM header of a SELF without decrypting it. False when the file is not a SELF.
bool self_info(const std::string &self, SelfInfo &info);

// Decrypts a SELF into its ELF. licence: the RAP's key, needed for a paid (network or local) licence, else null.
bool decrypt_self(const std::string &self, const Keys &keys, const Key16 *licence, std::string &elf, std::string &error);

// Installs a PS3 game package into games/<title id>, with USRDIR/EBOOT.elf decrypted beside its EBOOT.BIN. A package is
// installed only with its RAP: a file named <the package's content id>.rap whose licence key decrypts the package's
// own USRDIR/EBOOT.BIN. The one exception is a free (licence-free) update that free_ok accepts (it is given the decrypted
// EBOOT): it needs no RAP, and rap is not used. A package without an EBOOT (DLC) is installed only with the RAP named
// after its content id, whose licence key opens the package's paid licence files (EDAT) of that content id, as RPCS3
// checks it: there must be at least one. A licence file without data (Uncharted's DLC licences hold none) has nothing
// the key could open, so there, as in RPCS3, the RAP is found by its name alone. Its files are
// added to the title's folder without replacing the title's own top-level files (PARAM.SFO and the like). Nothing is
// written when these checks fail. title_id: the folder it went into; update: it was such an update; dlc: it was DLC.
bool install_pkg(const std::filesystem::path &pkg, const std::filesystem::path &rap, const std::filesystem::path &games,
                 const Keys &keys, const std::function<bool(const std::string &elf)> &free_ok, std::string &title_id,
                 bool &update, bool &dlc, std::string &error);

}  // namespace ps3
