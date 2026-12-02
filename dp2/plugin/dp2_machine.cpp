#include "dp2_machine.hpp"
#include "dp2_panel.hpp"
#include "../core/catalog.h"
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

constexpr int kSlots = dp2::kSlots;
enum P {
    Program,
    BypassA,
    BypassB,
    SlotA,                       // unit A's list entries 1-23
    SlotB = SlotA + kSlots,      // unit B's
    Input = SlotB + kSlots,
    Output,
    ModeA,                       // per unit, what its bypass does: b (dry) or k (silence)
    ModeB,
    NumParams
};
constexpr int slot_param(int u, int s) { return (u ? SlotB : SlotA) + s; }
constexpr int bypass_param(int u) { return u ? BypassB : BypassA; }
constexpr int mode_param(int u) { return u ? ModeB : ModeA; }

// The front panel's INPUT and OUTPUT pots, taken as on the DP/4+ keypad-display board 401024101 Rev D,
// sheet 3 (the DP/2 has no schematic; assumed the same), computed as dp4_machine.cpp does: a 50k pot in an
// inverting stage, the wiper splitting it into Ra, in series with the stage's input resistor, and Rb, in its
// feedback with 1M across. Full up (Ra 0, Rb 50k):
//   input   (50k || 1M) / 2.80k                                   = 17.0  (+24.6 dB)
//   output  1.27k / 2.80k divider (0.688 from 0.874k), then 11.8k:
//           0.688 * (50k || 1M) / (0.874k + 11.8k)                = 2.58  (+8.2 dB)
// The parameters are that gain in dB (0 dB = unity); fully down (Rb 0) silences the stage.
double par(double a, double b) { return a * b / (a + b); }
const float kInMax = float(20.0 * std::log10(par(50e3, 1e6) / 2.80e3));
const float kOutMax = float(20.0 * std::log10(2.80 / (1.27 + 2.80) * par(50e3, 1e6) / (par(1.27e3, 2.80e3) + 11.8e3)));
constexpr float kInMin = -60.0f, kOutMin = -60.0f;
float pot_gain(float db, float lo) { return db <= lo + 1e-3f ? 0.0f : std::pow(10.0f, db / 20.0f); }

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
        host_.assign(NumParams, 0.0f);
        offered_.assign(NumParams, std::nanf(""));
        // the catalog: every algorithm's entries, drawn by the OS's own page code (about 40 ms)
        u28_ = roms.bytes(0), u27_ = roms.bytes(1);
        reader_ = std::make_unique<dp2::PageReader>(u28_.data(), u27_.data());
        const std::string bat = engine_.battery();
        catalog_.build(*reader_, reinterpret_cast<const uint8_t*>(bat.data()));
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // Two ROM presets hold what they are given for good: 56 (30th St. Station) settles into a steady
    // -65 dBFS cycle 35 dB under a burst, 90 (Blazing Phaser) feeds back at a loop gain of 1 or more
    // and keeps sounding near -27 dBFS (both measured to 115 s). An edited program can ring longer
    // than any fixed figure (Versatile Hall's decay goes to 250 s), so it reports no end either.
    // Every other program reports Info::tail_seconds (see "Tails" in shared/README.md).
    double tail_seconds() const override {
        const dp2::Shown p = engine_.panel();
        const bool edited = p.valid && (p.unit[0].edited || p.unit[1].edited);
        return edited || target_.program == 56 || target_.program == 90 ? std::numeric_limits<double>::infinity() : -1.0;
    }

    // The program is always the host's. A unit's parameters, bypass and bypass mode go to the OS once
    // the host has moved them. What the host has not moved is the OS's: after each program load, and when a session
    // opens (the battery RAM holds its edits), the OS's own values are offered back to the host
    // (panel()), as are the panel's after it was used.
    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        const int prog = std::clamp(int(std::lround(v[Program])), 0, 99);
        const bool new_program = !first_ && prog != target_.program;
        auto moved = [&](int i) {
            return std::abs(v[size_t(i)] - host_[size_t(i)]) > 1e-6f &&
                   !(std::abs(v[size_t(i)] - offered_[size_t(i)]) <= 1e-6f);   // NaN: not offered
        };
        for (int u = 0; u < 2; u++) {
            for (int s = 0; s < kSlots; s++) {
                const int i = slot_param(u, s);
                if (new_program) target_.set[u][s] = 0;   // a new program brings its own
                else if (!first_ && moved(i)) target_.set[u][s] = 1;
                target_.value[u][s] = v[size_t(i)];
            }
            if (!first_ && moved(bypass_param(u))) bypass_set_[u] = true;   // the bypass outlasts a load
            target_.bypass[u] = int8_t(bypass_set_[u] ? (v[size_t(bypass_param(u))] > 0.5f ? 1 : 0) : -1);
            if (!first_ && moved(mode_param(u))) mode_set_[u] = true;       // so does the mode (the configuration's)
            target_.kill[u] = int8_t(mode_set_[u] ? (v[size_t(mode_param(u))] > 0.5f ? 1 : 0) : -1);
        }
        if (new_program || first_) target_.adopt++, want_load_ = true;
        first_ = false;
        target_.program = prog;
        host_ = v;
        engine_.set_target(target_);
        engine_.set_levels(pot_gain(v[Input], kInMin), pot_gain(v[Output], kOutMin));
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

    // Each slot's row is named from the catalog (catalog.h) by the unit's algorithm, and shows the value
    // as the OS's own page code draws it ("2.15 sec", "-75dB", "Out-of-Phase") on the newest copy of the
    // battery RAM. Until the host's program is loaded, both come from that program's record, so a
    // program change shows its names and values at once.
    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        o.label.assign(NumParams, "");
        const dp2::Shown p = engine_.panel();
        if (!p.valid) return o;
        o.panel = trim(p.lcd, 16) + "|" + trim(p.lcd + 16, 16);
        if (p.stopped) {
            o.status = "the OS stopped";
            return o;
        }
        if (want_load_ && (p.loaded == target_.program || (p.gave_up && p.failed == target_.program))) want_load_ = false;
        const bool pending = want_load_ && p.loaded != target_.program;
        draw(pending);
        char num[8];
        std::snprintf(num, sizeof num, "%02d", pending || p.loaded < 0 ? target_.program : p.loaded);
        const std::string name = pending ? drawn_.name : std::string(p.name);
        o.param[Program] = (pending || p.loaded >= 0) && !name.empty() ? std::string(num) + " " + name : std::string(num);
        for (int u = 0; u < 2; u++) {
            const dp2::UnitShown& U = p.unit[u];
            for (int s = 0; s < kSlots; s++) {
                o.param[size_t(slot_param(u, s))] = drawn_.text[u][s];
                o.label[size_t(slot_param(u, s))] = drawn_.label[u][s];
            }
            o.param[size_t(bypass_param(u))] = !U.bypass ? " " : U.kill ? "silent" : "dry";
            o.param[size_t(mode_param(u))] = " ";
        }
        auto db = [](float x, float lo) {
            if (x <= lo + 1e-3f) return std::string("off");
            char b[24];
            std::snprintf(b, sizeof b, "%+.1f dB", double(x));
            return std::string(b);
        };
        o.param[Input] = db(host_[Input], kInMin);
        o.param[Output] = db(host_[Output], kOutMin);
        if (p.loading || pending) o.status = "loading program " + std::string(num) + "...";
        else if (p.setting) o.status = "setting parameters on the unit...";
        else if (p.gave_up)
            o.status = "the unit did not take program change " + std::to_string(p.failed) +
                       " (its MIDI settings, on the SYS/MIDI pages, may have changed)";
        else if (p.sysex_off)
            o.status = "the unit's SysEx is off (SYS/MIDI pages): parameter changes cannot reach it";
        else if (p.refused >= 0)
            o.status = std::string("the unit did not take the value for ") + (p.refused / 100 ? "B" : "A") + " " +
                       drawn_.label[p.refused / 100][p.refused % 100];
        else if (p.panel_list && p.loaded < 0)
            o.status = std::string("a configuration from the panel: ") + p.name;
        return o;
    }

    // The 2U presets as the unit holds them: 0-49 in the battery RAM (factory copies after a cold
    // start, until rewritten on the panel), 50-99 in ROM.
    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        const auto names = engine_.program_names();
        for (int n = 0; n < int(names.size()); n++) {
            char b[40];
            std::snprintf(b, sizeof b, "%02d %s", n, names[size_t(n)].c_str());
            out.push_back({b, {float(n)}});
        }
        return out;
    }

    // The battery RAM: user presets, configurations, the MIDI settings, the last selection and its edits.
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
            const float nan = std::nanf("");
            s.adopt.assign(NumParams, nan);
            if (p.adopt_panel && p.adopt_program >= 0) s.adopt[Program] = float(p.adopt_program);
            // After a load or when a session opens: what the host has set since stays the host's, and what
            // it holds already (its value gives the unit's) is left alone, so nothing moves for nothing.
            // After the panel: all of it (the host's values may be older than set_params() has seen).
            for (int u = 0; u < 2; u++) {
                const int bi = bypass_param(u);
                if (p.adopt_panel || (!bypass_set_[u] && (host_[size_t(bi)] > 0.5f) != p.unit[u].bypass))
                    s.adopt[size_t(bi)] = p.unit[u].bypass ? 1.0f : 0.0f;
                const int mi = mode_param(u);
                if (p.adopt_panel || (!mode_set_[u] && (host_[size_t(mi)] > 0.5f) != p.unit[u].kill))
                    s.adopt[size_t(mi)] = p.unit[u].kill ? 1.0f : 0.0f;
                const dp2::UnitShown& U = p.unit[u];
                for (int sl = 0; sl < U.used; sl++) {
                    const dp2::Slot& S = U.slot[sl];
                    const int i = slot_param(u, sl);
                    if (S.ok < 2) continue;
                    if (!p.adopt_panel) {
                        const double h = std::clamp(double(host_[size_t(i)]), 0.0, 1.0);
                        if (target_.set[u][sl] || S.lo + int(std::lround(h * double(S.hi - S.lo))) == S.raw) continue;
                    }
                    s.adopt[size_t(i)] = float(double(S.raw - S.lo) / double(S.hi - S.lo));
                }
            }
            s.adopt_serial = p.adopt_serial;
            if (p.adopt_serial != seen_serial_) {   // a new offer: note it; after the panel, its values stand
                seen_serial_ = p.adopt_serial;
                for (int i = 0; i < NumParams; i++) offered_[size_t(i)] = i < int(s.adopt.size()) ? s.adopt[size_t(i)] : nan;
                if (p.adopt_panel)
                    for (int u = 0; u < 2; u++) {
                        bypass_set_[u] = mode_set_[u] = false;
                        for (int sl = 0; sl < kSlots; sl++)
                            if (!std::isnan(s.adopt[size_t(slot_param(u, sl))])) target_.set[u][sl] = 0;
                    }
            }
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
    // The slots' labels and value text, drawn again when the battery RAM copy or the program changes: from
    // the units as the copy has them, or (pending) from the host's program's record. A slot past the
    // algorithm's entries is "" (hidden); GainChange, a meter the OS draws live, is "(meter)".
    void draw(bool pending) const {
        const uint32_t serial = engine_.battery_serial();
        if (drawn_.serial == serial && drawn_.pending == pending && drawn_.program == target_.program) return;
        drawn_.serial = serial, drawn_.pending = pending, drawn_.program = target_.program;
        const std::string bat = engine_.battery();
        dp2::PageReader& r = *reader_;
        r.load(reinterpret_cast<const uint8_t*>(bat.data()));
        drawn_.name.clear();
        if (pending) {
            uint8_t block[dp2::Engine::kBlock];
            for (int u = 0; u < 2; u++)
                if (engine_.program_block(bat, target_.program, u, block)) r.use_block(u, block);
            const auto names = engine_.program_names();
            drawn_.name = names[size_t(std::clamp(target_.program, 0, 99))];
        }
        for (int u = 0; u < 2; u++) {
            const dp2::PageReader::Unit un = r.unit(u);
            const dp2::CatalogAlgorithm* A = un.ok ? catalog_.algorithm(un.algorithm) : nullptr;
            for (int s = 0; s < kSlots; s++) {
                const int e = s + 1;
                std::string& text = drawn_.text[u][s];
                drawn_.label[u][s] = A && e <= A->used ? A->entry[size_t(e)].label : std::string();
                text.clear();
                if (!A || e > A->used || e > un.last) continue;
                dp2::PageReader::Field f;
                if (A->entry[size_t(e)].kind == dp2::CatalogEntry::Meter) text = "(meter)";
                else if (r.field(u, e, &f) && f.value[0]) text = f.value;
                else text = " ";   // drawn as nothing: in use, nothing to show
            }
        }
    }

    dp2::Engine engine_;
    std::vector<uint8_t> u28_, u27_;          // the ROMs the page reader runs
    std::unique_ptr<dp2::PageReader> reader_;
    dp2::Catalog catalog_;
    struct Drawn {
        uint32_t serial = ~0u;
        bool pending = false;
        int program = -1;
        std::string name;                      // the pending program's
        std::string text[2][kSlots], label[2][kSlots];
    };
    mutable Drawn drawn_;
    mutable bool want_load_ = false;           // the host has asked for a program the OS has not loaded yet
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // control thread
    bool first_ = true;
    mutable dp2::Target target_;               // what the host asks for (panel() clears what the panel took over)
    mutable bool bypass_set_[2] = {false, false};
    mutable bool mode_set_[2] = {false, false};
    std::vector<float> host_;                  // the values set_params() last had
    mutable std::vector<float> offered_;       // the last offer, NaN where none
    mutable uint32_t seen_serial_ = 0;
    mutable kit::FirmwareOffer offer_;         // what the keys set, offered to the host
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
    i.params.resize(NumParams);
    i.params[Program] = {"program", "Program", K::Int, 0, 99, 2, {}, ""};
    for (int u = 0; u < 2; u++) {
        const std::string U(1, char('A' + u)), id(1, char('a' + u));
        K& b = i.params[size_t(bypass_param(u))];
        b = {id + "Bypass", U + " Bypass", K::Bool, 0, 1, 0, {}, ""};
        b.group = "Unit " + U, b.short_name = "Bypass", b.group_pos = 0;
        b.help = "Unit " + U + "'s key on the panel, pressed with the unit selected: the unit bypassed, or back. "
                               "What bypassing does is the Bypass mode: its input passes dry (b), or nothing passes (k). "
                               "A program load leaves it as it is.";
        K& md = i.params[size_t(mode_param(u))];
        md = {id + "Mode", U + " Bypass mode", K::Choice, 0, 1, 0, {"bypass (dry)", "kill (silent)"}, ""};
        md.group = "Unit " + U, md.short_name = "Bypass mode", md.group_pos = 1;
        md.help = "What bypassing unit " + U + " does, the configuration's \"(b)ypass (k)ill\" page: bypass passes the "
                  "unit's input dry (as with its Mix at 00), kill passes nothing (as with its Volume at 00; the unit's "
                  "red LED blinks). It belongs to the configuration, not the program: a program load leaves it as it is. "
                  "Set through the OS as a SysEx parameter change.";
        for (int s = 0; s < kSlots; s++) {
            char pid[8];
            std::snprintf(pid, sizeof pid, "%s%02d", id.c_str(), s + 1);
            const std::string what = s == 0 ? "Mix" : s == 1 ? "Volume" : "Param " + std::to_string(s + 1);
            K& p = i.params[size_t(slot_param(u, s))];
            p = {pid, U + " " + what, K::Float, 0, 1, 0, {}, ""};
            p.group = "Unit " + U, p.short_name = what, p.group_pos = s + 2;
            p.help = (s == 0 ? std::string("The unit's own mix of effect and input")
                      : s == 1 ? std::string("The unit's output volume")
                               : "A parameter of the algorithm on unit " + U + ", in its edit pages' order, named as its page names it") +
                     ", across the range the OS allows. The value is as the unit's display shows it. Set through the OS as a "
                     "SysEx parameter change; a new program brings its own values." +
                     (s >= 2 ? " Hidden when the algorithm has fewer parameters. GainChange (in the compressors, expanders "
                               "and gates of seven algorithms) is a meter of the gain change, read-only on the unit too: "
                               "its row shows it as one and sets nothing."
                             : "");
        }
    }
    std::vector<std::string> soft;
    for (int u = 0; u < 2; u++)
        for (int s = 0; s < kSlots; s++) soft.push_back(i.params[size_t(slot_param(u, s))].id);
    for (auto& p : i.params)
        if (std::find(soft.begin(), soft.end(), p.id) != soft.end()) p.soft = true;   // kit::soft(), for 46 ids
    i.params[Input] = {"input", "Input", K::Float, kInMin, kInMax, 0, {}, "dB"};
    i.params[Output] = {"output", "Output", K::Float, kOutMin, kOutMax, 0, {}, "dB"};
    kit::group(i.params, "Program", {{"program", "Program"}});
    kit::group(i.params, "In / Out", {{"input", "Input"}, {"output", "Output"}});
    i.groups = {"Program", "In / Out", "Unit A", "Unit B"};
    i.mix_group = "In / Out";
    kit::describe(i.params, {
        {"program",
         "The 2U preset, 0-99, loaded by the unit's own OS as a MIDI program change loads it (0-49 are the "
         "user presets in the battery RAM, factory copies until rewritten on the panel; 50-99 are in ROM). "
         "The readout is the name on the unit's display; the units' parameters then show what it loaded."},
        {"input",
         "The front panel's INPUT pot, before the converters: unity at 0 dB, up to +24.6 dB, off at the bottom. "
         "Its circuit is taken from the DP/4+ (assumed the same)."},
        {"output",
         "The front panel's OUTPUT pot, after the converters: unity at 0 dB, up to +8.2 dB, off at the bottom. "
         "Its circuit is taken from the DP/4+ (assumed the same)."},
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
