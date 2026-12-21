/*
 * UCMR: C++ port of the MPEG-4 Audio (ISO/IEC 14496-3) reference software's CELP narrowband multi-pulse excitation
 * (MPE) encoder (reference software v1refsoft990809, src_lpc_enc and the parts of src_lpc it uses), for UCMR.
 *
 * The reference modules this file is derived from carry the notices below, quoted as they stand. They must be
 * included in all copies or derivative works.
 *
 * --- celp_encoder.c (frame flow, input buffer, LPC analysis windows), phi_prep.c (DC notch), phi_lpc.c (LPC
 * analysis with lag window, autocorrelation, Levinson-Durbin recursion, perceptual weighting coefficients):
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
 *   nb_celp_enc.c (LPC quantisation and excitation analysis frame): originally developed by Ron Burns (Hughes
 *     Electronics) and edited by Naoya Tanaka (Matsushita Communication Industrial Co., Ltd.) and Toshiyuki Nomura
 *     (NEC Corporation); Copyright (c)1996.
 *   nec_abs_exc_analysis.c, nec_mode_decision.c, nec_qrms_enc.c, nec_exc_acb_enc.c, nec_exc_mp_enc.c,
 *     nec_exc_gain_enc.c (excitation analysis, mode decision and open-loop pitch, RMS, adaptive codebook, multi-pulse
 *     and gain searches): originally developed by Toshiyuki Nomura (NEC Corporation); Copyright (c)1996.
 *   nec_exc_module.c (nec_syn_filt, nec_pw_filt, nec_zero_filt, nec_pw_imprs, nec_mk_target): originally developed
 *     by Toshiyuki Nomura (NEC Corporation); Copyright (c)1996.
 *   pan_lspqtz2_dd.c (two-stage split LSP vector quantiser with delayed decision): originally developed by Naoya
 *     Tanaka (Matsushita Communication Industrial Co., Ltd.); Copyright (c)1996.
 *   att_pc2lsf.c (predictor coefficients to line spectral frequencies): originally developed by P. Kabal (McGill
 *     University) and Peter Kroon (Bell Laboratories, Lucent Technologies); Copyright (c) 1996.
 *   phi_lsfr.c (FNevChebP): originally developed by Peter Kroon (Bell Laboratories, Lucent Technologies) and P. Kabal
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

// Encoder of the MPEG-4 CELP narrowband multi-pulse base layer, MPE_Configuration 0 (celp_nb.h): the reference
// encoder's analysis for 8 kHz, 3850 bit/s, no enhancement or bandwidth-scalable layers, fine rate control off. Like
// the decoder it keeps the reference's order and precision (float where it uses float, double where its expressions
// are double); build without floating-point contraction (-ffp-contract=off). The quantised LSPs, the RMS values, the
// adaptive codebook vectors and the gains are computed by the decoder's own code (celp_nb_common.h), so the encoder's
// local decoder state follows the decoder's.
#include "celp_nb.h"

#include "celp_nb_common.h"
#include "celp_nb_tables.h"

#include <algorithm>
#include <cmath>

namespace celp {
namespace {

namespace t = tables;
namespace d = detail;

constexpr int kOrd = t::kLpcOrder;
constexpr int kNsf = t::kSubframes;
constexpr int kSub = t::kSubframeSamples;
constexpr int kFrame = t::kFrameSamples;
constexpr int kPulses = t::kPulses;
constexpr int kWin = 200;                   // LPC analysis window: 80 look-back + 80 + 40 look-ahead
constexpr double kNecPi = 3.141592654;      // NEC_PI (analysis window)
constexpr double kAttPi = 3.1415927;        // PI of att_pc2lsf.c
constexpr float kGammaNum = 0.9f;           // PAN_GAM_MA: weighting filter numerator A(z / 0.9)
constexpr float kGammaDen = 0.5f;           // PAN_GAM_AR: weighting filter denominator A(z / 0.5)
constexpr int kPitchMin = 17;               // NEC_PITCH_MIN
constexpr int kLagSearch = 16;              // NEC_LAG_IDX_RNG: adaptive codebook indices searched around open loop
constexpr int kLagIndexLast = 254;          // last lag index with a lag (255: none)
constexpr int kLspCands = 2;                // PAN_N_DC_LSP_CELP: delayed-decision candidates of the LSP quantiser
constexpr int kPrune = 32;                  // NEC_NUM_PRUNING: candidates kept in the pulse position search
constexpr int kGainCands = 4;               // NEC_NUM_CAND: pulse/sign candidates for the gain search
constexpr int kSignCombs = 4;               // NEC_NUM_COMB: position candidates tried with all signs

using Vec = std::array<float, kSub>;
using Coefs = std::array<float, kOrd>;

// int_to_indx of nec_mode_decision.c: the adaptive codebook index of an integer lag 17..144 (the index whose lag has
// this integer part and fraction 0).
uint32_t lag_index(int lag) {
    for (uint32_t i = 0; i <= static_cast<uint32_t>(kLagIndexLast); ++i)
        if (t::kLags[i].integer == lag && t::kLags[i].fraction == 0) return i;
    return static_cast<uint32_t>(kLagIndexLast);
}

// celp_preprocessing: DC notch y[n] = x[n] - x[n-1] + 0.99 y[n-1].
void dc_notch(const int16_t *in, float *out, float &prev_x, float &prev_y) {
    const float mult = 0.990000000f;
    for (int n = 0; n < kFrame; ++n) {
        const float x = static_cast<float>(in[n]);
        out[n] = x - prev_x + (prev_y * mult);
        prev_y = out[n];
        prev_x = x;
    }
    if (std::fabs(static_cast<double>(prev_y)) < 1e-17) prev_y = 0.0f;
}

// PHI_LevinsonDurbin: predictor a (s[n] ~ sum a[i] s[n-1-i]) of the autocorrelation; on an unstable stage the
// remaining coefficients are 0 (the reference leaves them unset).
void levinson(const double *acf, double *apar) {
    double tmp[kOrd] = {};
    for (int i = 0; i < kOrd; ++i) apar[i] = 0.0;
    double e = acf[0];
    if (!(e > 0.0)) return;
    for (int i = 0; i < kOrd; ++i) {
        double tmp1 = 0.0;
        for (int j = 0; j < i; ++j) tmp1 += tmp[j] * acf[i - j];
        const double rfc = (acf[i + 1] - tmp1) / e;
        if (std::fabs(rfc) >= 1.0) return;
        apar[i] = rfc;
        for (int j = 0; j < i; ++j) apar[j] = tmp[j] - rfc * tmp[i - j - 1];
        e *= (1.0 - rfc * rfc);
        for (int j = 0; j <= i; ++j) tmp[j] = apar[j];
    }
}

// PHI_lpc_analysis_lag: windowing, autocorrelation, lag window and Levinson-Durbin, in double; no bandwidth
// expansion.
void lpc_analysis(const float *x, const float *window, float *ap) {
    double block[kWin];
    for (int k = 0; k < kWin; ++k) block[k] = static_cast<double>(x[k]) * static_cast<double>(window[k]);
    double acf[kOrd + 1];
    for (int i = 0; i <= kOrd; ++i) {
        double sum = 0.0;
        for (int l = 0; l < kWin - i; ++l) sum += block[l] * block[l + i];
        acf[i] = sum;
    }
    for (int k = 0; k <= kOrd; ++k) acf[k] *= static_cast<double>(t::kLpcLagWindow[k]);
    double apar[kOrd];
    levinson(acf, apar);
    for (int k = 0; k < kOrd; ++k) ap[k] = static_cast<float>(apar[k]);
}

// FNevChebP: the Chebyshev series sum c[i] T_i(x), i < n.
float cheb_eval(float x, const float *c, int n) {
    float b0 = 0.0f;
    float b1 = 0.0f;
    float b2 = 0.0f;
    for (int i = n - 1; i >= 0; --i) {
        b2 = b1;
        b1 = b0;
        b0 = 2.0f * x * b1 - b2 + c[i];
    }
    return 0.5f * (b0 - b2 + c[0]);
}

// pc2lsf (even order): the line spectral frequencies (radians, ascending) of the prediction error filter
// pc[0] + pc[1] z^-1 + ... (pc[0] = 1), as the interlaced roots of its symmetric and antisymmetric polynomials,
// found by a sign-change scan in cos(w), 4 bisections and a linear interpolation. Frequencies not found stay 0, as in
// the reference (whose output array is cleared by the caller).
void pc_to_lsf(const float *pc, float *lsf) {
    static_assert(kOrd % 2 == 0);
    constexpr int na = kOrd / 2 + 1;
    constexpr int nb = kOrd / 2 + 1;
    float fa[na];
    float fb[nb];
    float ta[na];
    float tb[nb];
    fa[0] = 1.0f;
    for (int i = 1, j = kOrd; i < na; ++i, --j) fa[i] = pc[i] + pc[j];
    fb[0] = 1.0f;
    for (int i = 1, j = kOrd; i < nb; ++i, --j) fb[i] = pc[i] - pc[j];
    for (int i = 1; i < na; ++i) {
        fa[i] = fa[i] - fa[i - 1];
        fb[i] = fb[i] + fb[i - 1];
    }
    ta[0] = fa[na - 1];
    for (int i = 1, j = na - 2; i < na; ++i, --j) ta[i] = static_cast<float>(2.0 * fa[j]);
    tb[0] = fb[nb - 1];
    for (int i = 1, j = nb - 2; i < nb; ++i, --j) tb[i] = static_cast<float>(2.0 * fb[j]);

    constexpr int kBisections = 4;
    constexpr double dw = 0.01 * kAttPi;
    const float ss = static_cast<float>(std::sin(dw));
    const float aa = static_cast<float>(4.0 - 4.0 * std::cos(dw) - ss);
    for (int i = 0; i < kOrd; ++i) lsf[i] = 0.0f;
    int nf = 0;
    const float *tp = ta;
    int n = na;
    float xroot = 2.0f;
    float xlow = 1.0f;
    float ylow = cheb_eval(xlow, tp, n);
    while (xlow > -1.0 && nf < kOrd) {
        float xhigh = xlow;
        float yhigh = ylow;
        float dx = aa * xhigh * xhigh + ss;
        xlow = xhigh - dx;
        if (xlow < -1.0) xlow = -1.0f;
        ylow = cheb_eval(xlow, tp, n);
        if (ylow * yhigh <= 0.0) {
            dx = xhigh - xlow;
            float xmid = 0.0f;
            for (int i = 1; i <= kBisections; ++i) {
                dx = static_cast<float>(0.5 * dx);
                xmid = xlow + dx;
                const float ymid = cheb_eval(xmid, tp, n);
                if (ylow * ymid <= 0.0) {
                    yhigh = ymid;
                    xhigh = xmid;
                } else {
                    ylow = ymid;
                    xlow = xmid;
                }
            }
            if (yhigh != ylow)
                xmid = xlow + dx * ylow / (ylow - yhigh);
            else
                xmid = xlow + dx;
            lsf[nf] = static_cast<float>(std::acos(static_cast<double>(xmid)));
            ++nf;
            if (xmid >= xroot) xmid = xlow - dx;
            xroot = xmid;
            if (tp == ta) {
                tp = tb;
                n = nb;
            } else {
                tp = ta;
                n = na;
            }
            xlow = xmid;
            ylow = cheb_eval(xlow, tp, n);
        }
    }
}

// pan_v_qtz_w_dd: the `nd` codebook vectors nearest to `in` (weighted squared distance), best first.
void vq_candidates(const float *in, int *code, int cnum, const float *tbl, int dim, const float *wt) {
    float dmin[kLspCands];
    for (int i = 0; i < kLspCands; ++i) {
        dmin[i] = 1e9f;
        code[i] = 0;
    }
    for (int i = 0; i < cnum; ++i) {
        float dist = 0.0f;
        for (int j = 0; j < dim; ++j) dist += (in[j] - tbl[dim * i + j]) * (in[j] - tbl[dim * i + j]) * wt[j];
        for (int j = 0; j < kLspCands; ++j) {
            if (dist < dmin[j]) {
                for (int k = kLspCands - 1; k > j; --k) {
                    dmin[k] = dmin[k - 1];
                    code[k] = code[k - 1];
                }
                dmin[j] = dist;
                code[j] = i;
                break;
            }
        }
    }
}

// pan_d_qtz_w / pan_rd_qtz2_w: the signed second-stage vector nearest to the residual c (index + cnum: negated).
uint32_t vq_signed(const float *c, int cnum, const float *tbl, int dim, const float *wt) {
    uint32_t code = 0;
    float dmin = 1e9f;
    for (int i = 0; i < cnum; ++i) {
        float dist = 0.0f;
        for (int j = 0; j < dim; ++j) dist += (tbl[i * dim + j] - c[j]) * (tbl[i * dim + j] - c[j]) * wt[j];
        if (dist < dmin) {
            dmin = dist;
            code = static_cast<uint32_t>(i);
        }
        dist = 0.0f;
        for (int j = 0; j < dim; ++j) dist += (-tbl[i * dim + j] - c[j]) * (-tbl[i * dim + j] - c[j]) * wt[j];
        if (dist < dmin) {
            dmin = dist;
            code = static_cast<uint32_t>(cnum + i);
        }
    }
    return code;
}

// A second-stage codevector (negated for index >= cnum).
float stage2(const float *tbl, uint32_t code, int cnum, int dim, int i) {
    const uint32_t n = static_cast<uint32_t>(cnum);
    return code < n ? tbl[code * static_cast<uint32_t>(dim) + static_cast<uint32_t>(i)]
                    : -tbl[(code - n) * static_cast<uint32_t>(dim) + static_cast<uint32_t>(i)];
}

// nb_abs_lpc_quantizer and pan_lspqtz2_dd: LSPs of the predictor ap (the frame's last analysis), weighted by the
// inverse distances to their neighbours, quantised with the two-stage split VQ: the 2 best first-stage vectors of
// each half are tried with the plain and the predictive second stage, and the mode with the smaller total weighted
// error is sent (idx[4] = 1: predictive).
void quantize_lsp(const float *ap, const float *prev_q, std::array<uint32_t, 5> &idx) {
    float pc[kOrd + 1];
    pc[0] = 1.0f;
    for (int i = 0; i < kOrd; ++i) pc[i + 1] = -ap[i];
    float lsp[kOrd];
    pc_to_lsf(pc, lsp);
    for (int i = 0; i < kOrd; ++i) lsp[i] = static_cast<float>(lsp[i] / d::kPi);

    const float min_gap = t::kLspMinGap;
    const float p = t::kLspPredFactor;
    float dl[kOrd + 1];
    dl[0] = lsp[0];
    for (int i = 1; i < kOrd; ++i) dl[i] = lsp[i] - lsp[i - 1];
    dl[kOrd] = static_cast<float>(1. - lsp[kOrd - 1]);
    for (int i = 0; i <= kOrd; ++i)
        if (dl[i] < min_gap) dl[i] = min_gap;
    for (int i = 0; i <= kOrd; ++i) dl[i] = static_cast<float>(1. / dl[i]);
    float w[kOrd];
    for (int i = 0; i < kOrd; ++i) w[i] = dl[i] + dl[i + 1];

    constexpr int dim0 = t::kLspSplitDim[0];
    constexpr int dim1 = t::kLspSplitDim[1];
    constexpr int n1_0 = t::kLspStage1Size[0];
    constexpr int n2_0 = t::kLspStage2Size[0];
    constexpr int n2_1 = t::kLspStage2Size[1];
    const float *tbl1_lo = t::kLspStage1.data();
    const float *tbl1_hi = t::kLspStage1.data() + dim0 * n1_0;
    const float *d_lo = t::kLspStage2.data();
    const float *d_hi = t::kLspStage2.data() + dim0 * n2_0;
    const float *rd_lo = t::kLspStage2Pred.data();
    const float *rd_hi = t::kLspStage2Pred.data() + dim0 * n2_0;

    // first stage: the 2 best vectors of each half
    int cand_lo[kLspCands];
    int cand_hi[kLspCands];
    vq_candidates(lsp, cand_lo, t::kLspStage1Size[0], tbl1_lo, dim0, w);
    vq_candidates(lsp + dim0, cand_hi, t::kLspStage1Size[1], tbl1_hi, dim1, w + dim0);

    float out_v[kLspCands][kOrd];
    float qv_d[kLspCands][kOrd];
    float qv_rd[kLspCands][kOrd];
    uint32_t d_idx[kLspCands][2];
    uint32_t rd_idx[kLspCands][2];
    for (int j = 0; j < kLspCands; ++j) {
        for (int i = 0; i < dim0; ++i) out_v[j][i] = tbl1_lo[dim0 * cand_lo[j] + i];
        for (int i = 0; i < dim1; ++i) out_v[j][dim0 + i] = tbl1_hi[dim1 * cand_hi[j] + i];

        // second stage without prediction
        float c[kOrd];
        for (int i = 0; i < kOrd; ++i) c[i] = lsp[i] - out_v[j][i];
        d_idx[j][0] = vq_signed(c, n2_0, d_lo, dim0, w);
        d_idx[j][1] = vq_signed(c + dim0, n2_1, d_hi, dim1, w + dim0);
        for (int i = 0; i < dim0; ++i) qv_d[j][i] = out_v[j][i] + stage2(d_lo, d_idx[j][0], n2_0, dim0, i);
        for (int i = 0; i < dim1; ++i)
            qv_d[j][dim0 + i] = out_v[j][dim0 + i] + stage2(d_hi, d_idx[j][1], n2_1, dim1, i);

        // second stage with prediction from the previous frame
        for (int i = 0; i < kOrd; ++i)
            c[i] = static_cast<float>(lsp[i] - (p * prev_q[i] + (1. - p) * out_v[j][i]));
        rd_idx[j][0] = vq_signed(c, n2_0, rd_lo, dim0, w);
        rd_idx[j][1] = vq_signed(c + dim0, n2_1, rd_hi, dim1, w + dim0);
        for (int i = 0; i < dim0; ++i)
            qv_rd[j][i] = static_cast<float>((p * prev_q[i] + (1. - p) * out_v[j][i])
                                             + stage2(rd_lo, rd_idx[j][0], n2_0, dim0, i));
        for (int i = 0; i < dim1; ++i)
            qv_rd[j][dim0 + i] = static_cast<float>((p * prev_q[dim0 + i] + (1. - p) * out_v[j][dim0 + i])
                                                    + stage2(rd_hi, rd_idx[j][1], n2_1, dim1, i));
    }

    // mode selection: each half picks its best candidate per mode
    auto best = [&](float (*qv)[kOrd], int from, int to, float &dmin) {
        dmin = 1.0e9f;
        int sel = 0;
        for (int j = 0; j < kLspCands; ++j) {
            float dist = 0.0f;
            for (int i = from; i < to; ++i) dist += (lsp[i] - qv[j][i]) * (lsp[i] - qv[j][i]) * w[i];
            if (dist < dmin) {
                dmin = dist;
                sel = j;
            }
        }
        return sel;
    };
    float rd_min1 = 0.0f;
    float rd_min2 = 0.0f;
    float d_min1 = 0.0f;
    float d_min2 = 0.0f;
    const int rd1 = best(qv_rd, 0, dim0, rd_min1);
    const int rd2 = best(qv_rd, dim0, dim0 + dim1, rd_min2);
    const int d1 = best(qv_d, 0, dim0, d_min1);
    const int d2 = best(qv_d, dim0, dim0 + dim1, d_min2);
    if ((rd_min1 + rd_min2) < (d_min1 + d_min2)) {
        idx = {static_cast<uint32_t>(cand_lo[rd1]), static_cast<uint32_t>(cand_hi[rd2]), rd_idx[rd1][0],
               rd_idx[rd2][1], 1};
    } else {
        idx = {static_cast<uint32_t>(cand_lo[d1]), static_cast<uint32_t>(cand_hi[d2]), d_idx[d1][0], d_idx[d2][1],
               0};
    }
}

// celp_weighting_module: a[k] * gamma^(k+1) for the numerator and the denominator, negated to the sign the excitation
// analysis uses (A(z) = 1 + sum c[k] z^-(k+1)).
void weighting(const float *ap, float *wnum, float *wden) {
    float dg = kGammaDen;
    float ng = kGammaNum;
    for (int k = 0; k < kOrd; ++k) {
        wden[k] = ap[k] * dg;
        wnum[k] = ap[k] * ng;
        dg *= kGammaDen;
        ng *= kGammaNum;
    }
    for (int k = 0; k < kOrd; ++k) {
        wden[k] = -wden[k];
        wnum[k] = -wnum[k];
    }
}

// nec_syn_filt: 1 / A(z), A(z) = 1 + sum a[i] z^-(i+1), memory pm (most recent first).
void syn_filt(const float *di, const float *a, float *pm, float *xr) {
    for (int j = 0; j < kSub; ++j) {
        float s = 0.0f;
        for (int i = 0; i < kOrd; ++i) s = s - a[i] * pm[i];
        xr[j] = di[j] + s;
        for (int i = kOrd - 1; i > 0; --i) pm[i] = pm[i - 1];
        pm[0] = xr[j];
    }
}

// nec_pw_filt: the weighting filter (1 + sum gn z^-k) / (1 + sum gd z^-k); pm1: past inputs, pm2: past outputs.
void pw_filt(float *y, const float *x, const float *gd, const float *gn, float *pm1, float *pm2) {
    for (int j = 0; j < kSub; ++j) {
        float s = x[j];
        for (int i = 0; i < kOrd; ++i) s = s + gn[i] * pm1[i];
        float s2 = s;
        for (int i = 0; i < kOrd; ++i) s2 = s2 - gd[i] * pm2[i];
        y[j] = s2;
        for (int i = kOrd - 1; i > 0; --i) {
            pm1[i] = pm1[i - 1];
            pm2[i] = pm2[i - 1];
        }
        pm1[0] = x[j];
        pm2[0] = y[j];
    }
}

// nec_zero_filt: weighted synthesis from zero state.
void zero_filt(const float *x, float *y, const float *a, const float *gd, const float *gn) {
    float syn[kSub];
    Coefs z1{};
    Coefs z2{};
    syn_filt(x, a, z1.data(), syn);
    z1.fill(0.0f);
    pw_filt(y, syn, gd, gn, z1.data(), z2.data());
}

// nec_lpc2par product: the LPC filter's normalised prediction gain sqrt(prod(1 - k_i^2)).
float prediction_gain(const float *a) {
    float par[kOrd];
    d::lpc_to_reflection(a, par);
    float g = 1.0f;
    for (int i = 0; i < kOrd; ++i) g *= (1 - par[i] * par[i]);
    return (g > 0.0) ? static_cast<float>(std::sqrt(static_cast<double>(g))) : 0.0f;
}

float inv_norm(const float *v) {
    float e = 0.0f;
    for (int i = 0; i < kSub; ++i) e += v[i] * v[i];
    return e == 0.0 ? 0.0f : static_cast<float>(1.0 / std::sqrt(static_cast<double>(e)));
}

// nec_enc_rms: the RMS index whose mu-law interpolation from the previous frame's last value fits the 4 subframe
// RMS values best.
uint32_t quantize_rms(const float *xnorm, uint32_t mode, float prev_rms) {
    const float rms_max = static_cast<float>(mode == 0 ? t::kRmsMaxUnvoiced : t::kRmsMaxVoiced);
    const float mu_law = static_cast<float>(mode == 0 ? t::kMuLawUnvoiced : t::kMuLawVoiced);
    const long size = 1L << t::kRmsBits;
    const float delt = static_cast<float>(1.0 / size);
    const float aa = static_cast<float>(1.0 / std::log10(1.0 + mu_law));
    const float bb = rms_max / mu_law;
    const float pwk = static_cast<float>(aa * std::log10(1.0 + prev_rms / bb));
    float wk[kNsf];
    for (int i = 0; i < kNsf; ++i) wk[i] = static_cast<float>(aa * std::log10(1.0 + xnorm[i] / bb));
    float min_er = 1.0e30f;
    uint32_t idx = 0;
    for (long k = 0; k < size; ++k) {
        const float qwk = delt * static_cast<float>(k + 1);
        float er = 0.0f;
        for (int i = 0; i < kNsf; ++i) {
            const float nwk = (qwk - pwk) * static_cast<float>(i + 1) / static_cast<float>(kNsf) + pwk;
            er += (wk[i] - nwk) * (wk[i] - nwk);
        }
        if (er < min_er) {
            min_er = er;
            idx = static_cast<uint32_t>(k);
        }
    }
    return idx;
}

// Pulse candidates of the multi-pulse search: positions and signs (+-1) of the 3 pulses, best first.
struct PulseCands {
    int loc[kGainCands][kPulses];
    float amp[kGainCands][kPulses];
};

// nec_enc_mp, position and sign search: the target minus the scaled adaptive codebook contribution is matched by 3
// pulses filtered with the weighted synthesis filter and the comb filter. Pulses are searched one after the other
// (the pulse whose best single position fits best first), keeping the 32 best partial combinations; the 4 best
// combinations are then tried with every sign pattern, and the 4 best (combination, signs) go to the gain search.
void mp_search(const float *z, const float *syn_ac, float og_ac, const float *a, const float *gd, const float *gn,
               uint32_t mode, int ipart, float *fai, PulseCands &out) {
    const auto &layout = t::kPulseLayout;
    int num_pos[kPulses];
    for (int i = 0; i < kPulses; ++i) num_pos[i] = 1 << layout.bits[i];

    float zmsa1[kSub];
    for (int i = 0; i < kSub; ++i) zmsa1[i] = z[i] - og_ac * syn_ac[i];
    // nec_pw_imprs and the comb filter: the response of one pulse at position 0
    float hw[kSub];
    {
        float imp[kSub] = {};
        imp[0] = 1.0f;
        float h[kSub];
        zero_filt(imp, h, a, gd, gn);
        d::comb_filter(h, mode, ipart, hw);
    }
    float dest[kSub];
    for (int i = 0; i < kSub; ++i) {
        dest[i] = 0.0f;
        for (int j = i; j < kSub; ++j) dest[i] += zmsa1[j] * hw[j - i];
    }
    // fai[i][j]: correlation of the responses of pulses at i and j (truncated at the subframe end)
    for (int l = 0; l < kSub; ++l) {
        int pi = l;
        int pj = 0;
        float sum = 0.0f;
        for (int j = kSub - 1; j >= l; --j) {
            const int i = j - l;
            sum += hw[pi++] * hw[pj++];
            fai[i * kSub + j] = fai[j * kSub + i] = sum;
        }
    }
    // signs of the backward-filtered target; dest_abs = |dest|, and the position search uses the cross correlations
    // with those signs (doubled): fs(i, j)
    float sgn[kSub];
    float dest_abs[kSub];
    for (int i = 0; i < kSub; ++i) {
        sgn[i] = dest[i] < 0.0 ? -1.0f : 1.0f;
        dest_abs[i] = sgn[i] * dest[i];
    }
    auto fs = [&](int i, int j) {
        return i == j ? fai[i * kSub + i] : static_cast<float>(2.0 * sgn[i] * sgn[j] * fai[i * kSub + j]);
    };

    // search order: pulses by their best single-position match, best first (nec_alg_pre)
    int grp[kPulses];
    {
        float val[kPulses];
        for (int i = 0; i < kPulses; ++i) {
            float max_v = 0.0f;
            for (int j = 0; j < num_pos[i]; ++j) {
                const int k = layout.positions[i][j];
                const float v = (fai[k * kSub + k] == 0.0) ? 0.0f : dest_abs[k] * dest_abs[k] / fai[k * kSub + k];
                if (max_v < v) max_v = v;
            }
            val[i] = max_v;
        }
        for (int i = 0; i < kPulses; ++i) {
            float max_v = -1.0e30f;
            int max_i = -1;
            for (int j = 0; j < kPulses; ++j) {
                if (val[j] > max_v) {
                    max_v = val[j];
                    max_i = j;
                }
            }
            if (max_i >= 0) {
                grp[i] = max_i;
                val[max_i] = -1.0e30f;
            } else {
                grp[i] = i;
            }
        }
    }

    // position search with pruning
    constexpr int kMaxPos = 1 << 5;
    static_assert(kPrune * kMaxPos <= 1024);
    int loc[kPrune][kPulses] = {};
    int loc2[kPrune][kPulses] = {};
    float bf[kPrune] = {};
    float ps[kPrune] = {};
    float bft[kPrune * kMaxPos];
    float pst[kPrune * kMaxPos];
    float score[kPrune * kMaxPos];
    for (int np = 0; np < num_pos[grp[0]]; ++np) {
        const int kn = layout.positions[grp[0]][np];
        loc[np][grp[0]] = kn;
        bf[np] = dest_abs[kn];
        ps[np] = fai[kn * kSub + kn];
    }
    for (int np = num_pos[grp[0]]; np < kPrune; ++np) loc[np][grp[0]] = -1;
    int now_cand = num_pos[grp[0]];
    for (int i = 1; i < kPulses; ++i) {
        const int gi = grp[i];
        const int npos = num_pos[gi];
        for (int np = 0; np < now_cand; ++np) {
            if (loc[np][grp[i - 1]] == -1) {
                for (int mn = 0; mn < npos; ++mn) bft[np * npos + mn] = pst[np * npos + mn] = score[np * npos + mn] = 0.0f;
                continue;
            }
            for (int mn = 0; mn < npos; ++mn) {
                const int kn = layout.positions[gi][mn];
                const float bf0 = bf[np] + dest_abs[kn];
                float ps0 = ps[np] + fai[kn * kSub + kn];
                for (int k = i - 1; k >= 0; --k) ps0 += fs(kn, loc[np][grp[k]]);
                bft[np * npos + mn] = bf0;
                pst[np * npos + mn] = ps0;
                score[np * npos + mn] = (ps0 == 0.0) ? 0.0f : bf0 * bf0 / ps0;
            }
        }
        now_cand = now_cand * npos;
        const int nxt_cand = std::min(now_cand, kPrune);
        for (int np = 0; np < nxt_cand; ++np) {
            float max_s = -1.0e30f;
            int sidx = 0;
            for (int k = 0; k < now_cand; ++k) {
                if (max_s < score[k]) {
                    max_s = score[k];
                    sidx = k;
                }
            }
            score[sidx] = -1.0e30f;
            bf[np] = bft[sidx];
            ps[np] = pst[sidx];
            const int mn = sidx % npos;
            const int np2 = sidx / npos;
            for (int j = 0; j < i; ++j) loc2[np][grp[j]] = loc[np2][grp[j]];
            loc2[np][gi] = layout.positions[gi][mn];
        }
        for (int np = 0; np < nxt_cand; ++np)
            for (int j = 0; j <= i; ++j) loc[np][grp[j]] = loc2[np][grp[j]];
        for (int np = nxt_cand; np < kPrune; ++np)
            for (int j = 0; j <= i; ++j) loc[np][grp[j]] = -1;
        now_cand = nxt_cand;
    }

    // sign search: the 4 best combinations with each sign pattern (half of them; the other half by negation)
    constexpr int kSigns = 1 << kPulses;
    float sgnx[kSigns][kPulses];
    for (int k = 0; k < kSigns; ++k) {
        int s = k;
        for (int i = kPulses - 1; i >= 0; --i) {
            sgnx[k][i] = (s & 0x1) == 1 ? -1.0f : 1.0f;
            s >>= 1;
        }
    }
    float max_g[kGainCands];
    int sgn_opt[kGainCands] = {};
    int idx_comb[kGainCands] = {};
    for (float &g : max_g) g = -1.0e30f;
    for (int l = 0; l < kSignCombs; ++l) {
        for (int k = 0; k < kSigns / 2; ++k) {
            float bf0 = 0.0f;
            float ps0 = 0.0f;
            for (int i = 0; i < kPulses; ++i) {
                const int kn = loc[l][i];
                bf0 += sgnx[k][i] * dest[kn];
                ps0 += fai[kn * kSub + kn];
                for (int j = i - 1; j >= 0; --j) {
                    const int kt = loc[l][j];
                    ps0 = static_cast<float>(ps0 + (2.0 * sgnx[k][i] * sgnx[k][j] * fai[kn * kSub + kt]));
                }
            }
            int sgn_indx = k;
            if (bf0 < 0.0) sgn_indx = ~sgn_indx & ((1 << kPulses) - 1);
            const float bf2ps = (ps0 == 0.0) ? 0.0f : bf0 * bf0 / ps0;
            if (max_g[kGainCands - 1] < bf2ps) {
                max_g[kGainCands - 1] = bf2ps;
                sgn_opt[kGainCands - 1] = sgn_indx;
                idx_comb[kGainCands - 1] = l;
                for (int i = kGainCands - 1; i > 0; --i) {
                    if (max_g[i] > max_g[i - 1]) {
                        std::swap(max_g[i], max_g[i - 1]);
                        std::swap(sgn_opt[i], sgn_opt[i - 1]);
                        std::swap(idx_comb[i], idx_comb[i - 1]);
                    }
                }
            }
        }
    }
    for (int l = 0; l < kGainCands; ++l) {
        for (int i = 0; i < kPulses; ++i) {
            out.loc[l][i] = loc[idx_comb[l]][i];
            out.amp[l][i] = sgnx[sgn_opt[l]][i];
        }
    }
}

void place_pulses(const int *loc, const float *amp, float *exc) {
    for (int i = 0; i < kSub; ++i) exc[i] = 0.0f;
    for (int i = 0; i < kPulses; ++i) exc[loc[i]] = amp[i];
}

}  // namespace

NbEncoder::NbEncoder() {
    // asymmetric analysis window: Hamming rise over look-back + half the subframe, cosine fall over the rest
    constexpr int rise = kLookBack + kSubLen / 2;
    constexpr int fall = kLookAhead + kSubLen / 2;
    static_assert(rise + fall == kWindow && kWindow == kWin);
    static_assert(kPitchMax == t::kPitchMax && kPast == t::kPastExcitation && kOrder == kOrd && kSubLen == kSub);
    for (int x = 0; x < rise; ++x)
        window_[x] = static_cast<float>(.54 - .46 * std::cos(kNecPi * 2. * static_cast<double>(x)
                                                             / static_cast<double>(rise * 2 - 1)));
    for (int x = 0; x < fall; ++x)
        window_[rise + x] = static_cast<float>(std::cos(kNecPi * 2. * static_cast<double>(x)
                                                        / static_cast<double>(fall * 4 - 1)));
    reset();
}

void NbEncoder::reset() {
    buf_.fill(0.0f);
    dc_x_ = 0.0f;
    dc_y_ = 0.0f;
    for (int i = 0; i < kOrder; ++i) prev_lsp_[i] = static_cast<float>(i + 1) / static_cast<float>(kOrder + 1);
    prev_rms_ = 0.0f;
    past_exc_.fill(0.0f);
    syn_mem_.fill(0.0f);
    wsyn_mem_.fill(0.0f);
    in_num_mem_.fill(0.0f);
    in_den_mem_.fill(0.0f);
    ol_num_mem_.fill(0.0f);
    ol_den_mem_.fill(0.0f);
    ol_past_.fill(0.0f);
    local_syn_.fill(0.0f);
}

void NbEncoder::encode(const int16_t *pcm320, uint8_t *frame20) {
    NbFrame f;
    encode(pcm320, f);
    pack_nb_frame(f, frame20);
}

// celp_coder for MultiPulseExc at 8 kHz: preprocessing, LPC analysis and quantisation, then the excitation analysis
// subframe by subframe (nb_abs_excitation_analysis / nec_abs_excitation_analysis).
void NbEncoder::encode(const int16_t *pcm320, NbFrame &f) {
    static_assert(kWindow == kWin && kSubLen == kSub);
    // input buffer: look-back, the frame to code, look-ahead; the new samples go to the end
    for (int k = 0; k < kBuffer - kNbFrameSamples; ++k) buf_[k] = buf_[k + kNbFrameSamples];
    dc_notch(pcm320, buf_.data() + kBuffer - kNbFrameSamples, dc_x_, dc_y_);

    // LPC analysis: one window per subframe (look-back 80, the subframe, look-ahead 40)
    std::array<Coefs, kNsf> ap{};
    for (int s = 0; s < kNsf; ++s) lpc_analysis(buf_.data() + s * kSubLen, window_.data(), ap[s].data());

    // LSP quantisation of the last analysis and interpolation over the subframes
    quantize_lsp(ap[kNsf - 1].data(), prev_lsp_.data(), f.lsp);
    std::array<float, kOrder> qlsp{};
    d::decode_lsp(f.lsp, prev_lsp_.data(), qlsp.data());
    d::LpcSet lpc{};
    d::interpolate_lpc(prev_lsp_.data(), qlsp.data(), lpc);
    prev_lsp_ = qlsp;

    // perceptual weighting filters from the unquantised analyses, subframe after subframe
    float wnum[kNsf * kOrd];
    float wden[kNsf * kOrd];
    for (int s = 0; s < kNsf; ++s) weighting(ap[s].data(), wnum + s * kOrd, wden + s * kOrd);

    const float *speech = buf_.data() + kLookBack;

    // signal mode and open-loop lags
    uint32_t lag_center[kNsf];
    f.signal_mode = mode_decision(speech, wnum, wden, lag_center);

    // RMS
    float xnorm[kNsf];
    for (int i = 0; i < kNsf; ++i) {
        float e = 0.0f;
        for (int j = 0; j < kSubLen; ++j) e += (speech[i * kSubLen + j] * speech[i * kSubLen + j]);
        xnorm[i] = static_cast<float>(std::sqrt(static_cast<double>(e / static_cast<float>(kSubLen))));
    }
    f.rms = quantize_rms(xnorm, f.signal_mode, prev_rms_);
    const std::array<float, kNsf> qxnorm = d::decode_rms(f.signal_mode, f.rms, prev_rms_);

    for (int s = 0; s < kNsf; ++s) {
        const float qx = qxnorm[s] * static_cast<float>(std::sqrt(static_cast<double>(static_cast<float>(kSubLen))));
        encode_subframe(speech + s * kSubLen, lpc[s].data(), wnum + s * kOrd, wden + s * kOrd, f.signal_mode,
                        lag_center[s], qx, f.sub[s], local_syn_.data() + s * kSubLen);
    }
}

// nec_mode_decision: open-loop pitch per 80 samples on the weighted speech (lags 144 down to 17, the largest
// normalised correlation; a lag at least 17 shorter than the current best already wins at 0.75 of its value), and the
// signal mode from the frame RMS and the mean open-loop pitch prediction gain (dB).
uint32_t NbEncoder::mode_decision(const float *speech, const float *wnum, const float *wden, uint32_t *lag_index_out) {
    float wsp[kPitchMax + kNbFrameSamples];
    for (int i = 0; i < kPitchMax; ++i) wsp[i] = ol_past_[i];
    for (int sf = 0; sf < kNsf; ++sf)
        pw_filt(&wsp[kPitchMax + sf * kSubLen], &speech[sf * kSubLen], wden + sf * kOrder, wnum + sf * kOrder,
                ol_num_mem_.data(), ol_den_mem_.data());

    const float thr_spurms = 10.0f;
    const float thr_gain[3] = {9.0f, 3.5f, 1.5f};
    const float rms_m01 = 250.0f;
    constexpr int len = kSubLen;  // NEC_LEN_PITCH_ANALYSIS; one open-loop lag per subframe
    float gain_total = 0.0f;
    float frms = 0.0f;
    for (int fr = 0; fr < kNsf; ++fr) {
        const int ptr = kPitchMax + len * fr;
        float max_cr2ar = 0.0f;
        int max_lag = kPitchMax;
        for (int lag = kPitchMax; lag >= kPitchMin; --lag) {
            float cwx = 0.0f;
            float cwc = 0.0f;
            for (int k = 0; k < len; ++k) {
                cwx += wsp[ptr - lag + k] * wsp[ptr + k];
                cwc += wsp[ptr - lag + k] * wsp[ptr - lag + k];
            }
            const float cr2ar = (cwc == 0.0 || cwx < 0.0) ? 0.0f : cwx * cwx / cwc;
            const float lp1 = (max_lag - lag) >= kPitchMin ? 0.75f : 1.0f;
            if (cr2ar > lp1 * max_cr2ar) {
                max_lag = lag;
                max_cr2ar = cr2ar;
            }
        }
        float xwx = 0.0f;
        for (int i = 0; i < len; ++i) {
            xwx += wsp[ptr + i] * wsp[ptr + i];
            frms += speech[fr * len + i] * speech[fr * len + i];
        }
        float gain_p = (xwx != 0.0 ? max_cr2ar / xwx : 0.0f);
        gain_p = static_cast<float>(1.0 - gain_p);
        if (gain_p < 1.0e-4) gain_p = static_cast<float>(1.0e-4);
        gain_total = static_cast<float>(gain_total - 10.0 * std::log10(static_cast<double>(gain_p)));
        lag_index_out[fr] = lag_index(max_lag);
    }
    gain_total = gain_total / static_cast<float>(kNsf);
    frms = static_cast<float>(std::sqrt(static_cast<double>(frms / static_cast<float>(kNbFrameSamples))));

    uint32_t mode = 0;
    if (frms < thr_spurms || gain_total < thr_gain[2]) {
        mode = (frms * gain_total > rms_m01 * thr_gain[2]) ? 1 : 0;
    } else if (gain_total < thr_gain[1]) {
        mode = 1;
    } else if (gain_total < thr_gain[0]) {
        mode = 2;
    } else {
        mode = 3;
    }

    for (int i = 0; i < kPitchMax; ++i) ol_past_[i] = wsp[kNbFrameSamples + i];
    return mode;
}

// One subframe of nec_abs_excitation_analysis: target, adaptive codebook search, multi-pulse search, gain search,
// then the local decoder (past excitation, synthesis and weighting filter memories).
void NbEncoder::encode_subframe(const float *speech, const float *lpc, const float *wnum, const float *wden,
                                uint32_t mode, uint32_t lag_center, float qxnorm, NbFrame::Subframe &out,
                                float *syn) {
    // nec_mk_target: weighted speech minus the zero-input response of the weighted synthesis filter
    Vec target{};
    {
        Vec cur{};
        pw_filt(cur.data(), speech, wden, wnum, in_num_mem_.data(), in_den_mem_.data());
        Vec zero{};
        Vec xr{};
        Coefs pmw = syn_mem_;
        syn_filt(zero.data(), lpc, pmw.data(), xr.data());
        Coefs pmw1 = syn_mem_;
        Coefs pmw2 = wsyn_mem_;
        Vec fk{};
        pw_filt(fk.data(), xr.data(), wden, wnum, pmw1.data(), pmw2.data());
        for (int i = 0; i < kSubLen; ++i) target[i] = cur[i] - fk[i];
    }

    // nec_enc_acb: closed-loop search over 17 indices around the open-loop lag
    int st_idx = static_cast<int>(lag_center) - kLagSearch / 2;
    int ed_idx = static_cast<int>(lag_center) + kLagSearch / 2;
    if (st_idx < 0) {
        st_idx = 0;
        ed_idx = st_idx + kLagSearch;
    }
    if (ed_idx > kLagIndexLast) {
        ed_idx = kLagIndexLast;
        st_idx = ed_idx - kLagSearch;
    }
    std::array<float, kPast + kSubLen> mem{};
    std::copy(past_exc_.begin(), past_exc_.end(), mem.begin());
    const Vec zero{};
    Vec ac{};
    Vec syn_ac{};
    uint32_t lag = lag_center;
    int ipart = d::acb_generate(lag, zero.data(), ac.data(), mem.data(), false);
    zero_filt(ac.data(), syn_ac.data(), lpc, wden, wnum);
    float cwc_opt = 0.0f;
    float cwx_opt = 0.0f;
    for (int i = 0; i < kSubLen; ++i) {
        cwc_opt += syn_ac[i] * syn_ac[i];
        cwx_opt += syn_ac[i] * target[i];
    }
    float cwxcwx_opt = cwx_opt * cwx_opt;
    for (int idx = st_idx; idx <= ed_idx; ++idx) {
        Vec exc{};
        Vec s_exc{};
        const int ip = d::acb_generate(static_cast<uint32_t>(idx), zero.data(), exc.data(), mem.data(), false);
        zero_filt(exc.data(), s_exc.data(), lpc, wden, wnum);
        float cwc = 0.0f;
        float cwx = 0.0f;
        for (int i = 0; i < kSubLen; ++i) {
            cwc += s_exc[i] * s_exc[i];
            cwx += s_exc[i] * target[i];
        }
        const float cwxcwx = cwx * cwx;
        if (cwxcwx * cwc_opt < cwxcwx_opt * cwc || cwx <= 0.0) continue;
        cwxcwx_opt = cwxcwx;
        cwx_opt = cwx;
        cwc_opt = cwc;
        lag = static_cast<uint32_t>(idx);
        ipart = ip;
        ac = exc;
        syn_ac = s_exc;
    }
    float og_ac = (cwc_opt != 0.0 ? cwx_opt / cwc_opt : 0.0f);
    if (og_ac < 0.0) og_ac = 0.0f;
    if (og_ac > 1.2) og_ac = static_cast<float>(1.2);

    // nec_enc_mp: pulse positions and signs
    PulseCands cands{};
    mp_search(target.data(), syn_ac.data(), og_ac, lpc, wden, wnum, mode, ipart, fai_.data(), cands);

    // nec_enc_gain: the (candidate, gain pair) with the smallest weighted error; the gains are the codebook's
    // normalised gains scaled by the subframe RMS, the LPC prediction gain and the vectors' norms (as the decoder)
    float z_p = 0.0f;
    float zsax = 0.0f;
    float sasa = 0.0f;
    for (int i = 0; i < kSubLen; ++i) {
        z_p += target[i] * target[i];
        zsax += target[i] * syn_ac[i];
        sasa += syn_ac[i] * syn_ac[i];
    }
    const float renorm = qxnorm * prediction_gain(lpc);
    const float ivnorm1 = inv_norm(ac.data());
    const auto &gcb = t::kGains[mode];
    constexpr int kGainSize = 1 << t::kGainBits;
    float cand_er = 1.0e30f;
    int cand_gain = -1;
    int min_pulse = -1;
    float g_ac = 0.0f;
    float g_ec = 0.0f;
    float ivnorm2[kGainCands];
    for (int k = 0; k < kGainCands; ++k) {
        Vec exc1{};
        Vec exc12{};
        Vec fsc1{};
        place_pulses(cands.loc[k], cands.amp[k], exc1.data());
        d::comb_filter(exc1.data(), mode, ipart, exc12.data());
        zero_filt(exc12.data(), fsc1.data(), lpc, wden, wnum);
        float fz = 0.0f;
        float fsa = 0.0f;
        float fss = 0.0f;
        for (int i = 0; i < kSubLen; ++i) fz += target[i] * fsc1[i];
        for (int i = 0; i < kSubLen; ++i) fsa += syn_ac[i] * fsc1[i];
        for (int i = 0; i < kSubLen; ++i) fss += fsc1[i] * fsc1[i];
        ivnorm2[k] = inv_norm(exc12.data());
        for (int jg = 0; jg < kGainSize; ++jg) {
            const float nga = gcb[2 * jg + 0] * renorm * ivnorm1;
            const float ngc = gcb[2 * jg + 1] * renorm * ivnorm2[k];
            const float eg = static_cast<float>(z_p - 2.0 * nga * zsax - 2.0 * ngc * fz + 2.0 * nga * ngc * fsa
                                                + nga * nga * sasa + ngc * ngc * fss);
            if (eg < cand_er && eg >= 0.0) {
                cand_er = eg;
                cand_gain = jg;
                min_pulse = k;
                g_ac = nga;
                g_ec = ngc;
            }
        }
    }
    if (min_pulse == -1 || cand_gain == -1) {
        // nothing fit (the reference sends gain index 0 with zero gains locally; the gains here are the decoder's
        // for index 0, so the local state stays the decoder's)
        min_pulse = 0;
        cand_gain = 0;
        g_ac = gcb[0] * renorm * ivnorm1;
        g_ec = gcb[1] * renorm * ivnorm2[0];
    }
    const int *pul_loc = cands.loc[min_pulse];
    const float *pul_amp = cands.amp[min_pulse];
    Vec pulses{};
    Vec mpexc{};
    place_pulses(pul_loc, pul_amp, pulses.data());
    d::comb_filter(pulses.data(), mode, ipart, mpexc.data());

    // indices: pulse 0 in the high bits
    const auto &layout = t::kPulseLayout;
    uint32_t pos_idx = 0;
    uint32_t sgn_idx = 0;
    for (int i = 0; i < kPulses; ++i) {
        pos_idx <<= layout.bits[i];
        int j = 0;
        while (j < (1 << layout.bits[i]) && layout.positions[i][j] != pul_loc[i]) ++j;
        pos_idx += static_cast<uint32_t>(j);
        sgn_idx <<= 1;
        if (pul_amp[i] < 0.0) sgn_idx += 1;
    }
    out.lag = lag;
    out.pulse_pos = pos_idx;
    out.pulse_sign = sgn_idx;
    out.gain = static_cast<uint32_t>(cand_gain);

    // local decoder: excitation, past excitation, synthesis and weighting filter memories
    Vec core{};
    for (int i = 0; i < kSubLen; ++i) core[i] = g_ac * ac[i] + g_ec * mpexc[i];
    for (int i = 0; i < kPast - kSubLen; ++i) past_exc_[i] = past_exc_[i + kSubLen];
    for (int i = 0; i < kSubLen; ++i) past_exc_[kPast - kSubLen + i] = core[i];
    Coefs pmw = syn_mem_;
    syn_filt(core.data(), lpc, syn_mem_.data(), syn);
    Vec fk{};
    pw_filt(fk.data(), syn, wden, wnum, pmw.data(), wsyn_mem_.data());
}

}  // namespace celp
