// bridge_response: the rate bridge's frequency response and alias rejection, ROM-free. A sine goes in at the
// host's rate and comes back through a pass-through render at the machine's rate; its level is fitted by
// least squares after the bridge has settled. For the alias, the render makes a tone above the host's
// Nyquist on the internal side, and its level is fitted at the frequency it folds to.
//
// The limits are the ones machines are held to when they choose their taps (a 44.1 kHz host: no more than
// 0.3 dB down at 15 kHz, and a tone folding to 15 kHz at least 60 dB down). Measured when written:
//   192 kHz, 64 taps (SG323):  -0.27 dB at 15 kHz, alias -89 dB  (32 taps: -1.78 dB, -28 dB)
//   134 kHz, 64 taps (H910):   -0.01 dB,           alias -93 dB  (32 taps: -0.88 dB, -51 dB)
//    96 kHz, 32 taps (SST-282, V-Verb): -0.27 dB,  alias -89 dB
#include "../core/rate_bridge.hpp"
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fails = 0;

void check(bool ok, const char* what, double got, double limit) {
    std::printf("  %s %s: %.3f dB (limit %g)\n", ok ? "ok  " : "FAIL", what, got, limit);
    if (!ok) fails++;
}

double level(const std::vector<float>& x, size_t a, size_t b, double f, double fs) {
    double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0;
    for (size_t n = a; n < b; n++) {
        double w = 2 * M_PI * f * double(n) / fs, c = std::cos(w), s = std::sin(w);
        cc += c * c, ss += s * s, cs += c * s, xc += x[n] * c, xs += x[n] * s;
    }
    double det = cc * ss - cs * cs, A = (xc * ss - xs * cs) / det, B = (xs * cc - xc * cs) / det;
    return std::sqrt(A * A + B * B);
}

// dB from input to output: a host tone at f_host, or (f_host = 0) an internal tone at f_int
template <int Taps>
double gain(int host, long internal, double f_host, double f_int) {
    kit::RateBridgeT<Taps> b;
    const int blk = 512, n = host / 4;
    b.setup(host, blk, internal, 1, 0.0, 1);
    std::vector<float> in(size_t(n), 0.0f), l(size_t(n), 0.0f), r(size_t(n), 0.0f);
    if (f_host > 0)
        for (int i = 0; i < n; i++) in[size_t(i)] = float(0.5 * std::sin(2 * M_PI * f_host * i / host));
    uint64_t k = 0;
    auto render = [&](const float* const* x, float* ol, float* orr, int c) {
        for (int i = 0; i < c; i++)
            ol[i] = orr[i] = f_int > 0 ? float(0.5 * std::sin(2 * M_PI * f_int * double(k + uint64_t(i)) / double(internal)))
                                       : x[0][i];
        k += uint64_t(c);
    };
    for (int d = 0; d < n; d += blk) {
        const float* ip[1] = {in.data() + d};
        b.process(ip, l.data() + d, r.data() + d, std::min(blk, n - d), render);
    }
    double fold = f_host > 0 ? f_host : std::fabs(f_int - host * std::round(f_int / host));
    return 20 * std::log10(level(l, size_t(n / 4), size_t(n), fold, host) / 0.5);
}

template <int Taps>
void ratio(const char* name, long internal) {
    std::printf("%s: %ld Hz inside, %d taps, 44.1 kHz host\n", name, internal, Taps);
    double g1 = gain<Taps>(44100, internal, 1000, 0), g15 = gain<Taps>(44100, internal, 15000, 0);
    double alias = gain<Taps>(44100, internal, 0, 44100 - 15000);
    check(std::fabs(g1) < 0.01, "1 kHz", g1, 0.01);
    check(g15 > -0.3 && g15 < 0.05, "15 kHz", g15, -0.3);
    check(alias < -60, "29.1 kHz folding to 15 kHz", alias, -60);
}

}  // namespace

int main() {
    ratio<64>("SG323", 192000);
    ratio<64>("H910", 134000);
    ratio<32>("SST-282, V-Verb", 96000);
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
