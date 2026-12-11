// dctools/slicepak.hpp: a stand-alone PS3 package cut out of a PS3 package that holds several (see slicepak.cpp).
#pragma once
#include "ndpak.hpp"

namespace u3::slicepak {

// the art groups in a PS3 package (its ARTGROUP_DATA items)
std::vector<std::string> arts(const Pak &q);
// the PS3 package of one art group of q: the pages its own login / VRAM tables reach, with q's VRAM data
Bytes slice_art(const Pak &q, const std::string &art);
// the same for an art group whose pages it shares with others (an Uncharted 2 community-made package): the pages its own
// login table reaches, each listing only the items that login table and its VRAM descriptor table reach
Bytes slice_art_items(const Pak &q, const std::string &art);
// the PS3 sub-package whose login table is on `page` (and the pages it reaches, not past another art group or q's own
// login page); no VRAM data
Bytes slice_pages(const Pak &q, uint32_t page);

// The Lab maps' PS3 sources: the paks of update 1.03's dlc-patch13.psarc (`update` = the PS3 update's USRDIR) and of the
// packs the server's net18.bin lists (`data2` = DATA2's USRDIR; serverdata.hpp) whose names start like a Lab level or a
// piece Lab maps use; the server's pak wins. name (without .pak) -> (archive path, entry index; 0 = a plain file).
// Empty when the player has none of them.
const std::map<std::string, std::pair<std::string, size_t>> &lab_paks(const std::string &update, const std::string &data2);
// a Lab pak (lab_paks) read from its archive
Bytes lab_pak(const std::string &update, const std::string &data2, const std::string &name);
// a Lab art group as a PS3 pak: its own pak, or cut out of the PS3 pak that holds it with others (slice_art); nullopt
// when the Lab packs don't have it
std::optional<Bytes> lab_art(const std::string &update, const std::string &data2, const std::string &art);

}  // namespace u3::slicepak
