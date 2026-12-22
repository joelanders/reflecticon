// resampler_check: kit::ResamplerT (shared/core/resampler.hpp), the stage every machine's rate bridge is built
// from, measured on its own at rates the machines run: 40 kHz <-> 48 kHz, and 29,296.875 Hz (the DN780's,
// given in eighths of a hertz: 234375 with rate_unit 8) <-> 44.1 kHz, both up and down, with 32 and 64 taps a
// phase. Ported from the 224 plugin's measurements (224/juce-plugin/tests/resampler/resampler_quality.cpp, same
// author). Needs no ROMs; runs on every pull request (ctest), also under the sanitizers.
//
// Each stage must give
//   - unity gain at DC in every phase (a long run of DC through every phase in turn comes out as DC);
//   - the delay latency() reports: measured from the phase of a 50 Hz tone (a linear-phase filter delays every
//     frequency alike), within 0.01 output samples;
//   - the same output in any block sizes, and k outputs or more from inputs_needed(k) inputs, which is the
//     fewest that make k (what the rate bridge counts on);
//   - a flat passband and a stopband: an alias or image of a 0 dBFS tone, where the filter is to reject it, at
//     least as far down as the limits in main(), which today's filter meets with a margin. The edges are each
//     stage's own: the transition band is about 0.16 x the filter's input rate wide (Kaiser, beta 8) over 32
//     taps, half that over 64, centred on 0.9 x the lower Nyquist frequency.
#include "../core/resampler.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int fails = 0;
void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) fails++;
}

struct Fit {
    double amplitude = 0, phase = 0;   // of amplitude cos(w k + phase)
    double residual = 0, rms = 0;      // RMS of what the fit leaves, and of the window
};

// Least squares a cos(w k) + b sin(w k) + c over y[from, to).
Fit fit_tone(const std::vector<float>& y, double w, size_t from, size_t to) {
    double m[3][3] = {}, v[3] = {};
    for (size_t k = from; k < to; k++) {
        const double b[3] = {std::cos(w * double(k)), std::sin(w * double(k)), 1.0};
        for (int i = 0; i < 3; i++) {
            v[i] += b[i] * double(y[k]);
            for (int j = 0; j < 3; j++) m[i][j] += b[i] * b[j];
        }
    }
    for (int i = 0; i < 3; i++) {   // Gaussian elimination with partial pivoting
        int p = i;
        for (int r = i + 1; r < 3; r++)
            if (std::fabs(m[r][i]) > std::fabs(m[p][i])) p = r;
        for (int j = 0; j < 3; j++) std::swap(m[i][j], m[p][j]);
        std::swap(v[i], v[p]);
        for (int r = i + 1; r < 3; r++) {
            const double f = m[r][i] / m[i][i];
            for (int j = i; j < 3; j++) m[r][j] -= f * m[i][j];
            v[r] -= f * v[i];
        }
    }
    double x[3] = {};
    for (int i = 2; i >= 0; i--) {
        double s = v[i];
        for (int j = i + 1; j < 3; j++) s -= m[i][j] * x[j];
        x[i] = s / m[i][i];
    }
    Fit f;
    f.amplitude = std::hypot(x[0], x[1]);
    f.phase = std::atan2(-x[1], x[0]);
    double r2 = 0, y2 = 0;
    for (size_t k = from; k < to; k++) {
        const double e = double(y[k]) - (x[0] * std::cos(w * double(k)) + x[1] * std::sin(w * double(k)) + x[2]);
        r2 += e * e;
        y2 += double(y[k]) * double(y[k]);
    }
    f.residual = std::sqrt(r2 / double(to - from));
    f.rms = std::sqrt(y2 / double(to - from));
    return f;
}

double db(double x) { return x > 0 ? 20.0 * std::log10(x) : -400.0; }

// One stage: rates in `unit`s per hertz, as setup() takes them.
struct Stage {
    long in, out;   // in units
    double unit;
    double in_hz() const { return double(in) / unit; }
    double out_hz() const { return double(out) / unit; }
    std::string name() const {
        char b[96];
        std::snprintf(b, sizeof b, "%.3f Hz -> %.3f Hz", in_hz(), out_hz());
        return b;
    }
};

template <int Taps>
std::vector<float> run(const Stage& s, const std::vector<float>& x, const std::vector<int>& blocks = {512}) {
    kit::ResamplerT<Taps> r;
    const int most = *std::max_element(blocks.begin(), blocks.end());
    r.setup(s.in, s.out, most, 0, s.unit);
    std::vector<float> y(size_t(double(x.size()) * s.out_hz() / s.in_hz()) + size_t(4 * most) + 64);
    size_t made = 0, b = 0;
    for (size_t i = 0; i < x.size();) {
        const int n = int(std::min<size_t>(size_t(blocks[b++ % blocks.size()]), x.size() - i));
        made += size_t(r.process(x.data() + i, n, y.data() + made));
        i += size_t(n);
    }
    y.resize(made);
    return y;
}

std::vector<float> sine(double f, double rate, size_t n, double amp) {
    std::vector<float> x(n);
    for (size_t i = 0; i < n; i++) x[i] = float(amp * std::sin(2 * M_PI * f * double(i) / rate));
    return x;
}

template <int Taps>
Fit tone(const Stage& s, double f, double amp, double seconds) {
    const auto y = run<Taps>(s, sine(f, s.in_hz(), size_t(seconds * s.in_hz()), amp));
    return fit_tone(y, 2 * M_PI * f / s.out_hz(), size_t(s.out_hz() / 10), y.size() - 2 * Taps);
}

template <int Taps>
void measure(const Stage& s, double pass_hz, double ripple_limit, double stop_hz, double stop_limit) {
    std::printf("== %d taps, %s\n", Taps, s.name().c_str());
    const double lower = 0.5 * std::min(s.in_hz(), s.out_hz());

    {   // DC through every phase: the run is longer than up (out / gcd) outputs
        const auto y = run<Taps>(s, std::vector<float>(size_t(s.in_hz() * 1.2), 0.5f));
        double worst = 0;
        for (size_t k = size_t(Taps) * 4; k < y.size(); k++) worst = std::max(worst, std::fabs(double(y[k]) / 0.5 - 1.0));
        char b[128];
        std::snprintf(b, sizeof b, "DC gain 1 in every phase: worst %.2e off over %zu outputs", worst, y.size());
        check(worst < 1e-5, b);
    }
    {   // the delay latency() gives, from the phase of a 50 Hz tone: sin(w t) = cos(w t - pi/2)
        kit::ResamplerT<Taps> r;
        r.setup(s.in, s.out, 512, 0, s.unit);
        const Fit m = tone<Taps>(s, 50.0, 0.5, 1.5);
        const double w = 2 * M_PI * 50.0 / s.out_hz();
        double lag = -(m.phase + M_PI / 2);
        while (lag < -0.01) lag += 2 * M_PI;
        while (lag >= 2 * M_PI - 0.01) lag -= 2 * M_PI;
        const double measured = lag / w;
        char b[160];
        std::snprintf(b, sizeof b, "delay %.4f output samples, latency() %.4f", measured, r.latency());
        check(std::fabs(measured - r.latency()) < 0.01, b);
    }
    {   // any block sizes, the same samples; inputs_needed(k), the fewest inputs for k outputs
        const auto x = sine(997.0, s.in_hz(), size_t(s.in_hz() / 2), 0.7);
        const auto a = run<Taps>(s, x, {512});
        const auto b = run<Taps>(s, x, {1, 7, 333, 64, 2, 509, 128, 31});
        const size_t n = std::min(a.size(), b.size());
        check(n > a.size() - 4 && std::equal(a.begin(), a.begin() + long(n), b.begin()), "the same output in any block sizes");
        kit::ResamplerT<Taps> r;
        r.setup(s.in, s.out, 4096, 0, s.unit);
        std::vector<float> out(8192);
        bool enough = true, fewest = true;
        size_t at = 0;
        for (int k : {1, 5, 64, 300, 2, 1000, 17}) {
            const int need = r.inputs_needed(k);
            if (need > 0) {   // one input fewer makes fewer than k
                auto less = r;
                fewest = fewest && less.process(x.data() + at, need - 1, out.data()) < k;
            }
            enough = enough && r.process(x.data() + at, need, out.data()) >= k;
            at += size_t(need);
        }
        check(enough && fewest, "inputs_needed(k) is the fewest inputs that make k outputs (the rate bridge's count)");
    }
    {   // passband: 20 Hz to pass_hz
        double lo = 1e9, hi = -1e9;
        for (double f = 20; f <= pass_hz; f = f * 1.12 > pass_hz && f < pass_hz ? pass_hz : f * 1.12) {
            const double g = db(tone<Taps>(s, f, 1.0, 0.4).amplitude);
            lo = std::min(lo, g), hi = std::max(hi, g);
        }
        char b[128];
        std::snprintf(b, sizeof b, "passband 20 Hz-%.0f Hz: %+.4f to %+.4f dB (limit +-%.3f dB)", pass_hz, lo, hi, ripple_limit);
        check(hi - lo < ripple_limit && hi < ripple_limit && lo > -ripple_limit, b);
    }
    {   // stopband: what is rejected lies at or above stop_hz. Down: tones there fold into the output; up: in-band
        // tones whose image (in - f) lands there. The level is of the unwanted part alone.
        double worst = -400, worst_f = 0;
        const double in_nyq = 0.5 * s.in_hz(), out_nyq = 0.5 * s.out_hz();
        for (double f = 0.5 * lower; f < in_nyq - 20; f += 97) {
            const double rejected = s.in_hz() > s.out_hz() ? f : s.in_hz() - f;
            if (rejected < stop_hz) continue;
            const Fit m = tone<Taps>(s, f, 1.0, 0.3);
            const double level = db((f >= out_nyq ? m.rms : m.residual) * std::sqrt(2.0));
            if (level > worst) worst = level, worst_f = f;
        }
        char b[160];
        std::snprintf(b, sizeof b, "stopband (from %.0f Hz): worst %.1f dBFS, a 0 dBFS tone at %.0f Hz (limit %.0f)", stop_hz, worst,
                      worst_f, stop_limit);
        check(worst < stop_limit, b);
    }
}

}  // namespace

int main() {
    const Stage up{40000, 48000, 1}, down{48000, 40000, 1};
    const Stage dn_up{234375, 352800, 8}, dn_down{352800, 234375, 8};   // 29,296.875 Hz <-> 44.1 kHz, in eighths of a hertz
    // passband edge, its limit (dB either way), stopband start, its limit (dBFS)
    measure<32>(up, 14000, 0.01, 22000, -70);
    measure<32>(down, 14000, 0.01, 22000, -70);
    measure<32>(dn_up, 10000, 0.01, 16000, -70);
    measure<32>(dn_down, 9000, 0.01, 17500, -70);
    measure<64>(up, 16000, 0.01, 22000, -75);
    measure<64>(down, 16000, 0.01, 22000, -75);
    measure<64>(dn_up, 11000, 0.01, 16000, -75);
    measure<64>(dn_down, 11000, 0.01, 16000, -75);
    std::printf(fails ? "resampler_check: %d FAILED\n" : "resampler_check: all passed\n", fails);
    return fails ? 1 : 0;
}
