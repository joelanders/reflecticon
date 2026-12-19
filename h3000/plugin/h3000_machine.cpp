#include "h3000_machine.hpp"
#include "h3000_panel.hpp"
#include "hd44780_a00_upper.hpp"
#include "../core/engine.hpp"
#include "../core/programs.hpp"
#include "../core/settings.hpp"
#include <algorithm>
#include <array>
#include <atomic>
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
// Program is an index into the effect ROMs' program list (h3000::list_programs: 325 programs in the SE 2.16
// and SV ROMs), not the program's number: the numbers run 100-747 with gaps.
constexpr int kMaxPrograms = 512;

std::string hundreds(int number) { return std::to_string(number / 100) + "00s"; }

class H3000Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        for (size_t i = 0; i < 4; i++) rom_[i] = roms.bytes(i);
        programs_ = h3000::list_programs({&rom_[1], &rom_[2], &rom_[3]});
        if (programs_.empty()) {
            *err = "no programs in the effect ROMs (not the H3000's?)";
            return false;
        }
        h3000::Roms r;
        r.os = rom_[0].data(), r.os_len = rom_[0].size();
        for (int i = 0; i < 3; i++) r.effect[i] = rom_[size_t(i + 1)].data(), r.effect_len[i] = rom_[size_t(i + 1)].size();
        const bool bat = state.size() == h3000::Engine::kBattery;
        restored_ = bat;
        if (!engine_.boot(r, bat ? reinterpret_cast<const uint8_t*>(state.data()) : nullptr, bat ? state.size() : 0)) {
            *err = "the OS did not start (not the H3000 SE 2.16 ROM set?)";
            return false;
        }
        settings_.set_roms(r);
        offer_vec_.assign(NumParams, std::nanf(""));
        offered_raw_.fill(kNone);
        posted_raw_.fill(kNone);
        names_.clear();
        auto c = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        for (auto& p : programs_) {
            names_.push_back(std::to_string(p.number) + " " + p.name);
            (*c)[Program].columns.push_back(hundreds(p.number));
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
        if (changed(Program)) {
            const int idx = std::clamp(int(std::lround(v[Program])), 0, int(programs_.size()) - 1);
            pending_.program = programs_[size_t(idx)].number;
            any = true;
        }
        if (changed(Bypass)) pending_.bypass = v[Bypass] > 0.5f ? 1 : 0, any = true;
        // the slots the host moved (not to a value offered to it), typed on the unit, unless a program loads
        // in the same call: its own values then come back to the host. A session's first call types the slots
        // the unit does not hold as the session does (a setting the OS keeps in its SRAM, not the battery RAM:
        // DUAL SHIFT's sust); a new instance's first values are the slots' defaults, which mean nothing.
        const bool reload = changed(Program) && !first && pending_.program != snap.program;
        if (reload) withdraw_slots();
        bool sent = false;
        for (int k = 0; k < h3000::Settings::kSlots && (!first || restored_) && !reload; k++) {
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
        if (sent) {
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
        if (s.busy) o.status = "typing on the panel...";
        else if (s.gave_up) o.status = "the unit did not take the last program or bypass";
        else if (s.edits_gave_up != gave_up_seen_) o.status = "the unit did not take a setting (it refused the value, or could not be reached)";
        return o;
    }

    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (size_t i = 0; i < programs_.size(); i++) {
            kit::Preset p;
            p.name = names_[i];
            p.values = {float(i), 0.0f};
            p.column = hundreds(programs_[i].number);
            out.push_back(std::move(p));
        }
        return out;
    }

    // STRING MODELLER (algorithm 118) programs play notes held by MIDI, so they report an endless tail,
    // as do the factory programs that ring past 60 s in a sweep of all 325 (the research
    // project's tools/sweep/tails.py: a 0.5 s noise burst, then silence, the output with the analog model, to 60 dB under
    // the burst's peak). 541 ECHO RAMP and 648 decay at about 1 dB/s (about 66 s), 675 A 440 is a tone generator, and 664
    // and 669 sound from silence (an open emulation fault). The other 320 end within 25.1 s (656 RUNTHRUMYMIND), so
    // Info::tail_seconds is 40. Measured at factory settings: an edited feedback or decay can ring longer.
    double tail_seconds() const override {
        const int number = engine_.snapshot().program;
        const int idx = index_of(number);
        if (idx >= 0 && programs_[size_t(idx)].algorithm == 118) return std::numeric_limits<double>::infinity();
        for (int endless : {541, 648, 664, 669, 675})
            if (number == endless) return std::numeric_limits<double>::infinity();
        return -1;
    }

    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override {
        if (id >= 0 && id < h3000::kNumKeyIds) engine_.panel_key(id, down);
    }
    kit::PanelState panel() const override {
        kit::PanelState st;
        const auto s = engine_.snapshot();
        if (!s.valid) return st;
        st.valid = true;
        st.leds.assign(s.bars, s.bars + NumLeds);   // the input bargraphs, from the board's LM3915 model
        st.pixels.resize(kLcdGlass.dots());
        uint8_t cg[16][8];
        for (int g = 0; g < 16; g++) std::memcpy(cg[g], s.cgram[g & 7], 8);   // 5 x 8 glyphs: 08-0F repeat 00-07
        kit::hd44780::draw(kLcdGlass, s.lcd, cg, -1, st.pixels.data());
        draw_upper(kLcdGlass, s.lcd, st.pixels.data());   // A00 $80-$FF (the kit draws $00-$7F)
        if (s.driver_key >= 0) st.held.push_back(s.driver_key);
        std::lock_guard<std::mutex> g(ctl_);
        refresh();
        if (s.adopt_serial != engine_adopt_seen_) engine_adopt_seen_ = s.adopt_serial, adopt_serial_++;
        if (adopt_serial_) {
            st.adopt = offer_vec_;
            const int idx = index_of(s.adopt_program);
            st.adopt[Program] = idx >= 0 && s.adopt_serial ? float(idx) : std::nanf("");
            st.adopt[Bypass] = s.adopt_bypass >= 0 && s.adopt_serial ? float(s.adopt_bypass) : std::nanf("");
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
            withdraw_slots();
            slot_choices_.reset();
        }
        const h3000::HostImage im = engine_.image();
        if (im.serial && im.serial != image_seen_) {
            image_seen_ = im.serial;
            settings_.read(im);
            image_quiet_ = im.quiet;
        }
        offer();
    }
    // The slots stand for the running program's parameters: its menus are known, and no load is on its way.
    bool slots_live() const {
        const auto s = engine_.snapshot();
        return settings_.menus() && s.program == settings_.program() && (pending_.program < 0 || pending_.program == s.program);
    }
    // A slot whose value on the unit is not what the host holds (a panel edit, a load), offered to the host
    // once the unit is quiet
    void offer() const {
        const auto s = engine_.snapshot();
        if (host_.empty() || s.busy || !image_quiet_ || !slots_live()) return;
        bool any = false;
        for (int k = 0; k < h3000::Settings::kSlots; k++) {
            const int i = Slot0 + k;
            const auto& sl = settings_.slot(k);
            if (sl.param < 0) {
                if (!std::isnan(offer_vec_[size_t(i)])) offer_vec_[size_t(i)] = std::nanf(""), any = true;
                continue;
            }
            const float believed = std::isnan(offer_vec_[size_t(i)]) ? host_[size_t(i)] : offer_vec_[size_t(i)];
            posted_raw_[size_t(k)] = kNone;
            if (sl.raw(believed) == sl.held() || offered_raw_[size_t(k)] == sl.value) continue;
            offer_vec_[size_t(i)] = sl.norm(sl.value);
            offered_raw_[size_t(k)] = sl.value;
            any = true;
        }
        if (any) adopt_serial_++;
    }
    void withdraw_slots() const {
        bool any = false;
        for (int k = 0; k < h3000::Settings::kSlots; k++) {
            any = any || !std::isnan(offer_vec_[size_t(Slot0 + k)]);
            offer_vec_[size_t(Slot0 + k)] = std::nanf("");
            offered_raw_[size_t(k)] = kNone;
        }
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
    mutable std::array<int, h3000::Settings::kSlots> offered_raw_{}, posted_raw_{};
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
    i.inputs = 2;
    i.tail_seconds = 40;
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
    // (Readouts::label) and is hidden where the program has no such parameter. The top of its menus (and its
    // levels page) on Main, its submenus on Expert and Expert 2, each box as wide as two, its rows down the
    // left half and on down the right, under a sub-heading per submenu.
    using S = h3000::Settings;
    for (int k = 0; k < S::kSlots; k++) {
        char id[16], name[32];
        std::snprintf(id, sizeof id, "par%02d", k + 1);
        std::snprintf(name, sizeof name, "Parameter %d", k + 1);
        K p{id, name, K::Float, 0, 1, 0, {}, ""};
        p.soft = true;
        p.no_default = true;
        const bool main = k < S::kMainSlots, first = k < S::kMainSlots + S::kPageSlots;
        p.group = main ? "M: Parameters" : first ? "E: Parameters" : "X: Parameters";
        p.short_name = name;
        p.group_pos = k;
        p.help = main ? "A parameter at the top of the running program's menus (or on its levels page), named and shown as the "
                        "unit's display shows it. Set as on the unit: the plugin finds its page with PARAMETER, presses its "
                        "soft key and types the value on the keypad, then ENT; an edit made on the panel comes back here. "
                        "Hidden where the program has fewer."
                      : "A parameter in the running program's submenus (expert and the menus under it), named and shown as "
                        "the unit's display shows it, under the submenu's name. Set as on the unit: the plugin goes down "
                        "through the soft keys, presses the parameter's and types the value on the keypad, then ENT, and "
                        "goes back up to the top; an edit made on the panel comes back here. Hidden where the program "
                        "has fewer.";
        i.params.push_back(p);
    }
    i.groups.insert(i.groups.end(), {"M: Parameters", "E: Parameters", "X: Parameters"});
    i.wide_groups = {"M: Parameters", "E: Parameters", "X: Parameters"};
    i.pages = {{"Main", "M: "}, {"Expert", "E: "}, {"Expert 2", "X: "}};
    i.hide_unused = true;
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
