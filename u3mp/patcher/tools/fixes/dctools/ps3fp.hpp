// dctools/ps3fp.hpp: what the sky converter (paktools-sky) reads from a PS3 material's NV40 fragment program (main
// pass): ps3fp_nv40.py (the disassembly text), ps3blendpol.py, ps3blendsrc.py and ps3specmask.py, in C++.
//
// A material's first technique-pass node starts with the u16 program id; MATERIAL_TABLE_1 +0x1c lists the programs
// (0x10 each, +12 ptr program {u32 size, ..., +0x10 code offset}); the node's +0x18 lists its texture references
// (0x10 each: texture-table pointer, address word, 0, gamma word with bits 20-23 = R, G, B, A).
//  * blend polarity: 'inv' when the program computes (1 - map) * K (MAD x, -map.y, K, K) from a texture read into .y;
//  * blend source: the term f = sat(t + M / (2s + 0.01)) traced back to one channel of the texture on a sampler unit
//    (units -> references: the three lighting buffers are three consecutive 'missingtexture' references on units
//    12-14; references after them take the used units below 12 in ascending order without unit 0, then the one before
//    them, else the last, takes unit 0; when unit 0 also samples layer 1's colour, the first reference takes it), or a vertex-colour-only blend f = sat(1 - v);
//  * spec mask scale: the mean of the mask channel the program reads from the material's '-spec' texture.
#pragma once
#include "ps3bg.hpp"
#include "texcodec.hpp"
#include <array>
#include <set>
#include <tuple>

namespace u3::fp {

std::vector<std::string> dis(const Bytes &code, size_t maxn = 2000);   // the disassembly lines

struct Ps3Programs {   // per PS3 pak: the tables the three readers share (built on first use)
    explicit Ps3Programs(const Pak &p) : p(p) {}
    const Pak &p;
    std::optional<std::map<std::string, std::string>> polarity;   // material -> 'inv' / 'non'
    struct Ref_ {
        std::string shrt;
        uint32_t fl[3];
        std::string full;
    };
    std::optional<std::map<std::string, std::pair<std::vector<std::string>, std::vector<Ref_>>>> table;
    std::optional<std::map<std::string, std::map<int, size_t>>> units;   // U3: material -> (PS3 hardware sampler unit -> nref index)
    std::map<std::string, std::optional<double>> mask;
    std::optional<std::set<std::string>> vcpow;   // materials whose main-pass vertex program raises a vertex input to a power
    std::optional<std::set<std::string>> vctint_gamma;   // materials whose main-pass vertex program gamma-decodes v[4].rgb (3x LG2 on v[4])
    std::optional<std::map<std::string, std::set<std::string>>> tokens;   // material -> program_tokens
};

std::optional<std::string> material_polarity(Ps3Programs &P, const std::string &name);
struct BlendSource {
    bool vc_only = false;
    std::string full, chan, pol;
    bool gamma = false;
};
std::optional<BlendSource> blend_source(Ps3Programs &P, const std::string &name);
// the soft layer blend f = sat(v + t.c / (2s + 0.01)) of the main-pass program (the same trace as blend_source): the
// softness s its code uses and whether t is read inverted (1 - t)
struct BlendTerm {
    double s = 0;
    bool inv = false;
};
std::optional<BlendTerm> blend_term(Ps3Programs &P, const std::string &name);
// one channel of a PS3 texture or of a picture as grey BC1 (PS4 tiled, the full mip chain): (texels, w, h, mips). times: the
// channel is sRGB and is multiplied by the blue of this second picture (linear, the same coordinates)
std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> derive_texels(const Pak &p, const PakTexture &t, const std::string &chan, bool gamma, bool invert);
std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> derive_texels(const tc::Img &img, const std::string &chan, bool gamma, bool invert, const tc::Img *times = nullptr);
std::optional<double> mask_scale(Ps3Programs &P, const std::string &name);

// the texture reads of the main-pass program with UV set 2 (f[TEX0].zw), where the U3 overlay layers are laid out
int uv_set2_reads(Ps3Programs &P, const std::string &name);
// the texture coordinates of each texture read of the main-pass program (full name -> {"TEX0.xy", "TEX0.zw", ..., "reg"})
std::map<std::string, std::set<std::string>> texture_coords(Ps3Programs &P, const std::string &name);
// the main-pass vertex program raises the vertex colour to a power (LG2 of a vertex input, EX2): the blend programs of
// materials whose g_blendSoftness_blendOffset_linearBlendOffset offset is not 1 (retail: BLEND_FACTOR_OFFSET)
bool vc_blend_pow(Ps3Programs &P, const std::string &name);
// the main-pass fragment program blends its layers with a hard edge: f = sat(100 * t.c + v) (MAD_SAT, constant 100, t a
// texture channel), where the soft programs divide by 2s + 0.01; retail's twins of such materials have no BLEND_FACTOR_SOFTNESS
bool hard_blend(Ps3Programs &P, const std::string &name);

// the instruction lines of every technique pass of the material, normalised: register numbers and the values of inline
// constants left out ('MAD H.xyz, R, {K}.xxxx, R'); the main pass's lines as they are, the other passes' prefixed
// '@<pass id>:' (and '@<pass id>:' alone for each such pass). Empty for a material without a program
std::set<std::string> program_tokens(Ps3Programs &P, const std::string &name);
// U3: the main-pass fragment program outputs zero specular (reads tex14 only as .xyz, no tex15, no env/TXB/TXL, ends with
// diffuse MUL H0.xyz): PS3's debug pass (@5) may still reference tex14/tex15 when authored with COLOR_4_BLACK+COLOR_5_BLACK
bool no_specular(Ps3Programs &P, const std::string &name);
// the normal map whose blue channel the main program multiplies something by ("" = none): PS3 actors without a
// '-spec-mask' texture keep the mask of their highlight there
std::string normal_blue_mask(Ps3Programs &P, const std::string &name);
// ... the same of hair, whose main program only writes its normals: from its lit programs
std::string hair_blue_mask(const Pak &p, const std::string &name);
// U3: for each fragment program of a material, the constants it is given -> the components the program reads, one letter per
// read ("xxy": x twice, y once; "" = handed over but not read)
std::vector<std::map<std::string, std::string>> constant_reads(const Pak &p, const std::string &name);
// U3: how a PS3 water program joins the reflection to the refracted colour by its Fresnel amount: true = added on top
// (ND_FRENEL_ADDITIVE on PS4), false = a mix of the two. Unknown for a water with foam. On the retail waters without foam
// whose template has a Fresnel feature it agrees 19 of 19
std::optional<bool> water_fresnel_added(Ps3Programs &P, const std::string &name);
// U3: the prime-shader lighting / layer features the PS3 program decides. Learned on the PS3 programs of the 6185 PS3
// materials whose retail PS4 twins carry their feature set (427 retail U3 levels): one normalised instruction of a
// pass implies the feature (need = true) or its absence implies no feature (need = false); checked on the 20184
// material instances of those levels, every rule held for at least 99.1 % of those it applies to, most for all
struct FeatureNeed {
    std::string feat;
    bool need;
};
std::vector<FeatureNeed> program_features(Ps3Programs &P, const std::string &name);
// U3: the PS3 program masks its specular light by the product of two channels of a layer's own colour map (the rock /
// sand programs: spec * lerp(c2.r * c2.g, c1.r * c1.g, f)); per such layer (1 = the first colour map, 2 = the second)
// the texture and the two channels (x, y, z = R, G, B). Retail carries it as COLOR_4 / COLOR_5_APPLY_MASK_COLOR_MAP_<layer>
// _<channel>: all 93 retail twins whose PS3 program does it have the mask on that layer
struct ColourSpecMask {
    int layer = 0;
    std::string full;   // the colour texture ('' when the sampler unit could not be mapped to a reference)
    char c1 = 0, c2 = 0, c3 = 0;
    bool gamma = false;
};
std::vector<ColourSpecMask> colour_spec_mask(Ps3Programs &P, const std::string &name);
// U3: the mean of c1 * c2 over the top mip of a PS3 colour texture (gamma: the sampler decodes sRGB), NaN without one
double colour_mask_mean(const Pak &p, const std::string &full, char c1, char c2, bool gamma);
// U3: the mean of the product of channels in 'chans' ('x', 'xy', 'yz', 'xyz', ...) over the top mip of a PS3 colour texture
double colour_mask_mean_channels(const Pak &p, const std::string &full, const std::string &chans, bool gamma);
// U3: the mean of channel c over the top mip of a PS3 texture (gamma: the sampler decodes sRGB), NaN without one
double channel_mean(const Pak &p, const std::string &full, char c, bool gamma);
// U3: colour layer (1 or 2, else 0) whose PS3 program blends an overlay colour map over it using f[COL0].y
// (retail: COLOR_<d>_APPLY_OVERLAY_TEXTURE + COLOR_<d>_VERTEX_OVERLAY_CONTROL, e.g. horse-cliff-rock-two-layer-sand-slope-*)
int vertex_overlay_layer(Ps3Programs &P, const std::string &name);
// U3: an overlay whose colour map carries its own mask in the alpha channel, read with UV set 2 (f[TEX0].zw): colour =
// lerp(below, overlay.rgb, overlay.a) (painted markings, logos, stencils), in the order the program lays them on. layer: the
// colour layer it lies on (1 or 2), 3 when it covers the finished blend of the two or another overlay. vertex: the alpha is
// scaled by the vertex colour. Retail: COLOR_<layer>_OVERLAY_MASK_OVERLAY_TEXTURE_A with COLOR_<layer>_OVERLAY_USE_UV2 (and
// COLOR_<layer>_VERTEX_OVERLAY_CONTROL)
struct AlphaOverlay {
    int layer = 0;
    bool vertex = false;
    std::string full;
};
std::vector<AlphaOverlay> alpha_overlays(Ps3Programs &P, const std::string &name);
// U3: colour layer (1, else 0) whose PS3 program multiplies its diffuse colour by f[COL0].rgb (retail: COLOR_1_APPLY_VERTEX_TINT)
struct VertexTint {
    int layer = 0;
    bool gamma = false;
};
VertexTint vertex_tint(Ps3Programs &P, const std::string &name);
// U3: linear RGB tint (mR, mG, mB) baked into an sRGB BC1 copy (PS4 tiled, full mip chain) of a PS3 colour texture
// alpha: keep the texture's alpha (a BC3 copy) when it has one; `bc3` says which it became. mask: multiply by the green of
// this second texture, read with the same coordinates
std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> tint_texels(const Pak &p, const PakTexture &t, double mR, double mG, double mB, bool alpha, bool &bc3, const PakTexture *mask = nullptr);
// the same for a decoded picture: each linear colour x mult + add
std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> tint_picture(const tc::Img &img, const std::array<double, 3> &mult, const std::array<double, 3> &add, bool alpha, bool &bc3,
                                                                            const tc::Img *mask = nullptr);
// the mean of an sRGB picture in linear light, each texel weighted by the green of the cut-out map at its place; nothing drawn: 0
std::array<double, 3> mean_linear(const tc::Img &img, const tc::Img &cut);
tc::Img ps3_picture(const Pak &p, const PakTexture &t);   // the largest level as the PS3 sampler returns it; empty: not a DXT picture
// U3: the colour layers (1 to `layers`) whose g_colorTint<d> x g_colorBrightness<d> is not 1
struct LayerTint {
    int layer = 0;
    double rgb[3] = {1, 1, 1};
};
std::vector<LayerTint> own_tints(const bg::Params &p3, int layers);
// U3: a '-detail' (grime / streak) map that the PS3 program multiplies straight into one colour map's layer: one channel
// of the detail read is a factor of the colour read (only copies and scalings in between: the layer's tint and
// brightness), so on PS3 the layer is colour * tint * brightness * detail. Fort's stone ground: brightness 5 on a dark
// erosion detail. A detail that multiplies something else (the blend of two layers) comes with an empty colour
struct DetailOnColour {
    std::string detail, colour;   // full texture paths ('' colour: not one colour read)
    char chan = 0;                // the detail channel read
    bool gamma = false;           // the sampler decodes that channel as sRGB
};
std::vector<DetailOnColour> detail_on_colour(Ps3Programs &P, const std::string &name);
// U3: texture and channel a PS3 main-pass program samples for its incandescence mask or final transparency (alpha)
struct MaskTex {
    std::string full;
    char chan = 0;
    bool gamma = false;
    int unit = -1;
};
std::optional<MaskTex> incand_mask(Ps3Programs &P, const std::string &name);
std::optional<MaskTex> trans_map(Ps3Programs &P, const std::string &name);
// U3: true when the material's '-spec' texture is bound in PS3 hardware only as an incandescence mask and/or transparency map
bool spec_not_specular(Ps3Programs &P, const std::string &name);

// U3: how the PS3 programs of a pak read a texture: 1 every read decodes sRGB (gamma bits of its references), 0 none
// does, -1 both kinds or no read. Keyed by the texture's short path's last component ('x-color.tga')
int texture_gamma(Ps3Programs &P, const std::string &shrt);

}  // namespace u3::fp
