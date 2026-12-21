// selfsign.h - the package's EBOOT.BIN as a signed NPDRM SELF, so a console with PS3HEN or custom firmware starts it.
//
// A console's loader only starts an executable whose header carries a valid signature. PS3HEN and custom firmware
// accept the executable keys of firmware 3.55 and older, whose private keys are public. The patched ELF is therefore
// written as an NPDRM SELF made with the NPDRM keys of firmware 3.55 (key revision 0x000A) and a free licence (no
// licence file needed), its NPD record naming the package's own content id.
//
// No key is part of this source. The keys come from RPCS3's own key files (rpcs3/Crypto/key_vault.h and
// key_vault.cpp, the files the launcher already fetches for its EBOOT decryption); the loader's curve table, which RPCS3
// does not have, is the file scetool reads as data/ldr_curves (the launcher fetches it, or the player gives their own). The layout
// follows the SELF format as RPCS3 reads it and as scetool writes it (https://github.com/RPCS3/rpcs3, GPL v2; scetool
// by naehrwert and flatz); the code is written from the format, not copied.
#pragma once
#include "selfcrypto.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ps3pkg {

using Bytes = std::vector<uint8_t>;

struct SignKeys {
    uint16_t revision = 0x000A;          // the NPDRM key revision used
    uint8_t erk[32]{}, riv[16]{};        // its metadata keys
    uint8_t pub[40]{}, priv[21]{};       // its signing keys
    Curve curve;                         // its loader curve
    uint8_t klic_free[16]{}, klic_key[16]{}, np_tid[16]{}, np_ci[16]{};
    Curve vsh;                           // the curve of the NP signature at the end of the file
};

// Reads the keys out of RPCS3's key_vault.h and key_vault.cpp (their text) and the ldr_curves file's bytes.
// Returns an empty string, or what is missing.
std::string load_sign_keys(const std::string &key_vault_h, const std::string &key_vault_cpp, const Bytes &ldr_curves, SignKeys &keys);

// What the signed SELF keeps from the update's own EBOOT.BIN (its unencrypted header records).
struct SelfIdentity {
    uint64_t auth_id = 0, app_version = 0;
    uint32_t vendor_id = 0, np_app_type = 0;
    uint8_t ctrl_flags[0x20]{};
    uint8_t digest1[0x14]{};
};
// From the update's EBOOT.BIN; throws when it is not an NPDRM SELF.
SelfIdentity identity_of(const Bytes &self);

// The ELF as a signed NPDRM SELF. content_id: the package's (36 characters); random: 32 random bytes per call is
// enough, the signer stretches them (keys of the sections, the signature's nonce).
Bytes sign_self(const Bytes &elf, const SelfIdentity &id, const std::string &content_id, const SignKeys &keys, const Bytes &random);

// Checks a signed SELF with the same keys: the signature, every section's hash, and that its sections hold the ELF's
// bytes again. Returns an empty string, or the first difference (for the self-test).
std::string check_signed_self(const Bytes &self, const Bytes &elf, const SignKeys &keys);

// The NPD record's two check values of a content id (for the self-test against an update's own EBOOT.BIN).
void npd_hashes(const uint8_t npd[0x80], const std::string &real_name, const SignKeys &keys, uint8_t cid_name[16], uint8_t header[16]);

}  // namespace ps3pkg
