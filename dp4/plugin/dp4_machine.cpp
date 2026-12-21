#include "dp4_machine.hpp"
#include "dp4_panel.hpp"
#include "../core/analog_stage.hpp"
#include "../core/engine.hpp"
#include "../core/catalog.h"
#include "../core/pagereader.h"
#include "../../ensoniq/effect_types.hpp"
#include "../../shared/core/routing.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace dp4plug {
namespace {

using dp4::kSlots;

// The parameters, in table order: settled in round 10, so ids and order stay; anything new goes at the end.
// A kit::Preset sets the first five (configuration and unit presets).
enum P {
    Config, PresetA, PresetB, PresetC, PresetD, Inputs34, Outputs,
    Input1, Input2, Input3, Input4,     // the front panel's input pots, one per channel (before converters 1-4)
    Output1, Output2, Output3, Output4, // and its output pots (after DACs 1-4)
    BypassA, BypassB, BypassC, BypassD,
    ModeA, ModeB, ModeC, ModeD,         // what a bypass does: the configuration's (b)ypass (k)ill field per unit
    Slot0,                              // unit u's slot k (field k + 1) is Slot0 + u * kSlots + k
    AnalogOn = Slot0 + 4 * kSlots,      // the analog model switch (core/analog_stage.hpp)
    RouteABCD, RouteAB, RouteCD,        // the configuration's routing fields (dp4::kRouteAddr)
    SoloA, SoloB, SoloC, SoloD,         // the strip's Solo (the plugin's: Engine::set_holds)
    NumParams
};
constexpr int slot_param(int u, int k) { return Slot0 + u * kSlots + k; }
// What the display's ms lasts on the evenly stepped times (delays, taps, predelays, reflections), measured through
// the plugin: MultiTap 1 Time 0.993824 real ms a step (100 to 1800), the Dual Delay's 0.993810 (100 to 800), the
// Hall's Predelay Time 0.99369 (50 to 400). That is 35.5 samples at the unit's fs (1,536,000 / 43 Hz,
// core/engine.hpp): 0.993815. The reflections, inside the reverb, could not be told apart and are taken to count
// as the rest; the curved times (decays, attacks, releases) are taken as printed. For the host's tempo sync
// (choices()).
constexpr double kDisplayMs = 35.5 / (dp4::kFs / 1000.0);

// The analog model around the converters (core/analog_stage.hpp, from the DP/4+ analog board) always runs; the
// "Analog model" switch picks it (the default) or the converters alone, at the same latency. On is the default
// because the unit has the board: without its coupling capacitors the fixed-point loops' few LSB of DC (up to
// -54 dBFS at idle on some presets) reach the host (issue #79).

// The front-panel INPUT and OUTPUT pots (DP/4+ keypad-display board 401024101 Rev D, sheet 3): a 50k pot in
// an inverting stage, the wiper splitting it into Ra, in series with the stage's input resistor, and Rb, in
// its feedback with 1M across. Full up (Ra 0, Rb 50k):
//   input   (50k || R30 1M) / R29 2.80k                                        = 17.0  (+24.6 dB)
//   output  R50 1.27k / R51 2.80k divider (0.688 from 0.874k), then R31 11.8k:
//           0.688 * (50k || R73 1M) / (0.874k + 11.8k)                         = 2.58  (+8.2 dB)
// Full down (Rb 0) silences the stage. The parameters are that gain in dB, one per pot: input k before
// converter k, output k after DAC k (the analog model, when on, is normalised to unity midband without the
// pots); their floor stands for the pot at its stop.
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
// The status for a load of the host's that came out as another program (Engine::check_records, Shown::divert_*):
// the unit runs what its own MIDI settings made of the program change, and the host has been offered that
std::string divert_note(const dp4::Shown& p) {
    const int w = p.divert_unit;
    const std::string who = w == 4 ? "the configuration" : std::string("unit ") + char('A' + w);
    auto prog = [](int v) {
        return v >= 0 ? num2(v) : v == -1 ? std::string("the configuration's own") : std::string("a program the lists do not name");
    };
    switch (p.divert_cause) {
    case 1: return who + "'s Program Change Map (SYSTEM pages) loaded " + prog(p.divert_got) + " for " + prog(p.divert_asked);
    case 2:
        return who + "'s MIDI channel is not " + std::to_string(w + 1) + " (SYSTEM pages): it runs " + prog(p.divert_got) + ", not " +
               prog(p.divert_asked);
    case 3: return who + " takes the program change's MIDI channel too (SYSTEM pages): it loaded " + prog(p.divert_got);
    default: return who + " loaded " + prog(p.divert_got) + " for " + prog(p.divert_asked);
    }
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

// What each algorithm is, for the preset menus' headings (../../ensoniq/effect_types.hpp): our reading of its name,
// by its number in the OS's list (PageReader::algorithm_name, 1.15). The tests and the blank last entry are Utility.
using ensoniq::Fx;
constexpr Fx kAlgFx[] = {
    Fx::Utility,  Fx::Hall,     Fx::Room,     Fx::Room,     Fx::NonLin,      // No Effect, Hall Reverb, Large/Small Room Rev, NonLin Reverb1
    Fx::Plate,    Fx::Plate,    Fx::NonLin,   Fx::NonLin,   Fx::Delay,       // Large/Small Plate, Gated Reverb, Reverse Reverb, MultiTap Delay
    Fx::Delay,    Fx::Delay,    Fx::EqFilter, Fx::Amp,      Fx::Amp,         // Dual Delay, Tempo Delay, Parametric EQ, Guitar Amp 1, VCF-Distortion
    Fx::Amp,      Fx::Amp,      Fx::Dynamics, Fx::Dynamics, Fx::Dynamics,    // SpeakerCabinet, Rotating Spkr, EQ-Compressor, Inv.Compressor, Expander
    Fx::Dynamics, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod,    // InversExpander, 8 Voice Chorus, EQ-Chorus-DDL, Flanger, Phaser - DDL
    Fx::PitchMod, Fx::PitchMod, Fx::Amp,      Fx::EqFilter, Fx::Utility,     // PitchShift-DDL, PitchShifter, Guitar Amp 2, VandrPolFilter, Sine/Noise Gen
    Fx::Utility,  Fx::Utility,  Fx::EqFilter, Fx::EqFilter, Fx::EqFilter,    // ESP SplashTest, ESP DRAM Test, Vocoder Low, Mid1, Mid2
    Fx::EqFilter, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod,    // Vocoder High, Pitch Shift 2U (both parts), EQ-Tremolo-DDL, EQ-Vibrato-DDL
    Fx::Spatial,  Fx::Dynamics, Fx::Dynamics, Fx::Delay,    Fx::Delay,       // EQ-Panner-DDL, De-esser, Ducker / Gate, 3.3 sec DDL 2U (both parts)
    Fx::Amp,      Fx::NonLin,   Fx::PitchMod, Fx::PitchMod, Fx::Utility,     // TunableSpeaker, NonLin Reverb2, EQ-Flanger-DDL, FastPitchShift, DRAM write tst
    Fx::Amp,      Fx::Utility,  Fx::Utility,  Fx::Delay,    Fx::NonLin,      // Guitar Amp 3, DCR test, REV test, EQ-DDL-withLFO, ReverseReverb2
    Fx::EqFilter, Fx::PitchMod, Fx::PitchMod, Fx::Dynamics, Fx::NonLin,      // Rumble Filter, Ring Modulator, Octave Divider, Keyed Expander, NonLin Reverb3
    Fx::Utility,  Fx::Utility,                                               // Sweep I/O Test, (blank)
};
static_assert(std::size(kAlgFx) == dp4::PageReader::kAlgorithms, "a type for every algorithm");
// A preset's menu heading, from the algorithm (byte 0) of each unit's block in its record (Catalog::predict_preset
// puts unit u's at the record's byte 17 + kUnitBase[u] - kUnitBase[0]); "" where there is no record.
std::string preset_type(const uint8_t* ram, const uint8_t* data, dp4::PresetKind k, int n) {
    int len = 0;
    const uint8_t* r = dp4::Catalog::preset_record(ram, data, k, n, &len);
    if (!r) return "";
    const int units = k == dp4::PresetKind::U1 ? 1 : k == dp4::PresetKind::U2 ? 2 : 4;
    Fx f[4];
    for (int u = 0; u < units; u++) {
        const int a = r[17 + dp4::Catalog::kUnitBase[u] - dp4::Catalog::kUnitBase[0]];
        f[u] = a < dp4::PageReader::kAlgorithms ? kAlgFx[a] : Fx::Utility;
    }
    return ensoniq::preset_heading(f, units);
}

class Dp4Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        analog_ = std::make_unique<dp4::AnalogModel>();
        analog_->set_on(analog_on_);
        engine_.set_analog(analog_.get());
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
    // presets in the menu, one does not die away either, on whatever units it is set: 4U 24 (Vintage Tube Amp),
    // still sounding 32 s after a burst. (2U 67, Blazing Phaser, rang only through the ES5510 core's unsaturated
    // 0 - (-1.0), ES5510Options::sub_min_overflow; it dies away now.) A unit whose preset is edited (the OS's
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
            if (preset_kind(arrangement, u, &k) && k == dp4::PresetKind::U4 && preset(u) == 24)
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
        in34_ = std::lround(v[Inputs34]) == 1;
        outs_ = std::clamp(int(std::lround(v[Outputs])), 0, 2);
        engine_.set_io(in34_, dp4::Outs(outs_));
        float gi[4], go[4];
        for (int k = 0; k < 4; k++) {
            in_db_[k] = v[size_t(Input1 + k)], out_db_[k] = v[size_t(Output1 + k)];
            gi[k] = level_gain(in_db_[k]), go[k] = level_gain(out_db_[k]);
        }
        engine_.set_gains(gi, go);
        analog_on_ = v[AnalogOn] > 0.5f;
        if (analog_) analog_->set_on(analog_on_);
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

    // The host has written what was offered (PanelState::adopt) into its parameters, without a set_params:
    // those are now what it last sent, so its next move is told from them. Without this, a move back to the
    // value the host held before the adopt (its default, right after boot: Mix 0 on a unit the OS runs at 99)
    // looked like no move at all and was never sent (check_machine, section 8).
    void adopted(const std::vector<float>& values) override {
        if (!host_seen_.empty() && values.size() == host_seen_.size()) host_seen_ = values;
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
        // what the OS has loaded (a panel setting the host adopts is not typed back through set_params); while a
        // load is on its way, and before the first, what the host asked for, as the slots go. The readout is the
        // dropdown's name for it (lists(): the names the unit holds, core/pagereader.h), or as the display showed
        // it after the load.
        const bool have = p.config >= 0 && !slot_predicted_;
        // the slots' times (choices()) stand for the unit only once it has loaded: until then the synced values wait
        o.sync_unit.assign(NumParams, 0.0);
        if (!have)
            for (int k = 0; k < 4 * kSlots; k++) o.sync_unit[size_t(Slot0 + k)] = std::nan("");
        const int cfg = have ? p.config : target_.config;
        const Lists& ls = lists();
        o.param[Config] = cfg < int(ls.config.size()) && !ls.config[size_t(cfg)].empty() ? ls.config[size_t(cfg)]
                          : num2(cfg) + (p.config == cfg && p.name[0] ? " " + tidy(p.name, 16) : "");
        for (int u = 0; u < 4; u++) {
            std::string& r = o.param[size_t(PresetA + u)];
            const int v = have ? p.preset[u] : target_.preset[u];
            const auto& names = ls.preset[size_t(u)];
            if (!(slot_units_ >> u & 1)) r = "";   // no preset of its own (it runs the configuration's): no row
            else if (v == -2) r = "set on the panel";
            else if (v + 1 >= 0 && v + 1 < int(names.size())) r = names[size_t(v + 1)];
            else if (v < 0) r = "the configuration's";
            else r = num2(v) + (have && p.unit_name[u][0] ? " " + tidy(p.unit_name[u], 16) : "");
        }
        auto db = [](float x) {
            if (x <= kLevelOff + 1e-3f) return std::string("off");
            char b[24];
            std::snprintf(b, sizeof b, "%+.1f dB", double(x));
            return std::string(b);
        };
        // the I/O rows (Info::hide_unused: a row reading "" leaves the editor), as the slots go (the copy, or the
        // load on its way). The outputs choice always matters; inputs 3/4 only where units C/D hear them, the
        // gate array's separate-sources routing ($4978 = 2: the configurations of 2, 3 and 4 sources). A level's
        // row only where its channel is heard: inputs 1/2 always, 3/4 where units hear them and the host's pair
        // feeds them; outputs 1/2 and 3/4 where the host hears that pair, 3/4 never in a 4U configuration
        // (arrangements 0 and 5), where the board mutes them
        o.param[Outputs] = " ";
        o.param[AnalogOn] = " ";
        if (select_ == 2) o.param[Inputs34] = " ";
        const bool in34_heard = select_ == 2 && in34_;
        const bool out12_heard = outs_ != int(dp4::Outs::Out34);
        const bool out34_heard = outs_ != int(dp4::Outs::Out12) && slot_arr_ != 0 && slot_arr_ != 5;
        for (int k = 0; k < 4; k++) {
            if (k < 2 || in34_heard) o.param[size_t(Input1 + k)] = db(in_db_[k]);
            if (k < 2 ? out12_heard : out34_heard) o.param[size_t(Output1 + k)] = db(out_db_[k]);
        }
        // the units' bypass, as the latest RAM copy holds it: nothing beside the box while the unit is on (only
        // spaces: in use), and what a bypass does while it is bypassed; the mode's box says it all. Every unit that
        // runs an algorithm of its own has them, whether or not it takes a preset of its own; a unit ganged into
        // the unit before it (own_units) has neither, nor slots, so its box and page go. While a load is on its
        // way, a unit it reloads reads as on (a load clears the bypass).
        o.label.assign(NumParams, "");
        for (int u = 0; u < 4; u++) {
            if (!(slot_own_ >> u & 1)) continue;
            const bool byp = slot_keeps_[u] && bypassed_[u];
            o.param[size_t(BypassA + u)] = !byp ? " " : mode_[u] ? "silent" : "dry";
            if (slot_mode_[u]) o.param[size_t(ModeA + u)] = " ";
            o.param[size_t(SoloA + u)] = " ";
        }
        // the strip (Info::units): the configuration's routing fields as the OS prints them, where the configuration
        // has them and the value is one to choose (not a pair's "Not Available": one program on both units); the
        // routing drawn, and a note on each card whose unit takes no preset of its own
        for (int k = 0; k < 3; k++) {
            const auto& nm = route_names_[size_t(k)];
            if (route_field_[k] >= 0 && route_val_[k] <= route_top(k) && route_val_[k] < int(nm.size()))
                o.param[size_t(RouteABCD + k)] = nm[size_t(route_val_[k])];
        }
        o.routing = route_line_;
        o.unit_notes.assign(4, "");
        for (int u = 0; u < 4; u++) {
            if (!(slot_own_ >> u & 1)) {
                if (u > 0 && (slot_own_ >> (u - 1) & 1)) o.unit_notes[size_t(u)] = std::string("runs with Unit ") + char('A' + u - 1);
                continue;
            }
            const dp4::Catalog::Algorithm* al = catalog_->algorithm(slot_alg_[u]);
            if (!(slot_units_ >> u & 1) && al) o.unit_notes[size_t(u)] = tidy(al->name, 16) + "  (the configuration's)";
        }
        // the parameters: named from the catalog for the unit's algorithm, the value as the unit's page prints
        // it; from the latest RAM copy, or, while a load is on its way, from what it will load (predict())
        for (int u = 0; u < 4; u++)
            for (int k = 0; k < kSlots; k++) {
                const Slot& s = slot_[u][k];
                if (!s.ok) continue;
                o.param[size_t(slot_param(u, k))] = s.reading;
                o.label[size_t(slot_param(u, k))] = s.label;
                // a meter (GainChange): what the unit's page prints for the gain its ESP applies now (GPR $BF,
                // Engine's Shown::meter), run through the OS's own conversion and printer; while a load is on
                // its way, in use (" ") until the unit runs it
                char t[17];
                if (s.meter && !slot_predicted_ && (snap_own_ >> u & 1) && reader_->meter(u, k + 1, p.meter[u], t))
                    o.param[size_t(slot_param(u, k))] = t;
            }
        o.choices = choices();
        if (p.busy) o.status = "loading...";
        else if (p.divert_unit >= 0)
            o.status = divert_note(p);
        else if (p.ignored >= 0)
            o.status = "the unit did not take program change " + std::to_string(p.ignored % 128) + " on channel " +
                       std::to_string(p.ignored / 128 + 1) + " (its MIDI settings, on the SYSTEM pages, may have changed)";
        else if (p.edit_note == 1)
            o.status = "the unit's SysEx reception is off (SYSTEM pages): parameter and bypass changes are not sent";
        else if (p.edit_note == 2)
            o.status = "the unit did not take a parameter or bypass change";
        return o;
    }

    // Three menus: the 50 user configurations; the 4U presets (configuration 50 with the preset on unit A),
    // and the 2U presets (configuration 51, unit A), 0-49 the user's and 50-99 the ROM's, each under its type
    // (preset_type). Names as the unit holds them now (RAM and the data EPROM).
    std::vector<kit::Preset> presets() const override {
        refresh();
        std::vector<kit::Preset> out;
        char nm[17];
        for (int c = 0; c < 50; c++)
            if (dp4::config_name(ram_.data(), data_.data(), c, nm))
                out.push_back({num2(c) + " " + tidy(nm, 16), {float(c), -1, -1, -1, -1}, -1, "", "Configurations"});
        const struct { const char* tag; dp4::PresetKind kind; int config; } sets[] = {
            {"4U", dp4::PresetKind::U4, 50}, {"2U", dp4::PresetKind::U2, 51}};
        for (auto& s : sets)
            for (int n = 0; n < 100; n++)
                if (dp4::preset_name(ram_.data(), data_.data(), s.kind, n, nm))
                    out.push_back({std::string(s.tag) + " " + num2(n) + " " + tidy(nm, 16), {float(s.config), float(n), -1, -1, -1}, -1,
                                   preset_type(ram_.data(), data_.data(), s.kind, n), std::string(s.tag) + " Presets"});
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
        for (int i = 0; i < kOsLeds; i++) s.leds[size_t(i)] = (lit >> i & 1) ? 255 : 0;
        // the Signal/Peak LEDs: lit by the gate array from the converters' codes, not the OS (Engine::take_level_leds,
        // core/SOURCE.md); each the share of the machine's samples since the last poll that it was lit. The host polls
        // every 24 ms, and a host's block can be longer than that (2048 samples is 43 ms): a poll that finds no new
        // samples keeps the last reading, which otherwise went dark between blocks. After kLevelKeep with none the
        // audio has stopped, and they go dark.
        uint8_t level[kLevelLeds];
        const auto now = std::chrono::steady_clock::now();
        if (engine_.take_level_leds(level) > 0) {
            std::copy(level, level + kLevelLeds, level_last_);
            level_at_ = now;
        } else if (now - level_at_ > kLevelKeep) {
            std::fill(level_last_, level_last_ + kLevelLeds, uint8_t(0));
        }
        for (int i = 0; i < kLevelLeds; i++) s.leds[size_t(LedLevel + i)] = level_last_[i];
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
        s.pixels.resize(kLcdGlass.dots());   // the glass as the hardware panel draws it, the OS's own glyphs included
        kit::hd44780::draw(kLcdGlass, p.lcd_raw, p.glyph, p.cursor, s.pixels.data());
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
        bool meter = false;   // GainChange: no value in RAM; its readout the OS's text for the meter now (readouts())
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
            fill_slots(*reader_, snap_own_);
            slots_serial_ = snap_.serial;
            select_ = ram_[size_t(0x4978 - 0x4000)];
            slot_predicted_ = false;
            slot_units_ = snap_.units, slot_own_ = snap_own_, slot_arr_ = snap_.arrangement;
            for (int u = 0; u < 4; u++) slot_keeps_[u] = true, slot_mode_[u] = mode_field_[u] >= 0;
            if (!p.editing)   // the OS holds what was sent: start again from what it holds
                for (int u = 0; u < 4; u++)
                    for (int k = 0; k < kSlots; k++) posted_raw_[u][k] = slot_[u][k].value;
        }
        offer(p);
    }
    // The slots' lists (Readouts::choices): a slot on a field the catalog finds a list (the display prints a
    // word for each value) gets the names, and the slot value each stands for (Slot::norm of its raw). The
    // same pointer until a unit's slots change algorithm: the editor rebuilds its menus only then.
    // Configuration and Preset A-D get the names the unit holds (lists()). The same pointer until those
    // names or a unit's slots' algorithm change: the editor rebuilds its menus only then.
    std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices() const {
        const Lists& ls = lists();
        if (choices_ && choices_alg_ == slot_alg_ && choices_lists_ == lists_gen_ && choices_routes_ == route_names_gen_) return choices_;
        auto v = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        // configurations in the unit's banks, 0-49 the user's and 50-51 the ROM's; presets by type (preset_type)
        (*v)[Config].names = ls.config;
        (*v)[Config].columns = kit::columns(ls.config.size(), {{0, "User 00-49"}, {50, "ROM 50-51"}});
        for (int k = 0; k < 3; k++) {   // the routing fields: the OS's names, up to the last one to choose
            auto& c = (*v)[size_t(RouteABCD + k)];
            const auto& nm = route_names_[size_t(k)];
            const int top = route_top(k);
            for (int n = 0; n <= top && n < int(nm.size()); n++) c.names.push_back(nm[size_t(n)]);
            c.top = top;
        }
        for (int u = 0; u < 4; u++) {
            auto& c = (*v)[size_t(PresetA + u)];
            c.names = ls.preset[size_t(u)];
            if (!c.names.empty()) c.columns = ls.type[size_t(u)];
        }
        for (int u = 0; u < 4; u++) {
            const dp4::Catalog::Algorithm* al = catalog_->algorithm(slot_alg_[u]);
            if (!al) continue;
            for (int k = 0; k < kSlots; k++) {
                const Slot& s = slot_[u][k];
                const dp4::Catalog::Field& f = al->field[k + 1];
                if (s.ok && s.meter) (*v)[size_t(slot_param(u, k))].meter = true;   // its readout alone, no control
                // a time (the host's tempo sync): each value the slot takes and what it lasts, as the catalog has them
                if (s.ok && s.settable && k + 1 <= al->before_modulation() && f.timed && s.min == f.min && s.max == f.max) {
                    kit::Readouts::Choice& c = (*v)[size_t(slot_param(u, k))];
                    c.sync_values.reserve(size_t(s.max - s.min + 1));
                    c.sync_times.reserve(size_t(s.max - s.min + 1));
                    const double real = f.step > 0 ? kDisplayMs : 1.0;   // what the display's ms lasts
                    for (int raw = s.min; raw <= s.max; raw++)
                        c.sync_values.push_back(s.norm(raw)), c.sync_times.push_back(float(al->time(k + 1, raw) * real));
                }
                if (!s.ok || k + 1 > al->last || f.kind != dp4::Catalog::Kind::Choice || s.min != f.min || s.max != f.max) continue;
                kit::Readouts::Choice& c = (*v)[size_t(slot_param(u, k))];
                for (int n = 0; n < f.names; n++) {
                    c.names.push_back(al->choice(k + 1, n));
                    c.values.push_back(s.norm(f.min + n));
                }
            }
        }
        choices_ = std::move(v);
        choices_alg_ = slot_alg_;
        choices_lists_ = lists_gen_;
        choices_routes_ = route_names_gen_;
        return choices_;
    }
    // The program names, as the unit holds them now (the user's in its RAM, the rest in the data EPROM): the
    // configurations 0-51 ("14 Bloom Room"), and per unit "the configuration's" (-1) then presets 00-99 from
    // the table the slots' configuration takes for it (1U, 2U or 4U; none for a joined unit). Read again with
    // each RAM copy or arrangement; lists_gen_ moves only when a name changes.
    struct Lists {
        std::vector<std::string> config;
        std::array<std::vector<std::string>, 4> preset;
        std::array<kit::Columns, 4> type;   // each preset's heading (preset_type), "" for "the configuration's"
        bool operator==(const Lists& o) const { return config == o.config && preset == o.preset && type == o.type; }
    };
    const Lists& lists() const {
        if (lists_ok_ && lists_serial_ == snap_.serial && lists_arr_ == slot_arr_ && lists_units_ == slot_units_) return lists_;
        lists_ok_ = true, lists_serial_ = snap_.serial, lists_arr_ = slot_arr_, lists_units_ = slot_units_;
        Lists n;
        char nm[17];
        for (int c = 0; c <= 51; c++)
            n.config.push_back(num2(c) + (dp4::config_name(ram_.data(), data_.data(), c, nm) && tidy(nm, 16).size() ? " " + tidy(nm, 16) : ""));
        for (int u = 0; u < 4; u++) {
            dp4::PresetKind k;
            if (!(slot_units_ >> u & 1) || !preset_kind(slot_arr_, u, &k)) continue;
            auto& p = n.preset[size_t(u)];
            auto& t = n.type[size_t(u)];
            p.push_back("the configuration's");
            t.push_back("");
            for (int v = 0; v < 100; v++) {
                p.push_back(num2(v) + (dp4::preset_name(ram_.data(), data_.data(), k, v, nm) && tidy(nm, 16).size() ? " " + tidy(nm, 16) : ""));
                t.push_back(preset_type(ram_.data(), data_.data(), k, v));
            }
        }
        if (!(n == lists_)) lists_ = std::move(n), lists_gen_++;
        return lists_;
    }
    // The units with edit pages in a RAM image pr has loaded: those that run an algorithm of their own. A unit
    // ganged into the unit before it by a multi-unit algorithm runs that algorithm's second part, with no
    // fields (3.3 sec DDL 2U: 44 on D after 43 on C, configuration 41), and its unit key in EDIT shows the
    // first unit's pages; every other unit has fields and pages of its own, whether or not it takes a preset
    // of its own (configuration 14: B and D run the configuration's Large Plate and Large Room Rev). The same
    // test as Engine::own, which sends the edits; check_machine section 9 holds it to the OS's EDIT pages.
    static int own_units(const dp4::PageReader& pr) {
        int m = 0;
        for (int u = 0; u < 4; u++) {
            const auto un = pr.unit(u);
            if (un.ok && un.last > 0) m |= 1 << u;
        }
        return m;
    }
    // the slots from a RAM image pr has loaded, for the units in `units`
    void fill_slots(dp4::PageReader& pr, int units) const {
        for (int u = 0; u < 4; u++) {
            const auto un = pr.unit(u);
            const dp4::Catalog::Algorithm* al = (units >> u & 1) && un.ok ? catalog_->algorithm(un.algorithm) : nullptr;
            slot_alg_[u] = al ? un.algorithm : -1;
            for (int k = 0; k < kSlots; k++) {
                Slot& s = slot_[u][k];
                s = Slot();
                dp4::PageReader::Field f;
                // the fields before the modulation pages: their sources (MIDI controllers, the CV input, footswitch
                // 1) never move in the plugin (core/SOURCE.md)
                if (!al || k + 1 > un.last || k + 1 > al->before_modulation() || !pr.field(u, k + 1, &f)) continue;
                s.ok = true;
                s.settable = !f.read_only && f.max > f.min;
                s.wide = f.wide;
                s.min = f.min, s.max = f.max, s.value = f.value;
                s.label = al->field[k + 1].label;
                // the only read-only fields are the expanders' and gates' GainChange: a meter of the gain change now
                // (DP/4+ manual, Section 2), which the RAM does not hold; readouts() gives it the OS's text from the
                // unit's ESP (PageReader::meter). Any other read-only field would be hidden ("")
                s.meter = f.read_only && pr.is_meter(u, k + 1);
                s.reading = s.meter ? std::string(" ") : f.read_only ? std::string() : f.reading[0] ? std::string(f.reading) : std::string(" ");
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
        select_ = t.config == snap_.config ? int(ram_[size_t(0x4978 - 0x4000)]) : dp4::Catalog::config_select(ram_.data(), data_.data(), t.config);
        bool reload = t.config != snap_.config;
        for (int u = 0; u < 4; u++)
            reload = reload || ((units >> u & 1) && t.preset[u] < 0 && snap_.preset[u] != -1);
        if (reload && !dp4::Catalog::predict_config(pred_.data(), data_.data(), t.config)) return;
        slot_predicted_ = true;
        slot_units_ = units, slot_arr_ = arrangement;
        for (int u = 0; u < 4; u++) {
            // what the copy holds stays on a unit the load leaves alone
            slot_keeps_[u] = !reload && t.preset[u] == snap_.preset[u];
            dp4::PresetKind k;
            if (!(units >> u & 1) || !preset_kind(arrangement, u, &k) || t.preset[u] < 0) continue;
            if (reload || t.preset[u] != snap_.preset[u])
                dp4::Catalog::predict_preset(pred_.data(), data_.data(), u, k, t.preset[u]);
        }
        // every unit's area holds what it will run (the configuration's bytes, or a preset over them)
        side_->load(pred_.data());
        for (int u = 0; u < 4; u++) side_->set_algorithm(u, dp4::Catalog::area_algorithm(pred_.data(), u), false);
        slot_own_ = own_units(*side_);
        // a unit with pages of its own has its (b)ypass (k)ill field in every configuration (check_machine,
        // section 9)
        for (int u = 0; u < 4; u++) slot_mode_[u] = (slot_own_ >> u & 1) && (t.config == snap_.config ? mode_field_[u] >= 0 : true);
        fill_slots(*side_, slot_own_);
    }
    void read_copy() const {
        engine_.ram(ram_.data(), &snap_);
        reader_->load(ram_.data());
        snap_own_ = own_units(*reader_);
        for (int u = 0; u < 4; u++) {
            const uint8_t flags = ram_[size_t(0x510d - 0x4000 + u * 0x3c)];
            bypassed_[u] = (flags & 0x80) != 0;
            mode_[u] = ram_[size_t(0x497e - 0x4000 + u)] != 0;
            mode_field_[u] = reader_->find_field(4, uint16_t(0x497e + u));
            edited_[u] = (snap_own_ >> u & 1) && (flags & 0x04) != 0;
        }
        read_routing();
    }
    // The configuration's routing, from the copy: its fields (dp4::kRouteAddr) and their names as the OS prints them
    // (each value put in a copy of the RAM and drawn by the OS's page drawer, on the side reader: again only where
    // the fields or the number of sources change); the routing line (shared/core/routing.hpp) drawn over the strip
    // and from which Solo is worked out (update_holds).
    void read_routing() const {
        sources_ = ram_[size_t(dp4::kSourcesAddr - 0x4000)];
        int key = sources_;
        for (int k = 0; k < 3; k++) {
            route_field_[k] = reader_->find_field(4, dp4::kRouteAddr[k]);
            route_val_[k] = ram_[size_t(dp4::kRouteAddr[k] - 0x4000)];
            key = key * 64 + (route_field_[k] + 1);
        }
        if (key != route_names_key_) {
            route_names_key_ = key;
            std::vector<uint8_t> scratch = ram_;
            for (int k = 0; k < 3; k++) {
                auto& nm = route_names_[size_t(k)];
                nm.clear();
                dp4::PageReader::Field f;
                if (route_field_[k] < 0 || !reader_->field(4, route_field_[k], &f)) continue;
                for (int x = f.min; x <= f.max && x < 16; x++) {
                    scratch[size_t(dp4::kRouteAddr[k] - 0x4000)] = uint8_t(x);
                    side_->load(scratch.data());
                    dp4::PageReader::Field g;
                    nm.push_back(side_->field(4, route_field_[k], &g) ? tidy(g.reading, sizeof g.reading) : std::to_string(x));
                }
            }
            predicted_gen_ = ~0u;   // the side reader is the predictions' too: worked out again at the next load
            route_names_gen_++;
        }
        // the line: a pair of units joined as the configuration says ([X~Y] serial, [X+Y] parallel, feedback), one
        // box where the pair runs one program (its second unit has no fields of its own)
        auto own = [&](int u) { return (snap_own_ >> u & 1) != 0; };
        auto pair = [&](int x, int r) {
            const std::string X(1, char('A' + x)), Y(1, char('A' + x + 1));
            if (!own(x + 1)) return X + Y;
            switch (r) {
            case 0: return X + ">" + Y;
            case 1: return "(" + X + "+" + Y + ")";
            case 2: case 3: return "{" + X + ">" + Y + "}";
            default: return X + Y;
            }
        };
        const bool monoAB = ram_[size_t(0x497A - 0x4000)] == 1, monoCD = ram_[size_t(0x497B - 0x4000)] == 1;
        const std::string inAB = monoAB ? "1" : "1/2", inCD = monoCD ? "3" : "3/4";
        // a pair's own two lanes, input k + 1 to the first unit and k + 2 to the second; their outputs apart (dual
        // mono) or mixed to the pair's stereo outputs
        auto lanes = [&](int x, int sel) {
            const std::string a(1, char('1' + x)), b(1, char('2' + x)), both = a + "/" + b;
            if (!own(x + 1)) return both + ":" + std::string(1, char('A' + x)) + char('B' + x) + ":" + both;
            return a + ":" + std::string(1, char('A' + x)) + ":" + (sel ? both : a) + "|" + b + ":" + std::string(1, char('B' + x)) + ":" +
                   (sel ? both : b);
        };
        std::string line;
        switch (sources_) {
        case 0:   // 1 Source, 12 > ABCD: the pairs in series or side by side
            line = route_val_[0] == 1 ? inAB + ":(" + pair(0, route_val_[1]) + "+" + pair(2, route_val_[2]) + "):Out"
                                      : inAB + ":" + pair(0, route_val_[1]) + ">" + pair(2, route_val_[2]) + ":Out";
            break;
        case 1:   // 2 Source, 12 > AB, 34 > CD
            line = inAB + ":" + pair(0, route_val_[1]) + ":1/2|" + inCD + ":" + pair(2, route_val_[2]) + ":3/4";
            break;
        case 2:   // 3 Source, 1 > A, 2 > B, 34 > CD
            line = lanes(0, route_val_[1]) + "|" + inCD + ":" + pair(2, route_val_[2]) + ":3/4";
            break;
        case 3:   // 4 Source, each unit its own input
            line = lanes(0, route_val_[1]) + "|" + lanes(2, route_val_[2]);
            break;
        default: break;
        }
        if (kit::routing::parse(line).empty()) line.clear();
        if (line != route_line_) {
            route_line_ = line;
            update_holds();
        }
    }
    // the highest value of routing field k to choose: a unit routing's feedback2 (the rest the OS's own: "cant see
    // this", "Not Available"), else its last
    int route_top(int k) const {
        const int n = int(route_names_[size_t(k)].size());
        return n > 4 ? 3 : n - 1;
    }
    // Solo (the plugin's, not the unit's): what each unit is held at (Engine::set_holds, Machine::hold_levels), worked
    // out from the routing (kit::routing::solo_plan): the units a soloed one is heard through pass their input on, as
    // the OS's bypass leaves them; the rest are silent, as its kill. Only units that run a program of their own solo.
    void update_holds() const {
        std::string soloed;
        for (int u = 0; u < 4; u++)
            if ((solo_ >> u & 1) && (snap_own_ >> u & 1)) soloed += char('A' + u);
        uint8_t h[4] = {};
        if (!soloed.empty())
            for (auto& [tag, how] : kit::routing::solo_plan(kit::routing::parse(route_line_), soloed))
                if (tag >= 'A' && tag <= 'D') h[tag - 'A'] = uint8_t(how);
        engine_.set_holds(h);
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
        // a configuration or preset loaded on the panel: the configuration and each unit's program as the OS
        // holds them (Engine::adopt_panel); a unit whose program is not known (-2) keeps the host's value, and
        // its readout says it was set on the panel until the host's target loads over it. After a load of the
        // host's that came out as another program (Engine::check_records), only what differs (-1 and -3: not
        // offered)
        if (p.adopt_serial != engine_adopt_seen_) {
            engine_adopt_seen_ = p.adopt_serial;
            if (p.adopt_config >= 0) put(Config, float(p.adopt_config));
            for (int u = 0; u < 4; u++)
                if (p.adopt_preset[u] >= -1) put(PresetA + u, float(p.adopt_preset[u]));
        }
        // what was offered for an earlier load is withdrawn as soon as another load starts (or has happened), so
        // the host cannot adopt one preset's values into the next; they are offered again from the new copy
        if (p.busy || p.load_gen != offers_gen_) {
            withdraw_units();
            if (!p.busy) offers_gen_ = p.load_gen;
        }
        if (!host_seen_.empty() && !p.editing && !p.busy && snap_.load_gen == p.load_gen) {
            for (int u = 0; u < 4; u++) {
                const bool own = snap_own_ >> u & 1;
                const int bi = BypassA + u;
                const bool host_byp = believed(bi) > 0.5f;
                if (own && host_byp != bypassed_[u] && offered_byp_[u] != int(bypassed_[u])) {
                    put(bi, bypassed_[u] ? 1.0f : 0.0f);
                    offered_byp_[u] = int(bypassed_[u]);
                }
                const int mi = ModeA + u;
                const bool host_kill = believed(mi) > 0.5f;
                if (own && mode_field_[u] >= 0 && host_kill != mode_[u] && offered_mode_[u] != int(mode_[u])) {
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
            for (int k = 0; k < 3; k++) {   // the configuration's routing
                const int i = RouteABCD + k, x = route_val_[k];
                if (route_field_[k] < 0 || x > route_top(k) || std::lround(believed(i)) == x || offered_route_[k] == x) continue;
                put(i, float(x));
                offered_route_[k] = x;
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
            if (u < 3) offer_vec_[size_t(RouteABCD + u)] = std::nanf(""), offered_route_[u] = -1;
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
        // a value the host changed since its last call or adopt (adopted()), and not to a value that was on offer
        // for it since then (an adopt still on its way: another parameter's call may come first)
        auto changed = [&](int i) { return !first && std::fabs(v[size_t(i)] - host_seen_[size_t(i)]) >= 1e-6f; };
        auto moved = [&](int i) {
            if (!changed(i)) return false;
            for (int h = 0; h < std::min(hist_n_[i], kHist); h++)
                if (std::fabs(v[size_t(i)] - hist_[i][h]) < 1e-6f) return false;   // an adopted offer
            return true;
        };
        if (reload) withdraw_units();   // the target changes: what the OS holds now is about to go
        int solo = 0;   // Solo: held at once, whatever loads (Engine::set_holds)
        for (int u = 0; u < 4; u++) solo |= (v[size_t(SoloA + u)] > 0.5f ? 1 : 0) << u;
        if (solo != solo_) solo_ = solo, update_holds();
        for (int k = 0; k < 3 && !reload; k++) {   // the configuration's routing
            const int i = RouteABCD + k;
            if (!moved(i) || route_field_[k] < 0) continue;
            edits_.route[k] = uint8_t(std::clamp(int(std::lround(v[size_t(i)])), 0, std::max(0, route_top(k))));
            edits_.route_field[k] = int8_t(route_field_[k]);
            edits_.route_serial[k]++;
            offered_route_[k] = -1;
            sent = true;
        }
        for (int i = 0; i < NumParams; i++)
            if (moved(i) || (i <= PresetD && std::fabs(v[size_t(i)] - host_seen_[size_t(i)]) > 1e-6f)) offer_vec_[size_t(i)] = std::nanf("");
        for (int u = 0; u < 4 && !reload; u++) {
            const bool own = snap_own_ >> u & 1;
            const int bi = BypassA + u;
            if (moved(bi) && own) {
                edits_.bypass[u] = v[size_t(bi)] > 0.5f ? 1 : 0;
                edits_.bypass_serial[u]++;
                offered_byp_[u] = -1;
                sent = true;
            }
            const int mi = ModeA + u;
            if (moved(mi) && own && mode_field_[u] >= 0) {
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
    bool analog_on_ = true;                   // the host's Analog model switch
    std::vector<uint8_t> os_, data_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // control thread
    dp4::Target target_;   // what the host asked for
    float in_db_[4] = {}, out_db_[4] = {};   // the level pots, dB
    bool in34_ = true;                        // the host's pair feeds inputs 3/4 too
    int outs_ = int(dp4::Outs::Mix);          // which outputs the host hears
    dp4::Edits edits_;
    std::vector<float> host_seen_;   // the host's values at its last set_params
    // the Signal/Peak LEDs' last reading with samples in it, and when (panel(): the host's worker only)
    static constexpr std::chrono::milliseconds kLevelKeep{250};
    mutable uint8_t level_last_[kLevelLeds] = {};
    mutable std::chrono::steady_clock::time_point level_at_{};
    mutable std::unique_ptr<dp4::PageReader> reader_;
    mutable std::unique_ptr<dp4::PageReader> side_;   // the catalog's and the predictions' drawings
    std::unique_ptr<dp4::Catalog> catalog_;
    mutable std::vector<uint8_t> ram_, pred_;
    uint32_t target_gen_ = 0;                          // moves when the host's target changes
    mutable uint32_t predicted_gen_ = ~0u, slots_serial_ = 0;
    mutable int select_ = -1;                          // the gate array's input select ($4978) the slots go with
    mutable std::array<int, 4> slot_alg_{{-1, -1, -1, -1}};   // the algorithm on each unit's slots (-1 none)
    mutable std::array<int, 4> choices_alg_{{-2, -2, -2, -2}};
    mutable std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices_;
    // what the slots stand for: a prediction or the copy, its units that take a preset of their own and those
    // with pages, arrangement, units whose bypass the copy still tells, units with a (b)ypass (k)ill field
    mutable bool slot_predicted_ = false;
    mutable int slot_units_ = 0, slot_own_ = 0, slot_arr_ = -1;   // units with a preset of their own, with pages
    mutable int snap_own_ = 0;                                     // the copy's units with pages (own_units)
    mutable bool slot_keeps_[4] = {true, true, true, true}, slot_mode_[4] = {};
    mutable Lists lists_;
    mutable bool lists_ok_ = false;
    mutable uint32_t lists_serial_ = 0, lists_gen_ = 0, choices_lists_ = ~0u;
    mutable int lists_arr_ = -2, lists_units_ = -1;
    mutable dp4::Loaded snap_;
    mutable Slot slot_[4][kSlots];
    mutable bool bypassed_[4] = {};
    mutable bool mode_[4] = {};                       // (b)ypass (k)ill: true = kill ($497E + u)
    mutable int mode_field_[4] = {-1, -1, -1, -1};    // its field in the configuration (SysEx unit 4)
    mutable int offered_mode_[4] = {-1, -1, -1, -1};
    mutable bool edited_[4] = {};   // the unit's program is edited (byte 0 bit 2), units with pages only
    mutable int posted_raw_[4][kSlots] = {};
    mutable int offered_raw_[4][kSlots] = {};
    mutable int offered_byp_[4] = {-1, -1, -1, -1};
    // the configuration's routing (read_routing): sources less one ($4979), each field's number in the configuration
    // (-1 none), value and names; the line drawn; the Solo switches (bit u) and what was offered
    mutable int sources_ = -1, route_field_[3] = {-1, -1, -1}, route_val_[3] = {}, route_names_key_ = -1;
    mutable std::array<std::vector<std::string>, 3> route_names_;
    mutable uint32_t route_names_gen_ = 0, choices_routes_ = ~0u;
    mutable std::string route_line_;
    mutable int solo_ = 0, offered_route_[3] = {-1, -1, -1};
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
        {"input1", "Input 1 level", K::Float, kLevelOff, kInMax, 0, {}, "dB"},
        {"input2", "Input 2 level", K::Float, kLevelOff, kInMax, 0, {}, "dB"},
        {"input3", "Input 3 level", K::Float, kLevelOff, kInMax, 0, {}, "dB"},
        {"input4", "Input 4 level", K::Float, kLevelOff, kInMax, 0, {}, "dB"},
        {"output1", "Output 1 level", K::Float, kLevelOff, kOutMax, 0, {}, "dB"},
        {"output2", "Output 2 level", K::Float, kLevelOff, kOutMax, 0, {}, "dB"},
        {"output3", "Output 3 level", K::Float, kLevelOff, kOutMax, 0, {}, "dB"},
        {"output4", "Output 4 level", K::Float, kLevelOff, kOutMax, 0, {}, "dB"},
        {"bypassA", "Bypass A", K::Bool, 0, 1, 0, {}, ""},
        {"bypassB", "Bypass B", K::Bool, 0, 1, 0, {}, ""},
        {"bypassC", "Bypass C", K::Bool, 0, 1, 0, {}, ""},
        {"bypassD", "Bypass D", K::Bool, 0, 1, 0, {}, ""},
    };
    static const char* const kUnit = "ABCD";
    for (int u = 0; u < 4; u++)
        i.params.push_back({std::string("mode") + kUnit[u], std::string("Bypass mode ") + kUnit[u], K::Choice, 0, 1, 0,
                            {"bypass (dry)", "kill (silent)"}, ""});
    // Per unit, fields 1-23 of its algorithm's edit pages, in the OS's order (Mix and Volume, then the
    // algorithm's own): every field of all 62 algorithms but the modulation pages, the last 8 fields of 55 of
    // them (two routings, "Mod1 Src" on), whose sources are MIDI controllers, the CV input and footswitch 1,
    // none of which the plugin has (core/SOURCE.md). The most fields before those pages is 23 (catalog.h).
    for (int u = 0; u < 4; u++)
        for (int k = 0; k < kSlots; k++) {
            char id[16], name[40];
            std::snprintf(id, sizeof id, "slot%c%02d", kUnit[u], k + 1);
            std::snprintf(name, sizeof name, "Unit %c parameter %d", kUnit[u], k + 1);
            i.params.push_back({id, name, K::Float, 0, 1, 0, {}, ""});
        }
    i.params.push_back({"analog", "Analog model", K::Bool, 0, 1, 1, {}, ""});
    // the configuration's routing fields, named as its pages name them (readouts(): which of them it has, and their
    // names, change with the number of sources)
    i.params.push_back({"routeABCD", "AB - CD routing", K::Int, 0, 1, 0, {}, ""});
    i.params.push_back({"routeAB", "AB routing", K::Int, 0, 3, 0, {}, ""});
    i.params.push_back({"routeCD", "CD routing", K::Int, 0, 3, 0, {}, ""});
    for (int u = 0; u < 4; u++) i.params.push_back({std::string("solo") + kUnit[u], std::string("Solo ") + kUnit[u], K::Bool, 0, 1, 0, {}, ""});
    // the boxes (each page must fit 900 pt). "Configuration" over every page is the strip (Info::units): the
    // configuration and the kit's Mix, a card per unit (its preset, Bypass and Solo), the routing drawn, and the
    // configuration's routing fields. A page per unit: its box as wide as two, the preset, bypass mode, then its
    // parameters down the left half and on down the right. A page "I/O": "Inputs" (what feeds inputs 3/4, the four
    // input pots) and "Outputs" (which outputs the host hears, the four output pots), the box's halves split between
    // the two (rows of channels nobody hears are hidden, readouts()), and the analog model.
    kit::group(i.params, "Configuration",
               {{"config", "Configuration"}, {"presetA", "Unit A"}, {"presetB", "Unit B"}, {"presetC", "Unit C"}, {"presetD", "Unit D"},
                {"routeABCD", "AB - CD"}, {"routeAB", "AB"}, {"routeCD", "CD"}});
    kit::group(i.params, "I: I/O",
               {{"analog", "Analog model"}, {"inputs34", "Inputs 3/4"}, {"input1", "Input 1"}, {"input2", "Input 2"}, {"input3", "Input 3"},
                {"input4", "Input 4"}, {"outputs", "Host hears"}, {"output1", "Output 1"}, {"output2", "Output 2"}, {"output3", "Output 3"},
                {"output4", "Output 4"}});
    for (auto& p : i.params)
        if (p.id == "inputs34" || (p.id.size() == 6 && p.id.compare(0, 5, "input") == 0)) p.section = "Inputs";
        else if (p.id == "outputs" || (p.id.size() == 7 && p.id.compare(0, 6, "output") == 0 && p.id[6] != 's'))
            p.section = "Outputs";
    for (int u = 0; u < 4; u++) {
        const std::string g = std::string(1, kUnit[u]) + ": Unit " + kUnit[u];
        for (auto& p : i.params) {
            const bool mine = p.id == std::string("mode") + kUnit[u] || (p.id.size() == 7 && p.id.compare(0, 4, "slot") == 0 && p.id[4] == kUnit[u]);
            if (!mine) continue;
            p.group = g;
            p.short_name = p.id[0] == 'm' ? "Bypass mode" : "Param " + std::to_string(std::stoi(p.id.substr(5)));
            p.group_pos = p.id[0] == 'm' ? 2 : 2 + std::stoi(p.id.substr(5));
        }
        i.groups.push_back(g);
        i.pages.push_back({std::string("Unit ") + kUnit[u], std::string(1, kUnit[u]) + ": "});
        i.wide_groups.push_back(g);
    }
    i.groups.insert(i.groups.begin(), "Configuration");
    i.groups.push_back("I: I/O");
    i.wide_groups.push_back("I: I/O");
    i.pages.push_back({"I/O", "I: "});
    {
        using U = kit::Info::Units;
        i.units.group = "Configuration";
        i.units.first_line = {"config", "mix"};
        i.units.per_row = 2;
        for (int u = 0; u < 4; u++) {
            const std::string X(1, kUnit[u]);
            U::Unit c{"Unit " + X, X, "preset" + X, "bypass" + X, "solo" + X, u};
            i.units.units.push_back(c);
        }
    }
    // the slots are soft: each row takes the name the unit's algorithm gives the field (Readouts::label) and
    // is hidden where the algorithm has no such field; the host keeps the table's names
    // A slot that is a time in the running algorithm (a delay, predelay, tap, reflection, decay, attack or release:
    // catalog.h) can follow the host's tempo: its Sync menu is shown while it is one, and takes the value whose
    // time comes nearest the note (kit::tempo_sync_listed, choices(), kDisplayMs).
    for (auto& p : i.params)
        if (p.id.size() == 7 && p.id.compare(0, 4, "slot") == 0) p.soft = true, kit::tempo_sync_listed(p);
    // programs by name (the ROMs' and the unit's), never a bare number: left out while the machine gives none; the
    // routing fields by the OS's names
    for (auto& p : i.params)
        if (p.id == "config" || (p.id.size() == 7 && p.id.compare(0, 6, "preset") == 0) || p.id.compare(0, 5, "route") == 0) p.listed = true;
    // The kit's Mix, one wet/dry for the whole machine, beside the units' own Mix fields: two or four units run
    // in serial and parallel routings, so no one unit's Mix takes the sound from dry to wet (a 2U chain's
    // second unit follows the first). It defaults to 100 % wet; its dry is delayed by the latency told.
    i.mix_group = "Configuration";
    i.hide_unused = true;   // rows reading "" leave the editor: the slots past the algorithm's last field, a unit's
                            // Preset where it takes none, a ganged unit's rows (so its box and page), inputs 3/4
                            // and levels where nothing hears them
    kit::describe(i.params, {
        {"config",
         "The configuration, 0-51, loaded by the unit's own OS as a MIDI program change on channel 5 loads it: how "
         "the four units are joined and what each runs (0-49 in ROM until rewritten on the panel; 50 and 51 select "
         "4U and 2U presets). The list shows the names the unit holds."},
        {"presetA",
         "A preset of unit A's own, as a program change on channel 1 loads it, or -1 for the configuration's. In a "
         "configuration of one 4U unit it is a 4U preset, of two pairs a 2U preset, of single units a 1U preset "
         "(0-49 the user presets, 50-99 the ROM's); the list shows that table's names as the unit holds them, under "
         "the type of the algorithms its units run (Hall, Plate, Delay, Amp/Speaker...: ensoniq/effect_types.hpp)."},
        {"presetB", "Unit B's preset (channel 2), or -1 for the configuration's: only in configurations where B runs "
                    "on its own (1U)."},
        {"presetC", "Unit C's preset (channel 3), or -1 for the configuration's: in configurations of two pairs (a 2U "
                    "preset for C and D) or of single units."},
        {"presetD", "Unit D's preset (channel 4), or -1 for the configuration's: only in configurations of four "
                    "single units."},
        {"inputs34",
         "The DP/4 has four inputs: the host's pair always feeds inputs 1/2; this sets whether it feeds 3/4 too "
         "(configurations with more than one source then hear it on each). Shown only in those configurations, "
         "where units C and D take inputs 3/4."},
        {"outputs",
         "The DP/4 has four outputs: which the host hears. 1/2 and 3/4 is the sum the unit itself makes when "
         "nothing is plugged into Output 3 (the DP/4+ manual's jack section; on the DP/4+ board each pair joins "
         "outputs 1/2 at unity). In configurations of one 4U unit, outputs 1/2 carry the whole unit and 3/4 are "
         "muted, as on the DP/4+ board, so 1/2 and 3/4 then hears outputs 1/2."},
        {"routeABCD",
         "In configurations of one source (inputs 1/2 to all four units): whether pair AB feeds pair CD (serial) or the "
         "two pairs run side by side (parallel), the configuration's AB - CD Routing page. Sent as a MIDI SysEx "
         "parameter change on the configuration; the unit then reloads its programs (about 3 seconds), and the "
         "configuration counts as edited."},
        {"routeAB",
         "How units A and B are joined, the configuration's AB Unit Routing page: serial (A into B), parallel, or one of "
         "its two feedback routings (B's output fed back into A). In configurations of three and four sources, where A "
         "and B each hear an input of their own, it is AB Output Select: their outputs apart (A to output 1, B to 2) or "
         "mixed to outputs 1/2. Not shown where A and B run one program between them. Sent as AB - CD is."},
        {"routeCD", "As AB, for units C and D (CD Unit Routing; with four sources, CD Output Select)."},
        {"soloA",
         "Hear unit A alone (the plugin's, not the unit's): the units A is heard through pass the signal on dry, as the "
         "unit's own bypass leaves them, and the rest are silent, as its kill; held there however the unit's own levels "
         "move, and let go as they were. With more than one soloed, all of them are heard. Only units with a program "
         "of their own."},
        {"soloB", "Hear unit B alone, as Solo A."},
        {"soloC", "Hear unit C alone, as Solo A."},
        {"soloD", "Hear unit D alone, as Solo A."},
        {"analog",
         "On (the default): the DP/4+ analog board around the converters, modelled from its schematic: the input "
         "stage's treble boost (pre-emphasis) before the A/D converter, so loud treble clips sooner, as on the unit, "
         "and the matching cut after; the reconstruction filter's shape, rising to about 2 dB up at 16 kHz, then "
         "falling off faster; the coupling capacitors, which keep the DC the unit's arithmetic leaves from the "
         "output. Off: the converters alone, 16 bits each way, band-limited by the plugin's rate converter. Midband "
         "level is the same either way, and so is the latency the host is told. Assumed for the classic DP/4, which "
         "has no published schematic; one filter module on the board (M1) is taken as flat."},
    });
    for (auto& p : i.params) {
        // input1-4 / output1-4 only: "inputs34" and "outputs" end in letters
        if (p.id.size() == 6 && p.id.compare(0, 5, "input") == 0 && p.id[5] >= '1' && p.id[5] <= '4')
            p.help = std::string("The front panel's INPUT ") + p.id[5] + " pot, before converter " + p.id[5] +
                     ": its gain in dB, up to +24.6 dB with the pot full up (the DP/4+ keypad-display board; 0 dB is "
                     "unity, -0.55 dB the setting the board's levels are marked at). All the way down is the pot at its "
                     "stop: silence. The host's left channel feeds inputs 1 and 3, its right 2 and 4 (3/4 only when "
                     "Inputs 3/4 says so). Shown where the channel is heard.";
        else if (p.id.size() == 7 && p.id.compare(0, 6, "output") == 0 && p.id[6] >= '1' && p.id[6] <= '4')
            p.help = std::string("The front panel's OUTPUT ") + p.id[6] + " pot, after DAC " + p.id[6] +
                     ": its gain in dB, up to +8.2 dB with the pot full up (the DP/4+ keypad-display board; 0 dB is "
                     "unity). All the way down is the pot at its stop: silence. Shown where the host hears the "
                     "output (Host hears; outputs 3/4 are muted in configurations of one 4U unit).";
    }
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
                     "an editor sends it, so the unit shows the page; after a load it takes the loaded value. "
                     "GainChange (the expanders, gates and compressors) is a meter, read only on the unit too: its "
                     "readout is the gain change as the unit's page prints it, with no control. Hidden where the "
                     "algorithm has fewer parameters, on its modulation pages (their sources, MIDI controllers, the "
                     "CV input and footswitch 1, do not move in the plugin), and where the unit does not run on its "
                     "own. A time (a delay, predelay, tap, reflection, decay, attack or release) can follow the host's "
                     "tempo: Sync takes the value whose time comes nearest the note; a load sets its own and turns the "
                     "sync off, as does another algorithm in the unit. The display's ms on a delay, tap, predelay or "
                     "reflection lasts 0.994 ms (35.5 samples at the unit's 35.72 kHz), so a quarter note at 120 BPM "
                     "reads 503 ms and lasts 499.9; the curved times (decays, attacks, releases) are taken as the "
                     "display prints them. The Dual Delay's times sync in whole ms, the hundredths left as they are.";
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
