#include "h3000_machine.hpp"
#include "h3000_panel.hpp"
#include "hd44780_a00_upper.hpp"
#include "../core/engine.hpp"
#include "../core/programs.hpp"
#include "../core/settings.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace h3000plug {
namespace {

// The host's parameters, in this order (never reorder: hosts key automation by id, and presets set the
// first values.size() in table order).
// Slot0 + k: the running program's parameter k (h3000::Settings: its menus in the unit's order, the top's in
// slots 0-23, the submenus' in 24-79).
enum P { Program = 0, Bypass, Slot0, NumParams = Slot0 + h3000::Settings::kSlots };
// Program is an index into the program list, not the program's number (the numbers run 100-747 with gaps). The
// index is pinned (never change it: sessions and automation keep it): first the 325 programs of the SE 2.16 and SV
// ROMs in number order, as kPinned lists them, then any program another ROM adds (BROM2's 113 TIME SQUEEZE and its
// presets), appended in number order so nothing before it moves.
constexpr int kMaxPrograms = 512;
constexpr std::pair<int, int> kPinned[] = {{100, 112}, {114, 119}, {200, 257}, {500, 747}};

std::vector<h3000::Program> pinned_order(const std::vector<h3000::Program>& found) {
    std::vector<h3000::Program> out;
    std::vector<bool> used(found.size());
    for (auto [from, to] : kPinned)
        for (int n = from; n <= to; n++) {
            h3000::Program p;
            p.number = n;
            p.name = "(not in these ROMs)";
            p.algorithm = -1;
            for (size_t i = 0; i < found.size(); i++)
                if (found[i].number == n) p = found[i], used[i] = true;
            out.push_back(p);
        }
    for (size_t i = 0; i < found.size(); i++)
        if (!used[i]) out.push_back(found[i]);
    return out;
}

// The presets menu's groups, by type. The SE 2.16 numbers run in types already, each run alphabetical: 500-534
// modulation, 535-554 delays, 555-574 rooms, 575-589 halls and plates, 590-604 reverb effects, 605-629 pitch,
// 630-675 special effects, 676-689 STRING MODELLER, 690-699 MIDI-controlled. The 200s (the older factory list,
// alphabetical, most of them again in the 500s and 600s) and the 700s (the S-V ROM's, alphabetical) are not:
// ours, a 200 by its namesake in the 500s-600s, else by its name and algorithm (the tables below). Not from
// Eventide: the manual does not name the runs.
const char* const kTypes[] = {"Algorithms", "Pitch & harmony", "Modulation", "Delays", "Rooms", "Halls & plates",
                              "Reverb effects", "Special effects", "String modeller", "MIDI-controlled"};
enum Type { TAlg, TPitch, TMod, TDelay, TRoom, THall, TVerb, TFx, TString, TMidi, TOther };
Type type_of(int n) {
    // the 200s and the 700s, one type a program (by number from 200; 700 from 58)
    static constexpr Type k2[58] = {
        TFx,    TRoom,  TPitch, TFx,    TFx,    TPitch, THall,  THall,  TFx,    THall,    // 200-209
        TFx,    THall,  TDelay, THall,  TMod,   THall,  TFx,    TPitch, TPitch, TVerb,    // 210-219
        TMod,   TMod,   TMod,   TVerb,  THall,  TPitch, TPitch, TVerb,  TPitch, TPitch,   // 220-229
        TRoom,  TMod,   TMod,   TMidi,  TMidi,  TMidi,  TMidi,  TMod,   TPitch, TPitch,   // 230-239
        TVerb,  TVerb,  TMod,   THall,  TMidi,  TFx,    TVerb,  TMod,   TRoom,  TMod,     // 240-249
        TDelay, TDelay, TPitch, TPitch, TVerb,  TPitch, TPitch, THall};                   // 250-257
    static constexpr Type k7[48] = {
        TPitch, TPitch, TPitch, TPitch, TPitch, TPitch, TPitch, TPitch, TDelay, TRoom,    // 700-709
        TFx,    TFx,    TVerb,  TMod,   TMod,   TPitch, TRoom,  TVerb,  TDelay, TVerb,    // 710-719
        TMod,   TMod,   TFx,    TFx,    TFx,    TMod,   TMod,   TFx,    TMod,   TPitch,   // 720-729
        TPitch, TMod,   TPitch, TPitch, THall,  TDelay, TVerb,  TPitch, TRoom,  TRoom,    // 730-739
        TFx,    TFx,    TFx,    TPitch, TFx,    TMod,   TDelay, TDelay};                  // 740-747
    if (n >= 100 && n <= 199) return TAlg;
    if (n >= 200 && n <= 257) return k2[n - 200];
    if (n >= 700 && n <= 747) return k7[n - 700];
    constexpr std::pair<int, Type> runs[] = {{534, TMod},   {554, TDelay}, {574, TRoom}, {589, THall}, {604, TVerb},
                                             {629, TPitch}, {675, TFx},    {689, TString}, {699, TMidi}};
    if (n >= 500)
        for (auto [last, t] : runs)
            if (n <= last) return t;
    return TOther;
}
std::string type_heading(int number) {
    const Type t = type_of(number);
    return t == TOther ? std::string("Other") : std::string(kTypes[t]);
}

// A program's name as the menus show it: in title case ("541 Echo Ramp"; the LCD keeps the ROM's capitals). A
// word the ROM writes with small letters in it is left as it is (the S-V ROM's "A mi WATER WELL", "SLOPPY 5ths");
// a word with a digit keeps its first letter ("H910S" -> "H910s", "3RD" -> "3rd"); a few kept in capitals (MIDI,
// ADSR, LS, S/H, E.Z.); small joining words in small letters after the first ("Big and Long", "Rock 'n' Roll").
std::string title_case(const std::string& name) {
    static const char* const keep[] = {"MIDI", "ADSR", "LS", "KB", "S/H", "E.Z.", "A"};
    static const char* const small[] = {"AND", "TO", "OF", "THE", "N'", "'N'", "A", "IN", "ON"};
    std::string t = name;
    while (!t.empty() && t.back() == ' ') t.pop_back();
    std::string out;
    size_t i = 0;
    bool first = true;
    while (i < t.size()) {
        if (t[i] == ' ') {
            out += ' ';
            i++;
            continue;
        }
        size_t j = t.find(' ', i);
        if (j == std::string::npos) j = t.size();
        std::string w = t.substr(i, j - i);
        i = j;
        bool lower = false, digit = false;
        for (char c : w) lower |= c >= 'a' && c <= 'z', digit |= c >= '0' && c <= '9';
        bool kept = lower;
        for (auto* k : keep) kept |= w == k && !(std::string(k) == "A" && !first);
        if (!kept && !first)
            for (auto* m : small)
                if (w == m) {
                    for (auto& c : w) c = char(std::tolower(static_cast<unsigned char>(c)));
                    kept = true;
                }
        if (!kept) {
            // a capital at the word's start and after - / + : & (and after a leading quote: "'Verb")
            bool up = true;
            for (size_t k = 0; k < w.size(); k++) {
                const char c = w[k];
                const bool letter = std::isalpha(static_cast<unsigned char>(c));
                if (letter) {
                    w[k] = up && !(digit && k > 0) ? c : char(std::tolower(static_cast<unsigned char>(c)));
                    up = false;
                } else {
                    up = c == '-' || c == '/' || c == '+' || c == ':' || (c == '\'' && k == 0);
                    if (std::isdigit(static_cast<unsigned char>(c))) up = false;
                }
            }
        }
        out += w;
        first = false;
    }
    return out;
}

class H3000Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        for (size_t i = 0; i < 4; i++) rom_[i] = roms.bytes(i);
        const auto found = h3000::list_programs({&rom_[1], &rom_[2], &rom_[3]});
        if (found.empty()) {
            *err = "no programs in the effect ROMs (not the H3000's?)";
            return false;
        }
        programs_ = pinned_order(found);
        h3000::Roms r;
        r.os = rom_[0].data(), r.os_len = rom_[0].size();
        for (int i = 0; i < 3; i++) r.effect[i] = rom_[size_t(i + 1)].data(), r.effect_len[i] = rom_[size_t(i + 1)].size();
        // a session: the battery RAM, then 4 bytes: "H4" ("H3" before the output gain, 2026-12-21) and the program
        // the host's slot values were for (int16, high byte first; -1: none). The battery RAM alone is taken too.
        const bool bat = state.size() == h3000::Engine::kBattery || state.size() == h3000::Engine::kBattery + kTrailer;
        restored_ = bat;
        slots_for_restored_ = -1;
        bool old_gain = state.size() == h3000::Engine::kBattery;
        if (state.size() == h3000::Engine::kBattery + kTrailer &&
            (state.compare(h3000::Engine::kBattery, 2, "H4") == 0 || state.compare(h3000::Engine::kBattery, 2, "H3") == 0)) {
            const auto* t = reinterpret_cast<const uint8_t*>(state.data()) + h3000::Engine::kBattery;
            slots_for_restored_ = int16_t(uint16_t(t[2] << 8 | t[3]));
            old_gain = t[1] == '3';
        } else if (state.size() == h3000::Engine::kBattery) {
            slots_for_restored_ = -2;   // a session from before the tag: as before, type what differs
        }
        std::string battery = bat ? state.substr(0, h3000::Engine::kBattery) : std::string();
        // A session from before the output gain (board.hpp kOutGain): the driver had turned the four master levels
        // (battery RAM $0284-$0287, signed dB) from the reset's -8 dB to 0 dB to make up for a model 16 dB short.
        // Every such session takes the 16 dB off its two output masters (the last two), wherever they stood, so it
        // is as loud as it was; the input masters stay, so its converters and gates see the level they did.
        if (old_gain && !battery.empty())
            for (size_t k = kMasters + 2; k < kMasters + 4; k++) battery[k] = char(int8_t(std::max(-128, int(int8_t(battery[k])) - 16)));
        if (!engine_.boot(r, bat ? reinterpret_cast<const uint8_t*>(battery.data()) : nullptr, bat ? h3000::Engine::kBattery : 0)) {
            *err = "the OS did not start (not the H3000 SE 2.16 ROM set?)";
            return false;
        }
        settings_.set_roms(r);
        offer_vec_.assign(NumParams, std::nanf(""));
        offered_raw_.fill(kNone);
        seen_raw_.fill(kNone);
        posted_raw_.fill(kNone);
        names_.clear();
        auto c = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        for (auto& p : programs_) {
            names_.push_back(std::to_string(p.number) + " " + (p.algorithm < 0 ? p.name : title_case(p.name)));
            (*c)[Program].columns.push_back(type_heading(p.number));
        }
        (*c)[Program].names = names_;
        program_choice_ = (*c)[Program];
        choices_ = c;
        std::lock_guard<std::mutex> g(ctl_);
        refresh();
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }

    void set_params(const std::vector<float>& v) override {
        std::unique_lock<std::mutex> g(ctl_);
        offer_.host_set(v);
        refresh();
        const auto snap = engine_.snapshot();
        const bool first = host_.empty();
        auto changed = [&](int i) { return first || std::abs(v[size_t(i)] - host_[size_t(i)]) > 1e-4f; };
        if (snap.done_serial == serial_) pending_ = h3000::Target{};
        bool any = false;
        const int want_idx = std::clamp(int(std::lround(v[Program])), 0, int(programs_.size()) - 1);
        if (changed(Program) && programs_[size_t(want_idx)].algorithm >= 0) {   // not a pinned place these ROMs leave empty
            const int idx = want_idx;
            pending_.program = programs_[size_t(idx)].number;
            unit_program_ = std::nanf("");
            any = true;
        }
        if (changed(Bypass)) pending_.bypass = v[Bypass] > 0.5f ? 1 : 0, unit_bypass_ = std::nanf(""), any = true;
        // the slots the host moved (not to a value offered to it), typed on the unit, unless a program loads
        // in the same call: its own values then come back to the host. A session's first call types the slots
        // the unit does not hold as the session does (a setting the OS keeps in its SRAM, not the battery RAM:
        // DUAL SHIFT's sust); a new instance's first values are the slots' defaults, which mean nothing.
        const bool reload = changed(Program) && !first && pending_.program != snap.program;
        if (reload) withdraw_slots();
        bool sent = false;
        // a restored session's slot values are typed only into the program they were for
        const bool restore_ok = restored_ && (slots_for_restored_ == -2 || slots_for_restored_ == snap.program);
        for (int k = 0; k < h3000::Settings::kSlots && (!first || restore_ok) && !reload; k++) {
            const int i = Slot0 + k;
            if (!changed(i) || !slots_live()) continue;
            const float x = v[size_t(i)];
            const bool adopting = !std::isnan(offer_vec_[size_t(i)]) && std::abs(x - offer_vec_[size_t(i)]) < 1e-4f;
            offer_vec_[size_t(i)] = std::nanf("");
            offered_raw_[size_t(k)] = kNone;
            if (adopting) continue;
            const auto& sl = settings_.slot(k);
            if (sl.param < 0) continue;
            const int raw = sl.raw(x);
            if (raw == sl.held() && posted_raw_[size_t(k)] == kNone) continue;
            posted_raw_[size_t(k)] = raw;
            settings_.edit(edits_, k, raw);
            sent = true;
        }
        host_ = v;
        note_slots_for();
        if (sent) {
            edits_.post = ++edits_posted_;
            settings_.nav(edits_);
            engine_.set_edits(edits_);
            gave_up_seen_ = snap.edits_gave_up;
        }
        if (any) {
            pending_.serial = ++serial_;
            engine_.set_target(pending_);
        }
        g.unlock();
        any = any || sent;
        // before audio starts, type it here so the first block hears it; once audio runs, the audio thread's
        // driver types it
        if (any && !audio_started_.load(std::memory_order_acquire)) {
            int free = 0;
            if (owner_.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) {
                if (!audio_started_.load(std::memory_order_acquire)) engine_.run_until_idle();
                owner_.store(0, std::memory_order_release);
            }
        }
    }
    void adopted(const std::vector<float>& values) override {
        std::lock_guard<std::mutex> g(ctl_);
        host_ = values;
        note_slots_for();
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        o.label.assign(NumParams, "");
        const auto s = engine_.snapshot();
        if (!s.valid) return o;
        std::lock_guard<std::mutex> g(ctl_);
        refresh();
        o.choices = choices();
        const int idx = index_of(s.program);
        o.param[Program] = idx >= 0 ? names_[size_t(idx)] : "?";
        o.param[Bypass] = s.bypassed ? "on" : "off";
        if (slots_live())
            for (int k = 0; k < h3000::Settings::kSlots; k++) {
                const auto& sl = settings_.slot(k);
                if (sl.param < 0) continue;
                o.param[size_t(Slot0 + k)] = sl.reading.empty() ? std::string(" ") : sl.reading;
                o.label[size_t(Slot0 + k)] = settings_.label(k);
            }
        o.panel = lcd_text(s);
        if (s.busy) o.status = s.loading ? "loading..." : "typing on the panel...";
        else if (s.gave_up) o.status = "the unit did not take the last program or bypass";
        else if (s.edits_gave_up != gave_up_seen_) o.status = "the unit did not take a setting (it refused the value, or could not be reached)";
        else if (slots_live() && settings_.dropped() > 0)
            o.status = std::to_string(settings_.dropped()) + " of this program's settings have no row (only " +
                       std::to_string(h3000::Settings::kSlots) + " fit): set them on the hardware panel";
        return o;
    }

    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (size_t i = 0; i < programs_.size(); i++) {
            if (programs_[i].algorithm < 0) continue;
            kit::Preset p;
            p.name = names_[i];
            p.values = {float(i), 0.0f};
            p.column = type_heading(programs_[i].number);
            out.push_back(std::move(p));
        }
        return out;
    }

    // Info::tail_seconds (70 s) covers the factory programs: in a sweep of all 325 (the research project's
    // tools/sweep/tails.py: a 0.5 s noise burst, then silence, with the analog model, to 60 dB under the burst's
    // peak) 541 ECHO RAMP and 648 MAJOR WIND HARP ring longest, about 66 s; the other 320 end within 25.1 s. Endless
    // only where the unit holds: 675 A 440, a tone generator, and a feedback row at its top (the loop then holds:
    // fbtop in the H3000 notes). 664 and 669 sound from silence, an emulation fault (shared/README "Not yet").
    double tail_seconds() const override {
        constexpr double endless = std::numeric_limits<double>::infinity();
        if (engine_.snapshot().program == 675) return endless;
        std::lock_guard<std::mutex> g(ctl_);
        if (!slots_live()) return -1;
        for (int k = 0; k < h3000::Settings::kSlots; k++) {
            const auto& sl = settings_.slot(k);
            if (sl.param >= 0 && sl.max > 0 && sl.held() == sl.max && settings_.names(k).empty() && feedback_row(settings_.label(k)))
                return endless;
        }
        return -1;
    }
    // a feedback amount ("l fdback", "feedback 3", "fb 2", "global fb"), not a feedback tap or delay
    static bool feedback_row(const std::string& name) {
        for (const char* not_amount : {"tap", "dly", "delay", "from"})
            if (name.find(not_amount) != std::string::npos) return false;
        if (name.find("fdback") != std::string::npos || name.find("feedback") != std::string::npos) return true;
        const size_t f = name.find("fb");
        if (f == std::string::npos) return false;
        for (size_t i = f + 2; i < name.size(); i++)
            if (name[i] != ' ' && !(name[i] >= '0' && name[i] <= '9')) return false;
        return true;
    }

    // the battery RAM and which program the host's slot values are for (-1: none yet, or a load on its way), so a
    // session saved between a load and the host's adoption of its values does not type the old ones into it
    std::string state() const override {
        std::string s = engine_.battery();
        const int p = slots_for_.load(std::memory_order_relaxed);
        s += "H4";
        s += char((p >> 8) & 0xFF);
        s += char(p & 0xFF);
        return s;
    }

    void panel_key(int id, bool down) override {
        if (id >= 0 && id < h3000::kNumKeyIds) engine_.panel_key(id, down);
    }
    kit::PanelState panel() const override {
        kit::PanelState st;
        const auto s = engine_.snapshot();
        if (!s.valid) return st;
        st.valid = true;
        st.leds.assign(s.bars, s.bars + 2 * kBarLeds);   // the input bargraphs, from the board's LM3915 model
        st.leds.push_back(s.bypassed ? 0 : 255);         // LINE's LED: lit while the bypass relay holds the unit in line
        st.pixels.resize(kLcdGlass.dots());
        uint8_t cg[16][8];
        for (int g = 0; g < 16; g++) std::memcpy(cg[g], s.cgram[g & 7], 8);   // 5 x 8 glyphs: 08-0F repeat 00-07
        kit::hd44780::draw(kLcdGlass, s.lcd, cg, -1, st.pixels.data());
        draw_upper(kLcdGlass, s.lcd, st.pixels.data());   // A00 $80-$FF (the kit draws $00-$7F)
        if (s.driver_key >= 0) st.held.push_back(s.driver_key);
        std::lock_guard<std::mutex> g(ctl_);
        refresh();
        // The program and bypass the unit settled on, offered to the host when the change was the unit's own (its
        // keys, MIDI): while a host change is on its way the unit still shows the old program, which is no offer.
        if (s.adopt_serial != engine_adopt_seen_) {
            engine_adopt_seen_ = s.adopt_serial;
            if (target_done(s)) {
                const int idx = index_of(s.adopt_program);
                unit_program_ = idx >= 0 ? float(idx) : std::nanf("");
                unit_bypass_ = s.adopt_bypass >= 0 ? float(s.adopt_bypass) : std::nanf("");
                adopt_serial_++;
            }
        }
        if (adopt_serial_) {
            st.adopt = offer_vec_;
            st.adopt[Program] = unit_program_;
            st.adopt[Bypass] = unit_bypass_;
            st.adopt_serial = adopt_serial_;
        }
        offer_.report(st);
        return st;
    }

    void midi(const uint8_t* bytes, int n, int offset) override { engine_.midi(bytes, n, offset); }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int free = 0;
        if (!owner_.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) {   // the control side is typing
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_started_.store(true, std::memory_order_release);
        engine_.process(in, out_l, out_r, n);
        owner_.store(0, std::memory_order_release);
    }

private:
    static constexpr int kNone = std::numeric_limits<int>::min();

    // ---- control thread (under ctl_) ----
    // The running program's menus from the engine's load image (walked once per algorithm), its values from
    // the latest image, and what the unit holds offered back to the host.
    void refresh() const {
        const h3000::HostImage li = engine_.load_image();
        if (li.serial && li.serial != load_seen_) {
            load_seen_ = li.serial;
            const int idx = index_of(li.program);
            settings_.follow_load(li, idx >= 0 ? programs_[size_t(idx)].algorithm : li.program);
            for (auto& e : edits_.edit) e.menu = -1;
            posted_raw_.fill(kNone);
            seen_raw_.fill(kNone);
            moving_.fill(false);
            withdraw_slots();
            slot_choices_.reset();
        }
        const h3000::HostImage im = engine_.image();
        if (im.serial && im.serial != image_seen_) {
            image_seen_ = im.serial;
            if (im.loads != seen_loads_) {   // a load since (the running program again: its values reverted)
                seen_loads_ = im.loads;
                seen_raw_.fill(kNone);
                moving_.fill(false);
            }
            settings_.read(im);
            image_quiet_ = im.quiet;
            // a slot whose value changed between two images with no key or knob in between, nor for kUntouched
            // before the first (the OS answers a key a little later): the program moves it itself
            const bool untouched = im.quiet && seen_quiet_ && im.touched_at == seen_touched_ && seen_at_ - seen_touched_ >= kUntouched;
            seen_quiet_ = im.quiet, seen_touched_ = im.touched_at, seen_at_ = im.at;
            for (int k = 0; k < h3000::Settings::kSlots; k++) {
                const auto& sl = settings_.slot(k);
                if (sl.param < 0) continue;
                if (untouched && seen_raw_[size_t(k)] != kNone && sl.value != seen_raw_[size_t(k)]) moving_[size_t(k)] = true;
                seen_raw_[size_t(k)] = sl.value;
            }
        }
        offer();
    }
    // The slots stand for the running program's parameters: its menus are known, and no load is on its way.
    bool slots_live() const {
        const auto s = engine_.snapshot();
        return settings_.menus() && s.program == settings_.program() && (pending_.program < 0 || pending_.program == s.program);
    }
    // A slot whose value on the unit is not what the host holds (a panel edit, a load), offered to the host
    // once the unit is quiet. A value the program itself moves (507 DGDLY+WAH+MICRO's cutoffs follow the input;
    // refresh() marks it) is not offered until the next load: offered as it moved, 30 times a second, a host's
    // late echo of an older one read as the host moving the slot, and the driver chased the value on the
    // panel for good. Its readout still shows it moving, and the host can still set it.
    // once the unit is quiet and has taken everything the host sent (else the host's newest value looks like
    // one the unit does not hold, and the old one would go back to the host)
    void offer() const {
        const auto s = engine_.snapshot();
        if (host_.empty() || s.busy || !image_quiet_ || !slots_live()) return;
        if (s.edits_taken != edits_posted_ || !target_done(s)) return;
        bool any = false;
        for (int k = 0; k < h3000::Settings::kSlots; k++) {
            const int i = Slot0 + k;
            const auto& sl = settings_.slot(k);
            if (sl.param < 0) {
                if (!std::isnan(offer_vec_[size_t(i)])) offer_vec_[size_t(i)] = std::nanf(""), any = true;
                continue;
            }
            if (moving_[size_t(k)]) continue;
            const float believed = std::isnan(offer_vec_[size_t(i)]) ? host_[size_t(i)] : offer_vec_[size_t(i)];
            posted_raw_[size_t(k)] = kNone;
            if (sl.raw(believed) == sl.held() || offered_raw_[size_t(k)] == sl.value) continue;
            offer_vec_[size_t(i)] = sl.norm(sl.value);
            offered_raw_[size_t(k)] = sl.value;
            any = true;
        }
        if (any) adopt_serial_++, slots_for_.store(-1, std::memory_order_relaxed);
    }
    void withdraw_slots() const {
        bool any = false;
        for (int k = 0; k < h3000::Settings::kSlots; k++) {
            any = any || !std::isnan(offer_vec_[size_t(Slot0 + k)]);
            offer_vec_[size_t(Slot0 + k)] = std::nanf("");
            offered_raw_[size_t(k)] = kNone;
        }
        slots_for_.store(-1, std::memory_order_relaxed);
        if (any) adopt_serial_++;
    }
    // Program's names, and per slot of the running program: its names where the unit shows names for its
    // values (a list, a toggle), each at the slot value of its raw value, and the submenu it is in as the
    // sub-heading over it. The same pointer until the program's menus change.
    std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices() const {
        if (slot_choices_ && slot_choices_live_ == slots_live()) return slot_choices_;
        auto v = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        (*v)[Program] = program_choice_;
        slot_choices_live_ = slots_live();
        for (int k = 0; k < h3000::Settings::kSlots && slot_choices_live_; k++) {
            const auto& sl = settings_.slot(k);
            if (sl.param < 0) continue;
            auto& c = (*v)[size_t(Slot0 + k)];
            c.section = settings_.section(k);
            const auto n = settings_.names(k);
            for (size_t j = 0; j < n.size(); j++) {
                c.names.push_back(n[j]);
                c.values.push_back(sl.norm(sl.min + int(j)));
            }
        }
        slot_choices_ = v;
        return slot_choices_;
    }

    bool target_done(const h3000::Snapshot& s) const { return s.done_serial == serial_; }
    // which program the host's slot values are for: the running one once nothing it offered is still waiting
    // for the host, else none
    void note_slots_for() const {
        bool waiting = false;
        for (int k = 0; k < h3000::Settings::kSlots && !host_.empty(); k++) {
            const float o = offer_vec_[size_t(Slot0 + k)];
            waiting = waiting || (!std::isnan(o) && std::abs(o - host_[size_t(Slot0 + k)]) > 1e-4f);
        }
        const auto s = engine_.snapshot();
        slots_for_.store(slots_live() && !waiting && target_done(s) && !host_.empty() ? settings_.program() : -1, std::memory_order_relaxed);
    }
    int index_of(int number) const {
        for (size_t i = 0; i < programs_.size(); i++)
            if (programs_[i].number == number) return int(i);
        return -1;
    }
    static std::string lcd_text(const h3000::Snapshot& s) {
        std::string t;
        for (int i = 0; i < 80; i++) {
            if (i == 40) t += '\n';
            const uint8_t c = s.lcd[i];
            t += c >= 0x20 && c < 0x7F ? char(c) : c < 0x10 ? '#' : '?';
        }
        return t;
    }

    h3000::Engine engine_;
    std::vector<uint8_t> rom_[4];
    std::vector<h3000::Program> programs_;
    std::vector<std::string> names_;
    std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices_;
    std::atomic<int> owner_{0};   // 0 free, 1 control (typing before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    bool restored_ = false;   // booted from a session's battery RAM
    int slots_for_restored_ = -1;   // the program the restored session's slot values were for (-2: not told)
    static constexpr size_t kTrailer = 4;
    static constexpr size_t kMasters = 0x284;   // the battery RAM's four master levels (LEVELS), signed dB
    mutable std::atomic<int> slots_for_{-1};
    std::vector<float> host_;
    h3000::Target pending_;
    uint32_t serial_ = 0;
    mutable kit::FirmwareOffer offer_;

    // control thread: the running program's parameters (under ctl_)
    mutable std::mutex ctl_;
    mutable h3000::Settings settings_;
    mutable h3000::Edits edits_;
    mutable uint32_t load_seen_ = 0, image_seen_ = 0, engine_adopt_seen_ = 0, adopt_serial_ = 0, gave_up_seen_ = 0;
    mutable bool image_quiet_ = false;
    mutable std::vector<float> offer_vec_;
    mutable float unit_program_ = std::nanf(""), unit_bypass_ = std::nanf("");   // the unit's own change, offered
    uint32_t edits_posted_ = 0;
    mutable std::array<int, h3000::Settings::kSlots> offered_raw_{}, posted_raw_{}, seen_raw_{};
    mutable std::array<bool, h3000::Settings::kSlots> moving_{};   // moved by the program itself (refresh())
    mutable uint32_t seen_loads_ = 0;   // HostImage::loads of the image refresh() last read
    mutable bool seen_quiet_ = false;   // the image refresh() last read: quiet, its touched_at and at
    mutable uint64_t seen_touched_ = 0, seen_at_ = 0;
    static constexpr uint64_t kUntouched = uint64_t(h3000::ms(500));
    kit::Readouts::Choice program_choice_;
    mutable std::shared_ptr<const std::vector<kit::Readouts::Choice>> slot_choices_;
    mutable bool slot_choices_live_ = false;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROM missing";
        return nullptr;
    }
    auto m = std::make_unique<H3000Machine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon H3000";
    i.state_tag = "H3000KIT";
    i.settings_name = "ReflecticonH3000";
    i.rom_env = "H3000_ROMPATH";
    i.column_order.assign(std::begin(kTypes), std::end(kTypes));
    i.inputs = 2;
    i.tail_seconds = 70;   // see tail_seconds()
    i.midi_input = true;
    using K = kit::Param;
    i.params = {
        {"program", "Program", K::Int, 0, kMaxPrograms - 1, 0, {}, ""},
        {"bypass", "Bypass", K::Choice, 0, 1, 0, {"off", "on"}, ""},
    };
    i.params[Program].listed = true;
    i.params[Program].no_default = true;
    kit::group(i.params, "Program", {{"program", "Program"}, {"bypass", "Bypass"}});
    i.groups = {"Program"};
    i.mix_group = "Program";
    // The running program's parameters (h3000::Settings): each row takes the name the unit's display gives it
    // (Readouts::label) and is hidden where the program has no such parameter. Main holds 45, in three columns
    // (under 900 pt with the Program box): the top of the program's menus (and its levels page), then its submenus
    // (behind "expert") a submenu at a time while they fit, so a program of up to 45 (255 of the 325) has them all
    // on one page; the rest go on Expert. Each submenu under its sub-heading.
    using S = h3000::Settings;
    for (int k = 0; k < S::kSlots; k++) {
        char id[16], name[32];
        std::snprintf(id, sizeof id, "par%02d", k + 1);
        std::snprintf(name, sizeof name, "Parameter %d", k + 1);
        K p{id, name, K::Float, 0, 1, 0, {}, ""};
        p.soft = true;
        p.no_default = true;
        const bool main = k < S::kMainSlots;
        p.group = main ? "M: Parameters" : "E: Parameters";
        p.short_name = name;
        p.group_pos = k;
        p.help = main ? "A parameter of the running program (all of them where they fit one page, else the top of its "
                        "menus and the submenus that fit), named and shown as the unit's display shows it. Set as on the unit: the plugin finds its page with PARAMETER, presses its "
                        "soft key and types the value on the keypad, then ENT; an edit made on the panel comes back here. "
                        "Hidden where the program has fewer."
                      : "A parameter in the running program's submenus (expert and the menus under it), named and shown as "
                        "the unit's display shows it, under the submenu's name. Set as on the unit: the plugin goes down "
                        "through the soft keys, presses the parameter's and types the value on the keypad, then ENT, and "
                        "goes back up to the top; an edit made on the panel comes back here. Hidden where the program "
                        "has fewer.";
        i.params.push_back(p);
    }
    i.groups.insert(i.groups.end(), {"M: Parameters", "E: Parameters"});
    i.wide_groups = {"M: Parameters", "E: Parameters"};
    i.wide_columns = 3;
    i.pages = {{"Main", "M: "}, {"Expert", "E: "}};
    i.hide_unused = true;
    i.steady_window = true;   // the rows change with every program: the window holds still, at the largest any
    i.easy_min_w = 1510;      // program needs (h3000_editor_shot fit presets: three columns 1510 wide, the tallest
    i.easy_min_h = 878;       // page 878)
    kit::describe(i.params, {
        {"program", "The program, loaded as on the unit: PROGRAM, its number, ENT. A program chosen on the panel or by MIDI comes back here."},
        {"bypass", "The unit's BYPASS key: the relay passes the input straight to the outputs."},
    });
    i.roms = {
        {"OS EPROM (U53, SE 2.16)", {65536}, {{"52f715a0747e218df2924c4dcf4150cf42c4861ca85b6c732fe31c5e52ad499e", "SEROM1 2.16"}},
         {"rom1", "serom1", "operating system", "u53"}},
        {"effect EPROM 2 (SEROM2)", {131072}, {{"d46fdfa9d83d48720094a63d8a92914cca5458779e0601fe200ccc1ed87cddb8", "SEROM2"}},
         {"rom2", "serom2"}},
        {"effect EPROM 3 (SEROM3)", {131072}, {{"f8e40cafcec489f35ab889a75eac66149fb48fba8b5d674788bf5478f75a3d61", "SEROM3"}},
         {"rom3", "serom3"}},
        {"effect EPROM 4 (S-V studio & presets 2.16)", {65536}, {{"dd569110ff17334497e70df873427ba512ba2c762812d57d5f3e507e3e4353a7", "S-V 2.16"}},
         {"rom4", "s-v", "studio"}},
    };
    i.about = "An emulation of a 1988 multi-effects unit running its own operating system and DSP programs, from the service manual's "
              "schematics. Bring your own EPROM images. Not affiliated with or endorsed by the maker.";
    i.panel = h3000_layout();
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace h3000plug
