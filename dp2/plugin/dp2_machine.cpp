#include "dp2_machine.hpp"
#include "dp2_panel.hpp"
#include "../core/engine.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace dp2plug {
namespace {

enum P { Program, NumParams };

std::string trim(const char* s, size_t n) {
    std::string t(s, n);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

class Dp2Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        if (!engine_.boot(roms.bytes(0), roms.bytes(1), state)) {
            *err = "the OS did not start (not the DP/2 1.02 ROMs?)";
            return false;
        }
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // Two ROM presets hold what they are given for good: 56 (30th St. Station) settles into a steady
    // -65 dBFS cycle 35 dB under a burst, 90 (Blazing Phaser) feeds back at a loop gain of 1 or more
    // and keeps sounding near -27 dBFS (both measured to 115 s). Every other program reports
    // Info::tail_seconds (see "Tails" in shared/README.md for what that figure does not cover).
    double tail_seconds() const override {
        return program_ == 56 || program_ == 90 ? std::numeric_limits<double>::infinity() : -1.0;
    }

    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        dp2::Target t;
        t.program = std::clamp(int(std::lround(v[Program])), 0, 99);
        program_ = t.program;
        engine_.set_target(t);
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
        const dp2::Shown p = engine_.panel();
        if (!p.valid) return o;
        o.panel = trim(p.lcd, 16) + "|" + trim(p.lcd + 16, 16);
        if (p.stopped) {
            o.status = "the OS stopped";
            return o;
        }
        char num[8];
        std::snprintf(num, sizeof num, "%02d", p.loaded >= 0 ? p.loaded : program_);
        o.param[Program] = p.loaded >= 0 && p.name[0] ? std::string(num) + " " + p.name : std::string(num);
        if (p.busy) o.status = "loading program " + std::string(num) + "...";
        else if (p.gave_up)
            o.status = "the unit did not take program change " + std::to_string(p.failed) +
                       " (its MIDI settings, on the SYS/MIDI page, may have changed)";
        else if (p.panel_list && p.loaded < 0)
            o.status = std::string("a configuration from the panel: ") + p.name;
        return o;
    }

    // The battery RAM: user presets, configurations, the MIDI settings and the last selection.
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override { engine_.panel_key(id, down); }
    kit::PanelState panel() const override {
        kit::PanelState s;
        const dp2::Shown p = engine_.panel();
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
            if (p.adopt_program >= 0) s.adopt[Program] = float(p.adopt_program);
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
    dp2::Engine engine_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    int program_ = 2;                    // control thread: the program asked for
    mutable kit::FirmwareOffer offer_;   // control thread: what the keys set, offered to the host
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<Dp2Machine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon DP2";
    i.state_tag = "DP2KIT";
    i.settings_name = "ReflecticonDP2";
    i.rom_env = "DP2_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 30;   // fixed (shared/README.md, Tails): the longest decaying program, 69, rings 21.3 s
    using K = kit::Param;
    i.params = {
        {"program", "Program", K::Int, 0, 99, 2, {}, ""},
    };
    kit::group(i.params, "Program", {{"program", "Program"}});
    i.groups = {"Program"};
    i.mix_group = "Program";
    kit::describe(i.params, {
        {"program",
         "The 2U preset, 0-99, loaded by the unit's own OS as a MIDI program change loads it (0-29 are the "
         "user presets, factory copies until rewritten on the panel; 30-99 are in ROM). The readout is the "
         "name on the unit's display."},
    });
    i.roms = {
        {"OS EPROM U28", {32768}, {{"564a38bda5c6829f4160751d10ee6f5f1905db9a29e1b6864f873678ea5bf6a6", "1.02"}}, {"u28", "os"}},
        {"code EPROM U27", {262144}, {{"31c6e37f90182e7b627eeebeb3405b300ceae0f4941e8dc7f6e636ac1634c86e", "1.02"}}, {"u27", "code"}},
    };
    i.about = "An emulation of a 1990s dual-processor effects unit running its own OS and effect programs. "
              "Bring your own 1.02 ROM images (OS U28, code U27). Not affiliated with or endorsed by the maker.";
    i.panel = dp2_layout();
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dp2plug
