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

// Tables and fixed configuration of the MPEG-4 CELP narrowband (8 kHz) multi-pulse coder, MPE_Configuration 0
// (3850 bit/s): 40 ms frames of 4 subframes of 80 samples, LPC order 10, 3 pulses per subframe. The tables define the
// bitstream and are numerically identical to the reference software's. Shared by the decoder (celp_nb_decoder.cpp)
// and the encoder (celp_nb_encoder.cpp).
#pragma once

#include <array>
#include <cstdint>

namespace celp::tables {

inline constexpr int kLpcOrder = 10;
inline constexpr int kSubframes = 4;
inline constexpr int kSubframeSamples = 80;
inline constexpr int kFrameSamples = kSubframes * kSubframeSamples;

// Bit widths of the fields of one base-layer frame, in bitstream order (celp_decoder.c, MPE_Configuration 0):
// LSP indices 0..4, signal mode, RMS index, then for each subframe the adaptive codebook (lag) index, the pulse
// position index, the pulse sign index and the gain index. 22 + 2 + 6 + 4 * 31 = 154 bits.
inline constexpr std::array<int, 5> kLspBits = {4, 4, 7, 6, 1};
inline constexpr int kModeBits = 2;
inline constexpr int kRmsBits = 6;
inline constexpr int kLagBits = 8;
inline constexpr int kPulsePosBits = 14;
inline constexpr int kPulses = 3;            // also the width of the pulse sign index
inline constexpr int kGainBits = 6;
inline constexpr int kFrameBits = kLspBits[0] + kLspBits[1] + kLspBits[2] + kLspBits[3] + kLspBits[4] + kModeBits
                                  + kRmsBits + kSubframes * (kLagBits + kPulsePosBits + kPulses + kGainBits);
static_assert(kFrameBits == 154);

// LSP quantiser (inc_lsp22.tbl): two-stage split VQ of 2 x 5 LSPs (normalised to 0..1).
// Stage 1: codebook of 16 vectors for LSPs 0..4, then 16 vectors for LSPs 5..9.
inline constexpr std::array<int, 2> kLspSplitDim = {5, 5};
inline constexpr std::array<int, 2> kLspStage1Size = {16, 16};
// Stage 2: 64 vectors for LSPs 0..4, then 32 vectors for LSPs 5..9; an index past the codebook size selects the
// negated vector (index - size). kLspStage2 is used without prediction, kLspStage2Pred with prediction.
inline constexpr std::array<int, 2> kLspStage2Size = {64, 32};
inline constexpr float kLspPredFactor = 0.5f;                       // PAN_LSP_AR_R_CELP
inline constexpr float kLspMinGap = static_cast<float>(2. / 256.);  // PAN_MINGAP_CELP
extern const std::array<float, 5 * 16 + 5 * 16> kLspStage1;
extern const std::array<float, 5 * 64 + 5 * 32> kLspStage2;
extern const std::array<float, 5 * 64 + 5 * 32> kLspStage2Pred;

// Adaptive codebook: lags 17..144 in 1/6-sample resolution (fix_acb_int.tbl, nb_FIL: interpolation filter of
// 2 * 5 + 1 taps sampled at 1/6 sample).
inline constexpr int kPitchMax = 144;
inline constexpr int kPitchTaps = 5;
inline constexpr int kPitchResolution = 6;
inline constexpr int kPastExcitation = kPitchMax + kPitchTaps + 1;  // length of the past excitation memory
inline constexpr int kLagNone = 255;                                // lag index meaning "no adaptive codebook"
extern const std::array<float, 37> kPitchInterp;
struct Lag {
    int integer;   // integer part of the lag (0 for kLagNone)
    int fraction;  // fraction in 1/6 sample
};
extern const std::array<Lag, 256> kLags;  // lag index -> lag

// Excitation gains for 80-sample subframes (nec_gain_4m6b2d.tbl, the half for 80-sample subframes), one codebook per
// signal mode, 64 pairs (adaptive gain, multi-pulse gain) each.
extern const std::array<std::array<float, 2 * 64>, 4> kGains;

// Comb filter gain of the multi-pulse excitation per signal mode.
extern const std::array<float, 4> kCombGain;

// RMS quantiser (mu-law): unvoiced (signal mode 0) and voiced limits.
inline constexpr double kRmsMaxUnvoiced = 7932.0;
inline constexpr double kRmsMaxVoiced = 15864.0;
inline constexpr double kMuLawUnvoiced = 1024.0;
inline constexpr double kMuLawVoiced = 512.0;

// Multi-pulse positions (nec_exc_mp_config.c for 80 samples and 3 pulses): pulse i takes bits[i] bits of the
// position index and may sit at positions[i][0 .. (1 << bits[i]) - 1].
struct PulseLayout {
    std::array<int, kPulses> bits;
    std::array<std::array<int, kSubframeSamples>, kPulses> positions;
};
extern const PulseLayout kPulseLayout;

// Encoder only: lag window applied to the autocorrelation of the LPC analysis (phi_lpc.c, lagWin_10).
extern const std::array<float, kLpcOrder + 1> kLpcLagWindow;

}  // namespace celp::tables
