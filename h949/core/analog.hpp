// Eventide H949 analog stages, from the component values on the HA931 / HD921 / HP941 sheets.
//
// A C++ port of the H949 research project's eventide-h949/emu/analog.py, statement for statement (the
// complex arithmetic follows CPython's, so that coefficients agree with the Python model to rounding).
// Each stage is an exact s-domain transfer function of the drawn circuit (ideal op amps), discretised by
// the bilinear transform at the oversampled rate. Values not printed on the sheets are marked HYPOTHESIS
// here and in core/SOURCE.md. The filter toolkit and the dbx 303C card are shared with the H910
// (shared/core/sdomain.hpp, shared/chips/dbx303c/).
//
// Coefficient design (Chain::design, DbxCard::design, eq_network) allocates and runs on the control
// thread; Chain::operator() and DbxCard::operator() run on the audio thread and neither allocate nor lock.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "../../shared/chips/dbx303c/dbx303c.hpp"
#include "../../shared/core/sdomain.hpp"

namespace h949 {
namespace an {

using namespace kit::an;

// ---- HA931 Cauer low-pass sections (sheets 1-2) ------------------------------------------------------
constexpr double C0033 = 0.0033e-6;
// GIC low-pass-notch biquad; rs / ths = Thevenin source resistance / ratio of a divider feeding it.
inline Section gic_lpn(double r1, double r2, double r3, double r4, double r5, double c1, double c2, double rs = 0.0, double ths = 1.0) {
    const double r3e = r3 * r4 / r5, k = c1 * c2 * r2 * r3e;
    if (rs == 0.0) return {{1 + r2 / r1, 0.0, k}, {1.0, c2 * r2 * r3e / r1, k}};
    return {{ths * (r1 + r2), 0.0, ths * r1 * k}, {r1, c2 * r2 * (r3e + rs), (r1 + rs) * k}};
}
inline Section rc_sallen_key(double ra, double cp, double rb, double cf, double rc, double cg) {
    return {{1.0}, {1.0, ra * cp + cg * (ra + rb + rc), cg * cf * rc * (ra + rb) + ra * cp * cg * (rb + rc), ra * rb * rc * cp * cg * cf}};
}
inline std::vector<Section> input_lpf_sections() {
    const double rs = 976.0 * 140.0 / (976.0 + 140.0);
    return {gic_lpn(15e3, 8.66e3, 976.0, 976.0, 976.0, C0033, C0033),
            gic_lpn(2.94e3, 24.9e3, 464.0, 576.0, 576.0, C0033, C0033, rs, 140.0 / (976.0 + 140.0)),
            rc_sallen_key(1.5e3, 0.01e-6, 1.5e3, 0.044e-6, 1.5e3, 500e-12)};
}
// HD921 MDAC / DDAC -> HA931 sheet 2: the 576 / 576 divider, the same two GIC sections and RC +
// Sallen-Key, 510 pF (input: 500 pF) in the Sallen-Key.
inline std::vector<Section> output_lpf_sections() {
    const double rs = 976.0 * 140.0 / (976.0 + 140.0);
    return {gic_lpn(15e3, 8.66e3, 976.0, 976.0, 976.0, C0033, C0033, 288.0, 0.5),
            gic_lpn(2.94e3, 24.9e3, 464.0, 576.0, 576.0, C0033, C0033, rs, 140.0 / (976.0 + 140.0)),
            rc_sallen_key(1.5e3, 0.01e-6, 1.5e3, 0.044e-6, 1.5e3, 510e-12)};
}

// ---- HP941 feedback summer and EQ (PDF p34) ------------------------------------------------------------
// Audio taper: fraction of resistance from the CCW end at rotation 0..1, `mid` at half rotation.
// HYPOTHESIS: the pots are marked LOG; the curve is not printed. 10 % at mid is the common A taper.
inline double a_taper(double rot, double mid = 0.1) {
    const double a = std::pow((1 - mid) / mid, 2.0);
    return (std::pow(a, rot) - 1) / (a - 1);
}
// MAIN FB / DLY FB: 10k linear pot (top = the output, bottom = ground), wiper into 10k at IC9A's virtual
// ground, 4.7k feedback (CONFIRMED values): the voltage gain to IC9A's output (inverting).
inline double fb_pot_gain(double x) { return -4.7e3 * x / (10e3 + 10e3 * x * (1 - x)); }

inline Cx cdet(std::vector<std::vector<Cx>> m) {
    const size_t n = m.size();
    Cx d(1, 0);
    for (size_t k = 0; k < n; k++) {
        size_t piv = k;
        for (size_t i = k + 1; i < n; i++)
            if (cabs(m[i][k]) > cabs(m[piv][k])) piv = i;
        if (cabs(m[piv][k]) == 0) return Cx(0, 0);
        if (piv != k) {
            std::swap(m[k], m[piv]);
            d = Cx(-d.re, -d.im);
        }
        d = d * m[k][k];
        for (size_t i = k + 1; i < n; i++) {
            const Cx f = m[i][k] / m[k][k];
            if (f.re != 0 || f.im != 0)
                for (size_t j = k; j < n; j++) m[i][j] = m[i][j] - f * m[k][j];
        }
    }
    return d;
}

struct Elem {
    int a, c;   // node indices; -1 = ground, -2 = the source
    bool cap;
    double v;
};
// Exact V(out) / V(src) of an R / C network as polynomials in s, by evaluating the nodal determinants on
// a circle in s / w0 and transforming back (the degree is at most the number of capacitors).
inline std::pair<Poly, Poly> nodal_poly(const std::vector<Elem>& elems, int nodes, int out, double w0 = 2 * kPi * 1000.0, int npts = 32) {
    std::vector<Cx> dn, nn;
    for (int i = 0; i < npts; i++) {
        const Cx z(std::cos(2 * kPi * i / npts), std::sin(2 * kPi * i / npts));
        const Cx s = w0 * z;
        std::vector<std::vector<Cx>> y(size_t(nodes), std::vector<Cx>(size_t(nodes), Cx(0, 0)));
        std::vector<Cx> b(size_t(nodes), Cx(0, 0));
        for (auto& e : elems) {
            const Cx g = e.cap ? e.v * s : Cx(1.0 / e.v, 0);
            const int ends[2][2] = {{e.a, e.c}, {e.c, e.a}};
            for (auto& pq : ends) {
                const int p = pq[0], q = pq[1];
                if (p < 0) continue;
                y[size_t(p)][size_t(p)] = y[size_t(p)][size_t(p)] + g;
                if (q >= 0) y[size_t(p)][size_t(q)] = y[size_t(p)][size_t(q)] - g;
                else if (q == -2) b[size_t(p)] = b[size_t(p)] + g;
            }
        }
        dn.push_back(cdet(y));
        auto yk = y;
        for (int r = 0; r < nodes; r++) yk[size_t(r)][size_t(out)] = b[size_t(r)];
        nn.push_back(cdet(yk));
    }
    auto coeffs = [&](const std::vector<Cx>& vals) {
        Poly oc;
        for (int j = 0; j < npts / 2; j++) {
            Cx acc(0, 0);
            for (int i = 0; i < npts; i++) acc = acc + vals[size_t(i)] * Cx(std::cos(-2 * kPi * i * j / npts), std::sin(-2 * kPi * i * j / npts));
            acc = acc / Cx(double(npts), 0);
            oc.push_back(acc.re / std::pow(w0, double(j)));
        }
        for (;;) {
            if (oc.size() <= 1) break;
            double mx = 0;
            for (size_t i = 0; i < oc.size(); i++) mx = std::max(mx, std::fabs(oc[i]) * std::pow(w0, double(i)));
            if (std::fabs(oc.back()) < 1e-12 * mx / std::pow(w0, double(oc.size() - 1))) oc.pop_back();
            else break;
        }
        return oc;
    };
    return {coeffs(nn), coeffs(dn)};
}

// EQ OUT / IC9A output for EQ LOW / EQ HIGH rotations 0 (CCW, cut) .. 1 (CW, boost). CW = wiper to the top
// (from the owner's manual: CCW cuts, CW boosts). Pot law a_taper from the CCW (bottom) end.
inline Section eq_network(double low_rot, double high_rot, double c_low = 0.033e-6) {
    const double eps = 1.0, P = 100e3;
    const double bl = 1.0 - a_taper(low_rot), th = 1.0 - a_taper(high_rot);
    enum { T, BLt, W1, BLb, M, TH, K, B, N };
    constexpr int G = -1, S = -2;
    const std::vector<Elem> e = {
        {S, T, true, 0.1e-6},        {T, BLt, false, 10e3},
        {BLt, W1, true, c_low},      {BLt, W1, false, std::max(eps, P * bl)},
        {W1, BLb, true, 0.33e-6},    {W1, BLb, false, std::max(eps, P * (1 - bl))},
        {BLb, G, false, 1e3},        {W1, M, false, 1e3},
        {T, TH, true, 0.015e-6},     {TH, K, false, 10e3},
        {K, M, false, 10e3},         {TH, M, false, std::max(eps, P * th)},
        {M, B, false, 1e3},          {M, B, false, std::max(eps, P * (1 - th))},
        {B, G, true, 0.1e-6},        {M, G, false, 1e3},
    };
    auto [num, den] = nodal_poly(e, N, M);
    // IC9B: -10k || 0.001 uF over the 1k from M: EQ OUT = -10 V(M) / (1 + s 1e-5)
    for (auto& c : num) c *= -10.0;
    return {num, pmul(den, {1.0, 1e-5})};
}

}  // namespace an
}  // namespace h949
