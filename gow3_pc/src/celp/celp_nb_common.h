// Internal to src/celp: the decoder's building blocks that the encoder shares, so that the encoder's local copy of the
// decoder state is computed by the very same code (see celp_nb_decoder.cpp for the notices of the reference modules
// these functions are derived from). Not part of the public interface (celp_nb.h).
#pragma once

#include "celp_nb_tables.h"

#include <array>
#include <cstdint>

namespace celp::detail {

inline constexpr int kOrder = tables::kLpcOrder;
inline constexpr int kSubframes = tables::kSubframes;
inline constexpr int kSubLen = tables::kSubframeSamples;
inline constexpr int kPast = tables::kPastExcitation;
inline constexpr double kPi = 3.14159265358979;  // PAN_PI

using LpcSet = std::array<std::array<float, kOrder>, kSubframes>;

// pan_sort and pan_stab: sorts the LSPs and keeps them at least min_gap apart and inside (0, 1).
void stabilize_lsp(float *lsp, float min_gap);

// pan_lspdec: the quantised LSPs (0..1) of the five LSP indices, given the previous frame's quantised LSPs.
void decode_lsp(const std::array<uint32_t, 5> &idx, const float *prev, float *out);

// pan_lsp_interpolation and the LSP -> LPC conversion for the 4 subframes: lpc = a1 .. a10 of
// A(z) = 1 + a1 z^-1 + ... (the synthesis filter is 1 / A(z)).
void interpolate_lpc(const float *prev, const float *cur, LpcSet &lpc);

// nec_lpc2par: reflection coefficients of the predictor a (step-down recursion).
void lpc_to_reflection(const float *a_in, float *rc);

// nec_acb_generation at 8 kHz (see celp_nb_decoder.cpp). mem: kPast past excitation samples + room for a subframe.
int acb_generate(uint32_t idx, const float *exci, float *exco, float *mem, bool enhancement);

// nec_dec_rms: the 4 subframe RMS values of an RMS index; updates prev_rms (the last subframe's value).
std::array<float, kSubframes> decode_rms(uint32_t mode, uint32_t rms_index, float &prev_rms);

// nec_comb_filt: the pulses repeated at the integer lag with the signal mode's gain (a copy for integer_lag == 0).
void comb_filter(const float *pulses, uint32_t mode, int integer_lag, float *out);

}  // namespace celp::detail
