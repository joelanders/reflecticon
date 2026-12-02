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
    NumParams
};
constexpr int slot_param(int u, int s) { return s < kFirstSlots ? (u ? SlotB : SlotA) + s : u ? SlotB24 : SlotA24; }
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
    // Every other program reports Info::tail_seconds (see "Tails" in shared/README.md). How the list was
    // made (all 100 programs at 40 s, then 115 s on the two that rang to the end) and the gap it leaves:
    // core/SOURCE.md, "Endless tails".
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
        // The pots are the analog stage's, not the OS's: a move of them alone posts nothing to the OS (after a
        // configuration chosen on the panel a new target would load the host's program over it).
        engine_.set_levels(pot_gain(v[Input1], kInMin), pot_gain(v[Input2], kInMin), pot_gain(v[Output], kOutMin));
        bool pots_only = !first_ && v.size() == host_.size();
        for (int i = 0; i < NumParams && pots_only; i++)
            pots_only = i == Input1 || i == Input2 || i == Output || std::abs(v[size_t(i)] - host_[size_t(i)]) <= 1e-6f;
        if (pots_only) {
            host_[Input1] = v[Input1], host_[Input2] = v[Input2], host_[Output] = v[Output];
            return;
        }
        const int prog = std::clamp(int(std::lround(v[Program])), 0, 99);
        const bool new_program = !first_ && prog != target_.program;
        // The host adopts an offer without sending it back (adopt_through_params() is false), so its
        // values become the offered ones unseen. The first values to show it (an offered value arriving
        // where the host held another) stand for the whole offer: from then on the host holds the offered
        // values, and a move back to what it held before (a menu's other name) is a move.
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
    // program change shows its names and values at once. A slot whose entry is a list (the catalog
    // tells which) gets its names (Readouts::choices), each at the slot's value for it, drawn the same
    // way, so the readout is always one of them. Program is a list of the 100 names the unit holds.
    // Rows with a readout of "" leave the editor (Info::hide_unused): the slots past the algorithm's
    // entries; GainChange, a live meter the page drawer cannot read (it draws the OS's RAM copy, which
    // the OS fills only while its display shows that page); and unit B's bypass rows while one 2U
    // algorithm runs on both units (A's rows then bypass the pair), so unit B's page leaves. Program,
    // unit A's bypass rows and the pots always have one.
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
        // the rows every setting has: never hidden
        char num[8];
        std::snprintf(num, sizeof num, "%02d", target_.program);
        o.param[Program] = num;
        for (int u = 0; u < 2; u++) o.param[size_t(bypass_param(u))] = o.param[size_t(mode_param(u))] = " ";
        o.param[Input1] = db(host_[Input1], kInMin);
        o.param[Input2] = db(host_[Input2], kInMin);
        o.param[Output] = db(host_[Output], kOutMin);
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
        o.choices = drawn_.choices;
        std::snprintf(num, sizeof num, "%02d", pending || p.loaded < 0 ? target_.program : p.loaded);
        const std::string name = pending ? drawn_.name : std::string(p.name);
        // the name the list shows for the number; a configuration chosen on the panel is no program
        // (the status names it), so then nothing beside the list
        o.param[Program] = (pending || p.loaded >= 0) && !name.empty() ? std::string(num) + " " + name : std::string(" ");
        for (int u = 0; u < 2; u++) {
            const dp2::UnitShown& U = p.unit[u];
            for (int s = 0; s < kSlots; s++) {
                o.param[size_t(slot_param(u, s))] = drawn_.text[u][s];
                o.label[size_t(slot_param(u, s))] = drawn_.label[u][s];
            }
            o.param[size_t(bypass_param(u))] = !U.bypass ? " " : U.kill ? "silent" : "dry";
        }
        if (drawn_.joined) o.param[size_t(bypass_param(1))] = o.param[size_t(mode_param(1))] = "";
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
                offer_open_ = true;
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
    // algorithm's entries is "" (hidden); so is GainChange, a meter the OS draws live (label and text).
    void draw(bool pending) const {
        const uint32_t serial = engine_.battery_serial();
        if (drawn_.serial == serial && drawn_.pending == pending && drawn_.program == target_.program) return;
        drawn_.serial = serial, drawn_.pending = pending, drawn_.program = target_.program;
        const std::string bat = engine_.battery();
        dp2::PageReader& r = *reader_;
        uint8_t block[2][dp2::Engine::kBlock];
        bool have[2] = {false, false};
        if (pending)
            for (int u = 0; u < 2; u++) have[u] = engine_.program_block(bat, target_.program, u, block[u]);
        // the battery copy as the page drawer is to see it: a pending program's value blocks in its units
        auto prepare = [&] {
            r.load(reinterpret_cast<const uint8_t*>(bat.data()));
            for (int u = 0; u < 2; u++)
                if (have[u]) r.use_block(u, block[u]);
        };
        prepare();
        drawn_.name.clear();
        if (pending) {
            const auto names = engine_.program_names();
            drawn_.name = names[size_t(std::clamp(target_.program, 0, 99))];
        }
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
                text.clear();
                if (!A || e > A->used || e > un.last) continue;
                dp2::PageReader::Field f;
                if (A->entry[size_t(e)].kind == dp2::CatalogEntry::Meter) drawn_.label[u][s].clear();   // not drawn live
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
        {   // the program list: the 100 names as the unit holds them (0-49 can be rewritten on the panel)
            const auto pn = engine_.program_names();
            auto& n = names[size_t(Program)];
            for (size_t k = 0; k < pn.size(); k++) {
                char b[40];
                std::snprintf(b, sizeof b, "%02d %s", int(k), pn[k].c_str());
                n.push_back(b);
            }
        }
        bool same = drawn_.choices != nullptr;
        for (size_t i = 0; same && i < names.size(); i++) same = (*drawn_.choices)[i].names == names[i];
        if (same) return;
        auto ch = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        for (size_t i = 0; i < names.size(); i++) {
            if (names[i].empty()) continue;
            if (i == size_t(Program)) {   // an Int: name k is program k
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
    std::vector<uint8_t> u28_, u27_;          // the ROMs the page reader runs
    std::unique_ptr<dp2::PageReader> reader_;
    dp2::Catalog catalog_;
    struct Drawn {
        uint32_t serial = ~0u;
        bool pending = false;
        int program = -1;
        std::string name;                      // the pending program's
        std::string text[2][kSlots], label[2][kSlots];
        bool joined = false;                   // a 2U algorithm on both units: unit B's rows are A's
        std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices;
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
    i.params[Program] = {"program", "Program", K::Int, 0, 99, 2, {}, ""};
    i.params[Program].listed = true;   // the 100 names the unit holds (readouts()): no row while there are none
    for (int u = 0; u < 2; u++) {
        const std::string U(1, char('A' + u)), id(1, char('a' + u)), box = U + ": Unit " + U;   // on page "Unit A"
        K& b = i.params[size_t(bypass_param(u))];
        b = {id + "Bypass", U + " Bypass", K::Bool, 0, 1, 0, {}, ""};
        b.group = box, b.short_name = "Bypass", b.group_pos = 0;
        b.help = "Unit " + U + "'s key on the panel, pressed with the unit selected: the unit bypassed, or back. "
                               "What bypassing does is the Bypass mode: its input passes dry (b), or nothing passes (k). "
                               "A program load leaves it as it is. While one 2U algorithm runs on both units, unit A's "
                               "Bypass bypasses the pair (either key does on the unit) and unit B's rows are hidden.";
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
            p.help = (s == 0 ? std::string("The unit's own mix of effect and input")
                      : s == 1 ? std::string("The unit's output volume")
                               : "A parameter of the algorithm on unit " + U + ", in its edit pages' order, named as its page names it") +
                     ", across the range the OS allows. The value is as the unit's display shows it. Set through the OS as a "
                     "SysEx parameter change; a new program brings its own values." +
                     (s >= 2 ? " Hidden when the algorithm has fewer parameters. A menu when its values are names "
                               "(Left/Right LFO: Out-of-Phase, In-Phase). GainChange (in the compressors, expanders "
                               "and gates of seven algorithms) is a live meter, read-only on the unit too, and is not "
                               "shown here (the unit's display shows it on its page)."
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
    kit::group(i.params, "Program", {{"program", "Program"}});
    kit::group(i.params, "In / Out", {{"input1", "Input 1"}, {"input2", "Input 2"}, {"output", "Outputs"}});
    // A page per unit, its box as wide as two so its rows (up to 25) read in order down two columns;
    // Program and the pots on both. A unit whose box has no rows (B under a 2U algorithm) leaves the bar.
    i.groups = {"Program", "In / Out", "A: Unit A", "B: Unit B"};
    i.pages = {{"Unit A", "A: "}, {"Unit B", "B: "}};
    i.wide_groups = {"A: Unit A", "B: Unit B"};
    i.own_mix = true;   // the presets mix their own direct sound (each 1U preset's Mix entry): no kit wet/dry
    kit::describe(i.params, {
        {"program",
         "The 2U preset, 0-99, loaded by the unit's own OS as a MIDI program change loads it (0-49 are the "
         "user presets in the battery RAM, factory copies until rewritten on the panel; 50-99 are in ROM). "
         "A menu of the 100 names as the unit holds them; the readout is the name on the unit's display, and the "
         "units' parameters then show what it loaded."},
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
    });
    i.roms = {
        {"OS EPROM U28", {32768}, {{"564a38bda5c6829f4160751d10ee6f5f1905db9a29e1b6864f873678ea5bf6a6", "1.02"}}, {"u28", "os"}},
        {"code EPROM U27", {262144}, {{"31c6e37f90182e7b627eeebeb3405b300ceae0f4941e8dc7f6e636ac1634c86e", "1.02"}}, {"u27", "code"}},
    };
    i.about = "An emulation of a 1990s dual-processor effects unit running its own OS and effect programs. "
              "Bring your own 1.02 ROM images (OS U28, code U27). Not affiliated with or endorsed by the maker.";
    i.panel = dp2_layout();
    i.hide_unused = true;   // rows whose readout is "" leave the editor (readouts(): past the entries, meters, B when joined)
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dp2plug
