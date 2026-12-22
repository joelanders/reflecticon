#include "dp2_machine.hpp"
#include "../../dp4/core/analog_stage.hpp"
#include "dp2_panel.hpp"
#include "../core/catalog.h"
#include "../core/engine.hpp"
#include "../../ensoniq/effect_types.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include "../../shared/core/routing.hpp"
#include <limits>
#include <memory>

namespace dp2plug {
namespace {

constexpr int kSlots = dp2::kSlots, kFirstSlots = 23;
static_assert(kSlots == kFirstSlots + 1, "entry 24 has its own parameters, after the rest");
// The host's parameters. Their ids and order are permanent: anything new goes at the end.
enum P {
    Program,
    BypassA,
    BypassB,
    SlotA,                       // unit A's list entries 1-23
    SlotB = SlotA + kFirstSlots, // unit B's
    Input1 = SlotB + kFirstSlots,   // the front panel's input 1 and input 2 pots, then its outputs pot
    Input2,
    Output,
    ModeA,                       // per unit, what its bypass does: b (dry) or k (silence)
    ModeB,
    SlotA24,                     // unit A's and B's entry 24 (only FuzzBox has one: Gate Release Time)
    SlotB24,
    PresetA,                     // per unit, a 1U preset 0-199, or -1 (the configuration's own unit)
    PresetB,
    Config,                      // the configuration 0-199, or -1 (the program, a 2U preset, runs)
    AnalogOn,                    // the analog model switch (../dp4/core/analog_stage.hpp)
    RouteIn, RouteAB, RouteOut,  // the configuration's routing entries (dp2::Engine::kRoute)
    SoloA, SoloB,                // the strip's Solo (the plugin's: dp2::Engine::set_holds)
    NumParams
};
// The 2U presets that hold what they are given for good (tail_seconds(); core/SOURCE.md, "Endless tails").
constexpr int kEndless[] = {56};

constexpr int slot_param(int u, int s) { return s < kFirstSlots ? (u ? SlotB : SlotA) + s : u ? SlotB24 : SlotA24; }
// What the display's ms lasts on the evenly stepped times (delays, taps, predelays, reflections), measured through
// the plugin: MultiTap 1 Time 0.993836 real ms a step (100 to 1800, program 68), the Dual Delay's 0.993810 (100 to
// 800, program 100), the 3.6 sec DDL's 0.993810 (100 to 450, program 102). As on the DP/4 (dp4_machine.cpp), 35.5
// samples at the unit's fs (dp2::kFs): 0.993815. The reflections, inside the reverb, were not measured (on the DP/4
// they could not be told apart) and are taken to count as the rest; the curved times (decays, attacks, releases)
// are taken as printed. For the host's tempo sync (draw()).
constexpr double kDisplayMs = 35.5 / (dp2::kFs / 1000.0);
constexpr int bypass_param(int u) { return u ? BypassB : BypassA; }
constexpr int mode_param(int u) { return u ? ModeB : ModeA; }
constexpr int preset_param(int u) { return u ? PresetB : PresetA; }
constexpr int solo_param(int u) { return u ? SoloB : SoloA; }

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

// The menu column of a program, 1U preset or configuration number: the unit's four banks of 50
// (Engine::record), the battery RAM's then the EPROM's, twice
// What each algorithm is, for the 2U and 1U presets' menu headings (../../ensoniq/effect_types.hpp): our reading of
// its name, by its number in the OS's table (entry 0's value, Catalog; 1.02). Numbers 0-60 are the DP/4's but for
// 18 and 32-35 (No Effect here); the tests are Utility.
using ensoniq::Fx;
constexpr Fx kAlgFx[] = {
    Fx::Utility,  Fx::Hall,     Fx::Room,     Fx::Room,     Fx::NonLin,      // No Effect, Hall Reverb, Large/Small Room Rev, NonLin Reverb1
    Fx::Plate,    Fx::Plate,    Fx::NonLin,   Fx::NonLin,   Fx::Delay,       // Large/Small Plate, Gated Reverb, ReverseReverb1, MultiTap Delay
    Fx::Delay,    Fx::Delay,    Fx::EqFilter, Fx::Amp,      Fx::Amp,         // Dual Delay, Tempo Delay, Parametric EQ, Guitar Amp 1, VCF-Distort 1
    Fx::Amp,      Fx::Amp,      Fx::Dynamics, Fx::Utility,  Fx::Dynamics,    // SpeakerCabinet, Rotating Spkr, EQ-Compressor, No Effect, Expander
    Fx::Dynamics, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod,    // InversExpander, 8 Voice Chorus, EQ-Chorus-DDL, Flanger, Phaser - DDL
    Fx::PitchMod, Fx::PitchMod, Fx::Amp,      Fx::EqFilter, Fx::Utility,     // PitchShift-DDL, PitchShifter, Guitar Amp 2, VandrPolFilter, Sine/Noise Gen
    Fx::Utility,  Fx::Utility,  Fx::Utility,  Fx::Utility,  Fx::Utility,     // ESP SplashTest, ESP DRAM Test, No Effect (3)
    Fx::Utility,  Fx::PitchMod, Fx::PitchMod, Fx::PitchMod, Fx::PitchMod,    // No Effect, Pitch Shift 2U (both parts), EQ-Tremolo-DDL, EQ-Vibrato-DDL
    Fx::Spatial,  Fx::Dynamics, Fx::Dynamics, Fx::Delay,    Fx::Delay,       // EQ-Panner-DDL, De-esser, Ducker / Gate, 3.6 sec DDL 2U (both parts)
    Fx::Amp,      Fx::NonLin,   Fx::PitchMod, Fx::PitchMod, Fx::Utility,     // Tunable Spkr 1, NonLin Reverb2, EQ-Flanger-DDL, FastPitchShift, DRAM write tst
    Fx::Amp,      Fx::Utility,  Fx::Utility,  Fx::Delay,    Fx::NonLin,      // Guitar Amp 3, No Effect (2), EQ-DDL-withLFO, ReverseReverb2
    Fx::EqFilter, Fx::PitchMod, Fx::PitchMod, Fx::Dynamics, Fx::NonLin,      // Rumble Filter, Ring Modulator, Octave Divider, Keyed Expander, NonLin Reverb3
    Fx::Utility,  Fx::Utility,  Fx::Amp,      Fx::Amp,      Fx::Amp,         // Sweep I/O Test, MAC Test, DigitalTubeAmp, Tunable Spkr 2, Guitar Amp 4
    Fx::Amp,      Fx::Amp,      Fx::Spatial,  Fx::Utility,  Fx::Utility,     // VCF-Distort 2, DynamicTubeAmp, Vocal Remover, GuitarTuner 2U (both parts)
    Fx::Amp,      Fx::Amp,      Fx::Amp,      Fx::Amp,      Fx::EqFilter,    // CmprDstFlngRev, Wah-Dist-Revrb, Dist-Cho-Revrb, Dist-Roto-Revb, Vocoder Part 1
    Fx::EqFilter, Fx::Plate,    Fx::Reverb,   Fx::Reverb,   Fx::Reverb,      // Vocoder Part 2, Plate-Chorus, Phaser-Reverb, Flanger-Reverb, Chorus-Reverb
    Fx::Dynamics, Fx::Dynamics, Fx::Amp,                                     // EQ-Gate, ADSR Env Gen, FuzzBox
};
static_assert(std::size(kAlgFx) == dp2::PageReader::kAlgorithms, "a type for every algorithm");
Fx alg_fx(uint8_t a) { return a < dp2::PageReader::kAlgorithms ? kAlgFx[a] : Fx::Utility; }

std::string bank_heading(int n) {
    static const char* const kBanks[] = {"User 00-49", "ROM 50-99", "User 100-149", "ROM 150-199"};
    return kBanks[std::clamp(n / 50, 0, 3)];
}

std::string trim(const char* s, size_t n) {
    std::string t(s, n);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

class Dp2Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        analog_ = std::make_unique<dp4::AnalogModel>();
        analog_->set_on(true);
        engine_.set_analog(analog_.get());
        if (!engine_.boot(roms.bytes(0), roms.bytes(1), state)) {
            *err = "the OS did not start (not the DP/2 1.02 ROMs?)";
            return false;
        }
        host_.assign(NumParams, 0.0f);
        offered_.assign(NumParams, std::nanf(""));
        // the catalog: every algorithm's entries and times, drawn by the OS's own page code (about 130 ms)
        u28_ = roms.bytes(0), u27_ = roms.bytes(1);
        reader_ = std::make_unique<dp2::PageReader>(u28_.data(), u27_.data());
        const std::string bat = engine_.battery();
        catalog_.build(*reader_, reinterpret_cast<const uint8_t*>(bat.data()));
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // Some ROM programs hold what they are given for good (kEndless): 56 (30th St. Station), with the analog
    // model off, settles into a steady -65 dBFS 35 dB under a burst (measured to 115 s): a DC of 14-18 LSB the
    // loop's rounding keeps. The model's output coupling blocks the DC, but 56 then stands at the loop's noise,
    // -93 dBFS, only 56-58 dB under its burst and wandering by a dB or two (to 115 s), which the kit's tail
    // check counts as ring (60 dB down is rung out), so it stays endless either way. 90
    // (Blazing Phaser) was endless until the ES5510 core's SUB saturated 0 - (-1.0)
    // (ES5510Options::sub_min_overflow, issue #79): it now rings about 3 s. Bank 2's are in core/SOURCE.md. An edited
    // program can ring longer than any fixed figure (Versatile Hall's decay goes to 250 s), so it reports no
    // end either. Every other program reports Info::tail_seconds (see "Tails" in shared/README.md). How the
    // list was made (all 200 programs at 40 s, then 115 s on those that rang to the end) and the gap it
    // leaves: core/SOURCE.md, "Endless tails". The 200 1U presets and the configurations' own units were not
    // measured: they report the fixed figure (endless only where a program is known to hold).
    double tail_seconds() const override {
        const dp2::Shown p = engine_.panel();
        const bool edited = p.valid && (p.unit[0].edited || p.unit[1].edited);
        const bool endless = std::find(std::begin(kEndless), std::end(kEndless), target_.program) != std::end(kEndless);
        return edited || endless ? std::numeric_limits<double>::infinity() : -1.0;
    }

    // The selection is the host's: the program (a 2U preset) on both units, or a configuration with its own
    // units, in which (the 2-source ones) each unit may run a 1U preset instead. Choosing one kind sets the other to -1
    // (offered back to the host once loaded): a program, the Configuration; a configuration, the Program and
    // the 1U presets; a 1U preset, the Program (and, in a configuration whose units take none, 52 is chosen,
    // as the User's Guide selects 1-Unit Presets). -1 chosen on the Program loads the configuration it runs
    // in, with its own units; -1 on the Configuration goes back to the program last chosen. A session opens
    // on what ran (the battery RAM brings it back). A unit's parameters, bypass and bypass mode go to the OS
    // once the host has moved them. What the host has not moved is the OS's: after each load, and when a
    // session opens (the battery RAM holds its edits), the OS's own values are offered back to the host
    // (panel()), as are the panel's selection and values after it was used.
    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        // The pots and the analog model are the analog stage's, not the OS's: a move of them alone posts nothing
        // to the OS (after a configuration chosen on the panel a new target would load the host's program over it).
        engine_.set_levels(pot_gain(v[Input1], kInMin), pot_gain(v[Input2], kInMin), pot_gain(v[Output], kOutMin));
        analog_->set_on(v[AnalogOn] > 0.5f);
        // Solo is the plugin's too (Engine::set_holds): held at once, whatever loads, and nothing to the OS
        int solo = 0;
        for (int u = 0; u < 2; u++) solo |= (v[size_t(solo_param(u))] > 0.5f ? 1 : 0) << u;
        if (solo != solo_) solo_ = solo, update_holds(engine_.panel());
        auto analog_side = [](int i) { return i == Input1 || i == Input2 || i == Output || i == AnalogOn || i == SoloA || i == SoloB; };
        bool pots_only = !first_ && v.size() == host_.size();
        for (int i = 0; i < NumParams && pots_only; i++)
            pots_only = analog_side(i) || std::abs(v[size_t(i)] - host_[size_t(i)]) <= 1e-6f;
        if (pots_only) {
            for (int i : {int(Input1), int(Input2), int(Output), int(AnalogOn), int(SoloA), int(SoloB)}) host_[size_t(i)] = v[size_t(i)];
            return;
        }
        // The host adopts an offer without sending it back (adopt_through_params() is false); kit::Host
        // says what it then holds (adopted(), which closes the offer). For a host that adopts without
        // saying so, the first values to show it (an offered value arriving where the host held another)
        // stand for the whole offer: from then on the host holds the offered values, and a move back to
        // what it held before (a menu's other name) is a move.
        if (offer_open_) {
            bool seen = false;
            for (int i = 0; i < NumParams && !seen; i++) {
                const float o = offered_[size_t(i)];
                seen = !std::isnan(o) && std::abs(o - host_[size_t(i)]) > 1e-6f && std::abs(v[size_t(i)] - o) <= 1e-6f;
            }
            if (seen) {
                offer_open_ = false;
                for (int i = 0; i < NumParams; i++)
                    if (!std::isnan(offered_[size_t(i)])) host_[size_t(i)] = offered_[size_t(i)];
            }
        }
        auto moved = [&](int i) {
            return std::abs(v[size_t(i)] - host_[size_t(i)]) > 1e-6f &&
                   !(std::abs(v[size_t(i)] - offered_[size_t(i)]) <= 1e-6f);   // NaN: not offered
        };
        auto value = [&](int i, int lo, int hi) { return std::clamp(int(std::lround(v[size_t(i)])), lo, hi); };
        const int prog = value(Program, -1, 199), cfg = value(Config, -1, dp2::Engine::kConfigs - 1);
        const int16_t pre[2] = {int16_t(value(PresetA, -1, 199)), int16_t(value(PresetB, -1, 199))};
        const std::string bat = engine_.battery();
        const int16_t none[2] = {-1, -1};
        dp2::Target t = target_;
        auto program = [&](int n) { t.program = n, t.config = -1, t.preset[0] = t.preset[1] = -1; };
        auto config = [&](int c, const int16_t* p) {   // its units' 1U presets only where it takes them
            const bool units = engine_.config_two_src(bat, c);
            t.config = c, t.program = -1, t.preset[0] = units ? p[0] : -1, t.preset[1] = units ? p[1] : -1;
        };
        const dp2::Shown now = engine_.panel();
        bool fresh_selection = first_;
        if (first_) {
            // a session opens on what ran, as the host's values name it; else the Configuration, the 1U presets
            // (in 52), the program, in that order; nothing named: what runs (the cold start's configuration 50)
            const bool restored = engine_.restored() && now.valid;
            if (restored && now.loaded >= 0 && prog == now.loaded) program(prog);
            else if (restored && now.loaded < 0 && cfg == now.config) config(cfg, pre);
            else if (cfg >= 0) config(cfg, pre);
            else if (pre[0] >= 0 || pre[1] >= 0) config(dp2::Engine::kSelect1U, pre);
            else if (prog >= 0) program(prog);
            else if (now.valid && now.loaded >= 0) program(now.loaded);
            else config(now.valid ? std::clamp(now.config, 0, dp2::Engine::kConfigs - 1) : dp2::Engine::kColdConfig, none);
        } else {
            // what the host moved (a value it held still, while the offer of -1 is on its way, is no move)
            const bool mc = moved(Config) && cfg != t.config, mp = moved(Program) && prog != t.program;
            const bool mu[2] = {moved(PresetA) && pre[0] != t.preset[0], moved(PresetB) && pre[1] != t.preset[1]};
            if (mc && cfg >= 0) config(cfg, mu[0] || mu[1] ? pre : none);
            else if (mc) program(mp && prog >= 0 ? prog : last_program_);   // "the program's": back to it
            else if (mu[0] || mu[1]) {
                const int16_t p[2] = {mu[0] ? pre[0] : t.preset[0], mu[1] ? pre[1] : t.preset[1]};
                config(t.config >= 0 && engine_.config_two_src(bat, t.config) ? t.config : dp2::Engine::kSelect1U, p);
            } else if (mp && prog >= 0) program(prog);
            else if (mp)   // "the configuration's": the one the program runs in, with its own units
                config(now.valid ? std::clamp(now.config, 0, dp2::Engine::kConfigs - 1) : dp2::Engine::kColdConfig, none);
            fresh_selection = mc || mp || mu[0] || mu[1];
        }
        for (int u = 0; u < 2; u++) {
            // a new selection for this unit brings its own values
            const bool fresh = !first_ && (t.program != target_.program || t.config != target_.config || t.preset[u] != target_.preset[u]);
            for (int s = 0; s < kSlots; s++) {
                const int i = slot_param(u, s);
                if (fresh) target_.set[u][s] = 0;
                else if (!first_ && moved(i)) target_.set[u][s] = 1;
                target_.value[u][s] = v[size_t(i)];
            }
            if (!first_ && moved(bypass_param(u))) bypass_set_[u] = true;   // the bypass outlasts a load
            target_.bypass[u] = int8_t(bypass_set_[u] ? (v[size_t(bypass_param(u))] > 0.5f ? 1 : 0) : -1);
            if (!first_ && moved(mode_param(u))) mode_set_[u] = true;       // so does the mode (the configuration's)
            target_.kill[u] = int8_t(mode_set_[u] ? (v[size_t(mode_param(u))] > 0.5f ? 1 : 0) : -1);
        }
        // the configuration's routing entries go to the OS once the host has moved them; a new selection brings its own
        for (int k = 0; k < 3; k++) {
            const int i = RouteIn + k;
            if (!first_ && fresh_selection) route_set_[k] = false;
            else if (!first_ && moved(i)) route_set_[k] = true;
            target_.route[k] = int8_t(route_set_[k] ? value(i, 0, dp2::Engine::kRoute[k].top) : -1);
        }
        if (fresh_selection) {
            target_.adopt++;   // offer the OS's values once it is loaded
            want_load_ = true;
        }
        target_.program = t.program, target_.config = t.config;
        target_.preset[0] = t.preset[0], target_.preset[1] = t.preset[1];
        if (t.program >= 0) last_program_ = t.program;
        first_ = false;
        host_ = v;
        engine_.set_target(target_);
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

    // The host has written an offer into its parameters (kit::Host::adopt) and will not send it back:
    // `values` is all it holds now, so a move from them is the host's own, a move back to what it held
    // before the offer included (a Mix set on the panel, then back to its old value on the host). Without
    // this the comparison is with values from before the offer, where such a move is no move.
    void adopted(const std::vector<float>& values) override {
        if (values.size() != host_.size()) return;
        host_ = values;
        offer_open_ = false;
        std::fill(offered_.begin(), offered_.end(), std::nanf(""));
    }

    // Each slot's row is named from the catalog (catalog.h) by the unit's algorithm, and shows the value
    // as the OS's own page code draws it ("2.15 sec", "-75dB", "Out-of-Phase") on the newest copy of the
    // battery RAM. Until the host's selection is loaded, both come from its record (the 2U preset's, the
    // configuration's units, a unit's 1U preset), so a change shows its names and values at once. A slot whose
    // entry is a list (the catalog tells which) gets its names (Readouts::choices), each at the slot's value
    // for it, drawn the same way, so the readout is always one of them. The 2-Unit Preset (Program) is a list
    // of the 200 names the unit holds after -1, "the configuration's"; the Configuration of the 200 after -1,
    // "the program's"; each unit's 1-Unit Preset of the 200 after -1, "the configuration's". Each reads its
    // -1 entry while the other kind runs. GainChange (in the compressors, expanders and gates of seven
    // algorithms) is a live meter: a readout with no control (Readouts::Choice::meter), the OS's own text
    // for it ("-12dB"), drawn by the page drawer with the unit's ESP's GPR $BF as the OS reads it for the meter
    // (pagereader.h, set_meter()). Rows with a readout of "" leave the editor (Info::hide_unused): the slots
    // past the algorithm's entries; the 1-Unit Presets unless the configuration's units take them (2-source);
    // and unit B's bypass and preset rows while one 2U algorithm runs on both units (A's rows then bypass the
    // pair), so unit B's page leaves. The 2-Unit Preset, the Configuration, unit A's rows and the pots
    // always have one.
    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        o.label.assign(NumParams, "");
        auto db = [](float x, float lo) {
            if (x <= lo + 1e-3f) return std::string("off");
            char b[24];
            std::snprintf(b, sizeof b, "%+.1f dB", double(x));
            return std::string(b);
        };
        auto num2 = [](int n) {
            char b[8];
            std::snprintf(b, sizeof b, "%02d", n);
            return std::string(b);
        };
        const dp2::Target& T = target_;
        // the rows every setting has: never hidden
        o.param[Program] = T.program >= 0 ? num2(T.program) : std::string(" ");
        o.param[Config] = T.config >= 0 ? num2(T.config) : std::string(" ");
        for (int u = 0; u < 2; u++) o.param[size_t(bypass_param(u))] = o.param[size_t(mode_param(u))] = o.param[size_t(solo_param(u))] = " ";
        o.param[Input1] = db(host_[Input1], kInMin);
        o.param[Input2] = db(host_[Input2], kInMin);
        o.param[Output] = db(host_[Output], kOutMin);
        o.param[AnalogOn] = " ";
        const dp2::Shown p = engine_.panel();
        if (!p.valid) return o;
        o.panel = trim(p.lcd, 16) + "|" + trim(p.lcd + 16, 16);
        if (p.stopped) {
            o.status = "the OS stopped";
            return o;
        }
        using E = dp2::Engine;
        lists();
        const bool units = T.config >= 0 && drawn_.units_take[size_t(T.config)];   // its units take 1U presets
        const bool config_failed = p.gave_up && p.failed_kind == E::LoadConfig && p.failed == T.config;
        const bool program_failed = p.gave_up && p.failed_kind == E::LoadProgram && p.failed == T.program;
        bool unit_failed[2], unit_runs[2];
        for (int u = 0; u < 2; u++) {
            unit_failed[u] = p.gave_up && p.failed_kind == E::LoadUnitA + u && p.failed == T.preset[u];
            unit_runs[u] = T.preset[u] >= 0 ? p.two_src && p.unit[u].list == 0 && p.unit[u].number == T.preset[u] : p.unit[u].list != 0;
        }
        const bool config_runs = T.config >= 0 && p.config == T.config && p.unit[0].list != 1 && p.unit[1].list != 1;
        const bool runs = T.config >= 0 ? config_runs && (!units || (unit_runs[0] && unit_runs[1]))
                          : T.program >= 0 ? p.loaded == T.program : true;
        if (want_load_ && (runs || config_failed || program_failed || unit_failed[0] || unit_failed[1])) want_load_ = false;
        // what is on its way, drawn from its record: the 2U preset, a configuration's own units, a unit's 1U preset
        Pending pend;
        if (want_load_) {
            if (T.config < 0 && T.program >= 0 && p.loaded != T.program) pend.program = T.program;
            for (int u = 0; u < 2 && T.config >= 0 && !config_failed; u++) {
                if (units && T.preset[u] >= 0 && !unit_runs[u] && !unit_failed[u]) pend.preset[u] = T.preset[u];
                else if (T.preset[u] < 0 && (!config_runs || !unit_runs[u])) pend.config_unit[u] = T.config;
            }
        }
        route_names(p);
        draw(pend);
        const bool pending = pend.program >= 0 || pend.preset[0] >= 0 || pend.preset[1] >= 0 || pend.config_unit[0] >= 0 ||
                             pend.config_unit[1] >= 0;
        o.choices = drawn_.choices;
        // the slots' times (choices()) stand for the unit only once what is on its way has loaded: until then the
        // synced values wait
        o.sync_unit.assign(NumParams, 0.0);
        if (pending || p.loading)
            for (int u = 0; u < 2; u++)
                for (int s = 0; s < kSlots; s++) o.sync_unit[size_t(slot_param(u, s))] = std::nan("");
        auto entry = [](const std::vector<std::string>& l, int v) { return v + 1 >= 0 && v + 1 < int(l.size()) ? l[size_t(v + 1)] : std::string(" "); };
        o.param[Program] = entry(drawn_.program_list, T.program);
        o.param[Config] = entry(drawn_.config_list, T.config);
        for (int u = 0; u < 2; u++) {
            const dp2::UnitShown& U = p.unit[u];
            for (int s = 0; s < kSlots; s++) {
                o.param[size_t(slot_param(u, s))] = drawn_.text[u][s];
                o.label[size_t(slot_param(u, s))] = drawn_.label[u][s];
            }
            o.param[size_t(bypass_param(u))] = !U.bypass ? " " : U.kill ? "silent" : "dry";
            o.param[size_t(preset_param(u))] = units ? entry(drawn_.preset_list, T.preset[u]) : std::string();
        }
        if (drawn_.joined)
            o.param[size_t(bypass_param(1))] = o.param[size_t(mode_param(1))] = o.param[size_t(preset_param(1))] =
                o.param[size_t(solo_param(1))] = "";
        // the strip (Info::units): the configuration's routing entries as its page prints them, where it has them
        // and the value is one to choose (not "Not Available": one 2U algorithm on both units); the routing drawn;
        // on each card whose unit takes no 1U preset here, the algorithm it runs (or that B runs with A)
        update_holds(p);
        for (int k = 0; k < 3; k++) {
            const auto& nm = route_names_[size_t(k)];
            const int x = p.route[k];
            if (!drawn_.joined && x >= 0 && x <= dp2::Engine::kRoute[k].top && x < int(nm.size())) o.param[size_t(RouteIn + k)] = nm[size_t(x)];
        }
        o.routing = dp2::Engine::route_line(p.routing);
        o.unit_notes.assign(2, "");
        for (int u = 0; u < 2; u++) {
            if (!o.param[size_t(preset_param(u))].empty()) continue;
            const dp2::CatalogAlgorithm* A = catalog_.algorithm(p.unit[u].alg);
            o.unit_notes[size_t(u)] = u == 1 && drawn_.joined ? std::string("runs with Unit A") : A ? A->name : std::string();
        }
        if (!pending) meters(p, o);
        if (p.loading || pending) {
            const int n = p.loading_number;
            if (p.load_kind == E::LoadConfig) o.status = "loading configuration " + num2(n) + "...";
            else if (p.load_kind == E::LoadUnitA || p.load_kind == E::LoadUnitB)
                o.status = "loading 1-Unit Preset " + num2(n) + " on unit " + (p.load_kind == E::LoadUnitB ? "B" : "A") + "...";
            else if (p.load_kind == E::LoadProgram) o.status = "loading 2-Unit Preset " + num2(n) + "...";
            else if (T.config >= 0) o.status = "loading configuration " + num2(T.config) + "...";
            else o.status = "loading 2-Unit Preset " + num2(T.program) + "...";
        } else if (p.setting)
            o.status = "setting parameters on the unit...";
        else if (p.gave_up) {
            const std::string why = " (its MIDI settings, on the SYS/MIDI pages, may have changed)";
            const int n = p.failed;
            if (p.failed_kind == E::LoadConfig) o.status = "the unit did not take configuration " + num2(n) + why;
            else if (p.failed_kind == E::LoadUnitA || p.failed_kind == E::LoadUnitB)
                o.status = "the unit did not take 1-Unit Preset " + num2(n) + " on unit " +
                           (p.failed_kind == E::LoadUnitB ? "B" : "A") + why;
            else o.status = "the unit did not take 2-Unit Preset " + num2(n) + why;
        } else if (p.sysex_off)
            o.status = "the unit's SysEx is off (SYS/MIDI pages): parameter changes cannot reach it";
        else if (p.refused >= 0)
            o.status = std::string("the unit did not take the value for ") + (p.refused / 100 ? "B" : "A") + " " +
                       drawn_.label[p.refused / 100][p.refused % 100];
        return o;
    }

    // The 200 2U presets as the unit holds them: 0-49 and 100-149 in the battery RAM (factory copies after a
    // cold start, until rewritten on the panel), 50-99 and 150-199 in ROM, each under its type (type_of). Each
    // sets the 2-Unit Preset alone (a configuration running goes to -1 as when the host chooses one).
    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        const std::string bat = engine_.battery();
        const auto names = engine_.program_names(bat);
        for (int n = 0; n < int(names.size()); n++) {
            char b[40];
            std::snprintf(b, sizeof b, "%02d %s", n, names[size_t(n)].c_str());
            out.push_back({b, {float(n)}, -1, type_of(bat, true, n)});
        }
        return out;
    }
    // A 2U (two_unit) or 1U preset's menu heading, from the algorithm (byte 0) of each unit's value block in its
    // record (Engine::program_block, preset_block); "" where there is none.
    std::string type_of(const std::string& bat, bool two_unit, int n) const {
        Fx f[2];
        uint8_t b[dp2::Engine::kBlock];
        int units = 0;
        if (two_unit)
            for (int u = 0; u < 2; u++) {
                if (!engine_.program_block(bat, n, u, b)) return "";
                f[units++] = alg_fx(b[0]);
            }
        else if (engine_.preset_block(bat, n, b))
            f[units++] = alg_fx(b[0]);
        return ensoniq::preset_heading(f, units);
    }

    // The battery RAM: user presets, configurations, the MIDI settings, the last selection and its edits.
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override { engine_.panel_key(id, down); }
    kit::PanelState panel() const override {
        kit::PanelState s;
        const dp2::Shown p = engine_.panel();
        if (!p.valid) return s;
        update_holds(p);
        s.valid = !p.stopped;
        const bool blink_on =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() %
                500 < 250;
        const uint32_t lit = (p.led_on & ~p.led_blink) | (blink_on ? p.led_blink : 0u);
        s.leds.assign(kLeds, 0);
        for (int i = 0; i < kOsLeds; i++) s.leds[size_t(i)] = (lit >> i & 1) ? 255 : 0;
        // the inputs' signal and peak LEDs: each input converter's peak since the last look, against the
        // thresholds below its full scale (dp2_panel.hpp)
        for (int k = 0; k < 2; k++) {
            const float pk = engine_.take_input_peak(k);
            const float lvl = pk > 0.0f ? 20.0f * std::log10(pk) : -200.0f;
            s.leds[size_t(LedSignal1 + 2 * k)] = lvl >= kSignalDb ? 255 : 0;
            s.leds[size_t(LedPeak1 + 2 * k)] = lvl >= kPeakDb ? 255 : 0;
        }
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
        if (p.adopt_serial) {
            const float nan = std::nanf("");
            s.adopt.assign(NumParams, nan);
            // The selection: the panel's (the 2U preset, or the configuration and each unit's 1U preset); after
            // a load, the target's where the host holds another (the other kind sent to -1, 52 for a 1U preset).
            // After a load or when a session opens: what the host has set since stays the host's, and what
            // it holds already (its value gives the unit's) is left alone, so nothing moves for nothing.
            // After the panel: all of it (the host's values may be older than set_params() has seen).
            const struct { int param, panel, target; } sel[] = {
                {Program, p.adopt_program, target_.program},
                {Config, p.adopt_config, target_.config},
                {PresetA, p.adopt_preset[0], target_.preset[0]},
                {PresetB, p.adopt_preset[1], target_.preset[1]}};
            for (const auto& e : sel) {
                if (p.adopt_panel && e.panel >= -1) s.adopt[size_t(e.param)] = float(e.panel);
                else if (!p.adopt_panel && std::abs(host_[size_t(e.param)] - float(e.target)) > 0.5f)
                    s.adopt[size_t(e.param)] = float(e.target);
            }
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
            for (int k = 0; k < 3; k++) {   // the configuration's routing, where it has the entry and the value is one to choose
                const int i = RouteIn + k, x = p.route[k];
                if (x < 0 || x > dp2::Engine::kRoute[k].top) continue;
                if (p.adopt_panel || (!route_set_[k] && std::lround(host_[size_t(i)]) != x)) s.adopt[size_t(i)] = float(x);
            }
            s.adopt_serial = p.adopt_serial;
            if (p.adopt_serial != seen_serial_) {   // a new offer: note it; after the panel, its values stand
                seen_serial_ = p.adopt_serial;
                offer_open_ = true;
                for (int i = 0; i < NumParams; i++) offered_[size_t(i)] = i < int(s.adopt.size()) ? s.adopt[size_t(i)] : nan;
                if (p.adopt_panel) {
                    // what the panel selected is the target now: the host taking the offer moves nothing
                    target_.program = p.adopt_program, target_.config = p.adopt_config;
                    for (int u = 0; u < 2; u++) target_.preset[u] = int16_t(std::max(-1, p.adopt_preset[u]));
                    if (target_.program >= 0) last_program_ = target_.program;
                    want_load_ = false;
                }
                if (p.adopt_panel) route_set_[0] = route_set_[1] = route_set_[2] = false;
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
    // What is on its way to the unit, drawn from its record until the OS has it: the program (a 2U preset),
    // or per unit a 1U preset or the configuration's own unit.
    struct Pending {
        int program = -1;
        int preset[2] = {-1, -1};
        int config_unit[2] = {-1, -1};   // the configuration whose own unit it is
        bool operator==(const Pending& o) const {
            return program == o.program && preset[0] == o.preset[0] && preset[1] == o.preset[1] &&
                   config_unit[0] == o.config_unit[0] && config_unit[1] == o.config_unit[1];
        }
    };

    // The selection lists as the unit holds them, and which configurations' units take 1U presets: read again
    // from each new battery RAM copy.
    void lists() const {
        const uint32_t serial = engine_.battery_serial();
        if (drawn_.lists_serial == serial && !drawn_.program_list.empty()) return;
        drawn_.lists_serial = serial;
        const std::string bat = engine_.battery();
        auto listing = [](const char* none, const std::vector<std::string>& pn) {
            std::vector<std::string> n{none};
            for (size_t k = 0; k < pn.size(); k++) {
                char b[40];
                std::snprintf(b, sizeof b, "%02d %s", int(k), pn[k].c_str());
                n.push_back(b);
            }
            return n;
        };
        drawn_.program_list = listing("the configuration's", engine_.program_names(bat));
        drawn_.config_list = listing("the program's", engine_.config_names(bat));
        drawn_.preset_list = listing("the configuration's", engine_.preset_names(bat));
        drawn_.program_type.assign(1, "");   // the 2U and 1U presets' headings, none for -1's entry
        drawn_.preset_type.assign(1, "");
        for (int n = 0; n < 200; n++) {
            drawn_.program_type.push_back(type_of(bat, true, n));
            drawn_.preset_type.push_back(type_of(bat, false, n));
        }
        drawn_.units_take.assign(size_t(dp2::Engine::kConfigs), false);
        for (int c = 0; c < dp2::Engine::kConfigs; c++) drawn_.units_take[size_t(c)] = engine_.config_two_src(bat, c);
    }

    // The configuration's routing entries' names (Engine::kRoute), each value to choose drawn by the configuration's
    // page as the unit's display would: read once per kind of configuration, the first time one of that kind runs,
    // from a battery RAM copy holding one of that kind ($5AF7, Engine::two_src()). A copy made before the load would
    // read the other kind's entry under the same number (Input Select's names for Output Select's), so until the
    // copy catches up the names wait.
    void route_names(const dp2::Shown& p) const {
        bool need = false;
        for (int k = 0; k < 3; k++) need |= p.route[k] >= 0 && route_names_[size_t(k)].empty();
        if (!need) return;
        const std::string bat = engine_.battery();
        const bool copy_two_src = uint8_t(bat[0x5AF7 - 0x4000]) == 1;   // $4000-$5FFF: the copy's first 8 KB
        dp2::PageReader& r = *reader_;
        for (int k = 0; k < 3; k++) {
            if (p.route[k] < 0 || !route_names_[size_t(k)].empty() || dp2::Engine::kRoute[k].two_src != copy_two_src) continue;
            std::vector<std::string> nm;
            for (int x = 0; x <= dp2::Engine::kRoute[k].top; x++) {
                r.load(reinterpret_cast<const uint8_t*>(bat.data()));
                dp2::PageReader::Field f;
                if (!r.use_value(2, dp2::Engine::kRoute[k].entry, x) || !r.field(2, dp2::Engine::kRoute[k].entry, &f) || !f.value[0]) break;
                nm.push_back(f.value);
            }
            if (int(nm.size()) == dp2::Engine::kRoute[k].top + 1) route_names_[size_t(k)] = std::move(nm);
        }
    }
    // Solo (the plugin's, not the unit's): what each unit is held at (Engine::set_holds, Machine::hold_levels), worked
    // out from the routing (kit::routing::solo_plan): the unit a soloed one is heard through passes its input on, as
    // the OS's bypass leaves it; one beside it is silent, as its kill. Again whenever the routing or Solo changes.
    void update_holds(const dp2::Shown& p) const {
        const std::string line = p.valid ? dp2::Engine::route_line(p.routing) : std::string();
        if (line == holds_line_ && solo_ == holds_solo_) return;
        holds_line_ = line, holds_solo_ = solo_;
        std::string soloed;
        for (int u = 0; u < 2; u++)
            if (solo_ >> u & 1) soloed += char('A' + u);
        uint8_t h[2] = {};
        if (!soloed.empty())
            for (auto& [tag, how] : kit::routing::solo_plan(kit::routing::parse(line), soloed))
                if (tag == 'A' || tag == 'B') h[tag - 'A'] = uint8_t(how);
        engine_.set_holds(h);
    }

    // The meters' readouts (GainChange): each drawn by its page as the unit's display would, with the
    // reading of the unit's ESP the OS takes for it (Shown::meter).
    void meters(const dp2::Shown& p, kit::Readouts& o) const {
        bool any = false;
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < kSlots; s++) any |= drawn_.meter[u][s];
        if (!any) return;
        const std::string bat = engine_.battery();
        dp2::PageReader& r = *reader_;
        r.load(reinterpret_cast<const uint8_t*>(bat.data()));
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < kSlots; s++) {
                if (!drawn_.meter[u][s]) continue;
                r.set_meter(r.meter_index(r.record(u, s + 1), p.meter[u]));
                dp2::PageReader::Field f;
                std::string t = r.field(u, s + 1, &f) ? std::string(f.value) : std::string();
                t = t.substr(0, t.find(' '));   // line 1's dB text; the value runs on into line 2's bar
                o.param[size_t(slot_param(u, s))] = t.empty() ? std::string(" ") : t;
            }
        r.set_meter(-1);
    }

    // The slots' labels and value text, drawn again when the battery RAM copy or what is pending changes:
    // from the units as the copy has them, or from the record of what is on its way. A slot past the
    // algorithm's entries is "" (hidden); a meter (GainChange) gets its label, its text from meters().
    void draw(const Pending& pend) const {
        const uint32_t serial = engine_.battery_serial();
        if (drawn_.serial == serial && drawn_.pend == pend) return;
        drawn_.serial = serial, drawn_.pend = pend;
        const std::string bat = engine_.battery();
        dp2::PageReader& r = *reader_;
        uint8_t block[2][dp2::Engine::kBlock];
        bool have[2] = {false, false};
        for (int u = 0; u < 2; u++)
            have[u] = pend.program >= 0          ? engine_.program_block(bat, pend.program, u, block[u])
                      : pend.preset[u] >= 0      ? engine_.preset_block(bat, pend.preset[u], block[u])
                      : pend.config_unit[u] >= 0 ? engine_.config_block(bat, pend.config_unit[u], u, block[u])
                                                 : false;
        // the battery copy as the page drawer is to see it: what is pending, its value blocks in its units
        auto prepare = [&] {
            r.load(reinterpret_cast<const uint8_t*>(bat.data()));
            for (int u = 0; u < 2; u++)
                if (have[u]) r.use_block(u, block[u]);
        };
        prepare();
        const dp2::CatalogAlgorithm* alg[2] = {nullptr, nullptr};
        int last[2] = {0, 0};
        for (int u = 0; u < 2; u++) {
            const dp2::PageReader::Unit un = r.unit(u);
            const dp2::CatalogAlgorithm* A = un.ok ? catalog_.algorithm(un.algorithm) : nullptr;
            alg[u] = A, last[u] = un.last;
            for (int s = 0; s < kSlots; s++) {
                const int e = s + 1;
                std::string& text = drawn_.text[u][s];
                drawn_.label[u][s] = A && e <= A->used ? A->entry[size_t(e)].label : std::string();
                drawn_.meter[u][s] = false;
                text.clear();
                if (!A || e > A->used || e > un.last) continue;
                dp2::PageReader::Field f;
                if (A->entry[size_t(e)].kind == dp2::CatalogEntry::Meter) drawn_.meter[u][s] = true, text = " ";   // meters()
                else if (r.field(u, e, &f) && f.value[0]) text = f.value;
                else text = " ";   // drawn as nothing: in use, nothing to show
            }
        }
        // one 2U algorithm on both units: unit B has no entries of its own (its algorithm's list is empty;
        // "dry" has Mix and Volume)
        drawn_.joined = alg[0] && alg[0]->used > 0 && (!alg[1] || alg[1]->used == 0);
        // The lists (the entries the catalog found whose values are names): each drawn as its page draws
        // every value now, as a name can depend on more than the algorithm (3.6 sec DDL 2U's DelaySet
        // names the controllers as the system pages assign them). A new pointer only when they change.
        // The times (Catalog::times): each value a slot takes, as its plain value (Engine::want_raw), and what it lasts
        std::vector<std::vector<float>> sync_v(static_cast<size_t>(NumParams)), sync_t(static_cast<size_t>(NumParams));
        for (int u = 0; u < 2; u++)
            for (int s = 0; alg[u] && s < kSlots && s + 1 <= alg[u]->used && s + 1 <= last[u]; s++) {
                const dp2::CatalogEntry& c = alg[u]->entry[size_t(s + 1)];
                if (!c.timed) continue;
                const double real = c.step > 0 ? kDisplayMs : 1.0;   // what the display's ms lasts
                auto &v = sync_v[size_t(slot_param(u, s))], &t = sync_t[size_t(slot_param(u, s))];
                for (int x = c.min; x <= c.max; x++)
                    v.push_back(float(x - c.min) / float(c.max - c.min)), t.push_back(float(alg[u]->time(s + 1, x) * real));
            }
        std::vector<std::vector<std::string>> names(static_cast<size_t>(NumParams));
        bool fresh = true;
        for (int u = 0; u < 2; u++)
            for (int s = 0; alg[u] && s < kSlots && s + 1 <= alg[u]->used && s + 1 <= last[u]; s++) {
                const dp2::CatalogEntry& c = alg[u]->entry[size_t(s + 1)];
                if (c.names.empty() || c.max <= c.min) continue;
                if (!fresh) prepare();   // the value the last list left is the program's again
                fresh = false;
                auto& n = names[size_t(slot_param(u, s))];
                for (int32_t v = c.min; v <= c.max; v++) {
                    dp2::PageReader::Field f;
                    n.push_back(r.use_value(u, s + 1, v) && r.field(u, s + 1, &f) ? f.value : "");
                }
            }
        // the selection lists, as lists() read them: each after what -1 stands for
        names[size_t(Program)] = drawn_.program_list;
        names[size_t(Config)] = drawn_.config_list;
        for (int u = 0; u < 2; u++) names[size_t(preset_param(u))] = drawn_.preset_list;
        for (int k = 0; k < 3; k++) names[size_t(RouteIn + k)] = route_names_[size_t(k)];
        bool meter[NumParams] = {};
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < kSlots; s++) meter[slot_param(u, s)] = drawn_.meter[u][s];
        // the menus' headings: the configurations in the unit's four banks of 50 (Engine::record), the 2U and
        // 1U presets by type
        std::vector<kit::Columns> cols(names.size());
        for (int i : {int(Program), int(Config), int(PresetA), int(PresetB)}) {
            if (names[size_t(i)].empty()) continue;
            if (i == Program) cols[size_t(i)] = drawn_.program_type;
            else if (i == Config)
                for (size_t k = 0; k < names[size_t(i)].size(); k++) cols[size_t(i)].push_back(bank_heading(std::max(0, int(k) - 1)));
            else cols[size_t(i)] = drawn_.preset_type;
        }
        bool same = drawn_.choices != nullptr;
        for (size_t i = 0; same && i < names.size(); i++)
            same = (*drawn_.choices)[i].names == names[i] && (*drawn_.choices)[i].meter == meter[i] && (*drawn_.choices)[i].columns == cols[i] &&
                   (*drawn_.choices)[i].sync_times == sync_t[i] && (*drawn_.choices)[i].sync_values == sync_v[i];
        if (same) return;
        auto ch = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        for (size_t i = 0; i < names.size(); i++) {
            (*ch)[i].meter = meter[i];   // the readout alone, no control
            (*ch)[i].sync_values = std::move(sync_v[i]), (*ch)[i].sync_times = std::move(sync_t[i]);
            if (names[i].empty()) continue;
            if (i == size_t(Program) || i == size_t(Config) || i == size_t(PresetA) || i == size_t(PresetB)) {   // Ints: name k is value min + k
                (*ch)[i].columns = std::move(cols[i]);   // what -1 stands for under none, then the headings above
                (*ch)[i].names = std::move(names[i]);
                continue;
            }
            if (i >= size_t(RouteIn) && i <= size_t(RouteOut)) {   // Ints from 0, the values to choose (route_names)
                (*ch)[i].names = std::move(names[i]);
                continue;
            }
            // name k is the OS's value min + k: the slot's plain value for it, as Engine::want_raw maps it
            kit::Readouts::Choice& x = (*ch)[i];
            for (size_t k = 0; k < names[i].size(); k++) x.values.push_back(float(k) / float(names[i].size() - 1));
            x.names = std::move(names[i]);
        }
        drawn_.choices = ch;
    }

    dp2::Engine engine_;
    std::unique_ptr<dp4::AnalogModel> analog_;   // the DP/4+ analog board around the converters (boot())
    std::vector<uint8_t> u28_, u27_;          // the ROMs the page reader runs
    std::unique_ptr<dp2::PageReader> reader_;
    dp2::Catalog catalog_;
    struct Drawn {
        uint32_t serial = ~0u;
        Pending pend{-2, {-2, -2}, {-2, -2}};   // none drawn yet
        std::string text[2][kSlots], label[2][kSlots];
        bool meter[2][kSlots] = {};            // a meter: its text comes from meters()
        uint32_t lists_serial = ~0u;           // lists():
        std::vector<std::string> program_list, config_list, preset_list;   // the names from -1
        kit::Columns program_type, preset_type;   // the 2U and 1U presets' menu headings (type_of), from -1
        std::vector<bool> units_take;          // per configuration: its units take 1U presets
        bool joined = false;                   // a 2U algorithm on both units: unit B's rows are A's
        std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices;
    };
    mutable Drawn drawn_;
    mutable bool want_load_ = false;           // the host has asked for a selection the OS has not loaded yet
    mutable int last_program_ = 2;             // the 2U preset -1 on the Configuration goes back to
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // control thread
    bool first_ = true;
    mutable dp2::Target target_;               // what the host asks for (panel() clears what the panel took over)
    mutable bool bypass_set_[2] = {false, false};
    mutable bool mode_set_[2] = {false, false};
    mutable bool route_set_[3] = {false, false, false};   // the host has moved the routing entry since the selection
    mutable std::vector<std::string> route_names_[3];        // route_names()
    int solo_ = 0;                                           // per unit (bit u): Solo on
    mutable std::string holds_line_ = "-";                   // update_holds(): what the holds were worked out from
    mutable int holds_solo_ = 0;
    std::vector<float> host_;                  // the values set_params() last had
    mutable std::vector<float> offered_;       // the last offer, NaN where none
    mutable bool offer_open_ = false;          // set_params() has not yet shown the host adopting it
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
    // named as the User's Guide names them: 2-Unit Presets, Configurations, 1-Unit Presets
    i.params[Program] = {"program", "2-Unit Preset", K::Int, -1, 199, 2, {}, ""};
    i.params[Program].listed = true;   // the 200 names the unit holds after -1 (readouts()): no row while there are none
    i.params[Config] = {"config", "Configuration", K::Int, -1, dp2::Engine::kConfigs - 1, -1, {}, ""};
    i.params[Config].listed = true;    // the 200 names the unit holds after -1
    for (int u = 0; u < 2; u++) {
        const std::string U(1, char('A' + u)), id(1, char('a' + u)), box = U + ": Unit " + U;   // on page "Unit A"
        K& b = i.params[size_t(bypass_param(u))];
        b = {id + "Bypass", U + " Bypass", K::Bool, 0, 1, 0, {}, ""};   // on the unit's card in the strip (Info::units)
        b.help = "Unit " + U + "'s key on the panel, pressed with the unit selected: the unit bypassed, or back. "
                               "What bypassing does is the Bypass mode: its input passes dry (b), or nothing passes (k). "
                               "A program load leaves it as it is. While one 2U algorithm runs on both units, unit A's "
                               "Bypass bypasses the pair (either key does on the unit) and unit B's rows are hidden.";
        K& pr = i.params[size_t(preset_param(u))];
        pr = {"preset" + U, "1-Unit Preset " + U, K::Int, -1, 199, -1, {}, ""};
        pr.listed = true;   // the 200 names the unit holds, after -1 (readouts()); on the unit's card
        K& md = i.params[size_t(mode_param(u))];
        md = {id + "Mode", U + " Bypass mode", K::Choice, 0, 1, 0, {"bypass (dry)", "kill (silent)"}, ""};
        md.group = box, md.short_name = "Bypass mode", md.group_pos = 1;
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
            p.group = box, p.short_name = what, p.group_pos = s + 2;
            kit::tempo_sync_listed(p);   // where the algorithm makes it a time (draw(), kDisplayMs)
            p.help = (s == 0 ? std::string("The unit's own mix of effect and input")
                      : s == 1 ? std::string("The unit's output volume")
                               : "A parameter of the algorithm on unit " + U + ", in its edit pages' order, named as its page names it") +
                     ", across the range the OS allows. The value is as the unit's display shows it. Set through the OS as a "
                     "SysEx parameter change; a new program brings its own values." +
                     (s >= 2 ? " Hidden when the algorithm has fewer parameters. A menu when its values are names "
                               "(Left/Right LFO: Out-of-Phase, In-Phase). GainChange (in the compressors, expanders "
                               "and gates of seven algorithms) is a live meter, read-only on the unit too: shown as "
                               "the unit's display shows it on its page (\"-12dB\"), with no control. A time (a delay, "
                               "predelay, tap, reflection, decay, attack or release) can follow the host's tempo: Sync "
                               "takes the value whose time comes nearest the note; a load sets its own and turns the "
                               "sync off, as does another algorithm in the unit. The display's ms on a delay, tap, "
                               "predelay or reflection lasts 0.994 ms (35.5 samples at the unit's 35.72 kHz), so a "
                               "quarter note at 120 BPM reads 503 ms and lasts 499.9; the curved times (decays, "
                               "attacks, releases) are taken as the display prints them. The Dual Delay's times sync "
                               "in whole ms, the hundredths left as they are."
                             : "");
        }
    }
    std::vector<std::string> soft;
    for (int u = 0; u < 2; u++)
        for (int s = 0; s < kSlots; s++) soft.push_back(i.params[size_t(slot_param(u, s))].id);
    for (auto& p : i.params)
        if (std::find(soft.begin(), soft.end(), p.id) != soft.end()) p.soft = true;   // kit::soft(), for 46 ids
    i.params[Input1] = {"input1", "Input 1", K::Float, kInMin, kInMax, 0, {}, "dB"};
    i.params[Input2] = {"input2", "Input 2", K::Float, kInMin, kInMax, 0, {}, "dB"};
    i.params[Output] = {"output", "Outputs", K::Float, kOutMin, kOutMax, 0, {}, "dB"};
    i.params[AnalogOn] = {"analog", "Analog model", K::Bool, 0, 1, 1, {}, ""};
    // the configuration's routing entries, named as its page names them (readouts(): which of them it has)
    i.params[RouteIn] = {"routeIn", "AB input select", K::Int, 0, 1, 0, {}, ""};
    i.params[RouteAB] = {"routeAB", "AB unit routing", K::Int, 0, 3, 0, {}, ""};
    i.params[RouteOut] = {"routeOut", "AB output select", K::Int, 0, 1, 1, {}, ""};
    for (int r : {int(RouteIn), int(RouteAB), int(RouteOut)}) i.params[size_t(r)].listed = true;   // by the OS's names
    for (int u = 0; u < 2; u++) {
        const std::string U(1, char('A' + u));
        i.params[size_t(solo_param(u))] = {"solo" + U, "Solo " + U, K::Bool, 0, 1, 0, {}, ""};
    }
    // "Presets" over every page is the strip (Info::units): the 2-Unit Preset and the Configuration, a card per
    // unit (its 1-Unit Preset where the configuration takes them, else what it runs; its Bypass and Solo), the
    // routing drawn, the configuration's routing entries and the kit's Mix
    kit::group(i.params, "Presets",
               {{"program", "2-Unit Preset"}, {"config", "Configuration"}, {"presetA", "Unit A"}, {"presetB", "Unit B"},
                {"routeIn", "Input select"}, {"routeAB", "Unit routing"}, {"routeOut", "Output select"}});
    kit::group(i.params, "I: In / Out",
               {{"input1", "Input 1"}, {"input2", "Input 2"}, {"output", "Outputs"}, {"analog", "Analog model"}});
    // A page per unit, its box as wide as two so its rows (up to 26) read in order down two columns (each page
    // must fit 900 pt: the strip over it leaves no room for the pots too). A unit whose box has no rows (B under
    // a 2U algorithm) leaves the bar. A page "I/O": the pots and the analog model.
    i.groups = {"Presets", "A: Unit A", "B: Unit B", "I: In / Out"};
    i.pages = {{"Unit A", "A: "}, {"Unit B", "B: "}, {"I/O", "I: "}};
    i.wide_groups = {"A: Unit A", "B: Unit B", "I: In / Out"};   // the I/O page as wide as the others, for the strip
    {
        using Un = kit::Info::Units;
        i.units.group = "Presets";
        i.units.first_line = {"program", "config"};
        i.units.per_row = 2;
        for (int u = 0; u < 2; u++) {
            const std::string U(1, char('A' + u)), id(1, char('a' + u));
            i.units.units.push_back(Un::Unit{"Unit " + U, U, "preset" + U, id + "Bypass", "solo" + U, u});
        }
    }
    // The kit's Mix, one wet/dry for the whole machine, beside each unit's own Mix entry: the two units run in
    // series or in parallel, so no one unit's Mix takes the sound from dry to wet. It defaults to 100 % wet;
    // its dry is delayed by the latency told.
    i.mix_group = "Presets";
    kit::describe(i.params, {
        {"program",
         "The 2-Unit Preset, 0-199, loaded by the unit's own OS as a MIDI program change on channel 1 loads it (CC 32 "
         "picks the bank: 100-199 are bank 2, shown on the unit's digits with a dot, 50.). It runs in the 1-source "
         "configuration last loaded (50 \"1 Src: Mono In\", the cold start's, at first). 0-49 and 100-149 are user "
         "presets in the battery RAM (factory copies until rewritten on the panel); 50-99 and 150-199 are in ROM. "
         "A menu of the 200 names as the unit holds them, after -1, \"the configuration's\", which it reads while a "
         "configuration runs; the units' parameters then show what it loaded. Choosing a preset sets the "
         "Configuration to -1; choosing -1 loads the configuration it runs in, with that configuration's own units."},
        {"config",
         "The Configuration, 0-199: how the two units are wired, with an effect of its own on each, loaded as a MIDI "
         "program change on channel 3 loads it (CC 32 picks the bank: 100-199 are bank 2). 0-49 and 100-149 are user "
         "configurations in the battery RAM (factory copies until rewritten on the panel); 50-99 and 150-199 are in "
         "ROM (50 \"1 Src: Mono In\" and 51 \"1 Src: Stereo In\" with dry units, 52 \"Select 1U Preset\", 150 \"2 Src:"
         "Stereo Out\" and on). In the 2-source ones (33, 52, 100-139 and 150-199) each unit can run a 1-Unit "
         "Preset. A menu of the 200 names as the unit holds them, after -1, \"the program's\", which it reads while "
         "a 2-Unit Preset runs. Choosing one sets the 2-Unit Preset to -1; choosing -1 goes back to the 2-Unit "
         "Preset last chosen."},
        {"presetA",
         "A 1-Unit Preset for unit A, 0-199, or -1 for the configuration's own unit. Shown while a configuration "
         "whose units take 1-Unit Presets runs (the 2-source ones: 33, 52, 100-139 and 150-199; byte $57 of its "
         "record says so). The unit's OS loads it as a MIDI program change on channel 1 loads it (CC 32 picks "
         "100-199). Set while another configuration or a 2-Unit Preset runs, it loads 52 first, as the User's Guide "
         "selects 1-Unit Presets on the panel. A menu of the 200 names as the unit holds them (0-49 and 100-149 "
         "are user presets in the battery RAM; 50-99 and 150-199 in ROM)."},
        {"presetB",
         "A 1-Unit Preset for unit B, 0-199, or -1: as unit A's, on channel 2. Configuration 52 loads with unit B "
         "bypassed in kill mode, as the OS has it, so a preset there is silent until B's Bypass is off. Hidden "
         "while one 2U algorithm runs on both units."},
        {"routeIn",
         "In 1-source configurations (and the 2-Unit Presets, which run in one): what feeds the units, the configuration's "
         "AB Input Select page: (1,2) Stereo, or (1) Mono, input 1 alone. Sent as a MIDI SysEx parameter change on the "
         "configuration; the unit then reloads both units (about half a second), and the configuration counts as "
         "edited. A new 2-Unit Preset or Configuration brings its own."},
        {"routeAB",
         "In 1-source configurations (and the 2-Unit Presets): how units A and B are joined, the configuration's AB Unit "
         "Routing page: serial (A into B), parallel, or one of its two feedback routings. Not shown while one 2U "
         "algorithm runs on both units (the page reads \"Not Available\"). Sent as AB input select is."},
        {"routeOut",
         "In 2-source configurations (input 1 to unit A, input 2 to unit B): where the units' outputs go, the "
         "configuration's AB Output Select page: A to output 1 and B to output 2 (dual mono), or both mixed to "
         "outputs 1 and 2. Sent as AB input select is."},
        {"soloA",
         "Hear unit A alone (the plugin's, not the unit's): a unit A is heard through passes the signal on dry, as the "
         "unit's own bypass leaves it, and one beside it is silent, as its kill; held there however the unit's own "
         "levels move, and let go as they were. With both soloed, both are heard."},
        {"soloB", "Hear unit B alone, as Solo A. Hidden while one 2U algorithm runs on both units."},
        {"input1",
         "The front panel's input 1 pot, before the converter (the host's left channel, the unit's input 1): unity "
         "at 0 dB, up to +24.6 dB, off at the bottom. Its circuit is taken from the DP/4+ (assumed the same)."},
        {"input2",
         "The front panel's input 2 pot, before the converter (the host's right channel, the unit's input 2): "
         "unity at 0 dB, up to +24.6 dB, off at the bottom. A \"1 Src: Mono In\" configuration hears input 1 alone, so "
         "this pot does nothing there. Its circuit is taken from the DP/4+ (assumed the same)."},
        {"output",
         "The front panel's outputs pot, after the converters (both outputs): unity at 0 dB, up to +8.2 dB, off at "
         "the bottom. Its circuit is taken from the DP/4+ (assumed the same)."},
        {"analog",
         "On (the default): the analog board around the converters, the DP/4's model of the DP/4+ board (there is "
         "no DP/2 schematic; assumed the same, as for the pots): the input stage's treble boost (pre-emphasis) "
         "before the A/D converter and the matching cut after, the reconstruction filter's shape, and the coupling "
         "capacitors, which keep the DC the unit's arithmetic leaves (a few LSB at idle on most programs, more on "
         "some) from the output. Off: the converters alone, 16 bits each way, band-limited by the plugin's rate "
         "converter. Midband level is the same either way, and so is the latency the host is told."},
    });
    i.roms = {
        {"OS EPROM U28", {32768}, {{"564a38bda5c6829f4160751d10ee6f5f1905db9a29e1b6864f873678ea5bf6a6", "1.02"}}, {"u28", "os"}},
        {"code EPROM U27", {262144}, {{"31c6e37f90182e7b627eeebeb3405b300ceae0f4941e8dc7f6e636ac1634c86e", "1.02"}}, {"u27", "code"}},
    };
    i.about = "An emulation of a 1990s dual-processor effects unit running its own OS and effect programs. "
              "Bring your own 1.02 ROM images (OS U28, code U27). Not affiliated with or endorsed by the maker.";
    i.panel = dp2_layout();
    i.hide_unused = true;   // rows whose readout is "" leave the editor (readouts(): past the entries, B when joined)
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dp2plug
