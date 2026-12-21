/*
 * UCMR: C++ port of the MPEG-4 Audio (ISO/IEC 14496-3) reference software's CELP narrowband multi-pulse excitation
 * (MPE) decoder (reference software v1refsoft990809, src_lpc), for UCMR.
 *
 * The reference modules this file is derived from carry the notices below, quoted as they stand. They must be
 * included in all copies or derivative works.
 *
 * --- celp_decoder.c, celp_bitstream_demux.c, phi_lpc.c (frame flow, bitstream reading, LPC synthesis filter):
 *
 * This software module was originally developed by Rakesh Taori and Andy
 * Gerrits (Philips Research Laboratories, Eindhoven, The Netherlands) in
 * the course of development of the MPEG-4 Audio (ISO/IEC 14496-3). This
 * software module is an implementation of a part of one or more MPEG-4
 * Audio (ISO/IEC 14496-3) tools as specified by the MPEG-4 Audio
 * (ISO/IEC 14496-3). ISO/IEC gives users of the MPEG-4 Audio (ISO/IEC
 * 14496-3) free license to this software module or modifications thereof
 * for use in hardware or software products claiming conformance to the
 * MPEG-4 Audio (ISO/IEC 14496-3). Those intending to use this software
 * module in hardware or software products are advised that its use may
 * infringe existing patents. The original developer of this software
 * module and his/her company, the subsequent editors and their
 * companies, and ISO/IEC have no liability for use of this software
 * module or modifications thereof in an implementation. Copyright is not
 * released for non MPEG-4 Audio (ISO/IEC 14496-3) conforming products.
 * CN1 retains full right to use the code for his/her own purpose, assign
 * or donate the code to a third party and to inhibit third parties from
 * using the code for non MPEG-4 Audio (ISO/IEC 14496-3) conforming
 * products.  This copyright notice must be included in all copies or
 * derivative works. Copyright 1996.
 *
 * --- the other modules carry one common notice, each with its own developers and year:
 *   nb_celp_dec.c: originally developed by Ron Burns (Hughes Electronics) and edited by Naoya Tanaka (Matsushita
 *     Communication Industrial Co., Ltd.) and Toshiyuki Nomura (NEC Corporation); Copyright (c)1996.
 *   nec_abs_exc_generation.c, nec_exc_acb_dec.c: originally developed by Toshiyuki Nomura (NEC Corporation) and
 *     edited by Naoya Tanaka (Matsushita Communication Ind. Co., Ltd.); Copyright (c)1996.
 *   nec_exc_gain_dec.c, nec_exc_module.c, nec_exc_mp_config.c, nec_exc_mp_dec.c, nec_qrms_dec.c: originally
 *     developed by Toshiyuki Nomura (NEC Corporation); Copyright (c)1996.
 *   nec_gain_4m6b2d.tbl: originally developed by Toshiyuki Nomura (NEC Corporation); Copyright (c)1998.
 *   fix_acb_int.tbl carries no notice of its own; it is part of nec_exc_module.c (included by it).
 *   pan_lspdec.c: originally developed by Naoya Tanaka (Matsushita Communication Industrial Co., Ltd.) and edited by
 *     Yuji Maeda (Sony Corporation); Copyright (c)1996.
 *   pan_lsp_intp.c, pan_stab.c, pan_sort.c, pan_mv_data.c: originally developed by Naoya Tanaka (Matsushita
 *     Communication Industrial Co., Ltd.); Copyright (c)1996.
 *   inc_lsp22.tbl: originally developed by Naoya Tanaka (Matsushita Communication Industrial Co., Ltd.);
 *     Copyright (c)1998.
 *   att_abs_postp.c, att_bwx.c, att_firfilt.c, att_iirfilt.c, att_lsf2pc.c: originally developed by Peter Kroon
 *     (Bell Laboratories, Lucent Technologies); Copyright (c) 1996.
 *   phi_lsfr.c (lsffir): originally developed by Peter Kroon (Bell Laboratories, Lucent Technologies) and P. Kabal
 *     (McGill University), modified by Andy Gerrits (Philips Research Laboratories); Copyright (c) 1996.
 * The common notice, following "This software module was originally developed by <the developers above>":
 *
 * in the course of development of the
 * MPEG-2 NBC/MPEG-4 Audio standard ISO/IEC 13818-7, 14496-1,2 and 3.
 * This software module is an implementation of a part of one or more
 * MPEG-2 NBC/MPEG-4 Audio tools as specified by the MPEG-2 NBC/MPEG-4 Audio
 * standard. ISO/IEC  gives users of the MPEG-2 NBC/MPEG-4 Audio standards
 * free license to this software module or modifications thereof for use in
 * hardware or software products claiming conformance to the MPEG-2 NBC/
 * MPEG-4 Audio  standards. Those intending to use this software module in
 * hardware or software products are advised that this use may infringe
 * existing patents. The original developer of this software module and
 * his/her company, the subsequent editors and their companies, and ISO/IEC
 * have no liability for use of this software module or modifications
 * thereof in an implementation. Copyright is not released for non
 * MPEG-2 NBC/MPEG-4 Audio conforming products. The original developer
 * retains full right to use the code for his/her  own purpose, assign or
 * donate the code to a third party and to inhibit third party from using
 * the code for non MPEG-2 NBC/MPEG-4 Audio conforming products.
 * This copyright notice must be included in all copies or derivative works.
 * Copyright (c)1996.
 */

#include "celp_nb_tables.h"

#include <cstddef>

namespace celp::tables {
namespace {

// The reference writes each table entry as (float)numerator / (float)2^k; the numerators are kept here and divided
// the same way, so every entry is the same float.
template <std::size_t N>
constexpr std::array<float, N> ratios(const std::array<int32_t, N> &numerators, float denominator) {
    std::array<float, N> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = static_cast<float>(numerators[i]) / denominator;
    return out;
}

// inc_lsp22.tbl: lsp_tbl22 (/32768)
constexpr std::array<int32_t, 160> kLspStage1Num = {
    2465, 3900, 5664, 7874, 9529, 2430, 4275, 6343, 8750, 11411,
    1911, 2913, 4284, 6757, 12988, 2978, 5317, 8371, 11095, 14258,
    1878, 2844, 4285, 6524, 8539, 2382, 3849, 5636, 8795, 13807,
    1171, 1944, 4453, 9571, 12822, 3212, 6003, 9409, 12522, 15568,
    1755, 2837, 4879, 8370, 11087, 2987, 5164, 7422, 9876, 12412,
    1895, 2870, 4047, 7313, 15485, 1749, 3596, 7928, 12060, 15520,
    1545, 2253, 3430, 5844, 11194, 1816, 3463, 6818, 10315, 13176,
    1919, 2912, 4709, 10681, 15270, 3405, 6578, 11374, 14885, 17519,
    16725, 19702, 22552, 25746, 27870, 14891, 18400, 21563, 24768, 29116,
    18815, 21093, 23260, 25905, 28001, 14648, 18159, 21499, 24676, 27025,
    16274, 19321, 22413, 26092, 29415, 11847, 19451, 22070, 25544, 28584,
    20171, 22959, 25232, 27632, 29514, 12579, 16636, 20917, 23824, 26623,
    16685, 18912, 21352, 24430, 27213, 14427, 18039, 20139, 26405, 28635,
    17223, 20497, 23557, 26856, 29546, 14627, 17482, 19981, 22769, 26192,
    14411, 19945, 22550, 26869, 29219, 11882, 16454, 21931, 25698, 28836,
    18194, 21846, 24892, 27871, 29977, 13161, 16571, 19143, 23542, 28717,
};

// inc_lsp22.tbl: d_tbl22 (/262144)
constexpr std::array<int32_t, 480> kLspStage2Num = {
    -1126, -109, 2708, -1644, 4815, -2453, 2636, 8784, 5571, -1482,
    -1303, 5382, 2696, 7113, -4855, 2833, -70, 915, 1226, -223,
    3977, 1246, -3288, -719, 6271, 3881, 5460, 5880, 3784, -2910,
    -465, 443, -2027, 4891, 2781, 7186, 8149, -6311, 785, 766,
    3509, 4478, 5088, 354, 3239, -2612, -1774, 8384, 2234, 3546,
    455, -565, 17, 10318, -2947, 3618, 6966, 7303, -7657, 4683,
    -3251, -3354, -2990, 6106, 10100, 3272, 4496, 5938, -3011, -3413,
    -1571, -2953, -4055, 10707, 3887, 6610, 11258, -11073, -1875, 9146,
    661, 5993, -567, -2306, 8104, -2670, 8858, 6054, -96, 1956,
    -4109, -3480, 3662, 11658, -1416, -200, 425, 3682, 4465, -3850,
    6475, -1500, 5350, 6261, 570, 3196, 3229, 8497, 2406, -8489,
    751, 3263, 3153, 6347, 2053, 4730, 7170, -728, 3346, -5906,
    1520, 1650, 1984, 5703, 7990, -4481, -4064, 15246, 6561, -4680,
    1745, 3676, 7627, 12515, 177, 2901, 2443, 2531, -5361, 2756,
    988, -4549, -1624, 404, 9058, 6914, 11203, 8517, 683, -1274,
    -3178, -6034, 10596, 20414, 12845, 6578, 8953, -2591, -7687, 6476,
    4211, 104, 3424, -301, 8485, -2034, 1585, 11201, -5153, 1532,
    1639, 2492, 5533, 10513, -8746, 2358, 5574, -808, -495, -316,
    3080, 3666, -5363, 6444, 6223, 9041, 1554, 2776, 1534, -8749,
    -1962, -3634, 1107, 5018, 4525, 6003, 9151, 552, 2144, 5896,
    3118, 4920, 10734, 3848, 3150, -4584, -3459, 4470, 988, 10814,
    4337, 2406, -5712, 8307, -3022, -675, 3459, 7994, -2264, 9644,
    -1961, 960, -1511, 1664, 8638, 5874, 10566, 6805, -12232, -4384,
    1303, 1031, 231, 12526, 3738, 11179, 1372, -10700, 1154, 9015,
    573, 758, 906, -7236, 10705, -5865, 14935, 10133, 563, -8644,
    -2600, -2868, 6607, 8258, 4025, 244, -983, 7562, -440, -2133,
    6886, -5508, -2676, 5119, 4081, -1360, 4510, 12050, -1224, -5202,
    -6719, 3411, 2672, 5165, 3416, 6765, 10685, -3144, -5258, -5219,
    891, 4010, 6076, 11065, 12632, -6906, -6860, 13524, 3954, 4216,
    6686, 6774, 894, 9019, 380, 11611, 2335, 203, -1753, 1440,
    1729, 725, -5941, 624, 13626, 9827, 13514, 8008, -2229, -11638,
    -2343, -7659, -7405, 15476, 14625, 16104, 22055, -1580, 110, 3939,
    -784, 4977, 10919, 2178, -7243, -1182, -3519, 5460, 3383, 6735,
    2546, 6242, 2843, 2291, 6144, 6510, -2312, 3823, -3920, 5884,
    -166, 1153, 4178, 2694, -24, -6243, 6349, -1005, 7150, 2470,
    2245, 6605, 2211, 867, -3388, 326, 341, -2498, 2721, 5056,
    7981, 2249, 3442, 4998, 2602, -6443, -87, 11399, 890, 2895,
    3935, 1676, -5725, 10571, 2817, 1083, -1790, -950, 1243, 15407,
    5676, 7745, -1065, -6090, 5950, -383, 7422, 7295, 8602, 2479,
    6200, 768, 8053, -2876, -2433, 2730, -6624, 2061, 11171, 923,
    -496, 1617, 4072, 10057, -7194, 4849, -5669, 11789, 3548, -816,
    -911, 8873, -5233, 1736, 8291, -3367, 4160, 5035, -4114, 7573,
    5630, 810, -1134, 573, -292, -6603, -703, 5740, 10320, 2070,
    2973, 12420, 4445, -4076, -5042, 10283, 622, -7195, 1350, 7339,
    10608, -1538, 1579, 5882, -6505, -8052, 10656, 7008, -292, 1287,
    4279, 8612, -5498, 5182, -3520, -5223, -2292, 523, 9511, 13373,
    11418, 5020, 422, -4211, -911, 8496, 7600, 10246, 12203, 12798,
    2299, 5319, 13330, -8096, 1792, 7693, -7706, -249, 4207, 6541,
};

// inc_lsp22.tbl: pd_tbl22 (/524288)
constexpr std::array<int32_t, 480> kLspStage2PredNum = {
    2532, 3998, 7136, 9485, 5083, -2097, 5173, 3711, 4349, -2269,
    3145, 936, -3045, 4502, 3310, -2425, -3497, 2046, 7254, 4988,
    -1978, -2428, -5680, 11862, 7647, 4003, 306, 4245, -2666, 1903,
    1961, -2177, 1126, 120, 9677, -1550, 6306, 8296, -4272, 1462,
    1651, 1603, 5298, 10637, -10274, 3951, 10014, 1254, 4008, -10934,
    6296, 9279, -7936, 1487, 3241, -2658, -794, 12908, 609, -3544,
    631, 1808, 4942, 10243, 14943, 6384, 8886, 7088, -543, 7770,
    -707, 482, 6315, -6654, 11595, -11649, 12236, 13527, 9612, -2440,
    4684, 5285, 1631, 18867, 6223, 3528, 4132, 7496, -15, -7553,
    2181, 360, -3133, 12049, -1862, -2449, -1085, 9723, 2395, 6722,
    -560, -3142, -6080, 28195, 10042, 4649, 5443, -54, -8917, 3778,
    -2700, -4856, -5676, 10230, 23087, 4181, 6107, 16421, -6980, 887,
    -4017, -2248, 10625, 12374, -2242, 12560, 13793, 6109, 843, -11284,
    16905, 2231, -1388, -3055, 2074, -2914, -1769, 27848, 7691, -3565,
    2504, 5855, 4073, 3666, 25794, 16701, 15278, 9923, 8078, 1800,
    4846, 4518, -3418, -5273, 13037, 4344, 7195, 13937, 5995, -1118,
    6069, 9436, 4428, 9661, -1595, 2587, -1877, 4404, 5849, -2742,
    -2951, 10357, -5009, 10431, -1785, 9470, -8852, 10152, 4690, -1396,
    5616, 1774, -12799, 12062, 7965, -1384, 6827, 514, 732, 6505,
    -2066, 990, -5485, 2642, 14029, 6054, 9511, 5459, -6155, -3512,
    3894, 5517, 7460, 19731, -12932, 6945, 6225, -1180, 807, -3202,
    8980, 9279, -16470, -2140, 14198, -6027, -2368, 20039, -3642, 6502,
    6729, 5214, -821, 8497, 9492, 3454, 8769, 17467, 847, 14653,
    4004, 7837, 6595, -14235, 9321, -3091, 23678, 7283, -149, 8,
    4511, 6737, 14600, 21923, 4316, 2426, 8975, 16750, 1587, -14478,
    12018, 6049, -5398, 11537, -6297, -12145, 8219, 5436, -1020, 10428,
    -3522, -6973, 2794, 16587, 9151, 9935, 16017, -3390, -8287, 1157,
    -5035, -5864, 3814, 2300, 16845, 7871, 13250, 13574, -14814, -5398,
    -1223, -1589, 2711, 21386, -3234, 24577, 29116, 4713, -6772, -11585,
    10902, -8650, -4718, 3868, 10261, -6979, -10767, 20809, 14282, 10494,
    3887, 7227, 11996, 22138, 24134, 10278, 16482, -939, 5802, 13611,
    924, -278, -2632, -11433, 23190, 6606, 19360, 25601, 8376, 4412,
    6216, -10079, 2425, 14328, 263, 444, 660, 4677, 5548, 1890,
    -9634, 3530, -1050, 15523, 4278, -7425, 10943, -3973, 378, 14153,
    1564, 4930, 8272, 23911, -7335, -3677, 13414, 8730, -1472, -6113,
    -8226, 4572, 12153, -2383, 10206, 5960, 5150, -8113, 11969, 176,
    9559, 1543, -1145, 1563, -2662, 19979, 1828, 9044, 10797, 90,
    -6465, -6562, 1897, 5629, 15698, 5548, 6185, 4786, -5789, 4433,
    2335, -3422, 15593, 5129, -6218, -250, 3805, 20165, -10762, 2234,
    4761, 8374, 7904, 10727, 14375, 2897, 14078, -5945, -3216, 1636,
    20354, -10762, -5133, 5894, 2845, 8021, -7160, 10153, -3581, 7498,
    1747, -3572, -8747, 21621, 14054, 7631, 1608, -8888, 2778, 12518,
    10893, 13976, 3339, 6689, -11601, 7958, 24421, 15064, -14485, 795,
    -19013, 20319, 15065, 12309, 6725, -3356, 14533, 498, 9132, -1070,
    22372, 6674, -5593, -7807, 2231, 17496, 3465, 14129, -6401, -7937,
    10957, -11012, 5450, 8484, 19068, 8076, 4615, 132, -13695, 17504,
    -7926, -6788, 19762, 13593, 5532, 3638, 11875, 23191, 6498, 416,
    10807, 25123, 27312, 12296, 21037, 11303, 22562, -3922, 6445, 9484,
};

// fix_acb_int.tbl: nb_FIL (/32768)
constexpr std::array<int32_t, 37> kPitchInterpNum = {
    32767, 31236, 26910, 20534, 13174, 5989, 0, -4097, -6045, -6016,
    -4528, -2286, 0, 1768, 2700, 2750, 2100, 1068, 0, -822,
    -1246, -1253, -942, -469, 0, 346, 509, 498, 363, 176,
    0, -123, -181, -180, -138, -72, 0,
};

// nec_gain_4m6b2d.tbl: nec_gc[0..3] (/16384), the codebooks for 80-sample subframes, one per signal mode
constexpr std::array<int32_t, 4 * 2 * 64> kGainsNum = {
    96, 281, 845, 8737, 871, 6180, 4506, 9494,
    709, 4694, 706, 10947, 3881, 6269, 1279, 16019,
    716, 3313, 3065, 9462, 3005, 8360, 7511, 9871,
    2311, 4285, 3107, 12901, 5864, 8939, 5868, 19081,
    557, 2243, 2011, 9153, 1825, 7239, 5558, 11154,
    1952, 6072, 594, 12315, 5426, 6526, 3158, 22812,
    2101, 2949, 2963, 11141, 4469, 7696, 10380, 14515,
    3604, 4931, 5220, 13359, 7338, 7999, 9446, 26080,
    493, 1250, 760, 9893, 764, 7523, 4708, 10373,
    1639, 5099, 1750, 11533, 3557, 7381, 2017, 18755,
    1426, 3783, 3637, 10224, 3775, 8693, 8861, 11649,
    2766, 5362, 4064, 15446, 6091, 9979, 9807, 19395,
    1323, 2190, 2185, 10203, 2308, 7885, 6892, 11954,
    2820, 6600, 1252, 13617, 5622, 7800, 2966, 28962,
    3336, 3610, 4297, 11656, 4812, 8669, 15465, 16210,
    4959, 5156, 7145, 14652, 10026, 9255, 19180, 26086,
    368, 936, 5856, 5202, 986, 9557, 6509, 10788,
    967, 7335, 8873, 6200, 1282, 15500, 10471, 17218,
    1125, 5115, 6809, 8187, 4195, 9873, 8713, 9682,
    3743, 7146, 11690, 6429, 2797, 22418, 19571, 9804,
    772, 3424, 7457, 5735, 925, 12834, 7986, 12868,
    2791, 9451, 10061, 7133, 4846, 15527, 14455, 15456,
    3656, 3962, 8574, 8122, 4343, 12456, 12104, 10043,
    5513, 8467, 14517, 8918, 7715, 21994, 20331, 24179,
    1037, 2067, 5958, 6948, 1116, 11096, 7971, 10992,
    2369, 7838, 10381, 5297, 2307, 18621, 14314, 20305,
    2609, 5638, 7307, 9336, 4999, 10883, 10093, 10929,
    4448, 8137, 14209, 6152, 3392, 29021, 26110, 13673,
    2146, 3452, 7695, 7195, 2734, 13459, 9775, 13841,
    2876, 11267, 11657, 8071, 7343, 16406, 19660, 15528,
    4366, 5732, 10011, 8757, 6094, 12674, 12367, 12693,
    5834, 9531, 16105, 12086, 12981, 28541, 27798, 24140,
    1306, 2931, 7476, 4118, 5780, 4373, 12130, 3716,
    5905, 12020, 9709, 3898, 8719, 6102, 14796, 9719,
    1100, 9653, 9908, 6467, 3435, 8728, 15981, 5240,
    2705, 17876, 11973, 5831, 9299, 8816, 23501, 8763,
    1928, 6882, 9521, 5312, 7829, 5600, 13957, 4168,
    9505, 11808, 10872, 5904, 8007, 8422, 13886, 14573,
    1060, 13149, 11217, 6998, 5831, 7830, 17088, 8137,
    8486, 19002, 13544, 7879, 11773, 8537, 22611, 14536,
    3707, 4104, 8662, 4462, 6600, 5919, 12729, 4786,
    7255, 14492, 10847, 3952, 8907, 7296, 16349, 12224,
    2162, 10979, 10293, 7768, 4576, 10169, 18764, 6195,
    3795, 25643, 13187, 6012, 10528, 9754, 28108, 13457,
    4667, 6562, 10418, 5010, 7471, 7123, 14328, 5757,
    11101, 13711, 11569, 4879, 7996, 10345, 17861, 17087,
    3443, 13095, 12345, 7093, 6487, 9379, 19647, 10249,
    13310, 23800, 15149, 7295, 12619, 10600, 25784, 23526,
    3022, 6368, 9583, 2479, 7846, 2595, 11850, 2593,
    1480, 10720, 12085, 5902, 9043, 4222, 14434, 3000,
    6162, 3034, 11563, 4303, 10165, 4356, 12613, 3700,
    7575, 5897, 14900, 5233, 9774, 8479, 17281, 6495,
    6070, 5420, 10837, 4086, 9652, 3576, 12966, 2753,
    4916, 12059, 12947, 6324, 9093, 5935, 15696, 4124,
    7980, 4211, 12292, 4651, 10306, 5719, 13752, 4874,
    7582, 9357, 14949, 8191, 11595, 9334, 23132, 8850,
    4637, 3690, 10800, 2566, 8773, 3183, 11969, 3522,
    3708, 9061, 12039, 7252, 9639, 4995, 14379, 4154,
    7052, 3907, 11653, 5121, 10873, 5023, 13094, 4351,
    8457, 7271, 15496, 6400, 10810, 7304, 19747, 6402,
    6163, 7827, 11242, 3436, 10368, 3358, 13550, 3585,
    7341, 20130, 13531, 7617, 9750, 6737, 17267, 4304,
    8562, 5111, 12939, 5312, 11206, 6105, 14038, 6109,
    9634, 11944, 17026, 9771, 13830, 10845, 22790, 15754,
};

constexpr std::array<std::array<float, 2 * 64>, 4> make_gains() {
    std::array<std::array<float, 2 * 64>, 4> out{};
    for (std::size_t m = 0; m < 4; ++m)
        for (std::size_t i = 0; i < 2 * 64; ++i)
            out[m][i] = static_cast<float>(kGainsNum[m * 2 * 64 + i]) / 16384;
    return out;
}

// Lag index -> lag (nec_acb_generation, 8 kHz): indices 0..161 step 1/3 sample from 17, 162..199 step 1/2 sample
// from 71, 200..254 whole samples from 90, 255 = no adaptive codebook.
constexpr std::array<Lag, 256> make_lags() {
    std::array<Lag, 256> out{};
    for (int i = 0; i <= 161; ++i) out[i] = {17 + 2 * i / kPitchResolution, (2 * i) % kPitchResolution};
    for (int i = 162; i <= 199; ++i)
        out[i] = {71 + 3 * (i - 162) / kPitchResolution, (3 * (i - 162)) % kPitchResolution};
    for (int i = 200; i <= 254; ++i) out[i] = {90 + (i - 200), 0};
    out[255] = {0, 0};
    return out;
}

// nec_pulse_bit and nec_pulse_pos (nec_exc_mp_config.c): the subframe's len / 2 two-sample channels start with one
// bit each; neighbouring groups of equal size are merged (one more bit) until `num` groups are left. Each pulse then
// gets interleaved channels: the positions k + step * j of the channels k assigned to it.
constexpr PulseLayout make_pulse_layout(int len, int num) {
    PulseLayout out{};
    std::array<int, kSubframeSamples / 2 + 1> tbit{};
    std::array<int, kSubframeSamples / 2 + 1> nbit{};
    int xnum = len / 2;
    for (int i = 0; i < xnum; ++i) tbit[i] = 1;
    tbit[xnum] = 0;
    while (xnum > num) {
        tbit[xnum] = 0;
        int ynum = xnum;
        for (int i = 0, j = 0; i < xnum; ++j) {
            if (tbit[i] == tbit[i + 1]) {
                nbit[j] = tbit[i] + 1;
                i += 2;
                --ynum;
                if (ynum <= num) {
                    for (int k = j + 1, l = i; k < ynum; ++k) nbit[k] = tbit[l++];
                    break;
                }
            } else {
                nbit[j] = tbit[i];
                ++i;
            }
        }
        if (xnum == ynum) return PulseLayout{};  // no layout (fails the checks below)
        xnum = ynum;
        for (int i = 0; i < xnum; ++i) tbit[i] = nbit[i];
    }
    for (int i = 0; i < num; ++i) out.bits[i] = tbit[i];

    int mbit = 1 << 30;
    for (int i = 0; i < num; ++i)
        if (out.bits[i] < mbit) mbit = out.bits[i];
    const int num_p = 1 << mbit;
    const int step = len / num_p;
    std::array<int, kSubframeSamples / 2> channel{};
    for (int i = 0; i < step; ++i) channel[i] = -1;
    for (int i = 0; i < num; ++i) {
        const int merged = 1 << (out.bits[i] - mbit);
        for (int j = 0, k = 0; k < merged;) {
            if (channel[j] == -1) {
                channel[j] = i;
                ++k;
                j += static_cast<int>(static_cast<float>(step) / static_cast<float>(merged) + 0.5);
                j = j % step;
            } else {
                ++j;
            }
        }
    }
    for (int i = 0; i < num; ++i) {
        int l = 0;
        for (int k = 0; k < step; ++k)
            if (channel[k] == i)
                for (int j = 0; j < num_p; ++j) out.positions[i][l++] = k + step * j;
    }
    return out;
}

constexpr PulseLayout kPulseLayoutValue = make_pulse_layout(kSubframeSamples, kPulses);
static_assert(kPulseLayoutValue.bits[0] + kPulseLayoutValue.bits[1] + kPulseLayoutValue.bits[2] == kPulsePosBits);
static_assert(kPulseLayoutValue.bits[0] == 5 && kPulseLayoutValue.bits[1] == 5 && kPulseLayoutValue.bits[2] == 4);
static_assert(kPulseLayoutValue.positions[0][16] == 3 && kPulseLayoutValue.positions[1][0] == 1 &&
              kPulseLayoutValue.positions[2][15] == 77);

}  // namespace

const std::array<float, 5 * 16 + 5 * 16> kLspStage1 = ratios(kLspStage1Num, 32768.0f);
const std::array<float, 5 * 64 + 5 * 32> kLspStage2 = ratios(kLspStage2Num, 262144.0f);
const std::array<float, 5 * 64 + 5 * 32> kLspStage2Pred = ratios(kLspStage2PredNum, 524288.0f);
const std::array<float, 37> kPitchInterp = ratios(kPitchInterpNum, 32768.0f);
const std::array<Lag, 256> kLags = make_lags();
const std::array<std::array<float, 2 * 64>, 4> kGains = make_gains();
const std::array<float, 4> kCombGain = {0.0f, 0.0f, static_cast<float>(19661) / static_cast<float>(32768),
                                        static_cast<float>(26214) / static_cast<float>(32768)};
const PulseLayout kPulseLayout = kPulseLayoutValue;
const std::array<float, kLpcOrder + 1> kLpcLagWindow = {1.0001000f, 0.9988903f, 0.9955685f, 0.9900568f,
                                                       0.9823916f, 0.9726235f, 0.9608164f, 0.9470474f,
                                                       0.9314049f, 0.9139889f, 0.8949091f};

}  // namespace celp::tables
