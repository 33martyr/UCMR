// image2elf.h - turn a linked helper image (G3PROBE5) plus the retail big3 ELF into a PS4 ELF of big3-ps4_Shipping
// with the helper segments, relocations and the U3PLAT1 table added. C++ port of our own eboot/image2elf.py.
//
// Steps:
//   1. unwrap the retail SELF (or take a plain ELF as it is)
//   2. apply only the build-vs-base differences inside the game range (0 .. end of .bss) to the retail bytes;
//      the base's PC-runtime differences from retail (fs->gs TLS prefixes, prepared-image patches) are dropped,
//      except base patches that branch into the helper range (they belong to the menu-shell build)
//   3. every image segment at or above 0x2050000 becomes a new PT_LOAD with the same virtual address
//   4. the SCE RELA table moves to the end of .sce_dynlib_data and gains R_X86_64_RELATIVE entries for the image's
//      pointer records and R_X86_64_64 entries for imports big3 already has; imports big3 lacks go into the
//      U3PLAT1 table segment at 0x2400000 (the PS4 platform layer resolves them with sceKernelDlsym)
//   5. the result is checked structurally; the report records all of it
#pragma once
#include <functional>
#include <string>

#include "le.h"

namespace ps4pkg {

struct Image2ElfInputs {
    Bytes build_image;  // the helper build's linked image (boot-linked-ps4.bin)
    Bytes base_image;   // the frozen menu-shell-v1 boot-linked.bin the build was derived from
    Bytes game;         // retail big3-ps4_Shipping.elf: a SELF wrapper or a plain ELF
    // paths as they appear in the report (already in the platform's preferred form)
    std::string build_path, base_path, game_path, out_elf_path;
};

struct Image2ElfResult {
    Bytes elf;                // big3-ps4_Shipping.elf
    std::string report_json;  // image2elf-report.json (indent 1, "\n" line ends)
    std::string plat_json;    // plat-table.json
    bool ok = false;          // validation passed and every helper segment round-trips
};

// Runs all steps; progress lines go to `log`. Throws std::runtime_error on input that cannot be converted.
Image2ElfResult image2elf(const Image2ElfInputs& in, const std::function<void(const std::string&)>& log);

// The ELF a retail big3-ps4_Shipping.elf (a SELF wrapper) carries, or a plain ELF as it is. Throws on anything else.
Bytes retail_elf(const Bytes& game, const std::string& path);

}  // namespace ps4pkg
