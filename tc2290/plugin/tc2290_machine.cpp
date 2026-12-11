#include "tc2290_machine.hpp"
#include "tc2290_panel.hpp"
#include "../core/engine.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace tc2290plug {
namespace {

using tc2290::Target;

enum P {
    Preset, Delay, Feedback, HiCut, LoCut, FbInv, DelayVol, DirectVol, TotalVol, Pan, DelayInv, PanRoute,
    DlySpeed, DlyDepth, DlyWave, PanSpeed, PanDepth, PanWave, DynSpeed, DynDepth, DynWave,
    DlyMod, PanMod, DynMod, Reverse, DelayOn, Input, NumParams
};
constexpr int kAdopted = Input;   // the panel offers the parameters before Input
constexpr float kInMin = -30, kInMax = 12;

// HIGH cut, in the order the parameter lists them; the firmware's index runs the other way (0 = 33 kHz)
const char* kHiCut[4] = {"2 kHz", "4 kHz", "8 kHz", "33 kHz"};
const char* kLoCut[4] = {"0 kHz", "0.1 kHz", "0.2 kHz", "0.4 kHz"};
const char* kRoute[4] = {"none", "DELAY", "DIRECT", "DELAY + DIRECT"};
const char* kWave[4] = {"SINE", "RAND", "ENV", "TRIG"};

// The factory presets 80-99: names from the owner's manual (9.1); settings read back from version
// 28.12 after recalling each on its keys (tc2290_check_machine section 2 compares them again).
struct Factory {
    const char* name;
    int delay10, feedback, hicut, locut, fb_inv, dly, dir, total, pan, dly_inv, route;
    int speed[3], depth[3], wave[3];
    int dly_mod, pan_mod, dyn_mod, reverse;
};
// speed / depth / wave are listed per set as the RAM holds them: {DELAY, PAN, DYN}
const Factory kFactory[20] = {
    {"Long Delay", 10230, 0, 0, 0, 0, 99, 99, 85, 99, 0, 0, {40, 50, 200}, {35, 99, 35}, {0, 0, 3}, 0, 0, 0, 0},
    {"Chorus + Pan", 500, 15, 0, 0, 0, 99, 99, 88, 0, 0, 3, {50, 50, 100}, {25, 99, 5}, {0, 0, 0}, 1, 1, 0, 0},
    {"Dyn Delay Trig", 8500, 25, 0, 0, 0, 99, 99, 85, 0, 0, 0, {100, 44, 300}, {8, 99, 35}, {0, 3, 3}, 0, 0, 1, 0},
    {"Preset 82 + Pan", 8500, 25, 0, 0, 0, 99, 99, 85, 0, 0, 1, {80, 50, 200}, {20, 99, 30}, {0, 0, 3}, 0, 1, 1, 0},
    {"Delayed Dyn Chorus", 3000, 20, 0, 0, 0, 99, 99, 85, 0, 0, 0, {50, 75, 400}, {20, 99, 19}, {0, 1, 3}, 1, 0, 1, 0},
    {"Chorus", 200, 0, 0, 0, 0, 99, 99, 83, 0, 0, 0, {75, 37, 150}, {30, 99, 7}, {0, 0, 1}, 1, 0, 0, 0},
    {"Flanger I", 100, 50, 0, 0, 0, 96, 99, 82, 0, 1, 0, {20, 50, 200}, {20, 99, 99}, {0, 0, 3}, 1, 0, 0, 0},
    {"Delay Dyn Reversed", 2000, 50, 0, 3, 1, 99, 99, 90, 0, 0, 3, {50, 50, 400}, {6, 99, 30}, {0, 1, 3}, 1, 1, 1, 1},
    {"Dyn Delay+Pan Env", 5000, 25, 0, 0, 0, 99, 99, 85, 99, 0, 3, {100, 75, 200}, {13, 99, 25}, {0, 2, 3}, 1, 1, 1, 0},
    {"Dyn Delay+Pan Env", 3000, 25, 0, 0, 0, 90, 99, 92, 0, 0, 3, {49, 100, 300}, {17, 99, 25}, {0, 2, 3}, 1, 1, 1, 0},
    {"Dyn Delay+Pan Env", 2500, 25, 0, 0, 0, 99, 99, 90, 0, 0, 1, {49, 100, 400}, {17, 99, 21}, {0, 2, 3}, 0, 1, 1, 0},
    {"Flanger II", 200, 55, 0, 2, 1, 99, 80, 85, 0, 0, 0, {35, 50, 200}, {11, 99, 25}, {0, 0, 2}, 1, 0, 0, 0},
    {"AutoPan Direct", 0, 0, 0, 0, 0, 0, 99, 92, 50, 0, 2, {100, 40, 300}, {20, 99, 35}, {0, 0, 0}, 0, 1, 0, 0},
    {"Tremolo Direct", 0, 0, 0, 0, 0, 0, 99, 92, 0, 0, 0, {100, 50, 400}, {20, 99, 10}, {0, 0, 0}, 0, 0, 1, 0},
    {"AutoPan+Tremolo Dir", 0, 0, 0, 0, 0, 0, 99, 99, 0, 0, 2, {100, 40, 400}, {20, 99, 10}, {0, 0, 0}, 0, 1, 1, 0},
    {"Doubler I", 800, 25, 0, 0, 0, 99, 99, 88, 0, 0, 2, {30, 50, 200}, {20, 99, 25}, {1, 1, 1}, 1, 1, 0, 1},
    {"Delay short + Dir Pan", 1000, 35, 0, 0, 0, 99, 99, 92, 0, 0, 2, {49, 50, 300}, {17, 99, 25}, {0, 0, 3}, 0, 1, 0, 0},
    {"Doubler II", 300, 15, 0, 0, 0, 99, 99, 90, 30, 0, 3, {100, 100, 200}, {8, 10, 25}, {1, 1, 1}, 1, 1, 1, 1},
    {"Chorus+Pan+Tremolo", 100, 0, 0, 0, 0, 95, 99, 90, 0, 0, 2, {40, 40, 200}, {16, 99, 7}, {0, 0, 0}, 1, 1, 1, 0},
    {"Flanger III", 18, 78, 1, 1, 1, 88, 99, 92, 50, 0, 0, {15, 40, 300}, {90, 0, 35}, {0, 0, 0}, 1, 0, 0, 0},
};

std::string preset_name(int n) {
    char b[48];
    if (n >= 80 && n <= 99) std::snprintf(b, sizeof b, "%02d %s", n, kFactory[n - 80].name);
    else if (n == 0) std::snprintf(b, sizeof b, "00 (autostore)");
    else std::snprintf(b, sizeof b, "%02d", n);
    return b;
}

// The feedback VCA's code for each FEEDBACK value, as version 28.12 drives it (read back on its
// S&H; between the points it was read at, interpolated), and the loop gain it gives: 0.2255 dB a code
// (the 2150A's network, unit.hpp), +0.3 dB at $18 (99 %) with the reconstruction filter's 0.5 dB
// ripple trough, so +0.8 dB at its peaks.
double loop_peak_db(int feedback, bool hicut) {
    static const int pct[14] = {1, 3, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95, 99};
    static const int code[14] = {0xFF, 0xDC, 0xC9, 0xAA, 0x8A, 0x76, 0x66, 0x59, 0x4C, 0x40, 0x33, 0x26, 0x1F, 0x18};
    double c = 0xFF;
    if (feedback >= 99) c = 0x18;
    else
        for (int i = 1; i < 14; i++)
            if (feedback <= pct[i]) {
                c = code[i - 1] + double(code[i] - code[i - 1]) * (feedback - pct[i - 1]) / (pct[i] - pct[i - 1]);
                break;
            }
    if (hicut) c -= 1.0;   // the firmware makes up one code when a high cut is in (the filters' loss)
    return 0.2255 * (24.0 - c) + tc2290::Unit::kLoopDb + 20.0 * std::log10(tc2290::Unit::kConverterGain);
}

class Tc2290Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        const auto& b = roms.bytes(0);
        const bool bat = state.size() == size_t(tc2290::Engine::kBattery);
        if (!engine_.boot(b.data(), b.size(), bat ? reinterpret_cast<const uint8_t*>(state.data()) : nullptr,
                          bat ? state.size() : 0)) {
            *err = "the firmware did not start";
            return false;
        }
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }

    // From the unit's design, as the DMX 15-80's: the delay and the feedback loop's gain at its peak
    // (the firmware's VCA code for the FEEDBACK value), to 60 dB down, plus 1 s for the analog stages;
    // endless where that gain reaches 0 dB (FEEDBACK 97-99; 96 rings 162 s at 1023 ms). Modulation and the DYN section only take
    // gain away from the loop, except DYN REVERSE's expansion, which is not counted.
    double tail_seconds() const override {
        const double g = loop_peak_db(tail_fb_, tail_hicut_);
        if (g >= 0) return std::numeric_limits<double>::infinity();
        const double d = std::max(0.001, tail_delay_ms_ / 1000.0);
        return d * (1.0 + 60.0 / -g) + 1.0;
    }

    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        const Target t = target_of(v);
        engine_.set_target(t);
        tail_fb_ = t.feedback, tail_hicut_ = t.hicut != 0, tail_delay_ms_ = t.delay10 / 10.0;
        in_db_ = v[Input];
        engine_.set_input_gain(std::pow(10.0f, in_db_ / 20.0f));
        // before audio starts, type it here so the first block hears it (a session load, an offline
        // render); once audio runs, the audio thread's driver types it
        if (!audio_started_.load(std::memory_order_acquire)) {
            int free = 0;
            if (owner_.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) {
                if (!audio_started_.load(std::memory_order_acquire)) engine_.run_until_idle();
                owner_.store(0, std::memory_order_release);
            }
        }
    }

    // The host has taken what the unit offered (a recalled preset, or the panel's keys) without a
    // set_params: those values are now the target, so the driver does not type the old ones back.
    void adopted(const std::vector<float>& v) override {
        offer_.host_set(v);
        const Target t = target_of(v);
        engine_.set_target(t);
        tail_fb_ = t.feedback, tail_hicut_ = t.hicut != 0, tail_delay_ms_ = t.delay10 / 10.0;
    }

    static Target target_of(const std::vector<float>& v) {
        auto I = [&](int p, int lo, int hi) { return std::clamp(int(std::lround(v[size_t(p)])), lo, hi); };
        Target t;
        t.preset = I(Preset, 0, 99);
        t.delay10 = Target::legal_delay10(v[Delay]);
        t.feedback = I(Feedback, 0, 99);
        t.hicut = 3 - I(HiCut, 0, 3);
        t.locut = I(LoCut, 0, 3);
        t.fb_inv = v[FbInv] > 0.5f;
        t.dly_vol = I(DelayVol, 0, 99);
        t.dir_vol = I(DirectVol, 0, 99);
        t.total = I(TotalVol, 0, 99);
        t.pan = I(Pan, 0, 99);
        t.dly_inv = v[DelayInv] > 0.5f;
        t.pan_route = I(PanRoute, 0, 3);
        for (int s = 0; s < 3; s++) {
            t.speed[s] = Target::legal_speed(v[size_t(DlySpeed + 3 * s)]);
            t.depth[s] = I(DlyDepth + 3 * s, 0, 99);
            t.wave[s] = I(DlyWave + 3 * s, 0, 3);
        }
        t.dly_mod = v[DlyMod] > 0.5f;
        t.pan_mod = v[PanMod] > 0.5f;
        t.dyn_mod = v[DynMod] > 0.5f;
        t.reverse = v[Reverse] > 0.5f;
        t.on = v[DelayOn] > 0.5f;
        return t;
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        tc2290::Panel p = engine_.panel();
        if (!p.valid) return o;
        if (p.stopped) {
            o.status = "the firmware stopped";
            return o;
        }
        o.panel = display_text(p);
        if (!p.have_cur) return o;
        const Target& c = p.cur;
        char b[48];
        o.param[Preset] = preset_name(c.preset);
        if (c.delay10 >= 1000) std::snprintf(b, sizeof b, "%d ms", c.delay10 / 10);
        else std::snprintf(b, sizeof b, "%d.%d ms", c.delay10 / 10, c.delay10 % 10);
        o.param[Delay] = b;
        o.param[Feedback] = std::to_string(c.feedback) + " %";
        o.param[HiCut] = kHiCut[3 - (c.hicut & 3)];
        o.param[LoCut] = kLoCut[c.locut & 3];
        o.param[DelayVol] = std::to_string(c.dly_vol);
        o.param[DirectVol] = std::to_string(c.dir_vol);
        o.param[TotalVol] = std::to_string(c.total);
        o.param[PanRoute] = kRoute[c.pan_route & 3];
        // no panning at all unless DELAY or DIRECT is lit in the PAN section (owner's manual 5.5)
        const bool panning = c.pan_route != 0;
        if (panning) o.param[Pan] = std::to_string(c.pan);
        for (int s = 0; s < 3; s++) {
            if (s == tc2290::SetPan && !panning) continue;
            const int sp = c.speed[s];
            if (sp >= 1000) std::snprintf(b, sizeof b, "10 Hz");
            else if (sp >= 100) std::snprintf(b, sizeof b, "%d.%d Hz", sp / 100, sp / 10 % 10);
            else std::snprintf(b, sizeof b, "0.%02d Hz", sp);
            o.param[size_t(DlySpeed + 3 * s)] = b;
            o.param[size_t(DlyDepth + 3 * s)] = std::to_string(c.depth[s]) + " %";
            o.param[size_t(DlyWave + 3 * s)] = kWave[c.wave[s] & 3];
        }
        for (int q : {FbInv, DelayInv, DlyMod, DynMod, Reverse, DelayOn}) o.param[size_t(q)] = " ";
        if (panning) o.param[PanMod] = " ";
        std::snprintf(b, sizeof b, "%+.1f dB", double(in_db_));
        o.param[Input] = b;
        if (p.busy) o.status = "typing on the panel...";
        return o;
    }

    // The battery RAM: the 100 presets, the specials and the unit's last settings.
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override { engine_.panel_key(id, down); }
    kit::PanelState panel() const override {
        kit::PanelState s;
        tc2290::Panel p = engine_.panel();
        if (!p.valid) return s;
        s.valid = !p.stopped;
        s.digits.assign(kPanelDigits, 0);
        for (int k = 0; k < kPanelDigits; k++) s.digits[size_t(k)] = tc2290::seg4511(nibble(p, k));
        s.leds.assign(kPanelLeds, 0);
        for (int code = 0; code < kPanelLeds; code++)
            if (code % 10 < 8 && (p.led[code / 10] >> (code % 10) & 1)) s.leds[size_t(code)] = 255;
        if (p.driver_key) s.held.push_back(p.driver_key);
        if (p.adopt_serial) {
            s.adopt = values_of(p.adopt);
            s.adopt_serial = p.adopt_serial;
        }
        offer_.report(s);   // withdrawn if the host has moved what the keys set
        return s;
    }

    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (int i = 0; i < 20; i++) {
            const Factory& f = kFactory[i];
            Target t;
            t.preset = 80 + i;
            t.delay10 = f.delay10, t.feedback = f.feedback, t.hicut = f.hicut, t.locut = f.locut, t.fb_inv = f.fb_inv;
            t.dly_vol = f.dly, t.dir_vol = f.dir, t.total = f.total, t.pan = f.pan, t.dly_inv = f.dly_inv;
            t.pan_route = f.route;
            for (int s = 0; s < 3; s++) t.speed[s] = f.speed[s], t.depth[s] = f.depth[s], t.wave[s] = f.wave[s];
            t.dly_mod = f.dly_mod, t.pan_mod = f.pan_mod, t.dyn_mod = f.dyn_mod, t.reverse = f.reverse, t.on = true;
            out.push_back({preset_name(80 + i), values_of(t)});
        }
        return out;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int free = 0;
        if (!owner_.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) {   // the control side is typing
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_started_.store(true, std::memory_order_release);
        engine_.process(in[0], out_l, out_r, n);
        owner_.store(0, std::memory_order_release);
    }

private:
    // digit k as the panel numbers them: 0-5 the low nibbles of scan phases 0-5, 6-11 the high ones
    static int nibble(const tc2290::Panel& p, int k) { return k < 6 ? p.bcd[k] & 15 : p.bcd[k - 6] >> 4; }
    static std::string display_text(const tc2290::Panel& p) {
        auto field = [&](int from, int to) {
            std::string s;
            for (int k = from; k <= to; k++) {
                const int v = nibble(p, k);
                s += v < 10 ? char('0' + v) : ' ';
            }
            const size_t a = s.find_first_not_of(' ');
            return a == std::string::npos ? std::string() : s.substr(a);
        };
        return "DLY " + field(6, 9) + "  PRE " + field(10, 11) + "  FB " + field(0, 1) + "  OUT " + field(2, 3) +
               "  MOD " + field(4, 5);
    }
    // a Target as plain parameter values, in table order (the first kAdopted parameters)
    static std::vector<float> values_of(const Target& t) {
        std::vector<float> v(size_t(kAdopted), 0.0f);
        v[Preset] = float(t.preset);
        v[Delay] = float(t.delay10) / 10.0f;
        v[Feedback] = float(t.feedback);
        v[HiCut] = float(3 - (t.hicut & 3));
        v[LoCut] = float(t.locut & 3);
        v[FbInv] = t.fb_inv ? 1.0f : 0.0f;
        v[DelayVol] = float(t.dly_vol);
        v[DirectVol] = float(t.dir_vol);
        v[TotalVol] = float(t.total);
        v[Pan] = float(t.pan);
        v[DelayInv] = t.dly_inv ? 1.0f : 0.0f;
        v[PanRoute] = float(t.pan_route & 3);
        for (int s = 0; s < 3; s++) {
            v[size_t(DlySpeed + 3 * s)] = float(t.speed[s]) / 100.0f;
            v[size_t(DlyDepth + 3 * s)] = float(t.depth[s]);
            v[size_t(DlyWave + 3 * s)] = float(t.wave[s] & 3);
        }
        v[DlyMod] = t.dly_mod ? 1.0f : 0.0f;
        v[PanMod] = t.pan_mod ? 1.0f : 0.0f;
        v[DynMod] = t.dyn_mod ? 1.0f : 0.0f;
        v[Reverse] = t.reverse ? 1.0f : 0.0f;
        v[DelayOn] = t.on ? 1.0f : 0.0f;
        return v;
    }

    tc2290::Engine engine_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (typing before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    float in_db_ = 0;                                            // control thread
    int tail_fb_ = 0;                                            // control thread: the tail's settings
    bool tail_hicut_ = false;
    double tail_delay_ms_ = 1023;
    mutable kit::FirmwareOffer offer_;                           // control thread: what the keys set, offered to the host
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROM missing";
        return nullptr;
    }
    if (!roms.slots[0].known) {
        // another version keeps its settings elsewhere in RAM, which the driver reads back
        *err = "only version 28.12 of the firmware is supported (this image is not it)";
        return nullptr;
    }
    auto m = std::make_unique<Tc2290Machine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon 2290";
    i.state_tag = "TC2290KIT";
    i.settings_name = "Reflecticon2290";
    i.rom_env = "TC2290_ROMPATH";
    i.inputs = 1;
    i.tail_seconds = 10;
    i.own_mix = true;   // DELAY and DIRECT volumes are the panel's own: they are the wet/dry
    using K = kit::Param;
    std::vector<std::string> presets;
    for (int n = 0; n < 100; n++) presets.push_back(preset_name(n));
    const std::vector<std::string> hicut(kHiCut, kHiCut + 4), locut(kLoCut, kLoCut + 4), route(kRoute, kRoute + 4),
        wave(kWave, kWave + 4);
    i.params = {
        {"preset", "Preset", K::Choice, 0, 99, 80, presets, ""},
        {"delay", "Delay Time", K::Float, 0.0f, 1023.0f, 1023.0f, {}, "ms"},
        {"feedback", "Feedback Level", K::Int, 0, 99, 0, {}, "%"},
        {"hicut", "Feedback High Cut", K::Choice, 0, 3, 3, hicut, ""},
        {"locut", "Feedback Low Cut", K::Choice, 0, 3, 0, locut, ""},
        {"fbinv", "Feedback Inverse", K::Bool, 0, 1, 0, {}, ""},
        {"delayvol", "Delay Volume", K::Int, 0, 99, 99, {}, ""},
        {"directvol", "Direct Volume", K::Int, 0, 99, 99, {}, ""},
        {"totalvol", "Delay+Direct Volume", K::Int, 0, 99, 85, {}, ""},
        {"pan", "Pan Position", K::Int, 0, 99, 99, {}, ""},
        {"delayinv", "Delay Inverse", K::Bool, 0, 1, 0, {}, ""},
        {"panroute", "Pan Delay-Direct", K::Choice, 0, 3, 0, route, ""},
        {"dlyspeed", "Delay Mod Speed", K::Float, 0.1f, 10.0f, 0.4f, {}, "Hz"},
        {"dlydepth", "Delay Mod Depth", K::Int, 0, 99, 35, {}, "%"},
        {"dlywave", "Delay Mod Wave Form", K::Choice, 0, 3, 0, wave, ""},
        {"panspeed", "Pan Mod Speed", K::Float, 0.1f, 10.0f, 0.5f, {}, "Hz"},
        {"pandepth", "Pan Mod Depth", K::Int, 0, 99, 99, {}, "%"},
        {"panwave", "Pan Mod Wave Form", K::Choice, 0, 3, 0, wave, ""},
        {"dynspeed", "Dyn Mod Speed", K::Float, 0.1f, 10.0f, 2.0f, {}, "Hz"},
        {"dyndepth", "Dyn Mod Depth", K::Int, 0, 99, 35, {}, "%"},
        {"dynwave", "Dyn Mod Wave Form", K::Choice, 0, 3, 3, wave, ""},
        {"dlymod", "Delay Mod", K::Bool, 0, 1, 0, {}, ""},
        {"panmod", "Pan Mod", K::Bool, 0, 1, 0, {}, ""},
        {"dynmod", "Dyn Mod", K::Bool, 0, 1, 0, {}, ""},
        {"reverse", "Dyn Reverse", K::Bool, 0, 1, 0, {}, ""},
        {"delayon", "Delay On", K::Bool, 0, 1, 1, {}, ""},
        {"input", "Input", K::Float, kInMin, kInMax, 0, {}, "dB"},
    };
    kit::tempo_sync(i.params, {"delay", "dlyspeed", "panspeed", "dynspeed"});
    kit::group(i.params, "Preset", {{"preset", "Preset"}});
    kit::group(i.params, "Input", {{"input", "Input Gain"}, {"delayon", "Delay On"}});
    kit::group(i.params, "Delay", {{"delay", "Time"}, {"dlymod", "Mod"}});
    kit::group(i.params, "Feedback", {{"feedback", "Level"}, {"hicut", "High Cut"}, {"locut", "Low Cut"}, {"fbinv", "Inverse"}});
    kit::group(i.params, "Output Volumes", {{"delayvol", "Delay"}, {"directvol", "Direct"}, {"totalvol", "Delay+Direct"},
                                            {"pan", "Pan"}, {"delayinv", "Inverse"}});
    kit::group(i.params, "Pan", {{"panroute", "Delay-Direct"}, {"panmod", "Mod"}});
    kit::group(i.params, "Dyn", {{"dynmod", "Mod"}, {"reverse", "Reverse"}});
    kit::group(i.params, "Modulation: Delay", {{"dlyspeed", "Speed"}, {"dlydepth", "Depth"}, {"dlywave", "Wave Form"}});
    kit::group(i.params, "Modulation: Pan", {{"panspeed", "Speed"}, {"pandepth", "Depth"}, {"panwave", "Wave Form"}});
    kit::group(i.params, "Modulation: Dyn", {{"dynspeed", "Speed"}, {"dyndepth", "Depth"}, {"dynwave", "Wave Form"}});
    i.groups = {"Preset", "Input", "Delay", "Feedback", "Output Volumes", "Pan", "Dyn", "Modulation: Delay",
                "Modulation: Pan", "Modulation: Dyn"};
    kit::describe(i.params, {
        {"preset", "Recalls one of the unit's 100 presets: 80-99 are the factory's, 0-79 start as copies of 80. "
                   "Its settings then come back to the controls."},
        {"delay", "DELAY time: 0.1 ms steps below 100 ms, whole milliseconds up to 1023."},
        {"feedback", "FEEDBACK LEVEL: how much of the delay goes back to its input. Near the top the loop "
                     "gain reaches unity and short delays ring on their own."},
        {"hicut", "FEEDBACK HIGH cut: a low-pass in the feedback loop; 33 kHz is off."},
        {"locut", "FEEDBACK LOW cut: a high-pass in the feedback loop; 0 kHz is off."},
        {"fbinv", "FEEDBACK INV.: the feedback phase-inverted."},
        {"delayvol", "OUTPUT VOLUMES, DELAY: the delayed signal's level."},
        {"directvol", "OUTPUT VOLUMES, DIRECT: the direct signal's level."},
        {"totalvol", "OUTPUT VOLUMES, DELAY+DIRECT: both together."},
        {"pan", "OUTPUT VOLUMES, PAN: the fixed pan position (delay 0 = right, direct 0 = left). Only "
                "with DELAY or DIRECT lit in the PAN section."},
        {"delayinv", "OUTPUT VOLUMES INV.: the delayed signal phase-inverted at the outputs."},
        {"panroute", "PAN section DELAY-DIRECT: which signal the panner moves. With neither, the delay goes to "
                     "both outputs in opposite phase (broad, not mono-compatible) and the direct stays centred."},
        {"dlyspeed", "MODULATION, DELAY set: SPEED of the delay-time sweep (with ENV or TRIG, of the change)."},
        {"dlydepth", "MODULATION, DELAY set: DEPTH."},
        {"dlywave", "MODULATION, DELAY set: SINE, RAND (a random sweep), ENV (a ramp started by the input), "
                    "TRIG (a sine that stops when the input stops)."},
        {"panspeed", "MODULATION, PAN set: SPEED of the pan movement."},
        {"pandepth", "MODULATION, PAN set: DEPTH."},
        {"panwave", "MODULATION, PAN set: WAVE FORM."},
        {"dynspeed", "MODULATION, DYN set: SPEED of the volume modulation."},
        {"dyndepth", "MODULATION, DYN set: DEPTH."},
        {"dynwave", "MODULATION, DYN set: WAVE FORM (ENV and TRIG: compressing, ducking, gating)."},
        {"dlymod", "DELAY section MOD: the delay-time modulation on."},
        {"panmod", "PAN section MOD: the pan modulation on."},
        {"dynmod", "DYN section MOD: the volume modulation on."},
        {"reverse", "DYN section REVERSE: the dynamic effects turned round (tremolo moves delay against direct; "
                    "ducking becomes gating)."},
        {"delayon", "DELAY ON: off passes the direct signal only."},
        {"input", "INPUT GAIN: the level into the unit, before its converter. 0 dB puts the plugin's full scale "
                  "at the converter's full scale."},
    });
    i.roms = {
        {"firmware EPROM (27256)", {32768},
         {{"8519fd39a0d04d586c8c4ed790fc1fa0d033dcb36e22eb2b15762afbe359a490", "28.12"}},
         {"2290", "28.12", "28_12"}},
    };
    i.about = "An emulation of a 1980s digital delay running its own firmware, from the schematics and the "
              "owner's manual. Bring your own 28.12 EPROM image. Not affiliated with or endorsed by the maker.";
    i.panel = tc2290_layout();
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace tc2290plug
