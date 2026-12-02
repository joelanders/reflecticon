#include "dp4_machine.hpp"
#include "dp4_panel.hpp"
#include "../core/analog_stage.hpp"
#include "../core/engine.hpp"
#include "../core/catalog.h"
#include "../core/pagereader.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace dp4plug {
namespace {

using dp4::kSlots;

// The parameters, in table order. A kit::Preset sets the first five (configuration and unit presets).
enum P {
    Config, PresetA, PresetB, PresetC, PresetD, Inputs34, Outputs, Input, Output,
    BypassA, BypassB, BypassC, BypassD,
    Slot0,                              // unit u's slot k (field k + 1) is Slot0 + u * kSlots + k
    ModeA = Slot0 + 4 * kSlots,         // what a bypass does: the configuration's (b)ypass (k)ill field per unit
    NumParams = ModeA + 4
};
constexpr int slot_param(int u, int k) { return Slot0 + u * kSlots + k; }

// The analog model around the converters (core/analog_stage.hpp, from the DP/4+ analog board): off
// until the user decides; the converters alone run instead.
constexpr bool kAnalog = false;

// The front-panel INPUT and OUTPUT pots (DP/4+ keypad-display board 401024101 Rev D, sheet 3): a 50k pot in
// an inverting stage, the wiper splitting it into Ra, in series with the stage's input resistor, and Rb, in
// its feedback with 1M across. Full up (Ra 0, Rb 50k):
//   input   (50k || R30 1M) / R29 2.80k                                        = 17.0  (+24.6 dB)
//   output  R50 1.27k / R51 2.80k divider (0.688 from 0.874k), then R31 11.8k:
//           0.688 * (50k || R73 1M) / (0.874k + 11.8k)                         = 2.58  (+8.2 dB)
// Full down (Rb 0) silences the stage. The parameters are that gain in dB, applied before the converters
// and after them (the analog model, when on, is normalised to unity midband without the pots); their
// floor stands for the pot at its stop.
double par(double a, double b) { return a * b / (a + b); }
const float kInMax = float(20.0 * std::log10(par(50e3, 1e6) / 2.80e3));
const float kOutMax = float(20.0 * std::log10(2.80 / (1.27 + 2.80) * par(50e3, 1e6) / (par(1.27e3, 2.80e3) + 11.8e3)));
constexpr float kLevelOff = -60.0f;
float level_gain(float db) { return db <= kLevelOff + 1e-3f ? 0.0f : std::pow(10.0f, db / 20.0f); }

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
// which preset table a unit's presets come from, by the configuration's arrangement (Engine::units_of)
bool preset_kind(int arrangement, int u, dp4::PresetKind* k) {
    switch (arrangement) {
    case 0: case 5: *k = dp4::PresetKind::U4; return u == 0;
    case 1: case 4: *k = dp4::PresetKind::U2; return u == 0 || u == 2;
    case 2: *k = u < 2 ? dp4::PresetKind::U1 : dp4::PresetKind::U2; return u <= 2;
    case 3: *k = dp4::PresetKind::U1; return true;
    default: return false;
    }
}

class Dp4Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        if (kAnalog) {
            analog_ = std::make_unique<dp4::AnalogModel>();
            engine_.set_analog(analog_.get());
        }
        os_ = roms.bytes(0);
        data_ = roms.bytes(1);
        if (!engine_.boot(os_, data_, state)) {
            *err = "the OS did not start (not the DP/4 1.15 ROMs?)";
            return false;
        }
        reader_ = std::make_unique<dp4::PageReader>(os_.data(), data_.data());
        side_ = std::make_unique<dp4::PageReader>(os_.data(), data_.data());
        ram_.assign(size_t(dp4::Engine::kBattery), 0);
        pred_.assign(size_t(dp4::Engine::kBattery), 0);
        // every algorithm's fields, named, from the OS's tables in the user's ROMs (about 20 ms): a program
        // change is named at once, without waiting for the unit to load it
        engine_.ram(ram_.data(), &snap_);
        catalog_ = std::make_unique<dp4::Catalog>();
        if (!catalog_->build(*side_, ram_.data())) {
            *err = "the OS's algorithm tables could not be read (not the DP/4 1.15 ROMs?)";
            return false;
        }
        snap_ = dp4::Loaded();
        offer_vec_.assign(NumParams, std::nanf(""));
        for (auto& row : offered_raw_)
            for (int& x : row) x = kNone;
        refresh();
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // Three factory configurations hold what they are given for good, while the unit that does it runs
    // the configuration's own preset: 4 (PitchSwept Chain, unit A, pitch fed back into the reverb) and
    // 40 (DDL Plt Flanger, units C/D, delay fed back through the flanger) were still sounding at 115 s
    // after a burst; 49 (Lunar Self-Gen, units C/D) sounds at about -35 dBFS with no input at all. Of the
    // presets in the menu, two do not die away either, on whatever units they are set: 4U 24 (Vintage Tube Amp)
    // and 2U 67 (Blazing Phaser), both still sounding 32 s after a burst. A unit whose preset is edited (the OS's
    // mark, unit byte 0 bit 2) can ring far longer, so it counts as endless too, as on the DP/2. Every other
    // setting reports Info::tail_seconds (see "Tails" in shared/README.md for what it does not cover).
    double tail_seconds() const override {
        refresh();
        const dp4::Shown p = engine_.panel();
        const int config = p.config >= 0 ? p.config : target_.config;
        auto preset = [&](int u) { return p.config >= 0 ? p.preset[u] : target_.preset[u]; };
        auto own = [&](int u) { return preset(u) == -1; };
        bool held = (config == 4 && own(0)) || (config == 40 && own(2)) || (config == 49 && own(2));
        for (int u = 0; u < 4; u++) held = held || edited_[u];
        // the presets' table: configurations 50 and 51 are the 4U and 2U ones, the others by their arrangement
        const int arrangement = config == 50 ? 0 : config == 51 ? 1 : snap_.config == config ? snap_.arrangement : -1;
        for (int u = 0; u < 4; u++) {
            dp4::PresetKind k;
            if (preset_kind(arrangement, u, &k) &&
                ((k == dp4::PresetKind::U4 && preset(u) == 24) || (k == dp4::PresetKind::U2 && preset(u) == 67)))
                held = true;
        }
        return held ? std::numeric_limits<double>::infinity() : -1.0;
    }

    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        refresh();
        dp4::Target t;
        t.config = std::clamp(int(std::lround(v[Config])), 0, 51);
        for (int u = 0; u < 4; u++) t.preset[u] = std::clamp(int(std::lround(v[PresetA + u])), -1, 99);
        const bool reload = t != target_;
        target_ = t;
        if (reload) target_gen_++;
        engine_.set_target(t);
        engine_.set_io(std::lround(v[Inputs34]) == 1, dp4::Outs(std::clamp(int(std::lround(v[Outputs])), 0, 2)));
        engine_.set_gains(level_gain(v[Input]), level_gain(v[Output]));
        in_db_ = v[Input], out_db_ = v[Output];
        take_edits(v, reload);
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
        refresh();
        o.panel = trim(p.lcd, 16) + "|" + trim(p.lcd + 16, 16);
        if (p.stopped) {
            o.status = "the OS stopped";
            return o;
        }
        // what the OS has loaded (a panel setting the host adopts is not typed back through set_params);
        // before the first load, what the host asked for. Names from the OS's own tables (core/pagereader.h),
        // or as the display showed them after the load.
        const bool have = p.config >= 0;
        const int cfg = have ? p.config : target_.config;
        char nm[17];
        std::string cname = dp4::config_name(ram_.data(), data_.data(), cfg, nm) ? tidy(nm, 16) : have ? tidy(p.name, 16) : "";
        o.param[Config] = num2(cfg) + (cname.empty() ? "" : " " + cname);
        for (int u = 0; u < 4; u++) {
            std::string& r = o.param[size_t(PresetA + u)];
            const int v = have ? p.preset[u] : target_.preset[u];
            if (have && !(p.units >> u & 1)) {   // joined to the nearest separate unit before it (its 2U/4U preset)
                int k = u - 1;
                while (k > 0 && !(p.units >> k & 1)) k--;
                r = std::string("part of ") + char('A' + std::max(k, 0));
            }
            else if (v == -2) r = "set on the panel";
            else if (v < 0) r = "the configuration's";
            else {
                std::string name = have && p.unit_name[u][0] ? tidy(p.unit_name[u], 16) : "";
                dp4::PresetKind k;
                if (snap_.config == p.config && preset_kind(snap_.arrangement, u, &k) &&
                    dp4::preset_name(ram_.data(), data_.data(), k, v, nm))
                    name = tidy(nm, 16);
                r = num2(v) + (name.empty() ? "" : " " + name);
            }
        }
        auto db = [](float x) {
            if (x <= kLevelOff + 1e-3f) return std::string("off");
            char b[24];
            std::snprintf(b, sizeof b, "%+.1f dB", double(x));
            return std::string(b);
        };
        o.param[Input] = db(in_db_);
        o.param[Output] = db(out_db_);
        // the units' bypass, as the latest RAM copy holds it: nothing beside the box while the unit is on (only
        // spaces: in use), and what a bypass does while it is bypassed; the mode's box says it all
        o.label.assign(NumParams, "");
        for (int u = 0; u < 4; u++) {
            if (!(snap_.units >> u & 1)) continue;
            o.param[size_t(BypassA + u)] = !bypassed_[u] ? " " : mode_[u] ? "silent" : "dry";
            if (mode_field_[u] >= 0) o.param[size_t(ModeA + u)] = " ";
        }
        // the parameters: named from the catalog for the unit's algorithm, the value as the unit's page prints
        // it; from the latest RAM copy, or, while a load is on its way, from what it will load (predict())
        for (int u = 0; u < 4; u++)
            for (int k = 0; k < kSlots; k++) {
                const Slot& s = slot_[u][k];
                if (!s.ok) continue;
                o.param[size_t(slot_param(u, k))] = s.reading;
                o.label[size_t(slot_param(u, k))] = s.label;
            }
        if (p.busy) o.status = "loading...";
        else if (p.ignored >= 0)
            o.status = "the unit did not take program change " + std::to_string(p.ignored % 128) + " on channel " +
                       std::to_string(p.ignored / 128 + 1) + " (its MIDI settings, on the SYSTEM pages, may have changed)";
        else if (p.edit_note == 1)
            o.status = "the unit's SysEx reception is off (SYSTEM pages): parameter and bypass changes are not sent";
        else if (p.edit_note == 2)
            o.status = "the unit did not take a parameter or bypass change";
        return o;
    }

    // The menu: the 50 configurations, then the 4U presets (configuration 50 with the preset on unit A)
    // and the 2U presets (configuration 51, unit A), 0-49 the user's and 50-99 the ROM's. Names as the
    // unit holds them now (RAM and the data EPROM).
    std::vector<kit::Preset> presets() const override {
        refresh();
        std::vector<kit::Preset> out;
        char nm[17];
        for (int c = 0; c < 50; c++)
            if (dp4::config_name(ram_.data(), data_.data(), c, nm))
                out.push_back({num2(c) + " " + tidy(nm, 16), {float(c), -1, -1, -1, -1}});
        const struct { const char* tag; dp4::PresetKind kind; int config; } sets[] = {
            {"4U", dp4::PresetKind::U4, 50}, {"2U", dp4::PresetKind::U2, 51}};
        for (auto& s : sets)
            for (int n = 0; n < 100; n++)
                if (dp4::preset_name(ram_.data(), data_.data(), s.kind, n, nm))
                    out.push_back({std::string(s.tag) + " " + num2(n) + " " + tidy(nm, 16), {float(s.config), float(n), -1, -1, -1}});
        return out;
    }

    // The battery RAM (user presets and configurations, the MIDI settings, the units' programs with their
    // edits) and what the driver had loaded (Engine::battery).
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override { engine_.panel_key(id, down); }
    kit::PanelState panel() const override {
        kit::PanelState s;
        const dp4::Shown p = engine_.panel();
        if (!p.valid) return s;
        refresh();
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
        if (adopt_serial_) {
            s.adopt = offer_vec_;
            s.adopt_serial = adopt_serial_;
        }
        offer_.report(s);   // withdrawn if the host has moved what was offered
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
    struct Slot {
        bool ok = false, settable = false, wide = false;
        int min = 0, max = 0, value = 0;
        std::string label, reading;   // the catalog's name for the field, its value with its unit
        float norm(int raw) const { return max > min ? float(raw - min) / float(max - min) : 0.0f; }
        int raw(float x) const { return min + int(std::lround(std::clamp(x, 0.0f, 1.0f) * float(max - min))); }
    };

    // ---- control thread: the latest RAM copy, read into the slots ----
    // The offers are worked out on every call, not only with a new copy: a copy taken while the driver was
    // still finishing a load offers nothing, and the next copy is half a second of machine time away.
    // The slots follow the latest copy while the driver is not loading; while it is (or a target is on its way
    // to it), they show what the load will bring, from the records (predict()), so a program change is named
    // and read at once.
    void refresh() const {
        if (!reader_) return;
        const dp4::Shown p = engine_.panel();
        if (engine_.ram_serial() != snap_.serial) read_copy();
        if (p.busy) {
            if (predicted_gen_ != target_gen_) predict();
        } else if (slots_serial_ != snap_.serial) {
            fill_slots(*reader_, snap_.units);
            slots_serial_ = snap_.serial;
            if (!p.editing)   // the OS holds what was sent: start again from what it holds
                for (int u = 0; u < 4; u++)
                    for (int k = 0; k < kSlots; k++) posted_raw_[u][k] = slot_[u][k].value;
        }
        offer(p);
    }
    // the slots from a RAM image pr has loaded, for the units in `units`
    void fill_slots(dp4::PageReader& pr, int units) const {
        for (int u = 0; u < 4; u++) {
            const auto un = pr.unit(u);
            const dp4::Catalog::Algorithm* al = (units >> u & 1) && un.ok ? catalog_->algorithm(un.algorithm) : nullptr;
            for (int k = 0; k < kSlots; k++) {
                Slot& s = slot_[u][k];
                s = Slot();
                dp4::PageReader::Field f;
                if (!al || k + 1 > un.last || k + 1 > al->last || !pr.field(u, k + 1, &f)) continue;
                s.ok = true;
                s.settable = !f.read_only && f.max > f.min;
                s.wide = f.wide;
                s.min = f.min, s.max = f.max, s.value = f.value;
                s.label = al->field[k + 1].label;
                // the only read-only fields (all 300 presets) are the expanders' and gates' GainChange: a meter of
                // the gain reduction now (DP/4+ manual, Section 2), which the RAM copy does not follow
                s.reading = f.read_only ? std::string("(meter)") : std::string(f.reading);
                if (s.reading.empty()) s.reading = " ";
            }
        }
    }
    // What the driver's load will leave in the units: the target's configuration and presets written over a
    // copy of the RAM as the OS's load writes them (catalog.h, checked against the OS by pagecheck). A unit
    // whose configuration and preset stay keeps what the copy holds (its edits).
    void predict() const {
        predicted_gen_ = target_gen_;
        slots_serial_ = 0;   // the copy's slots again once the load is done
        if (snap_.config < 0) return;
        pred_ = ram_;
        // as the driver goes (Engine::next_step): the configuration first, when it is new or a unit goes back
        // to the configuration's own preset (which reloads it, every unit), then the presets that differ
        const dp4::Target& t = target_;
        const int arrangement = t.config == snap_.config
                                    ? snap_.arrangement
                                    : dp4::Catalog::config_arrangement(ram_.data(), data_.data(), t.config);
        const int units = dp4::Catalog::units_of(arrangement);
        bool reload = t.config != snap_.config;
        for (int u = 0; u < 4; u++)
            reload = reload || ((units >> u & 1) && t.preset[u] < 0 && snap_.preset[u] != -1);
        if (reload && !dp4::Catalog::predict_config(pred_.data(), data_.data(), t.config)) return;
        for (int u = 0; u < 4; u++) {
            dp4::PresetKind k;
            if (!(units >> u & 1) || !preset_kind(arrangement, u, &k) || t.preset[u] < 0) continue;
            if (reload || t.preset[u] != snap_.preset[u])
                dp4::Catalog::predict_preset(pred_.data(), data_.data(), u, k, t.preset[u]);
        }
        side_->load(pred_.data());
        for (int u = 0; u < 4; u++)
            if (units >> u & 1) side_->set_algorithm(u, dp4::Catalog::area_algorithm(pred_.data(), u), false);
        fill_slots(*side_, units);
    }
    void read_copy() const {
        engine_.ram(ram_.data(), &snap_);
        reader_->load(ram_.data());
        for (int u = 0; u < 4; u++) {
            const uint8_t flags = ram_[size_t(0x510d - 0x4000 + u * 0x3c)];
            bypassed_[u] = (flags & 0x80) != 0;
            mode_[u] = ram_[size_t(0x497e - 0x4000 + u)] != 0;
            mode_field_[u] = reader_->find_field(4, uint16_t(0x497e + u));
            const bool separate = snap_.units >> u & 1;
            edited_[u] = separate && (flags & 0x04) != 0;
        }
    }

    // What the OS holds and the host does not: offered for the host to adopt (PanelState::adopt). Built up
    // over time; an entry goes when the host moves that parameter, or with a newer value.
    void offer(const dp4::Shown& p) const {
        bool any = false;
        auto put = [&](int i, float x) {
            offer_vec_[size_t(i)] = x;
            hist_[i][hist_n_[i]++ % kHist] = x;
            any = true;
        };
        if (p.adopt_serial != engine_adopt_seen_) {   // a configuration loaded on the panel: its own presets
            engine_adopt_seen_ = p.adopt_serial;
            if (p.adopt_config >= 0) {
                put(Config, float(p.adopt_config));
                for (int u = 0; u < 4; u++) put(PresetA + u, -1.0f);
            }
        }
        // what was offered for an earlier load is withdrawn as soon as another load starts (or has happened), so
        // the host cannot adopt one preset's values into the next; they are offered again from the new copy
        if (p.busy || p.load_gen != offers_gen_) {
            withdraw_units();
            if (!p.busy) offers_gen_ = p.load_gen;
        }
        if (!host_seen_.empty() && !p.editing && !p.busy && snap_.load_gen == p.load_gen) {
            for (int u = 0; u < 4; u++) {
                const bool separate = snap_.units >> u & 1;
                const int bi = BypassA + u;
                const bool host_byp = believed(bi) > 0.5f;
                if (separate && host_byp != bypassed_[u] && offered_byp_[u] != int(bypassed_[u])) {
                    put(bi, bypassed_[u] ? 1.0f : 0.0f);
                    offered_byp_[u] = int(bypassed_[u]);
                }
                const int mi = ModeA + u;
                const bool host_kill = believed(mi) > 0.5f;
                if (separate && mode_field_[u] >= 0 && host_kill != mode_[u] && offered_mode_[u] != int(mode_[u])) {
                    put(mi, mode_[u] ? 1.0f : 0.0f);
                    offered_mode_[u] = int(mode_[u]);
                }
                for (int k = 0; k < kSlots; k++) {
                    const int i = slot_param(u, k);
                    const Slot& s = slot_[u][k];
                    if (!s.ok || !s.settable) {
                        offer_vec_[size_t(i)] = std::nanf("");
                        continue;
                    }
                    if (s.raw(believed(i)) == s.value || offered_raw_[u][k] == s.value) continue;
                    put(i, s.norm(s.value));
                    offered_raw_[u][k] = s.value;
                }
            }
        }
        if (any) adopt_serial_++;
    }
    // the units' offers (bypass, mode, slots) taken back: none of them stands for what the OS will hold next
    void withdraw_units() const {
        for (int u = 0; u < 4; u++) {
            offer_vec_[size_t(BypassA + u)] = std::nanf("");
            offer_vec_[size_t(ModeA + u)] = std::nanf("");
            offered_byp_[u] = offered_mode_[u] = -1;
            for (int k = 0; k < kSlots; k++) {
                offer_vec_[size_t(slot_param(u, k))] = std::nanf("");
                offered_raw_[u][k] = kNone;
            }
        }
    }
    // what the host holds, as far as the machine can tell: the newest of its last value and what was offered
    float believed(int i) const {
        const float x = offer_vec_[size_t(i)];
        return std::isnan(x) ? host_seen_[size_t(i)] : x;
    }

    // ---- control thread: the host's moves to the OS ----
    // A slot or bypass the host has moved since its last call (not to a value offered for it to adopt) is
    // sent, unless the configuration or a preset changes in the same call: those load first, and the slots
    // then follow what they load.
    void take_edits(const std::vector<float>& v, bool reload) {
        const bool first = host_seen_.empty();
        if (first) host_seen_ = v;
        bool sent = false;
        // a value the host changed since its last call, and not to a value that was on offer for it since then
        // (an adopt: the host writes those without a set_params, so another parameter's call may come first)
        auto changed = [&](int i) { return !first && std::fabs(v[size_t(i)] - host_seen_[size_t(i)]) >= 1e-6f; };
        auto moved = [&](int i) {
            if (!changed(i)) return false;
            for (int h = 0; h < std::min(hist_n_[i], kHist); h++)
                if (std::fabs(v[size_t(i)] - hist_[i][h]) < 1e-6f) return false;   // an adopted offer
            return true;
        };
        if (reload) withdraw_units();   // the target changes: what the OS holds now is about to go
        for (int i = 0; i < NumParams; i++)
            if (moved(i) || (i <= PresetD && std::fabs(v[size_t(i)] - host_seen_[size_t(i)]) > 1e-6f)) offer_vec_[size_t(i)] = std::nanf("");
        for (int u = 0; u < 4 && !reload; u++) {
            const bool separate = snap_.units >> u & 1;
            const int bi = BypassA + u;
            if (moved(bi) && separate) {
                edits_.bypass[u] = v[size_t(bi)] > 0.5f ? 1 : 0;
                edits_.bypass_serial[u]++;
                offered_byp_[u] = -1;
                sent = true;
            }
            const int mi = ModeA + u;
            if (moved(mi) && separate && mode_field_[u] >= 0) {
                edits_.mode[u] = v[size_t(mi)] > 0.5f ? 1 : 0;
                edits_.mode_field[u] = int8_t(mode_field_[u]);
                edits_.mode_serial[u]++;
                offered_mode_[u] = -1;
                sent = true;
            }
            for (int k = 0; k < kSlots; k++) {
                const int i = slot_param(u, k);
                const Slot& s = slot_[u][k];
                if (!moved(i) || !s.ok || !s.settable) continue;
                const int raw = s.raw(v[size_t(i)]);
                offered_raw_[u][k] = kNone;
                if (raw == posted_raw_[u][k]) continue;
                posted_raw_[u][k] = raw;
                edits_.word[u][k] = s.wide ? uint16_t(raw) : uint16_t(raw & 0xff);
                edits_.serial[u][k]++;
                sent = true;
            }
        }
        // from here, what the host may adopt is what stands on offer now and what is offered later: an offer
        // made before this call and still standing stays an adopt, not a move, if it comes in a later call
        for (int i = 0; i < NumParams; i++) {
            hist_n_[i] = 0;
            if (!std::isnan(offer_vec_[size_t(i)])) hist_[i][hist_n_[i]++] = offer_vec_[size_t(i)];
        }
        host_seen_ = v;
        if (sent) {
            edits_.load_gen = snap_.load_gen;
            engine_.set_edits(edits_);
        }
        if (first) offer(engine_.panel());   // what the OS holds against the host's first values
    }

    static constexpr int kHist = 4;
    static constexpr int kNone = std::numeric_limits<int>::min();
    dp4::Engine engine_;
    std::unique_ptr<dp4::AnalogModel> analog_;
    std::vector<uint8_t> os_, data_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // control thread
    dp4::Target target_;   // what the host asked for
    float in_db_ = 0, out_db_ = 0;
    dp4::Edits edits_;
    std::vector<float> host_seen_;   // the host's values at its last set_params
    mutable std::unique_ptr<dp4::PageReader> reader_;
    mutable std::unique_ptr<dp4::PageReader> side_;   // the catalog's and the predictions' drawings
    std::unique_ptr<dp4::Catalog> catalog_;
    mutable std::vector<uint8_t> ram_, pred_;
    uint32_t target_gen_ = 0;                          // moves when the host's target changes
    mutable uint32_t predicted_gen_ = ~0u, slots_serial_ = 0;
    mutable dp4::Loaded snap_;
    mutable Slot slot_[4][kSlots];
    mutable bool bypassed_[4] = {};
    mutable bool mode_[4] = {};                       // (b)ypass (k)ill: true = kill ($497E + u)
    mutable int mode_field_[4] = {-1, -1, -1, -1};    // its field in the configuration (SysEx unit 4)
    mutable int offered_mode_[4] = {-1, -1, -1, -1};
    mutable bool edited_[4] = {};   // the unit's preset is edited (byte 0 bit 2), separate units only
    mutable int posted_raw_[4][kSlots] = {};
    mutable int offered_raw_[4][kSlots] = {};
    mutable int offered_byp_[4] = {-1, -1, -1, -1};
    mutable std::vector<float> offer_vec_;
    mutable float hist_[NumParams][kHist] = {};   // values on offer at any time since the host's last set_params
    mutable int hist_n_[NumParams] = {};
    mutable uint32_t adopt_serial_ = 0, engine_adopt_seen_ = 0, offers_gen_ = 0;
    mutable kit::FirmwareOffer offer_;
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
        {"input", "Input level", K::Float, kLevelOff, kInMax, 0, {}, "dB"},
        {"output", "Output level", K::Float, kLevelOff, kOutMax, 0, {}, "dB"},
        {"bypassA", "Bypass A", K::Bool, 0, 1, 0, {}, ""},
        {"bypassB", "Bypass B", K::Bool, 0, 1, 0, {}, ""},
        {"bypassC", "Bypass C", K::Bool, 0, 1, 0, {}, ""},
        {"bypassD", "Bypass D", K::Bool, 0, 1, 0, {}, ""},
    };
    // Per unit, the first 16 fields of its algorithm's edit pages, in the OS's order (Mix and Volume, then
    // the algorithm's own). The largest algorithms have 31 (the last 8 of them the two modulation routings);
    // 16 slots hold every field of 21 of the 62 algorithms and every field before the modulation pages of
    // 43, and keep four units' boxes to an editor about as tall as the SP2016's.
    static const char* const kUnit = "ABCD";
    for (int u = 0; u < 4; u++)
        for (int k = 0; k < kSlots; k++) {
            char id[16], name[40];
            std::snprintf(id, sizeof id, "slot%c%02d", kUnit[u], k + 1);
            std::snprintf(name, sizeof name, "Unit %c parameter %d", kUnit[u], k + 1);
            i.params.push_back({id, name, K::Float, 0, 1, 0, {}, ""});
        }
    for (int u = 0; u < 4; u++)
        i.params.push_back({std::string("mode") + kUnit[u], std::string("Bypass mode ") + kUnit[u], K::Choice, 0, 1, 0,
                            {"bypass (dry)", "kill (silent)"}, ""});
    kit::group(i.params, "Configuration", {{"config", "Configuration"}, {"inputs34", "Inputs 3/4"}, {"outputs", "Outputs"}});
    kit::group(i.params, "Levels", {{"input", "Input"}, {"output", "Output"}});
    for (int u = 0; u < 4; u++) {
        const std::string g = std::string("Unit ") + kUnit[u];
        for (auto& p : i.params) {
            const bool mine = p.id == std::string("preset") + kUnit[u] || p.id == std::string("bypass") + kUnit[u] ||
                              p.id == std::string("mode") + kUnit[u] ||
                              (p.id.size() == 7 && p.id.compare(0, 4, "slot") == 0 && p.id[4] == kUnit[u]);
            if (!mine) continue;
            p.group = g;
            p.short_name = p.id[0] == 'p' ? "Preset" : p.id[0] == 'b' ? "Bypass" : p.id[0] == 'm' ? "Bypass mode"
                                                                                  : "Param " + std::to_string(std::stoi(p.id.substr(5)));
            p.group_pos = p.id[0] == 'p' ? 0 : p.id[0] == 'b' ? 1 : p.id[0] == 'm' ? 2 : 2 + std::stoi(p.id.substr(5));
        }
    }
    // the slots are soft: each row takes the name the unit's algorithm gives the field (Readouts::label) and
    // is hidden where the algorithm has no such field; the host keeps the table's names
    for (auto& p : i.params)
        if (p.id.size() == 7 && p.id.compare(0, 4, "slot") == 0) p.soft = true;
    i.groups = {"Configuration", "Levels", "Unit A", "Unit B", "Unit C", "Unit D"};
    i.mix_group = "Configuration";
    kit::describe(i.params, {
        {"config",
         "The configuration, 0-51, loaded by the unit's own OS as a MIDI program change on channel 5 loads it: how "
         "the four units are joined and what each runs (0-49 in ROM until rewritten on the panel; 50 and 51 select "
         "4U and 2U presets). The readout is the name the unit holds for it."},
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
         "The DP/4 has four outputs: which the host hears. 1/2 and 3/4 is the sum the unit itself makes when "
         "nothing is plugged into Output 3 (the DP/4+ manual's jack section; on the DP/4+ board each pair joins "
         "outputs 1/2 at unity). In configurations of one 4U unit, outputs 1/2 carry the whole unit and 3/4 are "
         "muted, as on the DP/4+ board, so 1/2 and 3/4 then hears outputs 1/2."},
        {"input",
         "The front panel's INPUT pot, before the converters: its gain in dB, up to +24.6 dB with the pot full up "
         "(the DP/4+ keypad-display board; 0 dB is unity, -0.55 dB the setting the board's levels are marked at). "
         "All the way down is the pot at its stop: silence."},
        {"output",
         "The front panel's OUTPUT pot, after the converters: its gain in dB, up to +8.2 dB with the pot full up (the "
         "DP/4+ keypad-display board; 0 dB is unity). All the way down is the pot at its stop: silence."},
    });
    for (auto& p : i.params) {
        if (p.id.compare(0, 6, "bypass") == 0)
            p.help = std::string("Unit ") + p.id[6] +
                     "'s bypass, as its key on the panel sets it (the unit's key, sent as a MIDI SysEx key press: "
                     "once to select the unit, again to bypass it). Only where the unit runs on its own; a load "
                     "clears it. What a bypass does is the unit's bypass mode: while bypassed, the readout says dry "
                     "(only the dry signal passes) or silent.";
        else if (p.id.compare(0, 4, "mode") == 0)
            p.help = std::string("What bypassing unit ") + p.id[4] +
                     " does: the configuration's (b)ypass (k)ill setting for it, set through the OS (a MIDI SysEx "
                     "parameter change on the configuration). Bypass (dry): only the dry signal passes through the "
                     "unit, like Mix 00. Kill (silent): no signal passes, like Volume 00 with the preset's values "
                     "kept. Each "
                     "configuration has its own (43, 4 Mono Reverbs, kills all four); a configuration load brings "
                     "its own back. On the DP/4+ (OS 2.0) a killed unit's red LED flashes; OS 1.15 lights it solid "
                     "either way.";
        else if (p.id.compare(0, 4, "slot") == 0)
            p.help = std::string("A parameter of the algorithm unit ") + p.id[4] +
                     " runs now, in the order of its edit pages (Mix and Volume first), named as the unit's pages "
                     "name it and shown as its display prints the value. Sent as a MIDI SysEx parameter change, as "
                     "an editor sends it, so the unit shows the page; after a load it takes the loaded value. Hidden "
                     "where the algorithm has fewer parameters or the unit does not run on its own.";
    }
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
