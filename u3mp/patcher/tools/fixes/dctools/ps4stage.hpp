// dctools/ps4stage.hpp: PS3 -> PS4 converter of Uncharted 3 background (stage) level paks: the latest converter's
// ps4stage.py with mkplan / fxextract (stageplan.cpp), fxremap.py, waterdata.py, collision.py (collision.cpp),
// visinfo.py (visinfo.cpp) and, for the 'mb' rows, paramfix.py and cubefix.py, in C++.
//
// The PS3 PM_COLLECTION_2 / BACKGROUND_SECTION / MATERIAL_TABLE_1 / ... items have no PS4 counterpart: the PS4 build
// keeps everything in one background GEOMETRY_1 (version 0x10):
//   GEOMETRY_1  +0x08 n/ptr submeshes (0x88), +0x18 prototypes*, +0x28 instances*, +0x38 textures (0x28), +0x48 materials
//   submesh     one per run of <= 20 PS3 blocks of a material group ('<stage>.Prototype<p>.Submesh<first block>');
//               streams in PS3 attribute order (pos f32x3, uv f16x2, colour / normal / tangent f16x4), streams2 = the
//               defaults of the per-instance attributes (ilight f16x4, lightmap uv f16x2, iconst f32x3)
//   prototype   0x78 {3, nsub, 0, hash, name, subname table, flags[16], 0, cb3, cb4, ..., +0x48 fade distances*}
//   instance    0xc0 {3, id, proto name, -1, 0, flags, 1, nsub, njoints, 0, instsub*, joints*, ..., AABB, matrix}
//   instsub     0x50 {submesh name, -1, 0, nstreams, 0, streams*, flags, flags2, 0x00ff0000, -1, AABB}
// Materials, effects and textures come from retail PS4 paks (stageplan.cpp); EFFECT string indices are remapped into
// the new pak's string table. Textures only on PS3 are converted (DXT re-tiled, A8R8G8B8 / remapped DXT re-encoded
// BC3, cube maps in the retail layout); the PS3 lightmaps become the stage's resident lightmaps.
// Uniform vertex streams (every vertex equal) share one buffer per value, sized by a first pass over the stage.
#pragma once
#include "json.h"   // launcher-qt/native/json.h
#include "ps4writer.hpp"
#include "stageplan.hpp"

namespace u3::stage {

struct Options {
    fs::path res, pak_dir, texdict, plan_dir;
    bool mapbuild = false;                                     // 'mb' rows: paramfix + cubefix
    bool sky = false;                                          // the sky converter's version (paktools-sky)
    // U2 server levels: a retail level material of any U2 shader that binds exactly the PS3 material's own textures is its
    // texture twin (retail U2 level materials keep their own shaders; U3 and the retail import: prime-shader ones only)
    bool u2_any_twin = false;
    bool fixes = false;   // the level fixes of the sky converter for a stage row: PS3 LEVEL_INFO, placeholder lightmap uvs,
                          // degenerate collision triangles, detail / height / glow / tint slots, blend polarity and source, spec maps
    fs::path water_templates;   // with fixes: the retail water.fx templates scored against the PS3 water materials
    // U3: the short path of each projector texture named by hash that the level itself does not carry (gobo_hash)
    std::function<std::map<uint32_t, std::string>(const std::set<uint32_t> &)> gobo_names;
    std::map<std::string, std::string> pins;                   // PS3 material -> pinned retail template key (data/overrides)
    std::map<std::string, std::string> ptwins;                 // U3: PS3 material -> its program twin's retail key (data/program_twins.tsv)
    std::shared_ptr<std::vector<BundleTex>> default_lightmaps;   // the two retail default lightmaps
    // Uncharted 2 (u2import.exe): its own LIGHT_TABLE_1, COLLISION_DATA_HAVOK_BG and WATER_DATA layouts replace the U3 ones
    std::function<std::shared_ptr<Blob>(const Pak &)> light_table;
    std::function<std::vector<std::shared_ptr<Blob>>(const Pak &)> collision;   // U2: item data 128-aligned in its page
    std::function<std::shared_ptr<Blob>(const Pak &, const std::function<std::string(const std::string &)> &)> water;
    // counts the approximations the converter makes (the report's 'approx' list): textures capped or re-encoded, a cube
    // map with short data, unmapped prototype flag bits, an incomplete lightmap set, water materials missing from the
    // plan, each template material, PS3 params without a template slot
    size_t *approx = nullptr;
    // the plan's summary line: '<stage>: N materials, N exact, N fallback; N source paks; N textures requested'
    std::string *plan_summary = nullptr;
    std::vector<std::string> exclude;   // retail paks the plan takes nothing from (U3: besides the stage's own name)
};
Bytes stage_convert(const fs::path &ps3, const Options &o);
// a PS3 level pak that only holds lights (co-op Syria's common pack), as the three retail PS4 paks of
// that kind: the light table, the small level items and a collision if it has one, no geometry
Bytes lights_convert(const fs::path &ps3, const std::string &level);
uint32_t gobo_hash(const std::string &ps3_path);   // the hash PS3 projector lights name a texture by
// the sky rows (lib/build_skies.py with paktools-sky): the plan's sky materials re-pointed to retail sky-clouds.fx
// templates with one PS3 texture per binding, one shared bundle of those templates, the level's other materials from
// their retail paks; the sky converter, then paramfix. o.res, o.pak_dir, o.texdict, o.plan_dir as for the stage rows;
// water_templates = pak23-levels/data/water_templates.json (the retail water.fx templates the sky planner scores)
Bytes sky_convert(const fs::path &ps3, const std::string &level, const Options &o, const fs::path &water_templates);
// true for a level the sky converter maps: such a level is always built by sky_convert, never by stage_convert (the
// stage plan has no sky shader: its fallback made the sky a lit prime-shader surface, e.g. a flat red-brown Airport sky)
bool sky_level(const std::string &level);

// a shader constant name as its parts: 'g_fUvScale_fUv2Scale' -> {g_fUvScale, g_fUv2Scale},
// 'g_slopeParamIn_slopeParamOut' -> {g_slopeParamIn, g_slopeParamOut} (every part after 'g_' camelCase, one float each);
// any other name is one part
std::vector<std::string> name_parts(const std::string &k);

// the cube texels of a PS3 cube map in the retail PS4 layout (mip-major, 8 slots per mip, PS4 tiled); none when the
// PS3 data is short
std::optional<Bytes> cube_texels(const PakTexture &t3, const Bytes &data, int bpb);
std::optional<Bytes> cube_texels_argb(const PakTexture &t3, const Bytes &data, uint32_t remap, bool sky = false);
// cubefix.fix: retail-template descs with cube texels get type 2; every resident type-1 desc whose short path is a PS3
// cube map gets retail-layout cube texels (appended to the VRAM)
Bytes cubefix_pak(const Bytes &d, const fs::path &ps3);

}  // namespace u3::stage
