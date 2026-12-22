// check_machine [REF_FILE]: the H910 machine, JUCE-free. The unit has no ROMs, so this runs anywhere.
//   1. the machine boots; the presets;
//   2. with REF_FILE (written by the H910 research project's emu/refgen.py): the core (h910::Unit: the HD910
//      slot logic, the HA920 analog path and the companders at 4 x fs) against the Python model, sample for
//      sample, in nine front-panel settings, some changed while running;
//   3. what is heard: the ADD'L DELAY buttons in DELAY ONLY delay by what the board's steps add up to; pitch
//      ratios of 2 and 0.5 move a tone an octave and the PITCH RATIO readout shows them; LINE OUT passes the
//      input untouched; the level and polarity; A-F holds the pitch round unity; controls changed while it
//      runs; LIMIT;
//   4. the front panel: its buttons ask for the settings, and the LEDs and the buttons drawn in follow;
//   5. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/h910_machine.hpp"
#include "../core/unit.hpp"
#include "../plugin/h910_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sstream>

enum { DelayOnly, Addl75, Addl15, Addl30, Addl60, PitchControl, Manual, AntiFeedback, CvIn, InputLevel, Feedback, FbPhase, Line, NumParams };

namespace {

constexpr int kRate = 48000;
int fails = 0;

void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) fails++;
}

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[600];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}

// A fresh host at 48 kHz with `p`; `in` (mono) through it; both outputs.
struct Run {
    std::vector<float> l, r;
    long latency = 0;
    std::unique_ptr<kit::Host> host;
};
Run run(const kit::MachineType& t, const kit::RomSet& roms, kit_test::Params& p, const std::vector<float>& in) {
    Run o;
    o.host = std::make_unique<kit::Host>(t, p.ptrs());
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::fprintf(stderr, "boot failed: %s\n", err.c_str());
        std::exit(1);
    }
    o.host->prepare(kRate, 512);
    o.host->install(std::move(m));
    o.latency = o.host->latency();
    const size_t total = in.size();
    o.l.assign(total, 0.0f), o.r.assign(total, 0.0f);
    for (size_t i = 0; i < total; i += 512) {
        const int n = int(std::min<size_t>(512, total - i));
        const float* ins[2] = {in.data() + i, in.data() + i};
        o.host->process(ins, o.l.data() + i, o.r.data() + i, n);
    }
    return o;
}

// power of x[a..b) at f Hz (Goertzel, Hann window)
double tone_power(const std::vector<float>& x, size_t a, size_t b, double f) {
    const double w = 2 * M_PI * f / kRate, c = 2 * std::cos(w);
    double s1 = 0, s2 = 0;
    const double n = double(b - a);
    for (size_t i = a; i < b; i++) {
        const double win = 0.5 - 0.5 * std::cos(2 * M_PI * double(i - a) / n);
        const double s0 = x[i] * win + c * s1 - s2;
        s2 = s1, s1 = s0;
    }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / n / n;
}
// the strongest tone between f0 and f1 (1 Hz steps)
double peak_freq(const std::vector<float>& x, size_t a, size_t b, double f0, double f1) {
    double best = f0, bp = -1;
    for (double f = f0; f <= f1; f += 1.0) {
        const double pw = tone_power(x, a, b, f);
        if (pw > bp) bp = pw, best = f;
    }
    return best;
}

// ---- 2. the core against the Python model ----
int check_reference(const char* path) {
    std::ifstream f(path);
    if (!f) {
        check(false, std::string("cannot read ") + path);
        return 1;
    }
    h910::an::Calibration cal;
    h910::an::calibrate(cal);
    struct Ev {
        long t;
        std::string key;
        double v;
    };
    struct Case {
        std::string name;
        h910::Settings s;
        std::vector<Ev> ev;
        double ss1 = 0, ss2 = 0, readout = 0;
        long board[7] = {};
        std::vector<double> o1, o2;
    };
    std::vector<Case> cases;
    long n = 0, every = 0, first = 0;
    int version = 0;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream in(line);
        std::string tag;
        in >> tag;
        if (tag == "h910-ref") in >> version >> n >> every >> first;
        else if (tag == "case") {
            Case c;
            int d, a, b, cc, e, ctl, inv;
            in >> c.name >> d >> a >> b >> cc >> e >> ctl >> c.s.manual >> c.s.af >> c.s.cv >> c.s.level >> c.s.feedback >> inv;
            c.s.delay_only = d, c.s.b75 = a, c.s.b15 = b, c.s.b30 = cc, c.s.b60 = e, c.s.control = ctl, c.s.fb_invert = inv;
            cases.push_back(c);
        } else if (cases.empty()) continue;
        else if (tag == "ev") {
            Ev e;
            in >> e.t >> e.key >> e.v;
            cases.back().ev.push_back(e);
        } else if (tag == "ss") in >> cases.back().ss1 >> cases.back().ss2;
        else if (tag == "board")
            for (auto& x : cases.back().board) in >> x;
        else if (tag == "readout") in >> cases.back().readout;
        else if (tag == "out1" || tag == "out2")
            for (double v; in >> v;) (tag == "out1" ? cases.back().o1 : cases.back().o2).push_back(v);
    }
    if (version != 1 || n <= 0 || every <= 0 || cases.empty()) {
        check(false, std::string(path) + " is not an h910-ref 1 file");
        return 1;
    }
    // the test signal, as refgen.py makes it
    const double fs = h910::kFs * h910::kOs;
    std::vector<double> x(static_cast<size_t>(n));
    for (long i = 0; i < n; i++)
        x[size_t(i)] = 0.5 * std::sin(2 * h910::an::kPi * 440.0 * double(i) / fs) + 0.3 * std::sin(2 * h910::an::kPi * 3150.0 * double(i) / fs);
    if (n > 1000) x[1000] += 1.2;
    int bad = 0;
    for (auto& c : cases) {
        h910::Unit u;
        u.reset(c.s, cal);
        h910::Settings s = c.s;
        double ss1 = 0, ss2 = 0, worst = 0;
        size_t e = 0, k = 0;
        for (long i = 0; i < n; i++) {
            if (i % h910::kOs == 0) {   // a change takes effect at the first period that starts at or after its time
                bool changed = false;
                for (; e < c.ev.size() && c.ev[e].t <= i; e++, changed = true) {
                    const std::string& key = c.ev[e].key;
                    const double v = c.ev[e].v;
                    if (key == "delay_only") s.delay_only = v != 0;
                    else if (key == "b75") s.b75 = v != 0;
                    else if (key == "b15") s.b15 = v != 0;
                    else if (key == "b30") s.b30 = v != 0;
                    else if (key == "b60") s.b60 = v != 0;
                    else if (key == "control") s.control = int(v);
                    else if (key == "manual") s.manual = v;
                    else if (key == "af") s.af = v;
                    else if (key == "cv") s.cv = v;
                    else if (key == "level") s.level = v;
                    else if (key == "feedback") s.feedback = v;
                    else if (key == "fb_invert") s.fb_invert = v != 0;
                }
                if (changed) u.set(s);
            }
            double o1, o2;
            u.process(x[size_t(i)], o1, o2);
            ss1 += o1 * o1, ss2 += o2 * o2;
            if (i >= first && (i - first) % every == 0 && k < c.o1.size() && k < c.o2.size()) {
                worst = std::max({worst, std::fabs(o1 - c.o1[k]), std::fabs(o2 - c.o2[k])});
                k++;
            }
        }
        const auto& st = u.board().stats();
        const long got[7] = {st.events, st.inc, st.dec, st.wraps, st.runs, u.board().pointer(), u.board().chp()};
        const bool board_ok = std::equal(got, got + 7, c.board);
        const bool ok = k == c.o1.size() && worst < 1e-9 && std::fabs(ss1 - c.ss1) <= 1e-9 * c.ss1 && std::fabs(ss2 - c.ss2) <= 1e-9 * c.ss2 &&
                        board_ok && std::fabs(u.readout() - c.readout) < 1e-9;
        bad += !ok;
        check(ok, fmt("%-13s %zu samples within %.1e V of the Python model, sums of squares %.10g / %.10g (its %.10g / %.10g), "
                      "board events %ld, INCB %ld, DECB %ld, wraps %ld, ramps %ld, pointer %ld, CHP %ld (%s), readout %.2f (its %.2f)",
                      c.name.c_str(), k, worst, ss1, ss2, c.ss1, c.ss2, got[0], got[1], got[2], got[3], got[4], got[5], got[6],
                      board_ok ? "the same" : "differ", u.readout(), c.readout));
    }
    return bad;
}

// a deterministic noise burst: `len` samples of +-amp from `at` in `total`
std::vector<float> burst(size_t total, size_t at, size_t len, float amp) {
    std::vector<float> x(total, 0.0f);
    uint32_t s = 12345;
    for (size_t i = at; i < at + len && i < total; i++) {
        s = s * 1664525u + 1013904223u;
        x[i] = amp * (float(s >> 8) / float(1 << 24) * 2.0f - 1.0f);
    }
    return x;
}
// the lag (0..max) at which y best matches x by cross-correlation, and that correlation's sign
long best_lag(const std::vector<float>& x, const std::vector<float>& y, size_t at, size_t len, long max, double* sign = nullptr) {
    long best = 0;
    double bv = -1, bs = 1;
    for (long lag = 0; lag <= max; lag++) {
        double acc = 0;
        for (size_t i = at; i < at + len && i + size_t(lag) < y.size(); i++) acc += double(x[i]) * y[i + size_t(lag)];
        if (std::fabs(acc) > bv) bv = std::fabs(acc), best = lag, bs = acc < 0 ? -1 : 1;
    }
    if (sign) *sign = bs;
    return best;
}

}  // namespace

int main(int argc, char** argv) {
    const auto& t = h910plug::machine_type();
    if (int(t.info.params.size()) != NumParams || t.info.params[Line].id != "line" || t.info.params[FbPhase].id != "fbPhase") {
        std::fprintf(stderr, "the parameter table and this check's enum differ\n");
        return 2;
    }
    const kit::RomSet roms = kit::recognise(t.info.roms, {});   // the unit has no ROMs
    std::printf("ROMs: %s\n", roms.describe(t.info.roms).c_str());

    std::printf("1. boot and presets\n");
    {
        check(t.info.roms.empty() && roms.complete(), "no ROM table, and the empty set is complete");
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (err.empty() ? std::string() : " (" + err + ")"));
        if (!m) return 1;
        auto ps = m->presets();
        std::string names;
        for (auto& p : ps) names += (names.empty() ? "" : ", ") + p.name;
        check(ps.size() == 17, fmt("%zu presets: %s", ps.size(), names.c_str()));
    }

    std::printf("2. the core against the Python model\n");
    if (argc >= 2) check_reference(argv[1]);   // each case counted by check()
    else std::printf("  skip: no REF_FILE (the H910 research project's emu/refgen.py writes one)\n");

    std::printf("3. what is heard\n");
    {
        // DELAY ONLY: none, then each button alone, then all four: heard n x 256 samples later (the board's steps)
        const size_t total = size_t(0.45 * kRate), at = 2000, len = 2400;
        const auto x = burst(total, at, len, 0.2f);
        double lag0 = 0;
        std::string got;
        bool ok = true;
        double sign0 = 1, sign15 = 1;
        for (int k = -1; k <= 4; k++) {
            kit_test::Params p(t.info);
            p.v[DelayOnly].store(1);
            if (k >= 0 && k < 4) p.v[size_t(Addl75 + k)].store(1);
            if (k == 4)
                for (int b = 0; b < 4; b++) p.v[size_t(Addl75 + b)].store(1);
            auto o = run(t, roms, p, x);
            double sg = 1;
            const double lag = double(best_lag(x, o.l, at, len, long(0.15 * kRate), &sg) - o.latency);
            if (k < 0) {
                lag0 = lag, sign0 = sg;
                got += fmt("none %.2f ms", lag * 1000.0 / kRate);
                continue;
            }
            if (k == 1) sign15 = sg;
            // all four: 3840 - 1, since with 30 and 60 both in (ZD = 0) the read comes before the write
            const double want = (k < 4 ? 256.0 * (1 << k) : 3839.0) / h910::kFs * kRate;
            ok = ok && std::fabs(lag - lag0 - want) <= 1.5;
            got += fmt(", %s +%.2f ms (%.2f)", k < 4 ? (const char*[]){"7.5", "15", "30", "60"}[k] : "all four", (lag - lag0) * 1000.0 / kRate,
                       want * 1000.0 / kRate);
        }
        check(ok, "DELAY ONLY, each ADD'L DELAY button alone and all four, heard after the input by (the board's 256-sample steps; all four one sample less): " + got);
        check(sign15 > 0, "DELAY ONLY 15, output B (as the pitch modes): in phase with the input (the correlation's sign)");
        check(sign0 < 0, "DELAY ONLY with neither 7.5 nor 15, output A: inverted, as the drawn summing amp (B - A) gives");
    }
    {
        // MANUAL at an octave up and down: a tone at 5.5 x fs / 512 (360 Hz, off the splice comb's notches) moves
        // an octave; the PITCH RATIO readout shows the ratio
        const size_t total = size_t(1.0 * kRate);
        const double f = 5.5 * h910::kFs / 512;
        std::vector<float> x(total);
        for (size_t i = 0; i < total; i++) x[i] = 0.2f * float(std::sin(2 * M_PI * f * double(i) / kRate));
        for (double ratio : {2.0, 0.5}) {
            kit_test::Params p(t.info);
            static const auto cal = [] {
                h910::an::Calibration k;
                h910::an::calibrate(k);
                return k;
            }();
            double lo = 0, hi = 1;   // the MANUAL law's knob for the ratio (fully CCW is 0.493)
            for (int i = 0; i < 50; i++) (h910::an::manual_ratio(cal.manual, 0.5 * (lo + hi)) < ratio ? lo : hi) = 0.5 * (lo + hi);
            const float knob = float(10 * 0.5 * (lo + hi));
            p.v[Manual].store(knob);
            auto o = run(t, roms, p, x);
            const size_t a = total / 2, b = total;
            const double pk = peak_freq(o.l, a, b, 100.0, 1000.0);
            check(std::fabs(pk - f * ratio) < 0.02 * f * ratio,
                  fmt("MANUAL %.2f: a %.1f Hz tone comes out strongest at %.0f Hz (ratio %.3f; %.1f wanted)", knob, f, pk, pk / f, f * ratio));
            o.host->refresh_readouts();
            const auto r = o.host->readouts();
            const std::string want = fmt("%.2f", ratio);
            check(r.param[Manual] == want, "the PITCH RATIO readout shows " + r.param[Manual] + " (" + want + ")");
        }
    }
    {
        // LINE OUT: the input on both outputs, delayed by the latency only
        const size_t total = size_t(0.3 * kRate);
        std::vector<float> x(total);
        for (size_t i = 0; i < total; i++)
            x[i] = float(0.3 * std::sin(2 * M_PI * 300.0 * double(i) / kRate) + 0.2 * std::sin(2 * M_PI * 1100.0 * double(i) / kRate));
        kit_test::Params p(t.info);
        p.v[Line].store(0);
        auto o = run(t, roms, p, x);
        double err = 0, peak = 0;
        for (size_t i = 2000; i + size_t(o.latency) < total; i++) {
            err = std::max({err, std::fabs(double(o.l[i + size_t(o.latency)]) - x[i]), std::fabs(double(o.r[i + size_t(o.latency)]) - x[i])});
            peak = std::max(peak, std::fabs(double(x[i])));
        }
        check(err < 0.05 * peak, fmt("LINE OUT: both outputs are the input %ld samples later, within %.4f of a %.2f peak", o.latency, err, peak));
    }
    {
        // the level: a 1 kHz tone at -20 dB passes DELAY ONLY near its own level (the companders' 2:1 and 1:2 cancel)
        const size_t total = size_t(1.0 * kRate);
        std::vector<float> x(total);
        for (size_t i = 0; i < total; i++) x[i] = 0.1f * float(std::sin(2 * M_PI * 1000.0 * double(i) / kRate));
        kit_test::Params p(t.info);
        p.v[DelayOnly].store(1);
        auto o = run(t, roms, p, x);
        double si = 0, so = 0, sr = 0;
        for (size_t i = total / 2; i < total; i++) si += double(x[i]) * x[i], so += double(o.l[i]) * o.l[i], sr += double(o.r[i]) * o.r[i];
        const double db = 10 * std::log10(so / si);
        check(std::fabs(db) < 1.5 && std::fabs(so - sr) <= 1e-9 * so, fmt("DELAY ONLY at -20 dB: OUT 1 %+.2f dB from the input (within 1.5 dB), on both outputs", db));
    }
    {
        // A-F: the readout swings round 1.00, the pointer stays put (no splices) and the output sounds
        const size_t total = size_t(1.5 * kRate);
        std::vector<float> x(total);
        for (size_t i = 0; i < total; i++) x[i] = 0.1f * float(std::sin(2 * M_PI * 440.0 * double(i) / kRate));
        kit_test::Params p(t.info);
        p.v[PitchControl].store(float(h910::AF));
        p.v[AntiFeedback].store(6.0f);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(kRate, 512);
        h.install(t.boot(roms, "", &err));
        std::vector<float> l(512), r(512);
        double lo = 9, hi = 0, so = 0, si = 0;
        for (size_t i = 0; i + 512 <= total; i += 512) {
            const float* ins[2] = {x.data() + i, x.data() + i};
            h.process(ins, l.data(), r.data(), 512);
            if (i > total / 3) {
                h.refresh_readouts();
                const double v = std::atof(h.readouts().panel.c_str());
                lo = std::min(lo, v), hi = std::max(hi, v);
                for (int k = 0; k < 512; k++) so += double(l[size_t(k)]) * l[size_t(k)], si += double(x[i + size_t(k)]) * x[i + size_t(k)];
            }
        }
        const double db = 10 * std::log10(so / si);
        check(lo >= 0.85 && hi <= 1.15 && hi > lo && std::fabs(db) < 3,
              fmt("A-F at 6: the PITCH RATIO readout swings between %.2f and %.2f round unity; the output %+.1f dB from the input", lo, hi, db));
    }
    {
        // controls changed while it runs: DELAY ONLY in and out, each button, each control, every 2400 samples;
        // the output keeps sounding, and the core allocates nothing (the kit's host check counts that)
        kit_test::Params p(t.info);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(kRate, 512);
        h.install(t.boot(roms, "", &err));
        std::vector<float> in(512), l(512), r(512);
        long ph = 0;
        int quiet = 0, steps = 0;
        double worst = 1e9;
        for (int k = 0; k < 48; k++) {
            p.v[DelayOnly].store(float(k % 2));
            p.v[size_t(Addl75 + (k / 2) % 4)].store(float((k / 8) % 2 ? 0 : 1));
            p.v[PitchControl].store(float((k / 3) % 4));
            p.v[Manual].store(float((k * 37) % 11));
            p.v[CvIn].store(float((k * 13) % 8));
            h.sync();
            double si = 0, so = 0;
            for (int done = 0; done < 4800; done += 480) {
                for (int i = 0; i < 480; i++, ph++) {
                    const double tt = double(ph) / kRate;
                    in[size_t(i)] = float(0.1 * (std::sin(2 * M_PI * 220.0 * tt) + std::sin(2 * M_PI * 650.0 * tt) + std::sin(2 * M_PI * 1730.0 * tt)));
                }
                const float* ins[2] = {in.data(), in.data()};
                h.process(ins, l.data(), r.data(), 480);
                if (done >= 2400)
                    for (int i = 0; i < 480; i++) si += double(in[size_t(i)]) * in[size_t(i)], so += double(l[size_t(i)]) * l[size_t(i)];
            }
            const double db = 10 * std::log10(so / si + 1e-30);
            steps++;
            if (db < -20) quiet++;
            worst = std::min(worst, db);
        }
        check(quiet == 0, fmt("controls changed while running (%d changes of DELAY ONLY, the buttons, PITCH CONTROL SELECT, MANUAL, C.V.): "
                              "%d left the output under -20 dB; quietest %+.1f dB",
                              steps, quiet, worst));
    }
    {
        // LIMIT: a tone 6 dB over full scale lights it; one 20 dB under does not
        bool lit[2] = {};
        for (int k = 0; k < 2; k++) {
            const size_t total = size_t(0.4 * kRate);
            std::vector<float> x(total);
            const float amp = k == 0 ? 0.1f : 2.0f;
            // faded in over 10 ms: a tone that starts at full level reaches the compressor while its detector
            // is still at rest, and with the bridge's 64 taps passing its onset's top octave, that clips the
            // converter for a moment at -20 dB too; the check is about the steady level
            for (size_t i = 0; i < total; i++)
                x[i] = std::min(1.0f, float(i) / 480.0f) * amp * float(std::sin(2 * M_PI * 1000.0 * double(i) / kRate));
            kit_test::Params p(t.info);
            p.v[DelayOnly].store(1);
            auto o = run(t, roms, p, x);
            o.host->refresh_panel();
            lit[k] = o.host->panel().leds[h910plug::LedLimit] == 255;
        }
        check(!lit[0] && lit[1], fmt("LIMIT: dark at -20 dB, lit at +6 dB (%s, %s)", lit[0] ? "lit" : "dark", lit[1] ? "lit" : "dark"));
    }

    std::printf("4. the front panel\n");
    {
        kit_test::Params p(t.info);
        std::vector<float> silence(size_t(0.2 * kRate), 0.0f);
        auto o = run(t, roms, p, silence);
        auto& h = *o.host;
        auto state = [&] {
            h.refresh_panel();
            return h.panel();
        };
        auto has = [](const std::vector<int>& v, int k) { return std::find(v.begin(), v.end(), k) != v.end(); };
        auto s = state();
        check(s.valid && s.digits.size() == 3 && s.digits[0] == (0x06 | 0x80) && s.digits[1] == 0x3F && s.digits[2] == 0x3F,
              "power-up: PITCH RATIO shows 1.00 (MANUAL at the centre)");
        check(s.leds[h910plug::LedPitch] == 255 && s.leds[h910plug::LedDelayOnly] == 0 && s.leds[h910plug::LedPower] == 255 &&
                  has(s.locked, h910plug::KeyControl1) && has(s.locked, h910plug::KeyLine) && !has(s.locked, h910plug::KeyDelayOnly),
              "the PITCH CONTROL LED and POWER lit; MAN and LINE in, DELAY ONLY out");
        kit_test::press(h, {h910plug::KeyDelayOnly});
        kit_test::press(h, {h910plug::KeyAddl1 + 3});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        s = state();
        check(p.v[DelayOnly].load() > 0.5f && p.v[Addl60].load() > 0.5f && s.leds[h910plug::LedDelayOnly] == 255 && s.leds[h910plug::LedPitch] == 0 &&
                  has(s.locked, h910plug::KeyDelayOnly) && has(s.locked, h910plug::KeyAddl1 + 3),
              "DELAY ONLY and 60 push on: drawn in, the DELAY ONLY LED lit and the PITCH CONTROL LED out");
        kit_test::press(h, {h910plug::KeyAddl1 + 3});
        kit_test::press(h, {h910plug::KeyControl1 + 3});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        s = state();
        check(p.v[Addl60].load() < 0.5f && std::lround(p.v[PitchControl].load()) == h910::CV && has(s.locked, h910plug::KeyControl1 + 3) &&
                  !has(s.locked, h910plug::KeyControl1),
              "60 pushed again is off (push-on / push-off); CV in, MAN out (interlocked)");
    }

    std::printf("5. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = Manual, spec.change_to = 8.0f;
        spec.settle_seconds = 0.1;
        std::vector<float> longest(NumParams);
        for (int i = 0; i < NumParams; i++) longest[size_t(i)] = t.info.params[size_t(i)].def;
        auto dly_all = longest;
        dly_all[DelayOnly] = 1;
        for (int k = 0; k < 4; k++) dly_all[size_t(Addl75 + k)] = 1;
        dly_all[Feedback] = 10;
        spec.tail_settings.push_back({"DELAY ONLY 112.5 ms, FEEDBACK full", dly_all});
        auto pitch = longest;
        pitch[Addl30] = pitch[Addl60] = 1;
        pitch[Feedback] = 9;
        pitch[Manual] = 8;
        spec.tail_settings.push_back({"pitch change 30 + 30, FEEDBACK 9, MANUAL 8", pitch});
        spec.tail_settle = 0.3;
        spec.panel_key = kit_test::Spec::Key{{h910plug::KeyDelayOnly}, DelayOnly, 0.0};
        spec.panel_override = kit_test::Spec::Override{{h910plug::KeyControl1 + 2}, PitchControl, float(h910::CV), 0.0};
        auto dry = longest;
        dry[Line] = 0;
        spec.dry = dry;
        spec.skip["soft"] = "no soft parameters: every control is the panel's own";
        fails += kit_test::run_standard_checks(t, roms, spec);
    }
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
