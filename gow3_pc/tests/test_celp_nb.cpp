// MPEG-4 CELP narrowband MPE decoder tests (gow3_pc/src/celp: no game, no audio device).
// Build: ninja -C gow3_pc/out/gpu celp-nb-test
// 1. The frame layout: 154 bits, fields MSB first in the reference's order; the tables' spot values and the pulse
//    layout of MPE_Configuration 0.
// 2. Robustness: a few hundred frames of pseudo-random bits (with and without the postfilter, with lost frames in
//    between) decode without NaN, and the state carried between frames stays bounded.
// 3. All-zero frames give low-level output; reset() gives the same output again; concealment fades to silence.
// 4. pack_nb_frame inverts unpack_nb_frame.
// 5. Encoder (NbEncoder): a speech-like signal is encoded and decoded again; the frames pack/unpack round trip, the
//    encoder's local decoder matches the decoder, the output follows the input (delay, correlation, SNR, envelope,
//    pitch), silence stays silent, no NaN; the encoder's time per frame is printed.
#include "../src/celp/celp_nb.h"
#include "../src/celp/celp_nb_tables.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <utility>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int failures = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

namespace t = celp::tables;

// Writes fields MSB first, back to back (the layout unpack_nb_frame expects).
struct BitWriter {
    std::array<uint8_t, celp::kNbFrameBytes> bytes{};
    int pos = 0;
    void put(uint32_t v, int bits) {
        for (int i = bits - 1; i >= 0; --i, ++pos)
            if ((v >> i) & 1u) bytes[size_t(pos >> 3)] |= uint8_t(0x80u >> (pos & 7));
    }
};

static uint32_t rng_state = 0x12345678u;
static uint32_t next_random() {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static double rms(const int16_t *p, size_t n) {
    double e = 0;
    for (size_t i = 0; i < n; ++i) e += double(p[i]) * p[i];
    return std::sqrt(e / double(n));
}

static void test_layout() {
    CHECK(t::kFrameBits == 154);
    CHECK(celp::kNbFrameBits == 154);
    CHECK(t::kPulseLayout.bits[0] == 5 && t::kPulseLayout.bits[1] == 5 && t::kPulseLayout.bits[2] == 4);
    // pulse 0: channels 0 and 3 of 5, pulse 1: channels 1 and 4, pulse 2: channel 2
    CHECK(t::kPulseLayout.positions[0][0] == 0 && t::kPulseLayout.positions[0][15] == 75);
    CHECK(t::kPulseLayout.positions[0][16] == 3 && t::kPulseLayout.positions[0][31] == 78);
    CHECK(t::kPulseLayout.positions[1][0] == 1 && t::kPulseLayout.positions[1][31] == 79);
    CHECK(t::kPulseLayout.positions[2][0] == 2 && t::kPulseLayout.positions[2][15] == 77);
    // table spot values (first and last entries of each reference table)
    CHECK(t::kLspStage1[0] == 2465.0f / 32768.0f && t::kLspStage1[159] == 28717.0f / 32768.0f);
    CHECK(t::kLspStage2[0] == -1126.0f / 262144.0f && t::kLspStage2[479] == 6541.0f / 262144.0f);
    CHECK(t::kLspStage2Pred[0] == 2532.0f / 524288.0f && t::kLspStage2Pred[479] == 9484.0f / 524288.0f);
    CHECK(t::kPitchInterp[0] == 32767.0f / 32768.0f && t::kPitchInterp[36] == 0.0f);
    CHECK(t::kGains[0][0] == 96.0f / 16384.0f && t::kGains[3][127] == 15754.0f / 16384.0f);
    CHECK(t::kLags[0].integer == 17 && t::kLags[0].fraction == 0 && t::kLags[1].fraction == 2);
    CHECK(t::kLags[254].integer == 144 && t::kLags[255].integer == 0);

    // unpack: every field at its place
    celp::NbFrame want;
    want.lsp = {0xA, 0x5, 0x6B, 0x2C, 1};
    want.signal_mode = 2;
    want.rms = 0x2D;
    for (uint32_t s = 0; s < 4; ++s) want.sub[s] = {0xC3u + s, 0x2A5Bu - s * 77, 5u - s, 0x27u + s};
    BitWriter w;
    for (int i = 0; i < 5; ++i) w.put(want.lsp[size_t(i)], t::kLspBits[size_t(i)]);
    w.put(want.signal_mode, 2);
    w.put(want.rms, 6);
    for (auto &sf : want.sub) {
        w.put(sf.lag, 8);
        w.put(sf.pulse_pos, 14);
        w.put(sf.pulse_sign, 3);
        w.put(sf.gain, 6);
    }
    CHECK(w.pos == 154);
    celp::NbFrame got;
    CHECK(celp::unpack_nb_frame(w.bytes.data(), w.bytes.size(), got));
    CHECK(got.lsp == want.lsp && got.signal_mode == want.signal_mode && got.rms == want.rms);
    for (size_t s = 0; s < 4; ++s) {
        CHECK(got.sub[s].lag == want.sub[s].lag && got.sub[s].pulse_pos == want.sub[s].pulse_pos);
        CHECK(got.sub[s].pulse_sign == want.sub[s].pulse_sign && got.sub[s].gain == want.sub[s].gain);
    }
    CHECK(!celp::unpack_nb_frame(w.bytes.data(), celp::kNbFrameBytes - 1, got));
}

static void test_random(bool postfilter) {
    celp::NbDecoder dec(postfilter);
    std::array<int16_t, celp::kNbFrameSamples> pcm{};
    float worst = 0.0f;
    for (int frame = 0; frame < 600; ++frame) {
        std::array<uint8_t, celp::kNbFrameBytes> bits{};
        for (auto &b : bits) b = uint8_t(next_random() >> 24);
        if (frame % 37 == 36) {
            dec.conceal(pcm.data());
        } else {
            CHECK(dec.decode(bits.data(), bits.size(), pcm.data()));
        }
        const float peak = dec.state_peak();
        CHECK(std::isfinite(peak));
        if (peak > worst) worst = peak;
    }
    // the excitation's level comes from the RMS index (at most 15864 per sample before the filter's gain)
    CHECK(worst < 1.0e6f);
    std::printf("random frames (postfilter %s): largest state value %.1f\n", postfilter ? "on" : "off", double(worst));
}

static void test_zero_and_reset() {
    const std::array<uint8_t, celp::kNbFrameBytes> zero{};
    celp::NbDecoder dec;
    std::vector<int16_t> first(50 * celp::kNbFrameSamples);
    for (int f = 0; f < 50; ++f) dec.decode(zero.data(), zero.size(), first.data() + f * celp::kNbFrameSamples);
    const double level = rms(first.data(), first.size());
    int peak = 0;
    for (int16_t v : first) peak = std::max(peak, std::abs(int(v)));
    std::printf("all-zero frames: rms %.2f, peak %d\n", level, peak);
    CHECK(level < 50.0);
    CHECK(peak < 1000);

    // reset: the same input gives the same output again
    std::vector<int16_t> again(first.size());
    dec.reset();
    for (int f = 0; f < 50; ++f) dec.decode(zero.data(), zero.size(), again.data() + f * celp::kNbFrameSamples);
    CHECK(again == first);

    // short input: concealed, reported
    std::array<int16_t, celp::kNbFrameSamples> pcm{};
    CHECK(!dec.decode(zero.data(), celp::kNbFrameBytes - 1, pcm.data()));
}

static void test_conceal_fades() {
    // a loud voiced frame: strongly voiced mode, high RMS, a lag, high gains
    BitWriter w;
    const std::array<uint32_t, 5> lsp = {3, 7, 20, 10, 0};
    for (int i = 0; i < 5; ++i) w.put(lsp[size_t(i)], t::kLspBits[size_t(i)]);
    w.put(3, 2);
    w.put(50, 6);
    for (int s = 0; s < 4; ++s) {
        w.put(100, 8);
        w.put(0x1234, 14);
        w.put(5, 3);
        w.put(60, 6);
    }
    celp::NbDecoder dec;
    std::array<int16_t, celp::kNbFrameSamples> pcm{};
    for (int f = 0; f < 10; ++f) dec.decode(w.bytes.data(), w.bytes.size(), pcm.data());
    const double good = rms(pcm.data(), pcm.size());
    dec.conceal(pcm.data());
    const double lost1 = rms(pcm.data(), pcm.size());
    for (int f = 0; f < 8; ++f) dec.conceal(pcm.data());
    const double lost9 = rms(pcm.data(), pcm.size());
    std::printf("concealment: good frame rms %.1f, first lost %.1f, ninth lost %.2f\n", good, lost1, lost9);
    CHECK(good > 100.0);
    CHECK(lost1 > 0.0 && lost1 < good * 1.5);
    CHECK(lost9 < 5.0);
}

// pack_nb_frame is the inverse of unpack_nb_frame (random fields, padding bits zero).
static void test_pack() {
    for (int n = 0; n < 200; ++n) {
        std::array<uint8_t, celp::kNbFrameBytes> bytes{};
        for (auto &b : bytes) b = uint8_t(next_random() >> 24);
        bytes[celp::kNbFrameBytes - 1] &= 0xC0;  // the 6 padding bits
        celp::NbFrame f;
        CHECK(celp::unpack_nb_frame(bytes.data(), bytes.size(), f));
        std::array<uint8_t, celp::kNbFrameBytes> again{};
        celp::pack_nb_frame(f, again.data());
        CHECK(again == bytes);
    }
}

// Two-pole resonator (formant) of centre frequency fc and bandwidth bw at 8 kHz.
struct Resonator {
    double a1 = 0, a2 = 0, y1 = 0, y2 = 0;
    void set(double fc, double bw) {
        const double r = std::exp(-M_PI * bw / 8000.0);
        a1 = 2.0 * r * std::cos(2.0 * M_PI * fc / 8000.0);
        a2 = -r * r;
    }
    double run(double x) {
        const double y = x + a1 * y1 + a2 * y2;
        y2 = y1;
        y1 = y;
        return y;
    }
};

// A speech-like test signal: a glottal pulse train with gliding pitch through three formants (vowel /a/, 2 s, pitch
// 100 -> 220 Hz), silence (0.6 s), a sine sweep 200 -> 2000 Hz (1 s), a second vowel /i/ (1.2 s, pitch 180 -> 120 Hz)
// with a syllable-like envelope, and silence again (0.4 s). Returns the voiced ranges [begin, end).
static std::vector<int16_t> make_test_signal(std::vector<std::pair<size_t, size_t>> &voiced, size_t &silence_begin,
                                             size_t &silence_end) {
    std::vector<double> x;
    auto vowel = [&](double seconds, double f0a, double f0b, const double (&formants)[3], bool syllables) {
        Resonator r[3];
        const double bw[3] = {90.0, 110.0, 160.0};
        for (int i = 0; i < 3; ++i) r[i].set(formants[i], bw[i]);
        const size_t n = size_t(seconds * 8000.0);
        double phase = 1.0;
        double glottal = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double f0 = f0a + (f0b - f0a) * double(i) / double(n);
            phase += f0 / 8000.0;
            double e = 0.0;
            if (phase >= 1.0) {
                phase -= 1.0;
                e = 1.0;
            }
            glottal = 0.9 * glottal + e;  // pulse shaping (low-pass)
            double y = glottal;
            for (auto &res : r) y = res.run(y) * 0.25;
            double env = std::min(1.0, std::min(double(i), double(n - i)) / 400.0);
            if (syllables) env *= 0.55 + 0.45 * std::sin(2.0 * M_PI * 3.0 * double(i) / 8000.0);
            x.push_back(y * env);
        }
    };
    const double a[3] = {700.0, 1200.0, 2600.0};
    const double ii[3] = {300.0, 2300.0, 3000.0};
    // scale each vowel to a peak of about 12000
    auto normalise_from = [&](size_t from, double peak) {
        double m = 0.0;
        for (size_t i = from; i < x.size(); ++i) m = std::max(m, std::fabs(x[i]));
        if (m > 0.0)
            for (size_t i = from; i < x.size(); ++i) x[i] *= peak / m;
    };
    size_t from = x.size();
    vowel(2.0, 100.0, 220.0, a, false);
    normalise_from(from, 12000.0);
    voiced.push_back({from, x.size()});
    silence_begin = x.size();
    x.resize(x.size() + 4800, 0.0);
    silence_end = x.size();
    const size_t sweep = 8000;
    double ph = 0.0;
    for (size_t i = 0; i < sweep; ++i) {
        ph += 2.0 * M_PI * (200.0 + 1800.0 * double(i) / double(sweep)) / 8000.0;
        x.push_back(4000.0 * std::sin(ph));
    }
    from = x.size();
    vowel(1.2, 180.0, 120.0, ii, true);
    normalise_from(from, 12000.0);
    voiced.push_back({from, x.size()});
    x.resize(x.size() + 3200, 0.0);
    x.resize((x.size() + celp::kNbFrameSamples - 1) / celp::kNbFrameSamples * celp::kNbFrameSamples, 0.0);
    std::vector<int16_t> pcm(x.size());
    for (size_t i = 0; i < x.size(); ++i) pcm[i] = int16_t(std::lround(std::clamp(x[i], -32768.0, 32767.0)));
    return pcm;
}

// Pitch period (samples, 20..160) of x[0..n) by normalised autocorrelation; 0 when unvoiced.
static int pitch_of(const double *x, size_t n) {
    double best = 0.0;
    int lag_best = 0;
    for (int lag = 20; lag <= 160; ++lag) {
        double c = 0.0, e1 = 0.0, e2 = 0.0;
        for (size_t i = size_t(lag); i < n; ++i) {
            c += x[i] * x[i - size_t(lag)];
            e1 += x[i] * x[i];
            e2 += x[i - size_t(lag)] * x[i - size_t(lag)];
        }
        const double r = (e1 > 0 && e2 > 0) ? c / std::sqrt(e1 * e2) : 0.0;
        if (r > best * 1.05) {  // prefer the shortest strong lag (no octave errors from period multiples)
            best = r;
            lag_best = lag;
        }
    }
    return best > 0.5 ? lag_best : 0;
}

// Encoder: encode the test signal, decode it again and compare.
static void test_encoder() {
    std::vector<std::pair<size_t, size_t>> voiced;
    size_t sil_b = 0, sil_e = 0;
    const std::vector<int16_t> in = make_test_signal(voiced, sil_b, sil_e);
    const size_t frames = in.size() / celp::kNbFrameSamples;

    celp::NbEncoder enc;
    celp::NbDecoder dec;
    std::vector<int16_t> out(in.size());
    int roundtrip_bad = 0;
    int sync_worst = 0;
    bool finite = true;
    std::array<int, 4> modes{};
    for (size_t f = 0; f < frames; ++f) {
        std::array<uint8_t, celp::kNbFrameBytes> bytes{};
        enc.encode(in.data() + f * celp::kNbFrameSamples, bytes.data());
        CHECK((bytes[celp::kNbFrameBytes - 1] & 0x3F) == 0);
        celp::NbFrame fr;
        CHECK(celp::unpack_nb_frame(bytes.data(), bytes.size(), fr));
        std::array<uint8_t, celp::kNbFrameBytes> again{};
        celp::pack_nb_frame(fr, again.data());
        if (again != bytes) ++roundtrip_bad;
        ++modes[fr.signal_mode];
        int16_t *o = out.data() + f * celp::kNbFrameSamples;
        CHECK(dec.decode(bytes.data(), bytes.size(), o));
        // the encoder's local decoder follows the decoder (up to the summation order of the synthesis filter)
        const auto &local = enc.local_synthesis();
        for (size_t i = 0; i < local.size(); ++i) {
            if (!std::isfinite(local[i])) finite = false;
            const double l = std::clamp(double(local[i]), -32768.0, 32767.0);
            sync_worst = std::max(sync_worst, int(std::lround(std::fabs(l - double(o[i])))));
        }
        if (!std::isfinite(dec.state_peak())) finite = false;
    }
    CHECK(roundtrip_bad == 0);
    CHECK(finite);
    CHECK(sync_worst <= 2);

    // delay: the best correlating shift of the output against the input (expected: the 40-sample look-ahead)
    int best_shift = 0;
    double best_corr = -2.0;
    for (int sh = 0; sh <= 80; ++sh) {
        double c = 0, e1 = 0, e2 = 0;
        for (size_t i = size_t(sh); i < in.size(); ++i) {
            c += double(out[i]) * in[i - size_t(sh)];
            e1 += double(out[i]) * out[i];
            e2 += double(in[i - size_t(sh)]) * in[i - size_t(sh)];
        }
        const double r = c / std::sqrt(e1 * e2 + 1e-9);
        if (r > best_corr) {
            best_corr = r;
            best_shift = sh;
        }
    }
    CHECK(best_shift == 40);
    const size_t delay = 40;

    // per voiced range: correlation, SNR, segmental SNR, envelope and pitch tracking
    for (size_t v = 0; v < voiced.size(); ++v) {
        const size_t b = voiced[v].first, e = voiced[v].second;
        double c = 0, ein = 0, eout = 0, err = 0;
        double segsnr = 0;
        int segs = 0;
        std::vector<double> env_in, env_out;
        int pitch_frames = 0, pitch_ok = 0;
        for (size_t s = b; s + celp::kNbFrameSamples <= e; s += celp::kNbFrameSamples) {
            double si = 0, se = 0;
            std::vector<double> xi(celp::kNbFrameSamples), xo(celp::kNbFrameSamples);
            for (size_t i = 0; i < size_t(celp::kNbFrameSamples); ++i) {
                const double a = in[s + i];
                const double o = out[s + i + delay];
                xi[i] = a;
                xo[i] = o;
                c += a * o;
                ein += a * a;
                eout += o * o;
                err += (a - o) * (a - o);
                si += a * a;
                se += (a - o) * (a - o);
            }
            if (si > 1e4 * celp::kNbFrameSamples) {  // frames above rms 100
                segsnr += std::clamp(10.0 * std::log10(si / (se + 1e-9)), -10.0, 35.0);
                ++segs;
            }
            env_in.push_back(10.0 * std::log10(si / celp::kNbFrameSamples + 1.0));
            env_out.push_back(10.0 * std::log10(
                std::inner_product(xo.begin(), xo.end(), xo.begin(), 0.0) / celp::kNbFrameSamples + 1.0));
            const int pi = pitch_of(xi.data(), xi.size());
            if (pi > 0) {
                ++pitch_frames;
                const int po = pitch_of(xo.data(), xo.size());
                if (po > 0 && std::abs(po - pi) <= std::max(2, pi / 20)) ++pitch_ok;
            }
        }
        const double corr = c / std::sqrt(ein * eout);
        const double snr = 10.0 * std::log10(ein / err);
        segsnr /= std::max(segs, 1);
        // envelope: correlation of the frame energies (dB)
        double mi = 0, mo = 0;
        for (size_t i = 0; i < env_in.size(); ++i) {
            mi += env_in[i];
            mo += env_out[i];
        }
        mi /= double(env_in.size());
        mo /= double(env_out.size());
        double cc = 0, vi = 0, vo = 0;
        for (size_t i = 0; i < env_in.size(); ++i) {
            cc += (env_in[i] - mi) * (env_out[i] - mo);
            vi += (env_in[i] - mi) * (env_in[i] - mi);
            vo += (env_out[i] - mo) * (env_out[i] - mo);
        }
        const double env_corr = cc / std::sqrt(vi * vo + 1e-9);
        std::printf("encoder, vowel %zu: correlation %.3f, SNR %.2f dB, segmental SNR %.2f dB, level %.1f dB in / "
                    "%.1f dB out, envelope correlation %.3f, pitch kept in %d of %d frames\n",
                    v + 1, corr, snr, segsnr, 10.0 * std::log10(ein / double(e - b)),
                    10.0 * std::log10(eout / double(e - b)), env_corr, pitch_ok, pitch_frames);
        CHECK(corr > 0.5);
        CHECK(segsnr > 0.0);
        CHECK(env_corr > 0.8);
        CHECK(pitch_ok * 10 >= pitch_frames * 8);
    }

    // sine sweep: correlation only
    {
        const size_t b = sil_e, e = sil_e + 8000;
        double c = 0, ein = 0, eout = 0;
        for (size_t i = b; i < e; ++i) {
            c += double(in[i]) * out[i + delay];
            ein += double(in[i]) * in[i];
            eout += double(out[i + delay]) * out[i + delay];
        }
        const double corr = c / std::sqrt(ein * eout);
        std::printf("encoder, sine sweep: correlation %.3f, level ratio out/in %.2f\n", corr, std::sqrt(eout / ein));
        CHECK(corr > 0.3);
    }

    // silence after speech: near-silent output once the filters have settled (from 3 frames in), up to the last frame
    // before the sweep (the coded frame that holds the sweep's onset spreads its level over the whole frame)
    {
        const size_t b = sil_b + delay + 3 * celp::kNbFrameSamples, e = sil_e + delay - celp::kNbFrameSamples;
        const double level = rms(out.data() + b, e - b);
        int peak = 0;
        for (size_t i = b; i < e; ++i) peak = std::max(peak, std::abs(int(out[i])));
        std::printf("encoder, silence: rms %.2f, peak %d; per frame:", level, peak);
        for (size_t s = sil_b + delay; s + celp::kNbFrameSamples <= e; s += celp::kNbFrameSamples)
            std::printf(" %.1f", rms(out.data() + s, celp::kNbFrameSamples));
        std::printf("\n");
        CHECK(level < 10.0);
    }
    std::printf("encoder: %zu frames, signal modes %d/%d/%d/%d, local decoder vs decoder at most %d LSB apart\n", frames,
                modes[0], modes[1], modes[2], modes[3], sync_worst);

    // reset gives the same frames again; all-zero input from a new encoder gives near-silent output
    {
        celp::NbEncoder e1;
        celp::NbEncoder e2;
        std::array<uint8_t, celp::kNbFrameBytes> b1{}, b2{};
        bool same = true;
        for (size_t f = 0; f < 20; ++f) {
            e1.encode(in.data() + f * celp::kNbFrameSamples, b1.data());
            e2.encode(in.data() + f * celp::kNbFrameSamples, b2.data());
        }
        e1.reset();
        celp::NbEncoder e3;
        for (size_t f = 0; f < 20; ++f) {
            e1.encode(in.data() + f * celp::kNbFrameSamples, b1.data());
            e3.encode(in.data() + f * celp::kNbFrameSamples, b2.data());
            if (b1 != b2) same = false;
        }
        CHECK(same);

        celp::NbEncoder ez;
        celp::NbDecoder dz;
        const std::array<int16_t, celp::kNbFrameSamples> zero{};
        std::vector<int16_t> zo(40 * celp::kNbFrameSamples);
        for (size_t f = 0; f < 40; ++f) {
            ez.encode(zero.data(), b1.data());
            dz.decode(b1.data(), b1.size(), zo.data() + f * celp::kNbFrameSamples);
        }
        int peak = 0;
        for (int16_t v : zo) peak = std::max(peak, std::abs(int(v)));
        std::printf("encoder, all-zero input: output rms %.2f, peak %d\n", rms(zo.data(), zo.size()), peak);
        CHECK(peak <= 2);
    }

    // speed
    {
        celp::NbEncoder e;
        std::array<uint8_t, celp::kNbFrameBytes> b{};
        const auto t0 = std::chrono::steady_clock::now();
        const int rounds = 4;
        for (int r = 0; r < rounds; ++r)
            for (size_t f = 0; f < frames; ++f) e.encode(in.data() + f * celp::kNbFrameSamples, b.data());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("encoder: %.3f ms per 40 ms frame\n", ms / double(rounds * frames));
    }
}

int main() {
    test_layout();
    test_random(false);
    test_random(true);
    test_zero_and_reset();
    test_conceal_fades();
    test_pack();
    test_encoder();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("celp-nb-test: all checks passed\n");
    return 0;
}
