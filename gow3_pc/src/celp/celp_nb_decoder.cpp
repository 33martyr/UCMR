/*
 * UCMR: C++ port of the MPEG-4 Audio (ISO/IEC 14496-3) reference software's CELP narrowband multi-pulse excitation
 * (MPE) decoder (reference software v1refsoft990809, src_lpc), for UCMR.
 *
 * The reference modules this file is derived from carry the notices below, quoted as they stand. They must be
 * included in all copies or derivative works.
 *
 * --- celp_decoder.c, celp_bitstream_demux.c, phi_lpc.c (frame flow, bitstream reading, LPC synthesis filter), and
 * celp_bitstream_mux.c (bitstream writing, pack_nb_frame; the same notice, its developers "Rakesh Taori and Andy
 * Gerrits (Philips Research Laboratories, Eindhoven, The Netherlands) and edited by Naoya Tanaka (Matsushita
 * Communication Ind. Co., Ltd.)"):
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

// Decoder of the MPEG-4 CELP narrowband multi-pulse base layer, MPE_Configuration 0 (celp_nb.h). The arithmetic keeps
// the reference's order and precision (float where it uses float, double where its expressions are double), so build
// this file without floating-point contraction (-ffp-contract=off).
#include "celp_nb.h"

#include "celp_nb_common.h"
#include "celp_nb_tables.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace celp {
namespace {

// Concealment (not in the reference): the adaptive codebook continues with this gain per subframe, for this many
// lost frames in a row; after that the excitation is silent.
constexpr float kConcealFade = 0.85f;
constexpr int kConcealFrames = 4;

}  // namespace

// The building blocks shared with the encoder (celp_nb_common.h).
namespace detail {

namespace t = tables;

// pan_sort and pan_stab: sorts the LSPs and keeps them at least min_gap apart and inside (0, 1).
void stabilize_lsp(float *lsp, float min_gap) {
    for (int i = kOrder; i > 1; --i) {
        bool swapped = false;
        for (int j = 0; j < i - 1; ++j) {
            if (lsp[j] > lsp[j + 1]) {
                std::swap(lsp[j], lsp[j + 1]);
                swapped = true;
            }
        }
        if (!swapped) break;
    }
    for (int i = 0; i < kOrder; ++i)
        if (lsp[i] < min_gap) lsp[i] = min_gap;
    for (int i = 0; i < kOrder - 1; ++i)
        if (lsp[i + 1] - lsp[i] < min_gap) lsp[i + 1] = lsp[i] + min_gap;
    for (int i = 0; i < kOrder; ++i)
        if (lsp[i] > 1 - min_gap) lsp[i] = 1 - min_gap;
    for (int i = kOrder - 1; i > 0; --i)
        if (lsp[i] - lsp[i - 1] < min_gap) lsp[i - 1] = lsp[i] - min_gap;
}

// pan_lspdec (stabilisation and prediction on): two-stage split VQ; with idx[4] == 1 the first stage is mixed with
// the previous frame's LSPs before the (predictive) second stage is added.
void decode_lsp(const std::array<uint32_t, 5> &idx, const float *prev, float *out) {
    const int d0 = t::kLspSplitDim[0];
    const int d1 = t::kLspSplitDim[1];
    const uint32_t n2_0 = static_cast<uint32_t>(t::kLspStage2Size[0]);
    const uint32_t n2_1 = static_cast<uint32_t>(t::kLspStage2Size[1]);
    const auto &tbl = t::kLspStage1;
    for (int i = 0; i < d0; ++i) out[i] = tbl[d0 * idx[0] + i];
    for (int i = 0; i < d1; ++i) out[d0 + i] = tbl[d0 * t::kLspStage1Size[0] + d1 * idx[1] + i];

    if (idx[4] == 0) {
        const auto &d = t::kLspStage2;
        if (idx[2] < n2_0) {
            for (int i = 0; i < d0; ++i) out[i] = out[i] + d[idx[2] * d0 + i];
        } else {
            for (int i = 0; i < d0; ++i) out[i] = out[i] - d[(idx[2] - n2_0) * d0 + i];
        }
        if (idx[3] < n2_1) {
            for (int i = 0; i < d1; ++i) out[d0 + i] = out[d0 + i] + d[d0 * n2_0 + idx[3] * d1 + i];
        } else {
            for (int i = 0; i < d1; ++i) out[d0 + i] = out[d0 + i] - d[d0 * n2_0 + (idx[3] - n2_1) * d1 + i];
        }
    } else {
        const auto &rd = t::kLspStage2Pred;
        const float p = t::kLspPredFactor;
        if (idx[2] < n2_0) {
            for (int i = 0; i < d0; ++i)
                out[i] = static_cast<float>((p * prev[i] + (1. - p) * out[i]) + rd[idx[2] * d0 + i]);
        } else {
            for (int i = 0; i < d0; ++i)
                out[i] = static_cast<float>((p * prev[i] + (1. - p) * out[i]) - rd[(idx[2] - n2_0) * d0 + i]);
        }
        if (idx[3] < n2_1) {
            for (int i = 0; i < d1; ++i)
                out[d0 + i] = static_cast<float>((p * prev[d0 + i] + (1. - p) * out[d0 + i])
                                                 + rd[d0 * n2_0 + idx[3] * d1 + i]);
        } else {
            for (int i = 0; i < d1; ++i)
                out[d0 + i] = static_cast<float>((p * prev[d0 + i] + (1. - p) * out[d0 + i])
                                                 - rd[d0 * n2_0 + (idx[3] - n2_1) * d1 + i]);
        }
    }
    stabilize_lsp(out, t::kLspMinGap);
}

// lsf2pc / lsffir: the predictor polynomial 1, a1 .. a10 of the line spectral frequencies (radians), as the impulse
// response of the LSF lattice, in double.
void lsf_to_pc(const float *lsf, float *pc) {
    static_assert(kOrder % 2 == 0);
    double w[2 * kOrder + 2] = {};
    for (int i = 0; i < kOrder + 1; ++i) pc[i] = 0.0f;
    pc[0] = 1.0f;
    constexpr int n4 = 4 * (kOrder / 2 - 1) + 3;  // the last stage's n4, used after the loop
    for (int j = 0; j < kOrder + 1; ++j) {
        double xin1 = static_cast<double>(pc[j]);
        double xin2 = static_cast<double>(pc[j]);
        for (int i = 0; i < kOrder / 2; ++i) {
            const int n1 = i * 4;
            const int n2 = n1 + 1;
            const int n3 = n2 + 1;
            const int n4i = n3 + 1;
            const double xout1 = -2. * std::cos(static_cast<double>(lsf[i * 2 + 0])) * w[n1] + w[n2] + xin1;
            const double xout2 = -2. * std::cos(static_cast<double>(lsf[i * 2 + 1])) * w[n3] + w[n4i] + xin2;
            w[n2] = w[n1];
            w[n1] = xin1;
            w[n4i] = w[n3];
            w[n3] = xin2;
            xin1 = xout1;
            xin2 = xout2;
        }
        const double xout1 = xin1 + w[n4 + 1];
        const double xout2 = xin2 - w[n4 + 2];
        pc[j] = static_cast<float>(0.5 * (xout1 + xout2));
        w[n4 + 1] = xin1;
        w[n4 + 2] = xin2;
    }
}

// The LPC of one subframe from interpolated LSPs (nb_abs_lpc_decode): lpc = a1 .. a10 of A(z) = 1 + a1 z^-1 + ...
// (the excitation decoder's and the postfilter's sign); the synthesis filter uses -lpc.
void lsp_to_lpc(const float *lsp01, float *lpc) {
    std::array<float, kOrder> lsf{};
    for (int j = 0; j < kOrder; ++j) lsf[j] = static_cast<float>(lsp01[j] * kPi);
    std::array<float, kOrder + 1> pc{};
    lsf_to_pc(lsf.data(), pc.data());
    for (int j = 0; j < kOrder; ++j) {
        const float syn = -pc[j + 1];
        lpc[j] = -syn;
    }
}

// pan_lsp_interpolation and the conversion, for the 4 subframes.
void interpolate_lpc(const float *prev, const float *cur, LpcSet &lpc) {
    for (int s = 0; s < kSubframes; ++s) {
        const float ratio = static_cast<float>(s + 1) / static_cast<float>(kSubframes);
        std::array<float, kOrder> lsp{};
        for (int i = 0; i < kOrder; ++i) lsp[i] = static_cast<float>(ratio * cur[i] + (1. - ratio) * prev[i]);
        lsp_to_lpc(lsp.data(), lpc[s].data());
    }
}

// nec_lpc2par: reflection coefficients of the predictor a (step-down recursion).
void lpc_to_reflection(const float *a_in, float *rc) {
    std::array<float, kOrder> a{};
    std::array<float, kOrder> b{};
    for (int j = 0; j < kOrder; ++j) a[j] = a_in[j];
    for (int mr = kOrder - 1; mr >= 0; --mr) {
        const float d = static_cast<float>(1.0 - a[mr] * a[mr]);
        rc[mr] = a[mr];
        for (int k = 0; k <= mr; ++k) b[k] = a[k];
        for (int k = 0; k < mr; ++k) a[k] = (b[k] - b[mr] * b[mr - k - 1]) / d;
    }
}

// nec_acb_generation at 8 kHz. mem holds kPast past excitation samples followed by room for one subframe.
// enhancement == false (adaptive codebook): exco = exci + the past excitation one lag back, interpolated at 1/6
// sample and repeated every lag; the new samples are appended to mem. enhancement == true (pitch enhancement):
// exco = the signal exci one lag back, interpolated; exci's samples are appended to mem as they pass.
// Returns the integer part of the lag (0 for "no adaptive codebook", where exco = exci).
int acb_generate(uint32_t idx, const float *exci, float *exco, float *mem, bool enhancement) {
    const int i_part = t::kLags[idx].integer;
    const int f_part = t::kLags[idx].fraction;
    constexpr int taps = t::kPitchTaps;
    constexpr int res = t::kPitchResolution;
    const float ga = 1.0f;
    if (idx == t::kLagNone) {
        for (int i = 0; i < kSubLen; ++i) exco[i] = exci[i];
        return i_part;
    }
    if (!enhancement) {
        int f_part0 = 0;
        for (int sample = 0; sample < kSubLen;) {
            f_part0 += f_part;
            const int i_part0 = i_part + f_part0 / res;
            f_part0 = f_part0 % res;
            for (int i = 0; i < i_part0 && sample < kSubLen; ++i, ++sample) {
                float d = 0.0f;
                for (int k = -taps; k <= taps; ++k) {
                    const int kk = (k + 1) * res - f_part0;
                    d += t::kPitchInterp[std::abs(kk)] * mem[kPast - (i_part0 - i + k + 1)];
                }
                d = exci[sample] + ga * d;
                exco[sample] = d;
                mem[kPast + sample] = d;
            }
        }
    } else {
        for (int sample = 0; sample < kSubLen; ++sample) {
            float d = 0.0f;
            for (int k = -taps; k <= taps; ++k) {
                const int kk = (k + 1) * res - f_part;
                d += t::kPitchInterp[std::abs(kk)] * mem[kPast - (i_part + k + 1) + sample];
            }
            exco[sample] = d;
            mem[kPast + sample] = exci[sample];
        }
    }
    return i_part;
}

// nec_dec_rms: the frame's RMS index, mu-law quantised, interpolated (in the mu-law domain) from the previous frame's
// last subframe over the 4 subframes.
std::array<float, kSubframes> decode_rms(uint32_t mode, uint32_t rms_index, float &prev_rms) {
    const float rms_max = static_cast<float>(mode == 0 ? t::kRmsMaxUnvoiced : t::kRmsMaxVoiced);
    const float mu_law = static_cast<float>(mode == 0 ? t::kMuLawUnvoiced : t::kMuLawVoiced);
    const long size = 1L << t::kRmsBits;
    const float delt = static_cast<float>(1.0 / size);
    const float aa = static_cast<float>(1.0 / std::log10(1.0 + mu_law));
    const float bb = rms_max / mu_law;
    const float pwk = static_cast<float>(aa * std::log10(1.0 + prev_rms / bb));
    const float qwk = delt * static_cast<float>(static_cast<long>(rms_index) + 1);
    std::array<float, kSubframes> q{};
    for (int i = 0; i < kSubframes; ++i) {
        const float nwk = (qwk - pwk) * static_cast<float>(i + 1) / static_cast<float>(kSubframes) + pwk;
        q[i] = static_cast<float>(bb * (std::pow(10.0, static_cast<double>(nwk / aa)) - 1.0));
    }
    prev_rms = q[kSubframes - 1];
    return q;
}

// nec_comb_filt
void comb_filter(const float *pulses, uint32_t mode, int integer_lag, float *out) {
    if (integer_lag == 0) {
        for (int n = 0; n < kSubLen; ++n) out[n] = pulses[n];
        return;
    }
    for (int n = 0; n < kSubLen; ++n) {
        float d = n - integer_lag >= 0 ? out[n - integer_lag] : 0.0f;
        d = pulses[n] + t::kCombGain[mode] * d;
        out[n] = d;
    }
}

// Output conversion of the reference (AudioWriteData): round half up, clip to 16 bits.
int16_t to_pcm(float x) {
    if (std::isnan(x)) return 0;
    const double v = static_cast<double>(x) + 32768.5;
    if (v < 0.0) return -32768;
    if (v >= 65536.0) return 32767;
    return static_cast<int16_t>(static_cast<long>(v) - 32768);
}

}  // namespace detail

using namespace detail;

bool unpack_nb_frame(const uint8_t *frame, std::size_t bytes, NbFrame &out) {
    if (frame == nullptr || bytes < kNbFrameBytes) return false;
    std::size_t pos = 0;
    auto get = [&](int bits) {
        uint32_t v = 0;
        for (int i = 0; i < bits; ++i, ++pos) v = (v << 1) | ((frame[pos >> 3] >> (7 - (pos & 7))) & 1u);
        return v;
    };
    NbFrame f;
    for (int i = 0; i < 5; ++i) f.lsp[i] = get(t::kLspBits[i]);
    f.signal_mode = get(t::kModeBits);
    f.rms = get(t::kRmsBits);
    for (auto &sf : f.sub) {
        sf.lag = get(t::kLagBits);
        sf.pulse_pos = get(t::kPulsePosBits);
        sf.pulse_sign = get(t::kPulses);
        sf.gain = get(t::kGainBits);
    }
    out = f;
    return true;
}

void pack_nb_frame(const NbFrame &f, uint8_t *frame) {
    for (std::size_t i = 0; i < kNbFrameBytes; ++i) frame[i] = 0;
    std::size_t pos = 0;
    auto put = [&](uint32_t v, int bits) {
        for (int i = bits - 1; i >= 0; --i, ++pos)
            if ((v >> i) & 1u) frame[pos >> 3] = static_cast<uint8_t>(frame[pos >> 3] | (0x80u >> (pos & 7)));
    };
    for (int i = 0; i < 5; ++i) put(f.lsp[i], t::kLspBits[i]);
    put(f.signal_mode, t::kModeBits);
    put(f.rms, t::kRmsBits);
    for (const auto &sf : f.sub) {
        put(sf.lag, t::kLagBits);
        put(sf.pulse_pos, t::kPulsePosBits);
        put(sf.pulse_sign, t::kPulses);
        put(sf.gain, t::kGainBits);
    }
}

NbDecoder::NbDecoder(bool postfilter) : postfilter_(postfilter) { reset(); }

void NbDecoder::reset() {
    for (int i = 0; i < kOrder; ++i) prev_lsp_[i] = static_cast<float>(i + 1) / static_cast<float>(kOrder + 1);
    syn_mem_.fill(0.0f);
    past_exc_.fill(0.0f);
    prev_rms_ = 0.0f;
    pf_fir_mem_.fill(0.0f);
    pf_iir_mem_.fill(0.0f);
    pf_tilt_mem_ = 0.0f;
    pf_agc_ = 0.0f;
    pf_prev_tilt_ = 0.0f;
    last_lag_ = t::kLagNone;
    lost_ = 0;
}

bool NbDecoder::decode(const uint8_t *frame, std::size_t bytes, int16_t *pcm320) {
    NbFrame f;
    if (!unpack_nb_frame(frame, bytes, f)) {
        conceal(pcm320);
        return false;
    }
    decode(f, pcm320);
    return true;
}

void NbDecoder::decode(const NbFrame &frame_in, int16_t *pcm320) {
    // fields wider than their bit widths (an NbFrame not made by unpack_nb_frame) are cut to them
    NbFrame f = frame_in;
    for (int i = 0; i < 5; ++i) f.lsp[i] &= (1u << t::kLspBits[i]) - 1;
    f.signal_mode &= (1u << t::kModeBits) - 1;
    f.rms &= (1u << t::kRmsBits) - 1;
    for (auto &sf : f.sub) {
        sf.lag &= (1u << t::kLagBits) - 1;
        sf.pulse_pos &= (1u << t::kPulsePosBits) - 1;
        sf.pulse_sign &= (1u << t::kPulses) - 1;
        sf.gain &= (1u << t::kGainBits) - 1;
    }

    // LPC (nb_abs_lpc_decode)
    std::array<float, kOrder> lsp{};
    decode_lsp(f.lsp, prev_lsp_.data(), lsp.data());
    LpcSet lpc{};
    interpolate_lpc(prev_lsp_.data(), lsp.data(), lpc);
    prev_lsp_ = lsp;

    // excitation (nec_abs_excitation_generation), all subframes
    std::array<float, kSubframes> qxnorm = decode_rms(f.signal_mode, f.rms, prev_rms_);
    std::array<std::array<float, kSubLen>, kSubframes> excitation{};
    for (int s = 0; s < kSubframes; ++s) {
        qxnorm[s] = qxnorm[s] * static_cast<float>(std::sqrt(static_cast<double>(static_cast<float>(kSubLen))));
        subframe_excitation(f.sub[s], f.signal_mode, lpc[s].data(), qxnorm[s], excitation[s].data());
    }

    // synthesis and post-processing
    float out[kNbFrameSamples];
    for (int s = 0; s < kSubframes; ++s) {
        std::array<float, kOrder> syn{};
        for (int j = 0; j < kOrder; ++j) syn[j] = -lpc[s][j];
        synthesize(excitation[s].data(), syn.data(), lpc[s].data(), out + s * kSubLen);
    }
    for (int i = 0; i < kNbFrameSamples; ++i) pcm320[i] = to_pcm(out[i]);

    last_lag_ = f.sub[kSubframes - 1].lag;
    lost_ = 0;
}

// One subframe of nec_abs_excitation_generation (nec_dec_acb, nec_dec_mp, nec_dec_gain, nec_pitch_enhancement).
void NbDecoder::subframe_excitation(const NbFrame::Subframe &sf, uint32_t mode, const float *lpc, float qxnorm,
                                    float *excitation) {
    // adaptive codebook vector
    std::array<float, kPast + kSubLen> mem{};
    std::copy(past_exc_.begin(), past_exc_.end(), mem.begin());
    std::array<float, kSubLen> zero{};
    std::array<float, kSubLen> ac{};
    const int integer_lag = acb_generate(sf.lag, zero.data(), ac.data(), mem.data(), false);

    // multi-pulse vector: the position index holds the pulses' channel offsets from the last pulse (low bits) to the
    // first, the sign index one bit per pulse the same way (1: negative)
    const auto &layout = t::kPulseLayout;
    std::array<float, kSubLen> pulses{};
    {
        std::array<int, t::kPulses> location{};
        std::array<float, t::kPulses> sign{};
        uint32_t sgn = sf.pulse_sign;
        int k = 0;
        for (int i = t::kPulses - 1; i >= 0; --i) {
            uint32_t loc = 0;
            for (int j = 0; j < layout.bits[i]; ++j, ++k) loc |= ((sf.pulse_pos >> k) & 0x1u) << j;
            sign[i] = 1.0f;
            if ((sgn & 0x1u) == 1) sign[i] = -1.0f;
            sgn >>= 1;
            location[i] = layout.positions[i][loc];
        }
        for (int i = 0; i < t::kPulses; ++i) pulses[location[i]] = sign[i];
    }
    // nec_comb_filt: the pulses repeated at the integer lag with the signal mode's gain
    std::array<float, kSubLen> mp{};
    comb_filter(pulses.data(), mode, integer_lag, mp.data());

    // gains: the codebook's normalised gains scaled by the subframe RMS times the prediction gain of the LPC filter
    std::array<float, kOrder> par{};
    lpc_to_reflection(lpc, par.data());
    float parpar0 = 1.0f;
    for (int i = 0; i < kOrder; ++i) parpar0 *= (1 - par[i] * par[i]);
    parpar0 = (parpar0 > 0.0) ? static_cast<float>(std::sqrt(static_cast<double>(parpar0))) : 0.0f;
    const float renorm = qxnorm * parpar0;
    float vnorm1 = 0.0f;
    float vnorm2 = 0.0f;
    for (int i = 0; i < kSubLen; ++i) {
        vnorm1 += ac[i] * ac[i];
        vnorm2 += mp[i] * mp[i];
    }
    const float ivnorm1 = vnorm1 == 0.0 ? 0.0f : static_cast<float>(1.0 / std::sqrt(static_cast<double>(vnorm1)));
    const float ivnorm2 = vnorm2 == 0.0 ? 0.0f : static_cast<float>(1.0 / std::sqrt(static_cast<double>(vnorm2)));
    const auto &gcb = t::kGains[mode];
    const float g_ac = gcb[2 * sf.gain + 0] * renorm * ivnorm1;
    const float g_ec = gcb[2 * sf.gain + 1] * renorm * ivnorm2;

    std::array<float, kSubLen> core{};
    for (int i = 0; i < kSubLen; ++i) core[i] = g_ac * ac[i] + g_ec * mp[i];

    // nec_pitch_enhancement (post-processing only): adds the excitation one lag back, weighted by its correlation
    if (postfilter_ && sf.lag != t::kLagNone && mode != 0) {
        std::array<float, kPast + kSubLen> pmem{};
        std::copy(past_exc_.begin(), past_exc_.end(), pmem.begin());
        std::array<float, kSubLen> enh{};
        acb_generate(sf.lag, core.data(), enh.data(), pmem.data(), true);
        float acc = 0.0f;
        float cc = 0.0f;
        for (int i = 0; i < kSubLen; ++i) {
            acc += enh[i] * enh[i];
            cc += core[i] * enh[i];
        }
        float gain_pf = acc != 0.0 ? cc / acc : 0.0f;
        if (gain_pf > 1.0) gain_pf = 1.0f;
        if (gain_pf < 0.0) gain_pf = 0.0f;
        gain_pf = static_cast<float>(0.4 * gain_pf);
        const float gain_norm = static_cast<float>(1.0 / (1.0 + gain_pf));
        for (int i = 0; i < kSubLen; ++i) excitation[i] = gain_norm * (core[i] + gain_pf * enh[i]);
    } else {
        for (int i = 0; i < kSubLen; ++i) excitation[i] = core[i];
    }

    // the adaptive codebook memory takes the excitation before pitch enhancement
    push_past_excitation(core.data());
}

void NbDecoder::push_past_excitation(const float *core) {
    for (int i = 0; i < kPast - kSubLen; ++i) past_exc_[i] = past_exc_[i + kSubLen];
    for (int i = 0; i < kSubLen; ++i) past_exc_[kPast - kSubLen + i] = core[i];
}

// celp_lpc_synthesis_filter (1 / A(z) with syn_lpc = -lpc), then the postfilter or a copy.
void NbDecoder::synthesize(const float *excitation, const float *syn_lpc, const float *lpc, float *out) {
    float syn[kSubLen];
    for (int n = 0; n < kSubLen; ++n) {
        float y = excitation[n];
        for (int i = 0; i < kOrder; ++i) y += syn_lpc[i] * syn_mem_[i];
        for (int i = kOrder - 1; i > 0; --i) syn_mem_[i] = syn_mem_[i - 1];
        syn_mem_[0] = y;
        syn[n] = y;
    }
    if (postfilter_) {
        postfilter(syn, out, lpc);
    } else {
        for (int n = 0; n < kSubLen; ++n) out[n] = syn[n];
    }
}

// att_abs_postprocessing: short-term postfilter A(z / 0.55) / A(z / 0.70), spectral tilt compensation and gain
// control.
void NbDecoder::postfilter(const float *in, float *out, const float *lpc) {
    const float alpha = 0.55f;
    const float beta = 0.70f;
    const float mu = 0.25f;
    constexpr double agc = 0.95;

    // bwx: coefficients weighted by gamma^(i+1), behind a leading 1
    float ax[kOrder + 1];
    float bx[kOrder + 1];
    float s = alpha;
    for (int i = 0; i < kOrder; ++i) {
        ax[i + 1] = lpc[i] * s;
        s = s * alpha;
    }
    ax[0] = 1.0f;
    s = beta;
    for (int i = 0; i < kOrder; ++i) {
        bx[i + 1] = lpc[i] * s;
        s = s * beta;
    }
    bx[0] = 1.0f;

    // firfilt
    for (int n = 0; n < kSubLen; ++n) {
        const float temp = in[n];
        float o = ax[0] * in[n];
        for (int j = kOrder; j > 1; --j) {
            o += ax[j] * pf_fir_mem_[j - 1];
            pf_fir_mem_[j - 1] = pf_fir_mem_[j - 2];
        }
        o += ax[1] * pf_fir_mem_[0];
        pf_fir_mem_[0] = temp;
        out[n] = o;
    }
    // iirfilt, in place
    for (int n = 0; n < kSubLen; ++n) {
        float o = bx[0] * out[n];
        for (int j = kOrder; j > 1; --j) {
            o -= bx[j] * pf_iir_mem_[j - 1];
            pf_iir_mem_[j - 1] = pf_iir_mem_[j - 2];
        }
        o -= bx[1] * pf_iir_mem_[0];
        pf_iir_mem_[0] = o;
        out[n] = o;
    }

    // spectral tilt compensation
    float c0 = 0.0f;
    for (int i = 0; i < kSubLen; ++i) c0 += in[i] * in[i];
    float c1 = 0.0f;
    for (int i = 1; i < kSubLen; ++i) c1 += in[i - 1] * in[i];
    float rc0 = c0 == 0.0 ? 0.0f : c1 / c0;
    rc0 = static_cast<float>(0.75 * pf_prev_tilt_ + 0.25 * rc0);
    pf_prev_tilt_ = rc0;
    const float rx = mu * rc0;

    float ein = static_cast<float>(0.0001);
    float eout = static_cast<float>(0.0001);
    for (int i = 0; i < kSubLen; ++i) {
        ein += in[i] * in[i];
        const float xtmp = out[i];
        out[i] = out[i] - rx * pf_tilt_mem_;
        pf_tilt_mem_ = xtmp;
        eout += out[i] * out[i];
    }
    const float scale = eout > 1. ? static_cast<float>(std::sqrt(static_cast<double>(ein / eout))) : 1.0f;

    // amplitude correction
    for (int i = 0; i < kSubLen; ++i) {
        pf_agc_ = static_cast<float>(agc * pf_agc_ + (1. - agc) * scale);
        out[i] = out[i] * pf_agc_;
    }
}

void NbDecoder::conceal(int16_t *pcm320) {
    ++lost_;
    // the last frame's LSPs for every subframe
    std::array<float, kOrder> lpc{};
    lsp_to_lpc(prev_lsp_.data(), lpc.data());
    std::array<float, kOrder> syn{};
    for (int j = 0; j < kOrder; ++j) syn[j] = -lpc[j];

    float out[kNbFrameSamples];
    for (int s = 0; s < kSubframes; ++s) {
        std::array<float, kSubLen> excitation{};
        if (lost_ <= kConcealFrames && last_lag_ != t::kLagNone) {
            std::array<float, kPast + kSubLen> mem{};
            std::copy(past_exc_.begin(), past_exc_.end(), mem.begin());
            std::array<float, kSubLen> zero{};
            std::array<float, kSubLen> ac{};
            acb_generate(last_lag_, zero.data(), ac.data(), mem.data(), false);
            for (int i = 0; i < kSubLen; ++i) excitation[i] = kConcealFade * ac[i];
        }
        push_past_excitation(excitation.data());
        synthesize(excitation.data(), syn.data(), lpc.data(), out + s * kSubLen);
    }
    for (int i = 0; i < kNbFrameSamples; ++i) pcm320[i] = to_pcm(out[i]);
}

float NbDecoder::state_peak() const {
    float peak = 0.0f;
    auto take = [&](float v) {
        if (std::isnan(v)) peak = std::numeric_limits<float>::infinity();
        else peak = std::max(peak, std::fabs(v));
    };
    take(prev_rms_);
    for (float v : prev_lsp_) take(v);
    for (float v : syn_mem_) take(v);
    for (float v : past_exc_) take(v);
    for (float v : pf_fir_mem_) take(v);
    for (float v : pf_iir_mem_) take(v);
    take(pf_tilt_mem_);
    take(pf_agc_);
    take(pf_prev_tilt_);
    return peak;
}

}  // namespace celp
