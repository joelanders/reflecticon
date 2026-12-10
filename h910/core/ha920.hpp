// Eventide H910 Harmonizer: the HA920 analog board, from the drawn values (sheets T19-T21) and the
// alignment section (T2-T4) of the technical manual.
//
// A C++ port of the H910 research project's eventide-h910/emu/ha920.py, statement for statement. Stages are
// exact s-domain networks with ideal op amps, discretised by the bilinear transform (shared/core/sdomain.hpp);
// the 303A compander modules, drawn as boxes, are the H949 machine's dbx 303C card (shared/chips/dbx303c/,
// a HYPOTHESIS: same family). core/SOURCE.md lists what is read, derived and assumed.
//
// Signal path (T20): balanced input legs (4.7K, 330K || 1 nF) -> IC1a difference amp -> INPUT LEVEL (10K LOG)
// -> IC0 summer (F.B. PHASE selects the feedback's polarity) -> 303A compressor -> 15K / 6.8K divider -> two
// Sallen-Keys (the first with HF TRIM) -> S/H and the single-slope ADC (HD910). Output: AUDIO OUT 1 (HD910)
// -> 303A expander -> OUT 1; IC4 (-1) -> OUT 2 and the feedback node -> F.B. LEVEL -> FEEDBACK -> IC0.
//
// Everything here runs on the control thread except the plain functions of one number (level_gain,
// feedback_gain, manual_ratio, cv_ratio, af_kappa, vco_freq, dac_volts), which allocate nothing.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "../../shared/chips/dbx303c/dbx303c.hpp"
#include "../../shared/core/sdomain.hpp"
#include "hd910.hpp"

namespace h910 {
namespace an {

using namespace kit::an;

// ---- input stage ---------------------------------------------------------------------------------------------
constexpr double kLegGain = 330e3 / (330e3 + 4.7e3);
constexpr double kDiv = 6.8e3 / (15e3 + 6.8e3);             // 0.312 into the filter
constexpr double kRThev = 15e3 * 6.8e3 / (15e3 + 6.8e3);    // 4.68K, part of Sallen-Key 1's R1

// Unity-gain Sallen-Key low-pass: R1 in, R2 to (+), C1 from the R1-R2 node to the output, C2 (+) to ground.
inline Section sk_lp(double r1, double r2, double c1, double c2) { return {{1.0}, {1.0, c2 * (r1 + r2), r1 * r2 * c1 * c2}}; }
inline Section rc_lp(double r, double c) { return {{1.0}, {1.0, r * c}}; }

inline std::vector<Section> input_lpf_sections(double hf_trim) {
    return {sk_lp(kRThev + hf_trim, 620.0, 0.03e-6, 330e-12), sk_lp(6.8e3, 4.7e3, 0.0034e-6, 0.0022e-6)};
}
// HD910 T17: the summing amp's pole (10K || 150 pF) and the 18K / 18K / 1 nF / 330 pF Sallen-Key.
inline std::vector<Section> output_sections() { return {rc_lp(10e3, 150e-12), sk_lp(18e3, 18e3, 1e-9, 330e-12)}; }
inline Section ic4_section() { return rc_lp(10e3, 750e-12); }   // IC4 inverter's feedback pole, 21 kHz
inline Section leg_section() { return rc_lp(4.7e3 * 330e3 / 334.7e3, 1e-9); }   // the input legs, 34.3 kHz

// ---- ADC (T20 front end, T17 counter) ----------------------------------------------------------------------------
constexpr double kISink = 6.2 / 10e3;          // 0.62 mA (DERIVED; Vbe and diode drop taken as equal)
constexpr double kCHold = 0.0037e-6;           // theory text T6; the drawn label is illegible
constexpr double kSlope = kISink / kCHold;     // V/s at the hold capacitor
constexpr double kLsbV = kSlope / kFosc;       // volts per count (one count per 51.456 MHz edge): 3.26 mV
constexpr double kAdcFsHold = 508 * kLsbV;     // +/- full scale at the hold around the trimmed offset
constexpr double kAdcFsComp = kAdcFsHold / kDiv;   // referred to the compressor output: 5.36 V peak

// ---- DAC (T17): AD7530, 4-quadrant offset binary: V = -REF (2D - 1023) / 1024, REF 0 .. -10 V ----------------------
inline double dac_volts(double code, double ref) { return -ref * (2 * code - 1023) / 1024.0; }

// ---- pots (T20) --------------------------------------------------------------------------------------------------
// Audio taper (HYPOTHESIS: marked LOG, curve not printed; the common 10 % A taper).
inline double log_taper(double rot, double mid = 0.1) {
    const double a = std::pow((1 - mid) / mid, 2.0);
    return (std::pow(a, rot) - 1) / (a - 1);
}
// IC0 output per volt at OUT_NODE. FEEDBACK 10K LIN, the wiper loaded by 10K into IC0's virtual ground (F.B.
// PHASE as drawn) or by 10K + 10K into pin 3 (the other position, x2 non-inverting). Source: 150 + F.B. LEVEL.
inline double feedback_gain(double rot, double r_fb, bool phase_invert = true) {
    rot = std::min(1.0, std::max(0.0, rot));
    const double rs = 150.0 + r_fb;
    const double r_up = (1 - rot) * 10e3, r_dn = rot * 10e3;
    const double r_load = phase_invert ? 10e3 : 20e3;
    const double g_s = 1.0 / rs, g_load = 1.0 / r_load;
    const double g_up = 1.0 / std::max(r_up, 1e-3);
    const double g_dn = rot > 0 ? 1.0 / std::max(r_dn, 1e-3) : 0.0;
    const double a11 = g_s + g_up, a12 = -g_up, a21 = -g_up, a22 = g_up + g_dn + g_load;
    const double det = a11 * a22 - a12 * a21;
    const double v_w = (-a21 * g_s) / det;
    if (phase_invert) return -v_w * 10e3 / 10e3;   // IC0: -R11 / R12 * Vw
    return v_w * 0.5 * 2.0;                        // divider 10K / 10K into pin 3, non-inverting gain 2
}
// INPUT LEVEL 10K LOG from DIFF_OUT to ground, wiper through 10K into IC0 (10K feedback). Inverting.
inline double level_gain(double rot) {
    const double k = log_taper(rot);
    const double r_src = 10e3 * k * (1 - k);
    return -k * 10e3 / (10e3 + r_src);
}

// ---- VCO and the MANUAL law (T21, T4) -------------------------------------------------------------------------------
constexpr double kVdd7 = 12.0;   // IC7 VDD from two unmarked zeners: HYPOTHESIS 12 V
constexpr double kFccw = 16.5e3, kFmid = 33.5e3, kFcw = 67e3;   // T4: MANUAL fully CCW, centre, fully CW at FPLL

inline double solve3_mid(double a[3][4]) {
    for (int i = 0; i < 3; i++) {
        int p = i;
        for (int r = i + 1; r < 3; r++)
            if (std::fabs(a[r][i]) > std::fabs(a[p][i])) p = r;
        if (p != i)
            for (int c = 0; c < 4; c++) std::swap(a[i][c], a[p][c]);
        for (int r = 0; r < 3; r++) {
            if (r == i) continue;
            const double f = a[r][i] / a[i][i];
            for (int c = i; c < 4; c++) a[r][c] -= f * a[i][c];
        }
    }
    return a[1][3] / a[1][1];
}
// MANUAL 1 MEG LIN: VDD -> 10K + MAXF (0-200K) -> top; bottom -> 33K -> GND; the wiper is loaded by 47K to the
// MIDF wiper (20K pot, top through 27K to +12, bottom GND). x = 0 fully CCW .. 1 fully CW.
inline double manual_wiper(double x, double maxf, double midf, double vdd = kVdd7) {
    x = std::min(1.0, std::max(0.0, x));
    const double r_top = 10e3 + maxf, r_bot = 33e3;
    const double r_up = std::max((1 - x) * 1e6, 1e-3), r_dn = std::max(x * 1e6, 1e-3);
    const double m = std::min(1.0, std::max(0.0, midf));
    const double r_lo = m * 20e3, r_hi = (1 - m) * 20e3 + 27e3;
    const double v_m = 12.0 * r_lo / (r_lo + r_hi);
    const double r_m = 47e3 + r_lo * r_hi / (r_lo + r_hi);
    const double gt = 1 / r_top, gu = 1 / r_up, gd = 1 / r_dn, gb = 1 / r_bot, gm = 1 / r_m;
    double a[3][4] = {{gt + gu, -gu, 0.0, gt * vdd}, {-gu, gu + gd + gm, -gd, gm * v_m}, {0.0, -gd, gd + gb, 0.0}};
    return solve3_mid(a);
}
// The VCO is taken as linear, f = f0 + k V9; T4's three MANUAL points fix f0, k and MAXF (MIDF at mid-travel:
// HYPOTHESIS).
struct ManualCal {
    double maxf = 0, midf = 0.5, k = 0, f0 = 0;
};
inline ManualCal calibrate_manual(double midf = 0.5, double vdd = kVdd7) {
    const double target = (kFcw - kFmid) / (kFmid - kFccw);
    auto wipers = [&](double maxf, double& v0, double& vm, double& v1) {
        v0 = manual_wiper(0.0, maxf, midf, vdd), vm = manual_wiper(0.5, maxf, midf, vdd), v1 = manual_wiper(1.0, maxf, midf, vdd);
        return (v1 - vm) / (vm - v0);
    };
    double lo = 0.0, hi = 200e3, v0, vm, v1;
    for (int i = 0; i < 80; i++) {
        const double mid = (lo + hi) / 2;
        if (wipers(mid, v0, vm, v1) > target) lo = mid;
        else hi = mid;
    }
    ManualCal c;
    c.maxf = (lo + hi) / 2;
    c.midf = midf;
    wipers(c.maxf, v0, vm, v1);
    c.k = (kFcw - kFccw) / (v1 - v0);
    c.f0 = kFccw - c.k * v0;
    return c;
}
inline double manual_ratio(const ManualCal& m, double x) { return (m.f0 + m.k * manual_wiper(x, m.maxf, m.midf)) / kFs; }
// KYBD: the PLL runs at 8 x the keyboard frequency (T7, T21 jumper '8').
inline double keyboard_ratio(double f_key) { return 8.0 * f_key / kFs; }

// ---- C.V. (T21: C.V. REMOTE -> 10K / 10K -> IC11c, gain 1 + 10K / (1K + C.V. ADJ) -> 10K -> VCO) -------------------
// Owner's manual p 8: 0 to 7.5 V; C.V. ADJ taken as trimmed so that 7.5 V gives 67 kHz (ratio 2). LM324 on +12:
// its output stops at 10.5 V.
constexpr double kCvMax = 7.5;
inline double cv_gain(const ManualCal& m) { return (kFcw - m.f0) / m.k / kCvMax; }
inline double cv_ratio(const ManualCal& m, double v) {
    const double v9 = std::min(10.5, std::max(0.0, cv_gain(m) * std::min(15.0, std::max(0.0, v))));
    return (m.f0 + m.k * v9) / kFs;
}

// ---- A.F. servo (T21: IC5 14528 monostables, IC6 LM324, IC9a 4066; the A.F.-mode path to the VCO is UNSURE) ---------
constexpr double kAfT = 0.5 * 68e3 * 160e-12;   // 14528 pulse, t = 0.5 R C at 12 V (data-sheet approximation)
constexpr double kAfVr = 12.0 * kAfT * kFs;      // V_R: the FREF pulses averaged by 10K / 1.5 uF
constexpr double kAfTauAvg = 10e3 * 1.5e-6;
constexpr double kAfVmax = 10.5;
// (V_w - V_A) / (V_pol - V_A): the ANTI-FEEDBACK pot (wiper at rot from the V_A end) loaded by 6.8K.
inline double af_kappa(double rot) {
    rot = std::min(1.0, std::max(0.0, rot));
    const double rl = 680.0 + 10e3 * rot;
    const double rr = 10e3 * (1 - rot) + 10e3;
    const double rp = rl * 6.8e3 / (rl + 6.8e3);
    return rp / (rr + rp);
}
inline double vco_freq(const ManualCal& m, double v9) { return m.f0 + m.k * std::min(kAfVmax, std::max(0.0, v9)); }
inline double v9_for(const ManualCal& m, double ratio) { return (ratio * kFs - m.f0) / m.k; }

// ---- calibration (T2-T4) -----------------------------------------------------------------------------------------
constexpr double kVrail = 13.5;   // op-amp swing on +/-15 V: HYPOTHESIS (as the H949 machine)
inline double v_in_limit() { return std::pow(10.0, 4.0 / 20) * 0.7746 * std::sqrt(2.0); }   // +4 dBm sine peak
constexpr double kDacFs = 10.0 * 1023 / 1024;   // REF trimmed to -10 V (T4)
constexpr double kOutPeak = 8.0;                // T3: 16 V p-p at OUT 1 with LIMIT just at threshold

inline double sinc(double x) { return x == 0 ? 1.0 : std::sin(kPi * x) / (kPi * x); }

// T3 INPUT FILTER: HF TRIM for the same level at 12 kHz as at 1 kHz (the whole chain). The drawn values cannot
// meet it (about -3 dB at best): the trim that comes closest, on a 250 ohm grid.
inline double calibrate_hf_trim() {
    auto h = [](double r, double f) {
        return cabs(chain_response(input_lpf_sections(r), f)) * cabs(chain_response(output_sections(), f)) * sinc(f / kFs);
    };
    double best_e = 0, best_r = 0;
    for (int i = 0; i < 81; i++) {
        const double r = 250.0 * i;
        const double e = std::fabs(std::log10(h(r, 12e3) / h(r, 1e3)));
        if (i == 0 || e < best_e || (e == best_e && r < best_r)) best_e = e, best_r = r;
    }
    return best_r;
}

struct Calibration {
    double loop_peak = 0.95;   // HYPOTHESIS: FEEDBACK max, zero delay: peak loop gain 0.95 ("oscillation just ceases")
    double tau = 0.010;        // dbx RMS time: not printed; PLACEHOLDER
    int out_sign = -1;         // the summing amp as drawn (T17): OUT = B - A
    // results
    double hf_trim = 0, ref_c = 1, ref_e = 1, r_fb = 0, k_fwd = 1, loop_shape_peak = 1;
    ManualCal manual;
};
// Compressor ref (+4 dBm with INPUT LEVEL max just reaches ADC full scale), expander ref (that level -> 16 V p-p
// at OUT 1), F.B. LEVEL (FEEDBACK max at zero delay gives a peak loop gain of loop_peak).
inline void calibrate(Calibration& c) {
    c.hf_trim = calibrate_hf_trim();
    const double hf = c.hf_trim;
    const double x_c = v_in_limit() * kLegGain * 1.0;
    const double h_in = cabs(chain_response(input_lpf_sections(hf), 1000.0));
    const double y_c = kAdcFsComp / h_in;
    c.ref_c = dbx_ref_for(true, x_c, y_c);
    const double h_out = cabs(chain_response(output_sections(), 1000.0));
    c.ref_e = dbx_ref_for(false, kDacFs * h_out, kOutPeak);
    c.k_fwd = kOutPeak / x_c;
    double worst = 0.0;
    for (int i = 1; i < 400; i++) {
        const double f = 50.0 * i;
        const double h = cabs(chain_response(input_lpf_sections(hf), f)) / h_in * cabs(chain_response(output_sections(), f)) / h_out *
                         cabs(chain_response({ic4_section()}, f)) * sinc(f / kFs) / sinc(1000.0 / kFs);
        worst = std::max(worst, h);
    }
    c.loop_shape_peak = worst;
    const double target = c.loop_peak / (c.k_fwd * worst);
    double lo = 0.0, hi = 50e3;
    for (int i = 0; i < 60; i++) {
        const double mid = (lo + hi) / 2;
        if (std::fabs(feedback_gain(1.0, mid)) > target) lo = mid;
        else hi = mid;
    }
    c.r_fb = (lo + hi) / 2;
    c.manual = calibrate_manual();
}

}  // namespace an
}  // namespace h910
