#include "dp4_machine.hpp"
#include "dp4_panel.hpp"
#include "../core/analog_stage.hpp"
#include "../core/engine.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace dp4plug {
namespace {

enum P { Config, PresetA, PresetB, PresetC, PresetD, Inputs34, Outputs, NumParams };

// The analog model around the converters (core/analog_stage.hpp, from the DP/4+ analog board): off
// until the user decides; the converters alone run instead.
constexpr bool kAnalog = false;

// the display's text without trailing spaces, runs of spaces as one (names are laid out in columns)
std::string tidy(const char* s, size_t n) {
    std::string t;
    for (size_t i = 0; i < n && s[i]; i++)
        if (s[i] != ' ' || (!t.empty() && t.back() != ' ')) t += s[i];
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}
std::string trim(const char* s, size_t n) {
    std::string t(s, n);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}
std::string num2(int v) {
    char b[8];
    std::snprintf(b, sizeof b, "%02d", v);
    return b;
}

class Dp4Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        if (kAnalog) {
            analog_ = std::make_unique<dp4::AnalogModel>();
            engine_.set_analog(analog_.get());
        }
        if (!engine_.boot(roms.bytes(0), roms.bytes(1), state)) {
            *err = "the OS did not start (not the DP/4 1.15 ROMs?)";
            return false;
        }
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // Three factory configurations hold what they are given for good, while the unit that does it runs
    // the configuration's own preset: 4 (PitchSwept Chain, unit A, pitch fed back into the reverb) and
    // 40 (DDL Plt Flanger, units C/D, delay fed back through the flanger) were still sounding at 115 s
    // after a burst; 49 (Lunar Self-Gen, units C/D) sounds at about -35 dBFS with no input at all. Every other
    // setting reports Info::tail_seconds (see "Tails" in shared/README.md for what it does not cover).
    double tail_seconds() const override {
        const dp4::Shown p = engine_.panel();
        const int config = p.config >= 0 ? p.config : target_.config;
        auto own = [&](int u) { return (p.config >= 0 ? p.preset[u] : target_.preset[u]) == -1; };
        const bool held = (config == 4 && own(0)) || (config == 40 && own(2)) || (config == 49 && own(2));
        return held ? std::numeric_limits<double>::infinity() : -1.0;
    }

    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        dp4::Target t;
        t.config = std::clamp(int(std::lround(v[Config])), 0, 51);
        for (int u = 0; u < 4; u++) t.preset[u] = std::clamp(int(std::lround(v[PresetA + u])), -1, 99);
        target_ = t;
        engine_.set_target(t);
        engine_.set_io(std::lround(v[Inputs34]) == 1, dp4::Outs(std::clamp(int(std::lround(v[Outputs])), 0, 2)));
        // before audio starts, load it here so the first block hears it (a session load, an offline
        // render); once audio runs, the audio thread's driver loads it
        if (!audio_started_.load(std::memory_order_acquire)) {
            int free = 0;
            if (owner_.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) {
                if (!audio_started_.load(std::memory_order_acquire)) engine_.run_until_idle();
                owner_.store(0, std::memory_order_release);
            }
        }
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        const dp4::Shown p = engine_.panel();
        if (!p.valid) return o;
        o.panel = trim(p.lcd, 16) + "|" + trim(p.lcd + 16, 16);
        if (p.stopped) {
            o.status = "the OS stopped";
            return o;
        }
        // what the OS has loaded (a panel setting the host adopts is not typed back through set_params);
        // before the first load, what the host asked for
        const bool have = p.config >= 0;
        o.param[Config] = num2(have ? p.config : target_.config) + (have && p.name[0] ? " " + tidy(p.name, 16) : "");
        for (int u = 0; u < 4; u++) {
            std::string& r = o.param[size_t(PresetA + u)];
            const int v = have ? p.preset[u] : target_.preset[u];
            if (have && !(p.units >> u & 1)) r = "not in this configuration";
            else if (v == -2) r = "set on the panel";
            else if (v < 0) r = "the configuration's";
            else r = num2(v) + (have && p.unit_name[u][0] ? " " + tidy(p.unit_name[u], 16) : "");
        }
        if (p.busy) o.status = "loading...";
        else if (p.ignored >= 0)
            o.status = "the unit did not take program change " + std::to_string(p.ignored % 128) + " on channel " +
                       std::to_string(p.ignored / 128 + 1) + " (its MIDI settings, on the SYSTEM pages, may have changed)";
        return o;
    }

    // The battery RAM: user presets and configurations, the MIDI settings and the last selection.
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override { engine_.panel_key(id, down); }
    kit::PanelState panel() const override {
        kit::PanelState s;
        const dp4::Shown p = engine_.panel();
        if (!p.valid) return s;
        s.valid = !p.stopped;
        const bool blink_on =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() %
                500 < 250;
        const uint32_t lit = (p.led_on & ~p.led_blink) | (blink_on ? p.led_blink : 0u);
        s.leds.assign(kLeds, 0);
        for (int i = 0; i < kLeds; i++) s.leds[size_t(i)] = (lit >> i & 1) ? 255 : 0;
        // the digits: LED 23 - k (left) and 31 - k (right) are segments a..g, 16 and 24 the points
        s.digits.assign(kDigits, 0);
        for (int d = 0; d < kDigits; d++) {
            const int top = d ? 31 : 23;
            uint8_t g = 0;
            for (int k = 0; k < 7; k++) g |= uint8_t(((lit >> (top - k)) & 1) << k);
            g |= uint8_t(((lit >> (top - 7)) & 1) << 7);
            s.digits[size_t(d)] = g;
        }
        s.alpha.assign(p.lcd, size_t(kLcd));
        if (p.adopt_serial) {
            s.adopt.assign(NumParams, std::nanf(""));
            if (p.adopt_config >= 0) {
                s.adopt[Config] = float(p.adopt_config);
                for (int u = 0; u < 4; u++) s.adopt[size_t(PresetA + u)] = -1.0f;   // its own presets
            }
            s.adopt_serial = p.adopt_serial;
        }
        offer_.report(s);   // withdrawn if the host has moved what the keys set
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int free = 0;
        if (!owner_.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) {   // the control side is loading
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_started_.store(true, std::memory_order_release);
        engine_.process(in, out_l, out_r, n);
        owner_.store(0, std::memory_order_release);
    }

private:
    dp4::Engine engine_;
    std::unique_ptr<dp4::AnalogModel> analog_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    dp4::Target target_;                 // control thread: what the host asked for
    mutable kit::FirmwareOffer offer_;   // control thread: what the keys set, offered to the host
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<Dp4Machine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon DP4";
    i.state_tag = "DP4KIT";
    i.settings_name = "ReflecticonDP4";
    i.rom_env = "DP4_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 30;   // fixed (shared/README.md, Tails): the longest decaying configuration, 45, rings 11.2 s
    using K = kit::Param;
    i.params = {
        {"config", "Configuration", K::Int, 0, 51, 14, {}, ""},
        {"presetA", "Preset A", K::Int, -1, 99, -1, {}, ""},
        {"presetB", "Preset B", K::Int, -1, 99, -1, {}, ""},
        {"presetC", "Preset C", K::Int, -1, 99, -1, {}, ""},
        {"presetD", "Preset D", K::Int, -1, 99, -1, {}, ""},
        {"inputs34", "Inputs 3/4", K::Choice, 0, 1, 1, {"silent", "inputs 1/2"}, ""},
        {"outputs", "Outputs", K::Choice, 0, 2, 2, {"1/2", "3/4", "1/2 and 3/4"}, ""},
    };
    kit::group(i.params, "Configuration", {{"config", "Configuration"}, {"inputs34", "Inputs 3/4"}, {"outputs", "Outputs"}});
    kit::group(i.params, "Units", {{"presetA", "A"}, {"presetB", "B"}, {"presetC", "C"}, {"presetD", "D"}});
    i.groups = {"Configuration", "Units"};
    i.mix_group = "Configuration";
    kit::describe(i.params, {
        {"config",
         "The configuration, 0-51, loaded by the unit's own OS as a MIDI program change on channel 5 loads it: how "
         "the four units are joined and what each runs (0-49 in ROM until rewritten on the panel; 50 and 51 select "
         "4U and 2U presets). The readout is the name on the unit's display."},
        {"presetA",
         "A preset of unit A's own, as a program change on channel 1 loads it, or -1 for the configuration's. In a "
         "configuration of one 4U unit it is a 4U preset, of two pairs a 2U preset, of single units a 1U preset "
         "(0-49 the user presets, 50-99 the ROM's)."},
        {"presetB", "Unit B's preset (channel 2), or -1 for the configuration's: only in configurations where B runs "
                    "on its own (1U)."},
        {"presetC", "Unit C's preset (channel 3), or -1 for the configuration's: in configurations of two pairs (a 2U "
                    "preset for C and D) or of single units."},
        {"presetD", "Unit D's preset (channel 4), or -1 for the configuration's: only in configurations of four "
                    "single units."},
        {"inputs34",
         "The DP/4 has four inputs: the host's pair always feeds inputs 1/2; this sets whether it feeds 3/4 too "
         "(configurations with more than one source then hear it on each)."},
        {"outputs",
         "The DP/4 has four outputs: which the host hears. 1/2 and 3/4 mixes the pairs at half level each. In "
         "configurations of one 4U unit, outputs 1/2 carry the whole unit and 3/4 are muted, as on the DP/4+ "
         "board, so 1/2 and 3/4 then hears outputs 1/2."},
    });
    i.roms = {
        {"OS EPROM", {32768}, {{"664c7c0f89ca9a4055bc5d19b84e5f561065dd44ee8dd3282f87ac2e1d7c2465", "1.15"}}, {"os"}},
        {"data EPROM", {131072}, {{"392f689ef2b9b2fcdfe0ce021fc8b5ea04d609fe5ce1d4928f47a321d7311302", "1.15"}}, {"ucode", "data"}},
    };
    i.about = "An emulation of a 1990s four-processor effects unit running its own OS and effect programs. "
              "Bring your own 1.15 ROM images (OS and data). Not affiliated with or endorsed by the maker.";
    i.panel = dp4_layout();
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dp4plug
