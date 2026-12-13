// The TC 2290's converter daughterboard (J5: ADSUM in, DAOUT out), modelled from TC's published
// figures because its schematic is not public (core/SOURCE.md):
//   "Dynamic Differential Conv.", samplerate 1 MHz; -3 dB at 25 kHz, -12 dB at 30 kHz;
//   20-23000 Hz +-0.5 dB; > 100 dB dynamic range; < 0.05 % THD at 1 kHz.
//
// Encoder and decoder are a syllabic-companded delta modulator: one bit per bit clock; the step
// grows while the last six bits agree and decays over 4 ms otherwise; the integrator leaks over
// 1 ms. The decoder rebuilds the step from the bits it reads, which a delay line needs (the step it
// plays back with is the one the signal was recorded with). Six-bit runs are the shortest rule that
// meets the THD figure (three, four and five give 0.09, 0.045 and 0.025 % at 0 dBFS; six 0.02 %);
// the largest step passes a full-scale 23 kHz sine without slope overload; the smallest sets the
// floor (-60 dBFS at 1 kHz gives THD+N -48 dB, a dynamic range of 108 dB).
//
// The reconstruction filter is a 4th-order Chebyshev, 0.5 dB ripple, edge 22.65 kHz, run on a fixed
// 512 kHz grid (the analog filter does not move with the bit clock): -3.0 dB at 25 kHz, -12.3 dB at
// 30 kHz, within +0.5 / -0.2 dB from 20 Hz to 23 kHz (measured through the whole chain). Plain C++17.
#pragma once
#include <cmath>
#include <cstdint>

namespace tc2290 {

struct AdmParams {
    double fs = 1024000.0;      // the bit clock the time constants are counted in (nominal)
    double step_max = 0.1411;   // 2 pi 23 kHz / fs: full scale (1.0) at 23 kHz
    double step_min = 4.0e-5;
    double syllabic_ms = 4.0;
    double leak_ms = 1.0;
    int run = 6;
};

// One end of the delta modulator. The encoder's local decoder and the playback decoder are the same.
struct Adm {
    double y = 0, v = 0;
    uint32_t hist = 0, mask = 63;
    double beta = 0, alpha = 0, smin = 0, srange = 0;

    void setup(const AdmParams& p) {
        mask = (1u << p.run) - 1;
        beta = std::exp(-1.0 / (p.fs * p.syllabic_ms * 1e-3));
        alpha = std::exp(-1.0 / (p.fs * p.leak_ms * 1e-3));
        smin = p.step_min;
        srange = p.step_max - p.step_min;
        y = v = 0;
        hist = 0;
    }
    // One bit in, the reconstruction after it out.
    inline double bit(int b) {
        hist = ((hist << 1) | uint32_t(b)) & mask;
        const double coinc = (hist == 0 || hist == mask) ? 1.0 : 0.0;
        v = beta * v + (1.0 - beta) * coinc;
        const double s = smin + srange * v;
        y = alpha * y + (b ? s : -s);
        return y;
    }
    // The encoder: compare, then follow its own bit.
    inline int encode(double x) {
        const int b = x > y ? 1 : 0;
        bit(b);
        return b;
    }
};

// Biquad, transposed direct form II.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    inline double run(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0; }
};

// 4th-order Chebyshev type I low-pass (ripple in dB, edge fp) at rate fs, bilinear prewarped at fp.
// Scaled so the ripple's peaks are 0 dB (DC sits at -ripple).
inline void chebyshev4(double fs, double fp, double ripple_db, Biquad out[2]) {
    const double pi = 3.14159265358979323846;
    const double eps = std::sqrt(std::pow(10.0, ripple_db / 10.0) - 1.0);
    const int n = 4;
    const double mu = std::asinh(1.0 / eps) / n;
    const double wp = 2.0 * fs * std::tan(pi * fp / fs);
    const double k = 2.0 * fs;
    for (int i = 0; i < 2; i++) {
        const double th = pi * (2.0 * i + 1) / (2.0 * n);
        const double sr = -std::sinh(mu) * std::sin(th) * wp;
        const double si = std::cosh(mu) * std::cos(th) * wp;
        const double w2 = sr * sr + si * si, a = -2.0 * sr;
        const double d = k * k + a * k + w2;
        Biquad& q = out[i];
        q.b0 = w2 / d, q.b1 = 2 * w2 / d, q.b2 = w2 / d;
        q.a1 = (2 * w2 - 2 * k * k) / d;
        q.a2 = (k * k - a * k + w2) / d;
        q.reset();
    }
    const double g = 1.0 / std::sqrt(1.0 + eps * eps);
    out[0].b0 *= g, out[0].b1 *= g, out[0].b2 *= g;
}

// One-pole RC sections at a fixed rate (impulse-invariant pole, unity DC / HF gain).
struct OnePole {
    double a = 0, y = 0;
    void set_tau(double fs, double tau_s) { a = tau_s > 0 ? std::exp(-1.0 / (fs * tau_s)) : 0.0; }
    void set_hz(double fs, double hz) { set_tau(fs, 1.0 / (2.0 * 3.14159265358979323846 * hz)); }
    inline double lp(double x) { return y = x + a * (y - x); }
    inline double hp(double x) { return x - lp(x); }
};

}  // namespace tc2290
