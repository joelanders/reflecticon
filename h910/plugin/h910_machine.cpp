#include "h910_machine.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include "../core/unit.hpp"
#include "h910_panel.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>

namespace h910plug {
namespace {

// Host parameters: never reorder (hosts keep sessions and automation by id and position).
enum P { DelayOnly, Addl75, Addl15, Addl30, Addl60, PitchControl, Manual, AntiFeedback, CvIn, InputLevel, Feedback, FbPhase, Line, NumParams };

const char* const kControls[4] = {"MAN", "A-F", "KYBD", "CV"};
const char* const kFbPhase[2] = {"As drawn", "Reversed"};

std::string fmt(const char* f, double v) {
    char b[96];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// The calibration (core/ha920.hpp calibrate: the alignment section's trims), once.
const h910::an::Calibration& cal() {
    static const h910::an::Calibration c = [] {
        h910::an::Calibration k;
        h910::an::calibrate(k);
        return k;
    }();
    return c;
}
// Host full scale = +4 dBm at the input terminals (the alignment's LIMIT point with INPUT LEVEL fully clockwise);
// OUT 1 gives 8 V peak there (16 V p-p, T3), so 8 V = host full scale. The drawn summing amp (B - A) puts
// outputs A and B in opposite polarity; the 303A modules' own inversions are not known, so the absolute sign
// is not either. The sign here keeps output B in phase with the input: the pitch modes and DELAY ONLY with 7.5
// or 15 (12 of its 16 settings). Output A (DELAY ONLY with neither) then comes out inverted (core/SOURCE.md).
const double kInVolts = h910::an::v_in_limit();
constexpr double kOutScale = -1.0 / h910::an::kOutPeak;

// The PITCH RATIO readout's value for these settings when it holds still (every control but A-F): the HR930
// counts FPLL / 10 over 1000 FREF periods, so it shows the ratio cut to two decimals.
double steady_readout(const h910::Settings& s) {
    double r = 1.0;
    if (s.control == h910::MAN) r = h910::an::manual_ratio(cal().manual, s.manual);
    else if (s.control == h910::CV) r = h910::an::cv_ratio(cal().manual, s.cv);
    return std::floor(r * 100.0 + 1e-9) / 100.0;
}
std::string readout_text(double r) { return fmt("%.2f", r); }

// The loop gain round the feedback path at its peak over frequency (core/ha920.hpp calibrate: 0.95 at FEEDBACK
// fully clockwise with F.B. PHASE as drawn, a HYPOTHESIS; the other position loads the wiper less).
double loop_gain(const h910::Settings& s) {
    if (s.feedback <= 0) return 0.0;
    const auto& c = cal();
    return std::fabs(h910::an::feedback_gain(s.feedback, c.r_fb, s.fb_invert)) * c.k_fwd * c.loop_shape_peak;
}

double ms(double samples) { return samples * 1000.0 / h910::kFs; }

struct Pending {
    h910::Settings s;
    bool line_in = true;
};

class H910Machine final : public kit::Machine {
public:
    void boot() {
        host_ = defaults();
        pend_ = pending(host_);
        settings_ = pend_.s;
        unit_.reset(settings_, cal());
        readout_.store(unit_.readout());
    }

    void prepare(int host_rate, int max_block) override { bridge_.setup(host_rate, max_block, 134000, 1, 0, 1); }   // 4 x 33.5 kHz
    long latency() const override { return bridge_.latency(); }

    void set_params(const std::vector<float>& v) override {
        host_ = v;
        panel_.host_set(host_);
        const Pending p = pending(v);
        settings_ = p.s;
        line_in_ = p.line_in;
        mail_.post(p);
    }
    bool live_readouts() const override { return true; }   // the PITCH RATIO readout moves in A-F

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        const auto& s = settings_;
        const std::string disp = readout_text(shown_ratio());
        o.param[DelayOnly] = delay_text(s);
        o.param[FbPhase] = o.param[Line] = " ";
        if (s.delay_only) {
            for (int k = 0; k < 4; k++) o.param[size_t(Addl75 + k)] = fmt("%.1f ms", ms(256.0 * (1 << k)));
        } else {
            o.param[Addl30] = o.param[Addl60] = fmt("+%.1f ms", ms(1024));
            // in MAN the MANUAL knob's readout shows the ratio; in DELAY ONLY the selector does nothing, so it hides
            o.param[PitchControl] = s.control != h910::MAN ? disp : " ";
            if (s.control == h910::MAN) o.param[Manual] = disp;
            if (s.control == h910::AF) o.param[AntiFeedback] = fmt("%.1f", double(host_[AntiFeedback]));
            if (s.control == h910::CV) o.param[CvIn] = fmt("%.2f V", s.cv);
        }
        o.param[InputLevel] = fmt("%.1f", double(host_[InputLevel]));
        o.param[Feedback] = fmt("%.1f", double(host_[Feedback]));
        o.panel = disp;
        o.status = status(s, disp);
        return o;
    }

    double tail_seconds() const override {
        // From the unit's own design: the longest delay round the loop, and the passes round it to fall
        // 60 dB at its gain. Each pass changes the level by a(L) dB: the loop's peak gain, plus EPS dB for
        // every dB the ring is under LIMIT, since the companders' exponents (dbx 303C record VCA (rms / ref) ^
        // -1.0129 in a feedback loop, play ^ 1) make the loop gain rise as the level drops (as the H949's).
        // The ring is taken to start 20 dB under LIMIT (a program that flashes LIMIT now and then; the kit's
        // tail check plays noise at that level). Where the loop's gain reaches 1 within 60 dB under that, the
        // ring holds at a low level for good: endless.
        const auto& s = settings_;
        const double d = s.delay_only ? (h910::delay_samples(s) + 2) / h910::kFs : (h910::delay_samples(s) + 1023) / h910::kFs;
        double t = d;
        const double g = loop_gain(s);
        if (g > 0) {
            constexpr double kEps = 1.0 - 2.0 / 2.0129, kStart = 20.0;
            if (g >= 1) return std::numeric_limits<double>::infinity();
            const double a = -20 * std::log10(g) - kEps * kStart;   // dB lost per pass at the ring's start
            if (a <= 60 * kEps) return std::numeric_limits<double>::infinity();
            const double passes = -std::log(1 - 60 * kEps / a) / kEps;
            t = std::max(t, std::max(d, 0.001) * (1 + passes));
        }
        return t + 1.0;   // the companders' and filters' settling
    }

    std::vector<kit::Preset> presets() const override;

    // ---- the front panel (h910_panel.hpp) ----
    bool adopt_through_params() const override { return true; }
    void panel_key(int id, bool down) override {
        if (!down || host_.size() != NumParams) return;
        auto cur = [&](int p) { return panel_.cur(p, host_); };
        auto toggle = [&](int p) { panel_.ask(p, cur(p) > 0.5f ? 0.0f : 1.0f, host_); };
        if (id == KeyLine) toggle(Line);
        else if (id == KeyDelayOnly) toggle(DelayOnly);
        else if (id >= KeyAddl1 && id < KeyAddl1 + 4) toggle(Addl75 + id - KeyAddl1);
        else if (id >= KeyControl1 && id < KeyControl1 + 4) panel_.ask(PitchControl, float(id - KeyControl1), host_);
    }
    kit::PanelState panel() const override {
        kit::PanelState s;
        if (host_.size() != NumParams) return s;
        s.valid = true;
        std::vector<float> v = host_;
        panel_.overlay(v);
        auto on = [&](int p) { return v[size_t(p)] > 0.5f; };
        // PITCH RATIO: three digits, the point after the first
        static const uint8_t font[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
        const long r = std::lround(shown_ratio() * 100.0);
        s.digits = {uint8_t(font[(r / 100) % 10] | 0x80), font[(r / 10) % 10], font[r % 10]};
        // LIMIT: lit for a moment whenever the converter ran out of range (owner's manual p 6: "a brief flash")
        const auto now = std::chrono::steady_clock::now();
        if (clips_.exchange(0) > 0) limit_until_ = now + std::chrono::milliseconds(150);
        s.leds.assign(NumLeds, 0);
        s.leds[LedLimit] = now < limit_until_ ? 255 : 0;
        s.leds[LedDelayOnly] = on(DelayOnly) ? 255 : 0;
        s.leds[LedPitch] = on(DelayOnly) ? 0 : 255;
        s.leds[LedPower] = 255;
        if (on(Line)) s.locked.push_back(KeyLine);
        if (on(DelayOnly)) s.locked.push_back(KeyDelayOnly);
        for (int k = 0; k < 4; k++)
            if (on(Addl75 + k)) s.locked.push_back(KeyAddl1 + k);
        s.locked.push_back(KeyControl1 + std::clamp(int(std::lround(v[PitchControl])), 0, 3));
        panel_.report(s, NumParams);
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        if (mail_.take(pend_)) unit_.set(pend_.s);
        const bool line_in = pend_.line_in;
        bridge_.process(in, out_l, out_r, n, [&](const float* const* rin, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                double o1, o2;
                // LINE OUT: the input goes straight to the output and the circuitry gets none (owner's manual p 6)
                unit_.process(line_in ? rin[0][i] * kInVolts : 0.0, o1, o2);
                l[i] = r[i] = line_in ? float(o1 * kOutScale) : rin[0][i];
            }
        });
        readout_.store(unit_.readout());
        clips_.fetch_add(unit_.take_clips());
    }

    static std::vector<float> defaults();

private:
    static Pending pending(const std::vector<float>& v) {
        auto at = [&](int i) { return i < int(v.size()) ? double(v[size_t(i)]) : 0.0; };
        Pending p;
        h910::Settings& s = p.s;
        s.delay_only = at(DelayOnly) > 0.5;
        s.b75 = at(Addl75) > 0.5, s.b15 = at(Addl15) > 0.5, s.b30 = at(Addl30) > 0.5, s.b60 = at(Addl60) > 0.5;
        s.control = std::clamp(int(std::lround(at(PitchControl))), 0, 3);
        s.manual = std::clamp(at(Manual) / 10.0, 0.0, 1.0);
        s.af = std::clamp(at(AntiFeedback) / 10.0, 0.0, 1.0);
        s.cv = std::clamp(at(CvIn), 0.0, h910::an::kCvMax);
        s.level = std::clamp(at(InputLevel) / 10.0, 0.0, 1.0);
        s.feedback = std::clamp(at(Feedback) / 10.0, 0.0, 1.0);
        s.fb_invert = std::lround(at(FbPhase)) == 0;
        p.line_in = at(Line) > 0.5;
        return p;
    }
    // The PITCH RATIO readout: live where it moves (A-F), else what the setting holds (so that the readout is
    // right before any audio has run).
    double shown_ratio() const { return settings_.control == h910::AF ? readout_.load() : steady_readout(settings_); }
    // The delay the setting gives: DELAY ONLY's, or the pitch change's range as the splice point moves.
    static std::string delay_text(const h910::Settings& s) {
        if (s.delay_only) return fmt("%.1f ms", ms(h910::delay_samples(s)));
        return fmt("%.1f", ms(h910::delay_samples(s))) + fmt(" to %.1f ms", ms(h910::delay_samples(s) + 1023));
    }
    std::string status(const h910::Settings& s, const std::string& disp) const {
        if (!line_in_) return "LINE OUT: the unit is bypassed";
        std::string o;
        if (s.delay_only) o = "DELAY ONLY " + delay_text(s);
        else {
            o = "PITCH CHANGE, ratio " + disp + ", delay " + delay_text(s) + " as the splice point moves";
            if (s.control == h910::KYBD) o += "; KYBD: no keyboard connected, so the ratio holds at 1.00";
            if (s.control == h910::AF) o += "; A-F: the pitch swings up and down round unity";
        }
        const double g = loop_gain(s);
        if (g >= 1) o += fmt("; feedback loop gain %.2f: it builds up and holds", g);
        return o;
    }

    h910::Unit unit_;
    // 64 taps per phase: at 134 kHz inside, 32 measured -0.88 dB at 15 kHz and 51 dB alias rejection at a
    // 44.1 kHz host; 64 measure -0.01 dB and 86 dB.
    kit::RateBridgeT<64> bridge_;
    kit::Mailbox<Pending> mail_;
    Pending pend_;                // audio thread's copy
    std::vector<float> host_;     // control thread
    h910::Settings settings_;     // control thread: what set_params last sent
    bool line_in_ = true;
    kit::PanelSettings panel_;
    std::atomic<double> readout_{1.0};
    mutable std::atomic<long> clips_{0};
    mutable std::chrono::steady_clock::time_point limit_until_{};
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet&, const std::string&, std::string*) {
    auto m = std::make_unique<H910Machine>();
    m->boot();
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon H910";
    i.state_tag = "H910KIT";
    i.settings_name = "ReflecticonH910";
    i.rom_env = "H910_ROMPATH";   // unused: the unit has no ROMs
    i.inputs = 1;                 // the unit's one input
    i.tail_seconds = 5;
    using K = kit::Param;
    const std::vector<std::string> ctl(kControls, kControls + 4), ph(kFbPhase, kFbPhase + 2);
    i.params = {
        {"delayOnly", "Delay Only", K::Bool, 0, 1, 0, {}, ""},
        {"addl75", "Add'l Delay 7.5", K::Bool, 0, 1, 0, {}, ""},
        {"addl15", "Add'l Delay 15", K::Bool, 0, 1, 0, {}, ""},
        {"addl30", "Add'l Delay 30", K::Bool, 0, 1, 0, {}, ""},
        {"addl60", "Add'l Delay 60", K::Bool, 0, 1, 0, {}, ""},
        {"pitchControl", "Pitch Control Select", K::Choice, 0, 3, 0, ctl, ""},
        {"manual", "Manual", K::Float, 0, 10, 5, {}, ""},
        {"antiFeedback", "Anti-Feedback", K::Float, 0, 10, 3, {}, ""},
        {"cvIn", "CV In", K::Float, 0, float(h910::an::kCvMax), 0, {}, "V"},
        {"inputLevel", "Input Level", K::Float, 0, 10, 10, {}, ""},
        {"feedback", "Feedback", K::Float, 0, 10, 0, {}, ""},
        {"fbPhase", "F.B. Phase", K::Choice, 0, 1, 0, ph, ""},
        {"line", "Line In/Out", K::Bool, 0, 1, 1, {}, ""},
    };
    kit::group(i.params, "Mode", {{"delayOnly", "DELAY ONLY"}, {"pitchControl", "PITCH CONTROL"}, {"line", "LINE IN"}});
    kit::group(i.params, "Add'l Delay", {{"addl75", "7.5"}, {"addl15", "15"}, {"addl30", "30"}, {"addl60", "60"}});
    kit::group(i.params, "Pitch Ratio", {{"manual", "MANUAL"}, {"antiFeedback", "ANTI-FEEDBACK"}, {"cvIn", "C.V. IN (rear)"}});
    kit::group(i.params, "Level and Feedback",
               {{"inputLevel", "INPUT LEVEL"}, {"feedback", "FEEDBACK"}, {"fbPhase", "F.B. PHASE (inside)"}});
    i.groups = {"Mode", "Add'l Delay", "Pitch Ratio", "Level and Feedback"};
    i.hide_unused = true;   // MANUAL / ANTI-FEEDBACK / C.V. by PITCH CONTROL SELECT; 7.5 and 15 only in DELAY ONLY;
                            // PITCH CONTROL SELECT and the knobs not in DELAY ONLY
    i.panel = h910_layout();
    kit::describe(i.params, {
        {"delayOnly", "DELAY ONLY: in, a plain delay line (the ADD'L DELAY buttons add up, 7.5 to 112.5 ms); out, the pitch "
                      "changer (PITCH CONTROL SELECT sets the ratio, the two right-hand ADD'L DELAY buttons add 30 ms each)."},
        {"addl75", "ADD'L DELAY 7.5 ms (DELAY ONLY). The board's steps are 256 samples, 7.64 ms."},
        {"addl15", "ADD'L DELAY 15 ms (DELAY ONLY)."},
        {"addl30", "ADD'L DELAY 30 ms (DELAY ONLY), or 30 ms more behind the pitch change."},
        {"addl60", "ADD'L DELAY 60 ms (DELAY ONLY), or 30 ms more behind the pitch change (its legend there is 30)."},
        {"pitchControl", "PITCH CONTROL SELECT: MAN (the MANUAL knob), A-F (the anti-feedback servo swings the pitch up and down round "
                         "unity), KYBD (no keyboard connected: the ratio holds at 1.00) or CV (the rear C.V. input)."},
        {"manual", "MANUAL: the pitch ratio, an octave down (0) to an octave up (10), unity at the centre, spread out round it. "
                   "The readout is the PITCH RATIO display."},
        {"antiFeedback", "ANTI-FEEDBACK: how far A-F swings the pitch round unity."},
        {"cvIn", "The rear C.V. input in CV: 0 to 7.5 V, an internal trim set so that 7.5 V gives an octave up."},
        {"inputLevel", "INPUT LEVEL: fully clockwise, a full-scale input just reaches the converter's limit (LIMIT flashes)."},
        {"feedback", "FEEDBACK: the output back to the input. Fully clockwise the loop just stops short of oscillating."},
        {"fbPhase", "F.B. PHASE, a slide switch inside the unit (HA920 board): the feedback's polarity. Reversed, FEEDBACK near "
                    "fully clockwise oscillates."},
        {"line", "LINE IN/OUT: out passes the input straight through."},
    });
    // no i.roms: the unit has no ROMs (hard-wired logic)
    i.about = "An emulation of a 1970s pitch changer from its schematics; it has no ROMs. "
              "Not affiliated with or endorsed by the maker.";
    return i;
}

// MANUAL knob (0..10) for a ratio, by the MANUAL law (core/ha920.hpp manual_ratio), found by bisection.
float knob_for(double ratio) {
    double lo = 0, hi = 1;
    for (int i = 0; i < 60; ++i) {
        const double m = 0.5 * (lo + hi);
        (h910::an::manual_ratio(cal().manual, m) < ratio ? lo : hi) = m;
    }
    return float(10.0 * 0.5 * (lo + hi));
}

}  // namespace

std::vector<float> H910Machine::defaults() {
    static const kit::Info info = make_info();
    std::vector<float> v;
    for (auto& p : info.params) v.push_back(p.def);
    return v;
}

// From the owner's manual: musical intervals (it refers to the H949's table of PITCH RATIO readouts),
// ANTI-FEEDBACK, the ADD'L DELAY extremes, and the effects its feature list names: "short delay with
// feedback ... a hollow flanging or tunneling effect; long delay generates a distinctive reverb";
// "maximum delay and one interval of pitch change combined with feedback generates a musical progression
// of a single note"; "pitch change and feedback with no delay gives an unusual robot or alien speech
// effect". The knob settings for those (FEEDBACK 7 or 8, the intervals) are this plugin's choice. Last, the
// alignment's feedback condition: FEEDBACK fully clockwise at zero delay.
std::vector<kit::Preset> H910Machine::presets() const {
    std::vector<kit::Preset> out;
    auto add = [&](const char* name, std::initializer_list<std::pair<int, float>> set) {
        kit::Preset p;
        p.name = name;
        p.values = defaults();
        for (auto [k, v] : set) p.values[size_t(k)] = v;
        out.push_back(std::move(p));
    };
    add("Unison 1.00", {});
    add("Octave down 0.500", {{Manual, knob_for(0.5)}});
    add("Fifth down 0.667", {{Manual, knob_for(0.6674)}});
    add("Fourth down 0.749", {{Manual, knob_for(0.7492)}});
    add("Minor third up 1.189", {{Manual, knob_for(1.1892)}});
    add("Major third up 1.260", {{Manual, knob_for(1.2599)}});
    add("Fourth up 1.335", {{Manual, knob_for(1.3348)}});
    add("Fifth up 1.498", {{Manual, knob_for(1.4983)}});
    add("Octave up 2.00", {{Manual, 10.0f}});
    add("Anti-feedback (A-F)", {{PitchControl, float(h910::AF)}, {AntiFeedback, 3.0f}});
    add("Delay only 7.5 ms", {{DelayOnly, 1}, {Addl75, 1}});
    add("Delay only 112.5 ms", {{DelayOnly, 1}, {Addl75, 1}, {Addl15, 1}, {Addl30, 1}, {Addl60, 1}});
    add("Tunnel: 7.5 ms with feedback", {{DelayOnly, 1}, {Addl75, 1}, {Feedback, 8.0f}});
    add("Reverb: 112.5 ms with feedback", {{DelayOnly, 1}, {Addl75, 1}, {Addl15, 1}, {Addl30, 1}, {Addl60, 1}, {Feedback, 8.0f}});
    add("Progression: fifth up, 30 + 30, feedback", {{Manual, knob_for(1.4983)}, {Addl30, 1}, {Addl60, 1}, {Feedback, 7.0f}});
    add("Robot: tone up, feedback, no added delay", {{Manual, knob_for(1.1225)}, {Feedback, 7.0f}});
    add("Alignment: feedback full at zero delay", {{DelayOnly, 1}, {Feedback, 10.0f}, {InputLevel, 9.0f}});   // 9.0 keeps a loud input under full scale
    return out;
}

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace h910plug
