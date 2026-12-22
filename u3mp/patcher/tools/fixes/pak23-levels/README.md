# pak23-levels: the converted level paks of overlay-port / -r2 / -r3

`u3fix.exe levels <port|r2|r3> --apply ...` (driver `levels.cpp`; recipe steps `convert-levels-port`, `-r2`, `-r3`)
builds every row of `plan.tsv` from the player's own PS3 / PS4 files with **the latest converter**, all in C++
(`tools/fixes/dctools`): f525859 for every row, the sky converter's version for the sky rows. No Python runs.
Since 2026-11-13 no older converter version and no recorded per-level choice is kept (owner's decision: all assets with
the latest converter).

| file | what |
|---|---|
| `plan.tsv` | one row per level pak: method, options (`mb` = map-build fix passes), PS3 source archive / pak, sha256 of the latest converter's build |
| `levels.cpp` | the driver: skip a file already at its sha256, build the rest, install only a matching build (no backup of the replaced file; an older import's `work/backup-pak23-levels/` is removed) |
| `data/conv_anim_actors.json` | actor names the converter treats as animated |
| `data/water_templates.json` | the retail water.fx templates the sky planner scores PS3 water materials against |

Methods (C++ files in `dctools/`):

| method | rows | what |
|---|---|---|
| stage | 321 | `stageplan.cpp` (the survey of the retail PS4 paks, the material plan, the retail material / effect / texture extraction) and `ps4stage.cpp` (the PS3 background pak as one PS4 GEOMETRY_1 with its materials, effects, textures, light table, water, collision `collision.cpp`, VIS `visinfo.cpp`); `mb`: + paramfix + cubefix |
| ingame | 355 | `ps4ingame.cpp` |
| empty | 123 | the 248-byte empty level (`ps4writer.cpp`) |
| lights | 1 | co-op Syria's common pack, which holds three lights and no geometry (`stage::lights_convert`) |
| vischeat | 23 | `vischeat.cpp` |
| sky | 8 | `ps4stage.cpp` `sky_convert` (the sky converter's version: sky materials on retail sky-clouds.fx templates, its own BC3 encoder and collision fix, the PS3 fragment-program readers in `ps3fp.cpp`) + paramfix |
| hud | 1 | the retail hud.pak with 2 full-size PS3 HUD textures (`texcodec.cpp`) |
| windoff | 1 | a retail pak with some wind strengths zeroed (`windoff.cpp`) |

Work folder: `<project>/scratch/pak23-levels-work` (PS3 extracts, ps3idx.tsv, the survey `res/`, plan files).

## Level fixes (recipe 1.17.0)

The in-place batches of 2026-10-29 / 30 (cloud-batches b102 / b103 / h017c / h017co / h028, lost-batches 97 / 98 / 99 /
100 / 101 / 101m / n012 / n014 / n015 / n015b) patched the old converter's output at recorded md5s, so none of them
could apply to the latest converter. Their rules are part of the stage conversion now (`stage::Options::fixes`, set by
levels.cpp for every stage row; the sky rows always had them):

| batch | rule in `dctools/ps4stage.cpp` / `collision.cpp` |
|---|---|
| n015 / n015b | LEVEL_INFO_1 = the PS3 level flags |
| 99, 100 C | a placeholder lightmap-uv stream (all integers) does not flag the instance as lightmapped |
| h017c / h017co | degenerate collision triangles (no area) dropped, as Havok's tools do, so no primitive reads as a Havok CUSTOM one (the Borneo co-op freeze; the older rotation left (a,b,b) as the CUSTOM (b,b,a): 19 installed paks, 154 primitives) |
| 101 / 101m | a detail-multiply colour layer gets the PS3 '-detail' map, else neutral white (not the black flat mask) |
| b102 | '-height' / '-blend2' / '-inc' maps in BlendMap / ColorTintMask3 / IncandescenceMask (BC1 UNORM) |
| b103 (+ b104) | blend-map polarity from the PS3 fragment program (inverted copy), blend factor from another texture's channel |
| h028 | spec terms of templates without a spec-map slot scaled by the PS3 mask mean |
| 98 | water materials on the best-scoring retail water.fx template (`data/water_templates.json`); the water collision layer was already right |
| n014 | ldn-train-multi-tunnel: light probes 3 and 4 take probe 5's data (a bad PS3 bake that lit the player white) |

batch100 A / B (shadow blockers) and n012 (Museum blockers and fades) are covered by the converter's shadow-only blocker
rule and its own fade records (recipe 1.30.0; before, the steps map-lighting and london-fade). Checked on the player's files: 0 of the 116 paks those batches
touched still has a LEVEL_INFO or lightmap-flag error (before: 60 and 52), no detail layer is black (before: 10), flat
blend / tint / glow bindings 182 -> 80 (the rest are the cases the batches left open too).

## Closer to PS3 (2026-11-22)

Each rule checked against the PS3 levels (their textures and material texture lists) and the retail PS4 paks:

| rule | where | effect (154 level paks measured) |
|---|---|---|
| a retail level pak holds only a resident 64x64 copy of each texture the game streams; the converted levels do not stream, so such a texture comes at full size from the PS4 texture dictionaries (`texturedict1/ps4`, same path and format, top mips above the PS3 texture's size left out), else from the PS3 texture | `stageplan.cpp` `dict_texture`, `ps4stage.cpp` `texture_for_full` | 10396 textures in 124 paks at full size instead of 64x64 (Desert: 139 of 143; the co-op London / Syria / Airport levels nearly all); VRAM of the built paks 1862 -> 3925 MB in all, at most ~1.3x the PS3 level's (PS4 normal maps are BC5) |
| layers 4..6 are the specular colour layers (retail binds its '-spec-mask' maps to Mask4 6275 times, Mask5 1133, Color4 1009, Mask6 549): not foreign to a PS3 material with a spec map, and a PS3 spec map counts as the mask it becomes (ps4stage binds it to a mask slot) | `stageplan.cpp` `v2_v23`, the role score | of the 30339 textures the PS3 materials list (lightmaps aside), 28463 -> 29241 are bound; spec-mask layers 2698 -> 3265 |
| a PS3 material with two normal maps needs a template with a second normal slot | `v2_v23` | second normal maps 3325 -> 4025 |
| a PS3 '-blend' map needs a template with a blend-map slot | the role score | blend-map materials 5531 -> 5580 |

A moving PS3 material (scroll / flow) keeps its scroll first: the three planner terms do not apply to it. Render classes
(blend / cut-off / two-sided) are unchanged. Open: san-upper-multi-stage is a retail pak (method windoff) and keeps its
resident copies.

## Soft blends, water reflections, cut-out maps (2026-11-22)

Checked against the PS3 levels (fragment programs, material textures and constants, render states, WATER_DATA kinds):

| rule | where | effect (113 level paks with a PS3 source) |
|---|---|---|
| a PS3 layer blend with a softness (the program divides the blend-map term by 2s + 0.01) needs a template with BLEND_FACTOR_SOFTNESS; without it the layer edge is a hard step and the blend map shows as black-and-white blotches (Facility's frozen ship and walls). Hard-edge PS3 programs are not asked for one | `stageplan.cpp` `soft_blend_score` | PS3 soft blends on a softness template 3208 -> 3367 of 3396 (Facility 37 -> 60 of 60, co-op Monastery cloister 23 -> 40, Highrise 80 -> 93, Graveyard 76 -> 88, Museum 43 -> 54) |
| a PS3 water program reflects its own '-env-reflection' cube: the water template needs a g_tNdFetchEnvCubeMap slot (ps4stage binds the PS3 cube), else the surface draws as its dark refraction colour (Museum's fountain: flat black). A template of another surface kind of the same class (4 / 5 mesh, 7 / 8 grid, 9 displacement) fits; a PS3 diffuse colour layer (algae) is kept first | `water_env_ok`, `water_class_ok`, `water_diffuse_ok` (the water template key) | PS3 env-cube waters with the cube bound 18 -> 21 of 27 (Museum's three basins); the 6 left are algae pools (Oasis, Dig co-op) whose colour + mask layer no env-cube template carries |
| an alpha-tested or blending PS3 material whose alpha is its own '-trans' map needs a template with a transparency-map slot; a template cutting by the colour map's alpha (opaque BC1 here) draws the cut-out parts solid (gate lattices) | `trans_map_score` | cut-out materials reading the PS3 '-trans' map 560 -> 564 of 576 (Facility's gate and girders, the ornate gates of Ruins and the co-op Monastery cloister) |
| a shadow-only blocker submesh's pass-exclusion word (+0x24: 0x1 = left out of the rain / snow occluder depth map, 0x100 = left out of the surface-reflection pass) follows retail's blockers by material: general/shadowblocker boxes 0 (a roof box keeps snow and rain off the ground under it: Facility's hangar box Prototype114.Submesh17 was 0x101), canopy shadows 0x100, library / layout / ik-only blockers 0x101 | `ps4stage.cpp` `blocker_pass_flags` | 66 stage rows (Facility, Fort, Airstrip, Chateau, Dig, Museum, Village, Warzone, Shambhala, co-op levels) |

Trade-off: the softness templates near some PS3 materials have no specular layers, so PS3 material textures bound 29050 -> 28990 of 30152 (107 lost, 66 of them on the co-op Monastery floors and walls: 83 spec masks, 12 second normal maps; 47 gained). Render classes unchanged. 154 stage rows rehashed, built together with the fix-up steps folded into the converter; 66 again for the blocker pass flags.

## Grime masks, second normals, PS3 constants, full-size donors (2026-11-28)

Checked against the PS3 levels (fragment programs, material textures and constants, the sRGB decode of each texture
read) and the retail PS4 templates:

| rule | where | effect (7 measured MP maps) |
|---|---|---|
| a PS3 grime / streak '-detail' map is a colour-layer mask: a template whose Mask slot holds a retail '-detail' map takes it (scored as the detail role, not as a foreign layer; -12 without such a slot, -6 when the mask cannot carry the PS3 `g_uvScale2` tiling). A Detail (detail-normal) slot never takes it. The old far-tiling penalty no longer fires when the grime map is the only texture on the second UV pair | `stageplan.cpp` (detail-mask scoring), `ps4stage.cpp` (Detail slot binding) | PS3 textures lost: Ruins 90 -> 36 (grime 50 -> 2), Museum 59 -> 30 (grime 21 -> 0), Yemen 27 -> 12 |
| grime maps stay sRGB (the PS3 programs decode them as sRGB: Ruins 74 of 75 reads, Museum 79 of 81, Yemen 79 of 79); spec maps are stored linear (read without decode: Facility 64 of 64) | `ps4stage.cpp` `convert_ps3_texture` | grime keeps its PS3 darkness |
| a template with NORMAL_2_USE_NORMAL_MAP (or another layer feature) but no slot for it gets the slot, filled with the PS3 second normal / layer texture (non-exact, non-twin prime-shader templates, only when the PS3 material has that texture) | `ps4stage.cpp` | features on with their map missing: Facility 16 -> 0, Museum 12 -> 0, Highrise 13 -> 0 |
| PS3 shading constants (rim, surfer rim, metalness, ambient diffuse bias, normal strength, translucency, facing tint) need the template feature that carries them: -6 per constant a template cannot carry; rim / facing-tint layers carrying them are not foreign | `stageplan.cpp` | PS3 constants kept: Facility 60.3 -> 76.5 %, Ruins 68.8 -> 78.9 %, Museum 76.1 -> 83.7 % |
| a retail texture the PS3 level lacks (a donor) gets its dictionary size, at most 512 x 512 (the size of the PS3 textures around it), not a 64 x 64 copy | `ps4stage.cpp` | 64 x 64 copies on Chateau 50 -> 8 (texture memory 81 -> 88 MB) |

All of it is Uncharted 3 only (`!g_u2`). The stage rows' hashes were recorded again with `u3fix.exe levels <family>
--apply --rehash`; a player's update rebuilds only the level paks whose hash changed.

## The PS3 programs decide the template (2026-11-29)

Retail ports the U3 levels straight from PS3: every material keeps the feature set ND compiled its PS3 program from,
every PS3 constant, the PS3 layer order, the blend-map inversion exactly where the PS3 program inverts, and sRGB exactly
where the PS3 sampler decodes gamma. Our exact twins already match that (208 of 208 feature sets on the retail MP
twins); the fallback did not (3 of 109), and nearly every material of the problem maps is a fallback (Sanctuary 2
exact of 174, Museum 7 of 211). The rules below were learned and checked on the 427 retail U3 levels that have their
PS3 originals (20184 material instances):

| rule | where | check on the 427 levels |
|---|---|---|
| lighting / layer features the PS3 program decides (`fp::program_features`: ambient diffuse, metalness, ambient-equalised env, env reflection, ambient spec, runtime / sun specular, black spec layer 4, normal map, normal blend): -18 per contradiction in the fallback score; a texture twin that contradicts one is no twin | `ps3fp.cpp`, `stageplan.cpp` | each rule holds for 99.1-100 % of the materials it applies to |
| a PS3 program that masks its specular by two channels of a layer's colour map (rock, sand) wants a template with that colour-map mask (`COLOR_4/5_APPLY_MASK_COLOR_MAP_<layer>_<channel>`): -14 without any spec mask, +6 per layer, +2 per channel; a template without one gets its specular scaled by the mean of the PS3 mask | `ps3fp.cpp` `colour_spec_mask`, `stageplan.cpp`, `ps4stage.cpp` | 93 of 93 such twins have the mask on that layer |
| a template that inverts its blend map on a PS3 program that blends by the map as it is gets the inverted copy of the map (the case the other way round already had it) | `ps4stage.cpp` | 6317 of the 6345 straight-read '-blend' twins have no inversion |
| no specular rescale on an exact twin or a template that masks its specular otherwise | `ps4stage.cpp` | retail keeps the PS3 value on 4212 of 4245 twins |
| a PS3 texture is sRGB exactly when the PS3 programs read it with gamma (read both ways: the role rule) | `ps4stage.cpp` `ps3_gamma` | per texture: colour maps with gamma 3160 sRGB / 7 linear, spec raw 668 linear / 1 |
| outdoor water does not take a template with `ND_EXPOSURE_COMPENSATION` (retail has it on 19 interior waters only) | `stageplan.cpp` | Fort's ocean left the Syria puzzle-room puddle |
| program twins (`data/program_twins.tsv`): a PS3 material whose PS3 programs (fragment program without its constants, its sampler gamma, vertex program, render state) a retail twin runs takes a template with that twin's feature set first (+60) | `levels.cpp`, `stageplan.cpp` | for materials not in the learning half: the twin's set was retail's for 81.8 % (fallback: 3 %) |
| (removed) the ambient-specular tie-break of da192acf: it gave 46 Museum materials an ambient-equalised env reflection their PS3 programs do not have | `stageplan.cpp` | |

### Program twins

`data/program_twins.tsv` holds `level <TAB> PS3 material <TAB> retail key` (names only). It was made from the PS3
programs of the 427 levels with retail twins and of every level we convert: a signature (fragment program hash with
its inline constants left out, the sampler gamma bits, the vertex program hash, the render state word) is kept when one
retail feature set holds at least 80 % of its twins, and the key is a retail material with that feature set in every
pak it is in. Rows whose key is the material's own (exact twins) are left out.

## A grime map on a colour layer the template cannot carry (2026-12-08)

Some PS3 programs multiply a grime / streak '-detail' map straight into one colour layer: one channel of the detail
read is a factor of the colour-map read, with only the layer's tint and brightness in between (`fp::detail_on_colour`),
so the layer is colour * tint * brightness * detail. Such layers carry a high brightness that only makes sense with the
dark detail: Fort co-op's stone ground (`fort-stone2moss`) has brightness 5 on an erosion detail whose sRGB-decoded
mean is 0.272. On a fallback template that binds the colour map but has no slot for the detail, the brightness stayed
5 and the ground came out about 3.7 times too bright. The layer's `g_colorBrightness<n>` is now multiplied by the
detail channel's mean as the PS3 sampler reads it (the same average brightness; the detail's pattern is lost, as for the
specular mask scale above). Exact twins and templates that bind the detail are unchanged (`ps4stage.cpp`).

The same lost detail on a template whose layer d is a tint-only layer (`COLOR_d_APPLY_COLOR_TINT` without a colour
map or mask: it multiplies the whole colour) that carries the PS3 `g_colorBrightness<d>` the program multiplies with
the detail (Fort co-op's moss-covered seawall, `fort-seawallbricks-moss`: colour * 2 * erosion detail on PS3, colour * 2
here, 3.7 times as bright; Monastery co-op's `mon-large-slab-leaves`) gets that brightness scaled by the detail's mean
the same way.

The other way round, a template that binds the detail to a mask layer but has no tint for the PS3 colour layer (1..3)
the detail belongs to lost that layer's tint and brightness: the PS3 program is blend(colour layers) * tint<d> *
brightness<d> * detail (`fort-crumbled`, `fort-plain-bricks-small`, `mon-external-brick`: brightness 2, drawn at half
the PS3 brightness; Ruins' `ruins-roof-tiles-*` 2, `ruins-customs-tile-circle` 0.4). The template's colour layers blend
linearly, so the factor now moves onto each colour layer's own tint and brightness (the same product), when every
colour layer has a tint (`grime_tint`; paramfix keeps those values). Layers 4..6 (the specular colour layers) never
move. Changed rows: the five Fort co-op paks, Fort, Monastery co-op (stage, front, courtyard, cloister, church, church
exterior) and Ruins (multi, stage, wide). Materials whose templates have a colour layer without a tint
(`fort-moss-piles`, Fort co-op cistern's `eroded-brick2red-brick` walls) are left as they were.

## Water that needs the refraction copy (2026-12-08)

A water material with `ND_DEPTH_IN_ALPHA` reads the water depth from the alpha of the scene's refraction copy. PS4
makes that copy only where the level's render settings ask for it (`need-copy-buffer-for-refraction`, word 779 of the
788-word render-settings record, the debug menu's "need-refraction-buffer"). Retail draws such water on a grid ocean
(WATER_DATA kind 7 / 8) anywhere, but on a mesh water surface (kind 4 / 5) or on plain background geometry (`h2o.fx`)
only in Syria, Sanctuary, Columbia and the Yemen temple, whose render settings ask for the copy there. Co-op Syria's
render settings do not ask for it (none of the 21 records of `render-settings/game/coop.bin`, on PS3 1.19 as on PS4;
the PS3 module converts to the retail PS4 file byte for byte), so on co-op Syria's puzzle-room underside (the Columbia
wide-ocean template) the depth came from a never-written copy: a flickering purple / green sheet. Some multiplayer /
co-op records do ask for it (PS3 1.19: six of the ten records of `fort.bin`, the render settings Fort and Fort co-op
share, among them the two that Fort co-op's stage, courtyard and tower select; three of `fort-multi.bin`, one of
`fort-coop-all.bin`, two of `cave-multi`), so where those are active Fort co-op's ocean had the copy; it was moved
as well and is left as it is.
Outside a grid ocean neither a name twin nor a template may now be such a water (`depth_in_alpha` in `stageplan.cpp`,
all three template paths). A PS3 water whose foam is off (no foam texture scale, no foam amount) also no longer asks for
a foam template (`ps3_foam_off`): counted, its foam constants drew Fort's ocean on a river template as an opaque
pale-green sheet. Changed rows: `coop-syria-connection` (the puzzle-room underside is now a Sanctuary waterfall
material) and `fort-coop-tower-wide` (the ocean is now Sanctuary's cistern-plaza water, no depth-in-alpha).

## Water that keeps the PS3 water colours (2026-12-10)

A PS3 water of the older water program sets its colours with two constants: `g_cRefracDepthColor` (what the refraction
fades to with depth) and `g_cBaseColor`. The water template choice (`stageplan.cpp`) scored the constant names, and a
water with many foam constants took a template of the newer program that has neither colour constant but colours the
water itself, with its own refraction colour and a depth-colour map: co-op Syria's puzzle-room water (the pool the
players drop into, `coop-syria-connection`; dark grey on PS3) went to `cha-forest-river-wide`, whose depth-colour and
foam maps are a moss texture, and drew moss green. Now a template without `g_cRefracDepthColor` is taken only when no
fitting template keeps it, and among the templates of the surface's own kind one that also keeps `g_cBaseColor` comes
first (the PS3 program adds one grey channel of its foam map, so a template with a coloured foam map, the Yemen
fountain's algae, is no better). The puzzle-room water is now on a Sanctuary cistern water
(`san-cistern-shallow-cube-reflect-noscroll`; co-op Syria's other cistern has been on a Sanctuary fountain water since
2026-12-08), and Fort co-op cistern's env-reflection water keeps its PS3 base colour on `san-fountain-cube-reflect-01`.
Only four PS3 waters of the converted level rows have a base colour. Changed rows: `coop-syria-connection` and
`fort-coop-cistern` (r2 and r3); every other level row rebuilds identical.

## Rock / cliff specular masks, slope overlays, matte shaders and lost colour tints (2026-12-11)

Checked across all 152 locally available U3 stage paks (10 298 materials) and 43 retail twin matte materials; all rules
are Uncharted 3 only (`!g_u2`):

| rule | where | effect |
|---|---|---|
| a pass-0 PS3 program that outputs zero specular (reads `tex14` only as `.xyz`, no `tex15`, no env / `TXB` / `TXL`, ends in diffuse `MUL H0.xyz`) drops debug-pass `@5` specular demands (`FINAL_COLOR_ADD_SPECULAR_LIGHT = false`), clears `spec3`, and zeroes leftover `g_specularBrightness` on non-exact fallback templates | `ps3fp.cpp` `no_specular`, `stageplan.cpp`, `ps4stage.cpp` | 43 of 43 retail twin checks match; 69 matte concrete / brick walls in London Streets (plus Village, Warzone, Facility, Gompa) lose glossy highlights |
| colour-map specular masks now detect 1-, 2- and 3-channel products (skipping NV40 no-op self-move barriers in `writer()`), detect structural `COLOR_4_BLACK` (`MAD dst.w, blend, -mask2, mask2`) and `COLOR_5_BLACK` (`MUL dst.w, blend, mask1`), ignore dead `COLOR_4_BLACK` / `COLOR_5_BLACK` on non-specular templates, penalize foreign `COLOR_4/5/6_APPLY_MASK_TEXTURE` slots (-18) when PS3 has no spec/mask texture (avoids binding all-black `flat-mask.tga`), and calibrate `g_specularBrightness` by `(M_ps3 * tint6_luma) / M_ps4` | `ps3fp.cpp`, `stageplan.cpp`, `ps4stage.cpp` | glossy unmasked rocks 120 -> 26, dead `flat-mask.tga` specular masks 154 -> 35; fixes Oasis cliffs, Shambhala stone / walls (79 materials), Ruins, Village, Facility, Train Wreck |
| vertex-controlled 3-layer rock overlays (`f[COL0].y` blending an overlay colour + normal map, `fp::vertex_overlay_layer`), packed camelCase slope constants (`g_slopeParamIn_slopeParamOut` unpacked to `g_slopeParamIn` / `g_slopeParamOut`), higher missing-slope penalty (-60), `TEX6.xy -> g_uvScale3` remapping, and `g_normalStrength<d> -> 1.0` in `paramfix()` | `ps3fp.cpp`, `stageplan.cpp`, `ps4stage.cpp` | Oasis canyon cliffs (`06-sand-slp`, `04-sand-slp`) match retail `horse-cliff-rock-two-layer-sand-slope-03/04` with all 3 layers bound; missing-slope rocks 24 -> 8 (Oasis 5 -> 0) |
| lost PS3 layer colour tints (`g_colorTint<d> * g_colorBrightness<d>`) and layer-1 vertex tints (`fp::vertex_tint`, `pow(vcol, 2.2)`) on templates without `APPLY_COLOR_TINT` / `APPLY_VERTEX_TINT` are scaled onto `g_colorBrightness1` / `g_colorTint1` when available, or baked into a cached sRGB BC1 copy (`tc::encode_bc1`, `fp::tint_texels`) when no colour-map specular mask reads that layer | `texcodec.cpp`, `ps3fp.cpp`, `ps4stage.cpp` | Oasis boulders (`smooth-01-tint`, `smooth-01-sand-slp-tint`) and cliff sand layers match PS3 brightness and hue |
| foreign `CAUSTICS` penalty raised to -30 when PS3 sets no `g_caustics*` constants and `g_caustics*Intensity` zeroed in `paramfix()` | `stageplan.cpp`, `ps4stage.cpp` | non-water caustics 13 -> 0 (Oasis `far-large-01` and 12 Shambhala stone / moss materials) |

Changed rows: 92 of 152 `r3` stage rows (plus 82 `r2` and 34 `port` rows) rehashed in `plan.tsv` (1 325 materials updated,
0 regressions). The tint copy is BC1 without alpha: it is made only from a DXT1 PS3 colour map and never for a
template with a `TRANSPARENCY_*` feature (cut-out nets, cloth, leaves keep their own colour maps). `lab-multi-14`, `lab34-stage`
and the r2 `coop-syria-area2` row are rehashed too.

## Temple, Shambhala and Monastery material fidelity fixes (2026-12-11, recipe 1.36.2)

All rules are Uncharted 3 only (`!g_u2`):

| rule | where | effect |
|---|---|---|
| detect pass-0 metalness (`MAD R.xyz, H, {K}.cccc, -{K}.cccc` followed by `ADD H.xyz, R, {1}` = `lerp(1, diffuse, metalness)`) in `fp::program_features()`, emit `SPECULAR_LIGHT_APPLY_METALNESS = true`, and raise the `SPECULAR_LIGHT_ENVIRONMENT_AMBIENT_EQUALIZATION` contradiction penalty to -36 when PS3 has an env map (`m.env3 && (m.r3 & R_ENV)`) | `ps3fp.cpp`, `stageplan.cpp` | eliminates glass/mirror sky reflections on Temple bronze ceilings (`tmp-metal-gold-dish*`, `chintimani-stone-metal/*`: 8 env-equalization mismatches -> 0) and selects `SPECULAR_LIGHT_APPLY_METALNESS` templates |
| calibrate `g_specularBrightness` / `g_specularEnvironmentStrength` / `g_specularSecondLobeBrightness` on non-exact fallback templates missing `COLOR_6_APPLY_COLOR_TINT` (even when a spec mask slot is present) and/or `SPECULAR_LIGHT_APPLY_METALNESS` (`lerp(1, mean_linear_luma(Color1Map), g_specularMetalness)`) | `ps4stage.cpp` | dark bronze/metal ceilings without metalness or tint6 slots match PS3 reflection intensity |
| treat `g_tNdFetchIncandescenceMaskMap` as role `"inc"` falling back to black `flat-mask.tga`; allow trailing incandescence/fog lerp in `fp::no_specular()` when `!has_pow`; extend `fp::colour_spec_mask()` to sequential 2-channel products on the same `(layer, unit)` and pre-multiplied `lerp(1, c1.ch, blend)` specular operands; penalize `COLOR_4/5/6_APPLY_COLOR_MAP` (-18) without a PS3 spec/mask texture and `COLOR_1_COLOR_MAP_USE_UV2 + UV_2_APPLY_SCALE` (-25) on far `g_uvScale2` | `ps3fp.cpp`, `stageplan.cpp`, `ps4stage.cpp` | fixes Shambhala (Lost City) glowing ice (`sham-multi-iceground*` no longer binds its spec mask into incandescence), 9 unmasked shiny floor/wood/card materials (`sham-wood-trim-moss`, `sham-ground-tile-grass`, `sham-darkwood-blend`, `sham-background-wide-card`), and 5 UV2-stretched floor materials (`sham-steps`) |
| never satisfy `mask_other` from diffuse `Mask1..3` or bind PS3 `-spec` textures into diffuse `Mask1..3` (fall back to white); require `NORMAL_1_BLEND_NORMAL_2` or a detail normal on 2-layer 2-normal materials; require `Mask3` (`dmask & 8`) when `fp::detail_on_colour` multiplies combined post-blend colour (`grime_all`); credit `grime_tint()` in `v2.3`; penalize `MASK_REMAP_RANGE` (-12); preserve UV-voted `g_uvScale<d>` in `paramfix()` | `stageplan.cpp`, `ps4stage.cpp` | fixes Monastery co-op floors (`mon-broken-path` and `mon-courtyard` no longer darken diffuse with spec masks; `mon-large-slab*` and `mon-cloister-tile*` keep `COLOR_3_APPLY_MASK_TEXTURE`, `NORMAL_1_BLEND_NORMAL_2`, and `g_uvScale4 = 12.0` instead of resetting to `1.0`) |
| require `f.tmap` (`TRANSPARENCY_USE_TRANSPARENCY_MAP` or `TRANSPARENCY_MAP_USE_SHARED_TEXTURE_1_*`) in `trans_map_score()`, rejecting templates that only bind `Transparency2Map` | `stageplan.cpp` | fixes Temple alpha-cut materials (`tmp-cloth-tubes-blend-cheaper/*`, `war-vdarkwood-wind`) that previously drew opaque |

Changed rows: 29 `port`, 73 `r2`, and 74 `r3` rows (176 total across all 906 level rows, 0 failed/mismatched) rehashed in `plan.tsv` (recipe 1.36.2).

## PS3 spec maps in the template's spec-colour slots (2026-12-12, recipe 1.36.4)

Uncharted 3 only (`!g_u2`). ps4stage puts a PS3 `-spec` map into the template's specular mask layer (`Mask4..6`), never
into a diffuse `Mask1..3` (1.36.2). Two rules were out of step with that:

| rule | where | effect |
|---|---|---|
| a template with no `Mask4..6` specular layer (other than a `-detail` layer mask) but a spec-colour map (`Color4` / `Color5`) gets the PS3 `-spec` map there, as retail does (a `-spec` map in 1009 of its 1546 `Color4` slots and 255 of its 399 `Color5` slots) | `ps4stage.cpp` | the colour role put the PS3 colour map there, and a `Color4` slot skips the mean scale of a missing mask: the surface shone all over in its diffuse colour at the full PS3 specular (Fort's cream plaster walls, Facility's windows, Airport's concrete) |
| a PS3 spec map counts as kept only by a template with such a slot (`SMat::specslot`: `Mask4..6` without a `-detail` mask, `Color4`, `Color5`, or the slot ps4stage adds for a `COLOR_4/5/6_APPLY_MASK_TEXTURE` / `COLOR_4/5_APPLY_COLOR_MAP` feature) | `stageplan.cpp` | a template whose only mask was a diffuse `Mask1..3` scored as keeping the spec map, which ps4stage then dropped (Monastery co-op) |

Measured on all 896 level rows built here (966 Uncharted 3 materials with a PS3 spec map): kept in a spec slot 644 -> 707;
lost and drawn with an even specular at the map's mean (ps4stage scales the specular of a template without a mask)
210 -> 196; lost on a template that masks with its own colour channels or holds another texture in its spec-colour slot
83 -> 34; lost where the PS3 program draws no specular (invisible) 29 -> 29. None is left with an unscaled specular. 245
of the 11966 non-exact materials change template (the spec materials, and others through the planner's tie-break
towards a pak already used); on 6 of them a PS3 env map loses its template slot, on 6 a PS3 normal map gains one.

Not done: a score penalty for a spec map lost on a specular template. It keeps more spec patterns but moves PS3 env maps
off their slot: -6 keeps 51 more (env slot lost on 17, gained on 2), -12 keeps 89 more (env lost on 22, gained on 6).

Changed rows: 19 `port`, 42 `r2`, 42 `r3` (103 stage rows) rehashed in `plan.tsv` (recipe 1.36.4).

## PS3 fragment-program incandescence masks and transparency maps (2026-12-12, recipe 1.36.5)

Uncharted 3 only (`!g_u2`). In 1.36.2, restricting `g_tNdFetchIncandescenceMaskMap` to `-inc` textures fell back to black
`flat-mask.tga` whenever PS3's fragment program sampled a `-spec-mask`, `-mask`, `-base-mask` or `-illum` texture as its
incandescence mask (such as `shambhala-multi`'s `sham-multi-iceground*`, where `icec-cracked-floor-spec-mask.tga` drives
both `tex5` incandescence and `tex1` transparency — killing `g_incandescenceStrength = 56.8` left the ice bridge pitch
black and the tunnel floor flat orange). Likewise, `g_tNdFetchTransparencyMap` fell back to opaque white `flat-trans.tga`
when the PS3 alpha texture was not named `-trans`, and `mask_scale()` / `stageplan` treated a `-spec` texture as a
specular mask even when PS3 only bound it to incandescence and transparency:

| rule | where | effect |
|---|---|---|
| read PS3's hardware sampler unit table from the material node (`node + 0x14`, `0x0202` entries) in `build_table()`, and trace the exact PS3 texture + channel sampled for incandescence (`fp::incand_mask`) and pixel alpha (`fp::trans_map`) | `ps3fp.hpp`, `ps3fp.cpp` | resolves exact PS3 incandescence masks and transparency maps regardless of texture filename (`icec-cracked-floor-spec-mask.tga`, `*-illum.tga`, `*-mask.tga`, `*-alpha.tga`, `*-spec.tga`) |
| bind `fp::incand_mask` to `g_tNdFetchIncandescenceMaskMap` and `fp::trans_map` to `g_tNdFetchTransparencyMap` (and `SharedTexture1Map` alpha slots) on non-twin `prime-shader.fx` materials, deriving a linear grey BC1 when the channel is not green or needs linear decode from a colour map | `ps4stage.cpp` | restores PS3 1:1 frosted cracked ice and transparency on Shambhala (`sham-multi-iceground`, `sham-multi-icegroundtunnel`), plus stained glass, lamps and `-alpha` windows across Fort co-op, Old Quarter, London Streets, Warzone, Facility and Graveyard |
| detect when a PS3 `-spec` texture is only bound to incandescence and/or transparency (`fp::spec_not_specular`): skip `mask_scale()` specular scaling, clear `R_SPEC` in `stageplan.cpp`, and set `R_TRANS` on blending / cut-out materials with `fp::trans_map()` | `ps3fp.cpp`, `stageplan.cpp` | keeps exact PS3 `g_specularBrightness` / `g_specularEnvironmentStrength` (`2.0 / 0.3` outdoor, `1.8 / 1.8` tunnel) and prevents `sham-multi-iceground` from losing `g_colorTint1 = 0.006` and its env map to a spec-slot template |

Changed rows: 10 `port`, 29 `r2`, 29 `r3` (68 stage rows across 895 built rows, 0 failed/mismatched) rehashed in `plan.tsv` (recipe 1.36.5).

## The rest of the materials: overlays, glow, tints, flow and tiling (2026-12-22)

Found by comparing every imported map with the PS3 one. The retail PS3 / PS4 pairs are the control of each rule: a
material on its exact retail template keeps it. All rules are Uncharted 3 only.

| rule | where | effect |
|---|---|---|
| an overlay whose colour map carries its own mask in the alpha channel (painted markings, logos) is recognised in the PS3 program (`fp::alpha_overlays`), is no colour layer, asks for a template with such an overlay on its layer and is bound there; an overlay the PS3 material does not have is switched off | `ps3fp.cpp`, `stageplan.cpp`, `ps4stage.cpp` | the runway numbers of Airstrip, the hazard and red paint and the logos of co-op Airport |
| a glow (strength x mask strength above 0), ripples and caustics are asked for by their PS3 constants, as the feature that draws them, and cost by their strength when lost; a fast scroll costs more than a slow one; a pulsing glow only for a material with `g_anim*` constants, a glow of layer 2 alone not for a one-layer material (`own_effects`) | `stageplan.cpp` | lit windows, signs and lanterns, rain running down Fort's walls, caustics under water, steady lamps in Facility |
| a layer tint x brightness the template has no constant for is baked into a copy of the layer's colour map also when the template uses the map's alpha (a BC3 copy) or reads its specular mask from it (the specular strength takes the factor back), and on texture twins; losing the constant costs in the choice where the copy cannot be exact | `ps3fp.cpp`, `stageplan.cpp`, `ps4stage.cpp` | co-op Syria's bright walls, London's pub, Yemen's painted rooms |
| PS3 vertex attribute 0x78 (the second vertex colour) goes to stream slot 6 as half4 with alpha 1, as on the retail pairs; a material whose colour or blend map flows in two phases asks for the flow features; lava without a colour map gets its hot layer from the '-detail' map times the '-trans' map | `ps4stage.cpp`, `ps3fp.cpp`, `stageplan.cpp` | the blowing sand around Desert Village, the crust on Ruins' lava |
| the UV channel and scale of the two colour layers and the blend map are compared with those of the template, a tiling it cannot give costs by how far it is off; channels without a scale constant get the common PS3 scale through the mesh coordinates, and a derived copy of a map votes for the scale of its source | `stageplan.cpp`, `ps4stage.cpp` | Highrise's path mask, Shambhala's grass, Fort's and Village's stone walls |
| a lost normal map, transparency map, reflection, light through leaves, specular tint or per-vertex tint costs in the choice; a template that differs from the PS3 material in one picture keeps retail's wiring; no shade map of another level's floor, no distance fade the PS3 material does not have | `stageplan.cpp`, `ps4stage.cpp` | the city of co-op Airport, Fort's canopy and cistern floor, Museum's roofs, Oasis' far dunes |

`plan.tsv` hashes are regenerated once with the next recipe version.
