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

// MPEG-4 Audio CELP decoder and encoder, narrowband (8 kHz) multi-pulse excitation, MPE_Configuration 0 (3850 bit/s),
// base layer only: the voice codec of the PS3's Uncharted 3 voice chat. The encoder (NbEncoder) is a C++ port of the
// reference encoder; the notices of its reference modules are quoted in celp_nb_encoder.cpp. One frame is 40 ms = 320 samples at 8 kHz, 154 bits
// carried in 20 bytes.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace celp {

inline constexpr int kNbSampleRate = 8000;
inline constexpr int kNbFrameSamples = 320;
inline constexpr int kNbFrameBits = 154;
inline constexpr std::size_t kNbFrameBytes = 20;

// The fields of one frame, in the order the reference demultiplexer reads them (celp_decoder.c, CelpBaseFrame).
struct NbFrame {
    std::array<uint32_t, 5> lsp{};  // LSP indices: 4, 4, 7, 6, 1 bits
    uint32_t signal_mode = 0;       // 2 bits: 0 unvoiced .. 3 strongly voiced
    uint32_t rms = 0;               // 6 bits
    struct Subframe {
        uint32_t lag = 0;         // 8 bits, adaptive codebook index (255: none)
        uint32_t pulse_pos = 0;   // 14 bits
        uint32_t pulse_sign = 0;  // 3 bits
        uint32_t gain = 0;        // 6 bits
    };
    std::array<Subframe, 4> sub{};
};

// Reads one frame's fields from `bytes` bytes. The bit packing lives only here: fields back to back, each value most
// significant bit first, starting at the most significant bit of frame[0]; the 6 bits after the 154th are padding.
// Returns false (and leaves `out` alone) if fewer than kNbFrameBytes bytes are given.
bool unpack_nb_frame(const uint8_t *frame, std::size_t bytes, NbFrame &out);

// The inverse of unpack_nb_frame: writes the fields to kNbFrameBytes bytes at `frame` in the same layout, each cut to
// its bit width; the padding bits are zero.
void pack_nb_frame(const NbFrame &f, uint8_t *frame);

class NbDecoder {
public:
    // postfilter: the reference decoder's optional post-processing (pitch enhancement of the excitation and the
    // spectral postfilter), off by default as in the reference decoder (dec_lpc.c, switch -lpc_p 0).
    explicit NbDecoder(bool postfilter = false);

    // Back to the state of a new decoder.
    void reset();

    // Decodes one frame into 320 samples at 8 kHz. Returns false and conceals the frame (see conceal) if fewer than
    // kNbFrameBytes bytes are given.
    bool decode(const uint8_t *frame, std::size_t bytes, int16_t *pcm320);
    void decode(const NbFrame &frame, int16_t *pcm320);

    // A lost frame: continues the last frame's pitch with a fading excitation through the last LPC filter (not part
    // of the reference, which has no concealment). Silent after a few lost frames in a row.
    void conceal(int16_t *pcm320);

    // The largest magnitude in the state carried between frames (tests).
    float state_peak() const;

private:
    static constexpr int kOrder = 10;
    static constexpr int kSubframes = 4;
    static constexpr int kSubLen = 80;
    static constexpr int kPast = 150;  // past excitation: longest lag + interpolation taps + 1

    void subframe_excitation(const NbFrame::Subframe &sf, uint32_t mode, const float *lpc, float qxnorm,
                             float *excitation);
    void push_past_excitation(const float *core);
    void synthesize(const float *excitation, const float *syn_lpc, const float *lpc, float *out);
    void postfilter(const float *in, float *out, const float *lpc);

    bool postfilter_;
    std::array<float, kOrder> prev_lsp_{};       // previous frame's quantised LSPs (0..1)
    std::array<float, kOrder> syn_mem_{};        // LPC synthesis filter memory
    std::array<float, kPast> past_exc_{};        // past excitation (adaptive codebook memory)
    float prev_rms_ = 0.0f;                      // last subframe's decoded RMS of the previous frame
    std::array<float, kOrder> pf_fir_mem_{};     // postfilter: numerator memory
    std::array<float, kOrder> pf_iir_mem_{};     // postfilter: denominator memory
    float pf_tilt_mem_ = 0.0f;                   // postfilter: last sample before tilt compensation
    float pf_agc_ = 0.0f;                        // postfilter: smoothed gain
    float pf_prev_tilt_ = 0.0f;                  // postfilter: smoothed first reflection coefficient
    uint32_t last_lag_ = 255;                    // concealment: last good subframe's lag index
    int lost_ = 0;                               // concealment: frames lost in a row
};

// Encoder of the same mode (celp_nb_encoder.cpp, a port of the reference encoder's analysis). The coded speech lags
// the input by 40 samples (the LPC analysis' look-ahead). No allocations after construction.
class NbEncoder {
public:
    NbEncoder();

    // Back to the state of a new encoder.
    void reset();

    // Encodes 320 samples at 8 kHz into one frame of kNbFrameBytes bytes.
    void encode(const int16_t *pcm320, uint8_t *frame20);
    void encode(const int16_t *pcm320, NbFrame &frame);

    // The encoder's local synthesis of the last frame (the reference decoder's output without postfilter, before the
    // conversion to 16 bits; tests).
    const std::array<float, kNbFrameSamples> &local_synthesis() const { return local_syn_; }

private:
    static constexpr int kOrder = 10;
    static constexpr int kSubLen = 80;
    static constexpr int kPast = 150;            // past excitation: longest lag + interpolation taps + 1
    static constexpr int kLookBack = 80;         // LPC analysis look-back
    static constexpr int kLookAhead = 40;        // LPC analysis look-ahead
    static constexpr int kBuffer = kLookBack + kNbFrameSamples + kLookAhead;
    static constexpr int kWindow = kLookBack + kSubLen + kLookAhead;
    static constexpr int kPitchMax = 144;

    uint32_t mode_decision(const float *speech, const float *wnum, const float *wden, uint32_t *lag_index);
    void encode_subframe(const float *speech, const float *lpc, const float *wnum, const float *wden, uint32_t mode,
                         uint32_t lag_center, float qxnorm, NbFrame::Subframe &out, float *syn);

    std::array<float, kWindow> window_{};       // LPC analysis window (fixed)
    std::array<float, kBuffer> buf_{};          // preprocessed input: look-back, frame, look-ahead
    float dc_x_ = 0.0f;                         // DC notch: last input sample
    float dc_y_ = 0.0f;                         // DC notch: last output sample
    std::array<float, kOrder> prev_lsp_{};      // previous frame's quantised LSPs (0..1)
    float prev_rms_ = 0.0f;                     // last subframe's quantised RMS of the previous frame
    std::array<float, kPast> past_exc_{};       // past excitation (adaptive codebook memory)
    std::array<float, kOrder> syn_mem_{};       // local synthesis filter memory
    std::array<float, kOrder> wsyn_mem_{};      // weighting filter memory on the local synthesis
    std::array<float, kOrder> in_num_mem_{};    // weighting filter memories on the input speech
    std::array<float, kOrder> in_den_mem_{};
    std::array<float, kOrder> ol_num_mem_{};    // open-loop pitch search: weighting filter memories
    std::array<float, kOrder> ol_den_mem_{};
    std::array<float, kPitchMax> ol_past_{};    // open-loop pitch search: past weighted speech
    std::array<float, kNbFrameSamples> local_syn_{};
    std::array<float, kSubLen * kSubLen> fai_{};  // multi-pulse search: correlation matrix (scratch)
};

}  // namespace celp
