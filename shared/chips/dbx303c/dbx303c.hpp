// dbx 303C TYPE II noise-reduction card: the signal networks with the drawn values and a behavioural VCA
// and RMS detector. The H949 manual draws the card (PDF p32); the H910 manual shows its 303A modules only as
// boxes, and the H910 machine uses this model for them (a HYPOTHESIS, in h910/core/SOURCE.md).
//
// Moved here from h949/core/analog.hpp (2026-12-10) when the H910 became the second machine to use it,
// unchanged: a C++ port of eventide-h949/emu/analog.py in the H949 research project.
//
// DbxCard::design allocates and runs on the control thread; DbxCard::operator() runs on the audio thread
// and neither allocates nor locks.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "../../core/sdomain.hpp"

namespace kit {
namespace an {

// ---- dbx 303C TYPE II card (PDF p32) -----------------------------------------------------------------
// Signal path (CONFIRMED values): input admittance [C6 -> R26] || [Cp -> R27] into the VCA virtual ground,
// output transimpedance R20 || C4 || (R19 + Cx). Record (the H949 input compressor): pin 3 strapped
// (Cp = C7 + C8), pin 5 open (Cx = C3). Playback (the expanders): pin 3 open, pin 5 strapped (Cx = C2 + C3).
namespace dbx {
constexpr double R26 = 100e3, R27 = 30.1e3, R20 = 100e3, R19 = 30.1e3, C6 = 0.33e-6, C7 = 68e-12, C8 = 3.3e-9, C2 = 3.3e-9,
                 C3 = 68e-12, C4 = 10e-12, R22 = 4.7e3, C10 = 3.3e-9, R29 = 15e3, R30 = 15e3, C11 = 3.3e-9, C9 = 330e-12,
                 C12 = 0.1e-6, R42 = 30.1e3, C13 = 0.012e-6, R41 = 3.01e3;
}
inline Section dbx_signal(bool record) {
    using namespace dbx;
    const double cp = record ? C7 + C8 : C7, cx = record ? C3 : C2 + C3;
    const Poly num_in{0.0, C6 + cp, C6 * cp * (R27 + R26)};
    const Poly den_in = pmul({1.0, C6 * R26}, {1.0, cp * R27});
    const Poly yf_num{1.0 / R20, C4 + cx * R19 / R20 + cx, C4 * cx * R19};
    return {pmul(num_in, {1.0, cx * R19}), pmul(den_in, yf_num)};
}
// Detector weighting into the RMS cell (scale irrelevant): the internal 3rd-order low-pass and the C12 -
// (R42 || C13) - R41 V-to-I network; the record card adds the H949's external Sallen-Key high-pass (2 x
// 0.1 uF, 2 x 100k) from the card output (HA931 sheet 1). Its loading of the card's input network is
// ignored (HYPOTHESIS-level approximation, about 0.6 dB mid-band).
inline std::vector<Section> dbx_detector(bool record) {
    using namespace dbx;
    const Poly dlp{1.0, (R29 + R30) * C9 + R22 * C10 + R22 * C9,
                   R29 * R30 * C9 * C11 + (R29 + R30) * C9 * R22 * C10 + R22 * C9 * R30 * C11, R29 * R30 * C9 * C11 * R22 * C10};
    const Poly yv_num{0.0, C12, C12 * R42 * C13};
    const Poly yv_den{1.0, R42 * C13 + C12 * R41 + C12 * R42, R42 * C13 * C12 * R41};
    std::vector<Section> secs{{{1.0}, dlp}, {yv_num, yv_den}};
    if (record) {
        const double r = 100e3, c = 0.1e-6;
        secs.insert(secs.begin(), Section{{0.0, 0.0, r * r * c * c}, {1.0, r * 2 * c, r * r * c * c}});
    }
    return secs;
}

// Behavioural dbx 303C: the exact linear networks above around an exponential VCA driven by an RMS detector.
//   record:   feedback compressor, VCA gain = (rms_w(out) / ref) ^ -1.0129 (OA2A gain 1 + 0.0129, sheet values)
//   playback: feed-forward expander, VCA gain = (rms_w(in) / ref) ^ +1
// The detector constant is taken as exactly the one that makes 2:1 / 1:2 (QA2's internals are not drawn:
// HYPOTHESIS). The RMS averaging time is set by C15 / R33, "select per spec", values not printed: tau is a
// PLACEHOLDER. ref comes from the alignment procedure (unit.hpp, calibrate).
struct DbxCard {
    bool record = true;
    Chain sig, det;
    double a = 0, expo = 1, ref = 1, ms = 0, gmax = 100, g = 1;
    void design(bool rec, double fs, double tau, double r, double gmax_db = 40.0) {
        record = rec;
        sig.design(to_sections(dbx_signal(rec).first, dbx_signal(rec).second), fs);
        std::vector<Section> d;
        for (auto& sec : dbx_detector(rec))
            for (auto& q : to_sections(sec.first, sec.second)) d.push_back(q);
        det.design(d, fs);
        det.gain = 1.0 / cabs(chain_response(dbx_detector(rec), 1000.0));   // weighting 0 dB at 1 kHz
        a = std::exp(-1.0 / (tau * fs));
        expo = rec ? -1.0129 : 1.0;
        ref = r;
        ms = 0;
        gmax = std::pow(10.0, gmax_db / 20);
        g = 1;
    }
    void clear() {
        sig.clear();
        det.clear();
        ms = 0;
        g = 1;
    }
    double gain_now() const {
        const double lvl = ms > 0 ? std::sqrt(ms) : 0.0;
        if (lvl <= 0.0) return record ? gmax : 1.0 / gmax;
        const double gg = std::pow(lvl / ref, expo);
        return std::min(gmax, std::max(1.0 / gmax, gg));
    }
    double operator()(double x) {
        const double v = sig(x);
        if (record) {
            const double gg = gain_now();   // the detector state from the previous output sample
            const double y = gg * v;
            const double w = det(y);
            ms = w * w + (ms - w * w) * a;
            g = gg;
            return y;
        }
        const double w = det(x);
        ms = w * w + (ms - w * w) * a;
        g = gain_now();
        return g * v;
    }
};

// The steady-state ref that maps a sine of x_peak at the card input to y_peak at its output.
inline double dbx_ref_for(bool record, double x_peak, double y_peak, double f = 1000.0) {
    const auto s = dbx_signal(record);
    const double h = cabs(freqz_s(s.first, s.second, f));
    const double g = y_peak / (h * x_peak);
    const double lvl = (record ? y_peak : x_peak) / std::sqrt(2.0);
    const double expo = record ? -1.0129 : 1.0;
    return lvl / std::pow(g, 1.0 / expo);
}
}  // namespace an
}  // namespace kit
