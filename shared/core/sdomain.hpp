// s-domain filter design for the analog stages of a machine modelled from its schematics: polynomials,
// frequency responses, the bilinear transform, factoring into first- and second-order sections, and the
// IIR cascade that runs them.
//
// Moved here from h949/core/analog.hpp (2026-12-10) when the H910 became the second machine to use it,
// unchanged. It is a C++ port of the H949 research project's eventide-h949/emu/analog.py, statement for
// statement; the complex arithmetic follows CPython's, so that coefficients agree with the Python models
// to rounding.
//
// Coefficient design (Chain::design) allocates and runs on the control thread; Chain::operator() runs on
// the audio thread and neither allocates nor locks.
#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace kit {
namespace an {

constexpr double kPi = 3.141592653589793;
using Poly = std::vector<double>;   // coefficients, lowest power first

// ---- complex numbers as CPython computes them ------------------------------------------------------
struct Cx {
    double re = 0, im = 0;
    Cx() = default;
    constexpr Cx(double r, double i = 0) : re(r), im(i) {}
};
inline Cx operator+(Cx a, Cx b) { return {a.re + b.re, a.im + b.im}; }
inline Cx operator-(Cx a, Cx b) { return {a.re - b.re, a.im - b.im}; }
inline Cx operator*(Cx a, Cx b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
inline Cx operator*(double c, Cx b) { return {c * b.re, c * b.im}; }
inline Cx operator/(Cx a, Cx b) {   // CPython's c_quot (Smith's method)
    const double abr = std::fabs(b.re), abi = std::fabs(b.im);
    if (abr >= abi) {
        if (abr == 0) return {NAN, NAN};
        const double ratio = b.im / b.re, denom = b.re + b.im * ratio;
        return {(a.re + a.im * ratio) / denom, (a.im - a.re * ratio) / denom};
    }
    const double ratio = b.re / b.im, denom = b.re * ratio + b.im;
    return {(a.re * ratio + a.im) / denom, (a.im * ratio - a.re) / denom};
}
inline double cabs(Cx a) { return std::hypot(a.re, a.im); }
inline Cx conj(Cx a) { return {a.re, -a.im}; }
inline Cx cpow(Cx x, int n) {   // CPython's c_powu (integer exponents)
    Cx r(1, 0), p = x;
    for (long mask = 1; mask > 0 && n >= mask; mask <<= 1) {
        if (n & mask) r = r * p;
        p = p * p;
    }
    return r;
}

// ---- polynomials -------------------------------------------------------------------------------------
inline Poly pmul(const Poly& a, const Poly& b) {
    Poly out(a.size() + b.size() - 1, 0.0);
    for (size_t i = 0; i < a.size(); i++)
        for (size_t j = 0; j < b.size(); j++) out[i + j] += a[i] * b[j];
    return out;
}
inline Poly ppow(const Poly& a, int n) {
    Poly out{1.0};
    for (int i = 0; i < n; i++) out = pmul(out, a);
    return out;
}
inline Cx polyval(const Poly& p, Cx s) {   // sum(c * s ** i), as the Python sums it
    Cx acc(0, 0);
    for (size_t i = 0; i < p.size(); i++) acc = acc + p[i] * cpow(s, int(i));
    return acc;
}
inline Cx freqz_s(const Poly& num, const Poly& den, double f) {
    const Cx s(0, 2 * kPi * f);
    return polyval(num, s) / polyval(den, s);
}
using Section = std::pair<Poly, Poly>;
inline Cx chain_response(const std::vector<Section>& secs, double f) {
    Cx h(1, 0);
    for (auto& [n, d] : secs) h = h * freqz_s(n, d, f);
    return h;
}

// s-domain num/den -> z-domain (b, a) in powers of z^-1, a[0] = 1; prewarped at f_warp when > 0.
inline std::pair<Poly, Poly> bilinear(const Poly& num, const Poly& den, double fs, double f_warp = 0) {
    const int m = int(std::max(num.size(), den.size())) - 1;
    const double k = f_warp > 0 ? 2 * kPi * f_warp / std::tan(kPi * f_warp / fs) : 2 * fs;
    const Poly zm{1.0, -1.0}, zp{1.0, 1.0};
    auto conv = [&](const Poly& p) {
        Poly out(size_t(m + 1), 0.0);
        for (size_t i = 0; i < p.size(); i++) {
            if (p[i] == 0.0) continue;
            const Poly term = pmul(ppow(zm, int(i)), ppow(zp, m - int(i)));
            for (size_t j = 0; j < term.size(); j++) out[j] += p[i] * std::pow(k, double(i)) * term[j];
        }
        return out;
    };
    Poly b = conv(num), a = conv(den);
    const double a0 = a[0];
    for (auto& x : b) x /= a0;
    for (auto& x : a) x /= a0;
    return {b, a};
}

// Direct form II transposed, up to order kMaxOrder; fixed storage (audio thread).
struct Iir {
    static constexpr int kMax = 8;
    int nb = 1, na = 1, n = 1;
    double b[kMax] = {1}, a[kMax] = {1}, z[kMax] = {0};
    void set(const Poly& bb, const Poly& aa) {
        nb = int(std::min<size_t>(bb.size(), kMax));
        na = int(std::min<size_t>(aa.size(), kMax));
        n = std::max(nb, na);
        for (int i = 0; i < kMax; i++) b[i] = i < nb ? bb[size_t(i)] : 0.0, a[i] = i < na ? aa[size_t(i)] : 0.0;
    }
    void clear() { std::fill(z, z + kMax, 0.0); }
    double operator()(double x) {
        const double y = b[0] * x + z[0];
        for (int i = 1; i < n; i++) z[i - 1] = (i < nb ? b[i] : 0.0) * x - (i < na ? a[i] : 0.0) * y + (i < n - 1 ? z[i] : 0.0);
        return y;
    }
};

// A cascade of sections, each discretised on its own (2nd-order ones warped at their pole frequency so
// the notch / peak land where the analog ones are).
struct Chain {
    static constexpr int kMaxSec = 8;
    int ns = 0;
    Iir f[kMaxSec];
    double gain = 1.0;
    void design(const std::vector<Section>& secs, double fs, double g = 1.0) {
        ns = int(std::min<size_t>(secs.size(), kMaxSec));
        for (int i = 0; i < ns; i++) {
            const auto& [num, den] = secs[size_t(i)];
            double fp = 0;
            if (den.size() == 3 && den[2] != 0 && den[0] > 0) fp = std::sqrt(den[0] / den[2]) / (2 * kPi);
            if (fp >= 0.45 * fs) fp = 0;
            auto [b, a] = bilinear(num, den, fs, fp);
            f[i].set(b, a);
        }
        gain = g;
    }
    // new coefficients, the filter states kept (a knob turned while audio runs)
    void take_coefficients(const Chain& o) {
        for (int i = 0; i < kMaxSec; i++) {
            double z[Iir::kMax];
            std::copy(f[i].z, f[i].z + Iir::kMax, z);
            f[i] = o.f[i];
            std::copy(z, z + Iir::kMax, f[i].z);
        }
        ns = o.ns;
        gain = o.gain;
    }
    void clear() {
        for (auto& s : f) s.clear();
    }
    double operator()(double x) {
        x *= gain;
        for (int i = 0; i < ns; i++) x = f[i](x);
        return x;
    }
};

// ---- factoring into first- and second-order sections -------------------------------------------------
// Roots of a real polynomial by Durand-Kerner, in a scaled variable for conditioning.
inline std::vector<Cx> poly_roots(Poly p) {
    while (p.size() > 1 && p.back() == 0.0) p.pop_back();
    const int n = int(p.size()) - 1;
    if (n < 1) return {};
    size_t nz = 0;
    while (p[nz] == 0.0) nz++;
    Poly q(p.begin() + long(nz), p.end());
    const int m = int(q.size()) - 1;
    std::vector<Cx> roots(nz, Cx(0, 0));
    if (m < 1) return roots;
    const double sc = std::pow(std::fabs(q[0] / q.back()), 1.0 / m);
    Poly qs(q.size());
    for (size_t i = 0; i < q.size(); i++) qs[i] = q[i] * std::pow(sc, double(i));
    const double top = qs.back();
    for (auto& c : qs) c = c / top;
    std::vector<Cx> z(static_cast<size_t>(m)), nz_(static_cast<size_t>(m));
    for (int k = 0; k < m; k++) z[size_t(k)] = cpow(Cx(0.4, 0.9), k);
    for (int it = 0; it < 500; it++) {
        double worst = 0;
        for (int i = 0; i < m; i++) {
            const Cx num = polyval(qs, z[size_t(i)]);
            Cx den(1, 0);
            for (int j = 0; j < m; j++)
                if (j != i) den = den * (z[size_t(i)] - z[size_t(j)]);
            nz_[size_t(i)] = z[size_t(i)] - num / den;
            worst = std::max(worst, cabs(nz_[size_t(i)] - z[size_t(i)]));
        }
        z = nz_;
        if (worst < 1e-14) break;
    }
    for (auto& r : z) roots.push_back(sc * r);
    return roots;
}

// num / den -> real first- and second-order sections, poles paired with the nearest zeros by size.
inline std::vector<Section> to_sections(const Poly& num, const Poly& den) {
    auto group = [](std::vector<Cx> rs) {
        std::stable_sort(rs.begin(), rs.end(), [](Cx a, Cx b) { return cabs(a) < cabs(b); });
        std::vector<Poly> out;
        std::vector<bool> used(rs.size(), false);
        for (size_t i = 0; i < rs.size(); i++) {
            if (used[i]) continue;
            used[i] = true;
            const Cx r = rs[i];
            if (std::fabs(r.im) > 1e-9 * std::max(1.0, cabs(r))) {
                size_t best = rs.size();
                double bd = 0;
                for (size_t j = 0; j < rs.size(); j++)
                    if (!used[j]) {
                        const double d = cabs(rs[j] - conj(r));
                        if (best == rs.size() || d < bd) best = j, bd = d;
                    }
                if (best < rs.size()) used[best] = true;
                out.push_back({(r * conj(r)).re, -2 * r.re, 1.0});
            } else {
                out.push_back({-r.re, 1.0});
            }
        }
        return out;
    };
    const auto zs = group(poly_roots(num)), ps = group(poly_roots(den));
    std::vector<Section> secs;
    for (size_t i = 0; i < ps.size(); i++) secs.push_back({i < zs.size() ? zs[i] : Poly{1.0}, ps[i]});
    for (size_t i = ps.size(); i < zs.size(); i++) secs.push_back({zs[i], Poly{1.0}});
    // the overall gain (sections are monic in s): match the original at 1 kHz
    const Cx h0 = freqz_s(num, den, 1000.0);
    Cx h1(1, 0);
    for (auto& [n, d] : secs) h1 = h1 * freqz_s(n, d, 1000.0);
    const double g = (h0 / h1).re;
    for (auto& c : secs[0].first) c *= g;
    return secs;
}

}  // namespace an
}  // namespace kit
