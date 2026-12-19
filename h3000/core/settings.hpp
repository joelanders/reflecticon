// h3000::Settings: the running program's parameters as the plugin's soft slots, on the control thread.
// JUCE-free, so the checks drive it as the plugin does.
//
//   menus      walked once per algorithm (menus.hpp) on a HostSide loaded with the engine's load image
//              (the program's first screen: the top of its menus), and kept.
//   slots      the walk's parameters in the unit's order, those at the top of the menus (and its
//              "levels" page) in slots 0-23 (the Main page), the rest, a submenu at a time, in 24-55 and
//              56-79 (Expert, Expert 2): kEditSlots in all. 118 STRING MODELLER has the most at the top
//              (23), 117 BAND DELAY the most below it (49).
//   readings   from the engine's latest image: each parameter selected on a HostSide copy as its soft key
//              selects it, its value read from the OS's current-edit block ($6074) and its text from line 1
//              (the unit's own text, less its name), or a toggle's label.
//   edits      what the host asks a slot for, as an Edit for the engine's driver (Edits): the menus to find
//              it by, its key, its raw value.
//
// A slot's value is a Float 0-1 over the parameter's min..max, as the OS keeps it (raw, $606E..$606C).
#pragma once
#include "engine.hpp"
#include "menus.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace h3000 {

class Settings {
public:
    static constexpr int kSlots = kEditSlots;
    static constexpr int kMainSlots = 24, kPageSlots = 32;   // Main 0-23, Expert 24-55, Expert 2 56-79

    struct Slot {
        int param = -1;            // index into menus().params; -1 = unused
        int value = 0;             // its raw value now (a toggle: the index of its label)
        std::string reading;       // as the unit shows it, less its name
        // (a program may hold a value past the range the OS's keys reach: FLANGER's feedback 100, max 99; it reads
        // as the nearest end)
        float norm(int raw) const { return max > min ? std::clamp(float(raw - min) / float(max - min), 0.0f, 1.0f) : 0.0f; }
        int held() const { return std::clamp(value, min, max); }   // the value, as the slot can hold it
        int raw(float x) const { return min + int(std::lround(std::clamp(x, 0.0f, 1.0f) * float(max - min))); }
        int min = 0, max = 0;
    };

    void set_roms(const Roms& r) { side_.set_roms(r.os, r.os_len, r.effect, r.effect_len); }

    // The menus for the program the load image shows, walked if this algorithm's are not known yet. `alg`:
    // the program's algorithm (100-119; the walk is the same for every program of one). true if the slots'
    // parameters changed.
    bool follow_load(const HostImage& load, int alg) {
        if (load.serial == load_serial_ || load.serial == 0) return false;
        load_serial_ = load.serial;
        program_ = load.program;
        auto it = cache_.find(alg);
        if (it == cache_.end()) {
            auto m = std::make_shared<Menus>();
            side_.load(load);
            m->build(side_, alg);
            it = cache_.emplace(alg, m).first;
        }
        // the program's soft functions, if it opens on them: a copy of the algorithm's menus with them added
        std::shared_ptr<Menus> use = it->second;
        auto f = functions_.find(load.program);
        if (f == functions_.end()) {
            auto m = std::make_shared<Menus>(*it->second);
            side_.load(load);
            f = functions_.emplace(load.program, m->add_functions(side_) ? m : nullptr).first;
        }
        if (f->second) use = f->second;
        const bool changed = use != menus_;
        menus_ = use;
        assign();
        values_hash_ = 0;
        (void)changed;
        return true;
    }
    // The readings from the latest image, if its values changed. true if any did.
    bool read(const HostImage& im) {
        if (!menus_ || im.serial == 0 || im.program != program_) return false;
        const uint64_t h = hash(im);
        if (h == values_hash_) return false;
        values_hash_ = h;
        bool any = false;
        for (auto& s : slot_) {
            if (s.param < 0) continue;
            const Menus::Param& p = menus_->params[size_t(s.param)];
            side_.load(im);
            int v = s.value;
            std::string r;
            if (p.kind == Menus::Param::Toggle) {
                menus_->select(side_, p);
                const std::string l = menus_->toggle_label(side_, p);
                for (size_t k = 0; k < p.names.size(); k++)
                    if (p.names[k] == l) v = int(k);
                r = toggle_name(p.names[size_t(std::clamp(v, 0, int(p.names.size()) - 1))]);
            } else if (menus_->select(side_, p)) {
                v = int16_t(side_.peek16(0x6074));
                if (p.kind == Menus::Param::List && v >= p.min && v - p.min < int(p.names.size()))
                    r = range_half(p.name, p.names[size_t(v - p.min)]);
                else if (p.kind == Menus::Param::Bar) r = bar_reading(p, v);
                else if (p.menu == menus_->function_menu) r = Menus::function_text(side_);
                else r = menus_->value_text(p, marked_text(side_.ddram(), side_.cgram()));
            } else {
                continue;
            }
            if (r.empty()) r = std::to_string(v);
            any = any || v != s.value || r != s.reading;
            s.value = v, s.reading = r;
        }
        return any;
    }

    const Menus* menus() const { return menus_.get(); }
    int dropped() const { return dropped_; }   // parameters with no slot
    int program() const { return program_; }
    const Slot& slot(int k) const { return slot_[size_t(k)]; }
    const Menus::Param* param(int k) const {
        const int i = slot_[size_t(k)].param;
        return menus_ && i >= 0 ? &menus_->params[size_t(i)] : nullptr;
    }
    // A slot's row name: the unit's own name for the parameter
    std::string label(int k) const {
        const Menus::Param* p = param(k);
        return p ? spaced(p->name, p->text) : std::string();
    }
    // A name as the LCD's line spaces it, where the two differ in spaces alone ("apdelay1", a soft key's label,
    // on the line "ap delay 1: 9.8mS")
    static std::string spaced(const std::string& name, const std::string& line) {
        const std::string t = squeeze(line);
        size_t i = 0, k = 0;
        for (; i < t.size() && k < name.size(); i++) {
            if (t[i] == ' ') continue;
            while (k < name.size() && name[k] == ' ') k++;
            if (k == name.size() || t[i] != name[k]) return name;
            k++;
        }
        while (k < name.size() && name[k] == ' ') k++;
        if (k < name.size() || i >= t.size() || (t[i] != ':' && t[i] != '=' && t[i] != ' ')) return name;
        std::string s = t.substr(0, i);
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }
    // The sub-heading over a slot: the submenus it is in ("levels", "eq", "triggers"), less "expert >" on
    // the Expert pages (whose name says it); "" at the top
    std::string section(int k) const {
        const Menus::Param* p = param(k);
        if (!p) return {};
        std::string w = p->where;
        if (w.empty() && menus_->function_menu >= 0) return "parameters";   // after the soft functions
        if (k >= kMainSlots && w.compare(0, 9, "expert > ") == 0) w = w.substr(9);
        else if (k >= kMainSlots && w == "expert") w.clear();
        return w;
    }
    // A list slot's names (a list or toggle), one per raw value from min, or empty
    std::vector<std::string> names(int k) const {
        const Menus::Param* p = param(k);
        if (!p) return {};
        if (p->kind == Menus::Param::List) {
            std::vector<std::string> n;
            for (auto& l : p->names) n.push_back(range_half(p->name, l));
            return n;
        }
        if (p->kind == Menus::Param::Toggle) {
            std::vector<std::string> n;
            for (auto& l : p->names) n.push_back(toggle_name(l));
            return n;
        }
        return {};
    }

    // The menus as the engine's driver walks them, into e (its slots' edits left as they are)
    void nav(Edits& e) const {
        e.program = program_;
        e.pages = e.menus = 0;
        e.function_menu = -1;
        if (!menus_) return;
        e.function_menu = int8_t(menus_->function_menu < kNavMenus ? menus_->function_menu : -1);
        e.function_hook = menus_->function_hook;
        const auto& ms = menus_->menus;
        e.menus = int(std::min<size_t>(ms.size(), kNavMenus));
        for (int m = 0; m < e.menus; m++) {
            e.parent[m] = int8_t(ms[size_t(m)].parent);
            e.parent_page[m] = int8_t(ms[size_t(m)].parent_page);
            e.parent_key[m] = int8_t(ms[size_t(m)].parent_slot);
            for (size_t pg = 0; pg < ms[size_t(m)].pages.size() && e.pages < kNavPages; pg++, e.pages++) {
                for (int k = 0; k < 4; k++) copy_label(e.label[e.pages][k], ms[size_t(m)].pages[pg].labels[size_t(k)]);
                e.page_menu[e.pages] = int8_t(m);
                e.page_index[e.pages] = int8_t(pg);
            }
        }
    }
    // Slot k's edit to `raw`, into e.edit[k] (with a new serial)
    void edit(Edits& e, int k, int raw) const {
        const Menus::Param* p = param(k);
        Edit& d = e.edit[size_t(k)];
        if (!p) {
            d.menu = -1;
            return;
        }
        d.menu = int8_t(p->menu), d.page = int8_t(p->page), d.key = int8_t(p->slot);
        d.toggle = p->kind == Menus::Param::Toggle;
        if (d.toggle) copy_label(d.label, p->names[size_t(std::clamp(raw, 0, int(p->names.size()) - 1))]);
        d.value = int16_t(std::clamp(raw, p->min, p->max));
        d.decimals = int8_t(p->decimals);
        d.routine[0] = p->routine[0], d.routine[1] = p->routine[1];
        d.serial++;
    }

    // a toggle's label as a value: what follows '=' ("sust=on" -> "on"), or the label less its dashes
    static std::string toggle_name(const std::string& l) {
        const size_t eq = l.find('=');
        if (eq != std::string::npos) return l.substr(eq + 1);
        std::string n = l;
        while (!n.empty() && n.front() == '-') n.erase(0, 1);
        while (!n.empty() && n.back() == '-') n.pop_back();
        return n;
    }

private:
    // A bar (a pan, an image width, a front/back position) reads as a number: from its centre for a short
    // range with one (a pan 0-20: -10 to +10), else its raw value
    static std::string bar_reading(const Menus::Param& p, int v) {
        const int span = p.max - p.min;
        if (span % 2 == 0 && span <= 24 && p.min >= 0) {
            const int c = v - (p.min + p.max) / 2;
            return c > 0 ? "+" + std::to_string(c) : std::to_string(c);
        }
        return std::to_string(v);
    }
    static void copy_label(char out[9], const std::string& s) {
        const size_t n = std::min<size_t>(s.size(), 8);
        std::memcpy(out, s.data(), n);
        out[n] = 0;
    }
    // what the readings depend on: the program's record in the battery RAM and the algorithm's working
    // values in SRAM 7000-7FFF
    static uint64_t hash(const HostImage& im) {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](const uint8_t* p, size_t n) {
            for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
        };
        mix(im.nvram.data(), im.nvram.size());
        mix(im.sram.data() + 0x1000, 0x1000);
        return h ? h : 1;
    }
    // Rows the plugin does not read right yet, left off the slots (shared/README H3000 "Not yet"): DIATONIC's
    // scale rows share one note cursor, so the host cannot set a note's interval, and they read the cursor's
    // raw value (21931 cents); its note range reads the whole range on both rows.
    static bool not_yet(int alg, const std::string& name) {
        if (alg == 100)
            for (const char* n : {"scale1 note", "scale1 interval", "scale2 note", "scale2 interval"})
                if (name == n) return true;
        return false;
    }
    // The pitch trackers' range ("low note" / "lownote", "highnote") shares one LCD line, "range=  D2  thru  C6": each
    // row shows its own end of it (a list's names were read with the other end where it stood)
    static std::string range_half(const std::string& name, const std::string& text) {
        const size_t t = text.find("thru");   // "D2  thru  C6", "49 Hzthru C4"
        if (t == std::string::npos) return text;
        std::string n;
        for (char c : name) if (c != ' ') n += c;
        auto trim = [](std::string x) {
            while (!x.empty() && x.front() == ' ') x.erase(0, 1);
            while (!x.empty() && x.back() == ' ') x.pop_back();
            return x;
        };
        if (n == "lownote") return trim(text.substr(0, t));
        if (n == "highnote") return trim(text.substr(t + 4));
        return text;
    }
    void assign() {
        for (auto& s : slot_) s = Slot{};
        const auto& ps = menus_->params;
        std::vector<int> top, below;
        auto shown = [&](size_t i) { return !not_yet(menus_->algorithm, ps[i].name); };
        for (size_t i = 0; i < ps.size(); i++)   // the soft functions first, the top's own, then its levels page
            if (ps[i].menu == menus_->function_menu && shown(i)) top.push_back(int(i));
        for (size_t i = 0; i < ps.size(); i++)
            if (ps[i].where.empty() && shown(i)) top.push_back(int(i));
        for (size_t i = 0; i < ps.size(); i++)
            if (ps[i].where == "levels" && shown(i)) top.push_back(int(i));
        for (size_t i = 0; i < ps.size(); i++)
            if (!ps[i].where.empty() && ps[i].where != "levels" && ps[i].menu != menus_->function_menu && shown(i))
                below.push_back(int(i));
        int at = 0;
        dropped_ = 0;
        for (int i : top) {
            if (at < kMainSlots) put(at++, i);
            else dropped_++;
        }
        // below the top: a submenu at a time, onto the next page where it does not fit what is left of this one
        at = kMainSlots;
        for (size_t a = 0; a < below.size();) {
            size_t b = a;
            while (b < below.size() && ps[size_t(below[b])].where == ps[size_t(below[a])].where) b++;
            const int n = int(b - a), page_end = at < kMainSlots + kPageSlots ? kMainSlots + kPageSlots : kSlots;
            if (at + n > page_end && n <= kSlots - page_end && at > kMainSlots && page_end < kSlots) at = page_end;
            for (size_t j = a; j < b; j++) {
                if (at < kSlots) put(at++, below[j]);
                else dropped_++;
            }
            a = b;
        }
    }
    void put(int k, int i) {
        const Menus::Param& p = menus_->params[size_t(i)];
        Slot& s = slot_[size_t(k)];
        s.param = i;
        s.min = p.min, s.max = p.max;
        s.value = p.value;
        if (p.kind == Menus::Param::Toggle) s.min = 0, s.max = int(p.names.size()) - 1, s.value = 0;
        s.reading.clear();
    }

    HostSide side_;
    std::map<int, std::shared_ptr<Menus>> cache_;
    std::map<int, std::shared_ptr<Menus>> functions_;   // per program: its menus with its soft functions, or null
    std::shared_ptr<Menus> menus_;
    std::array<Slot, kSlots> slot_{};
    int dropped_ = 0;   // the running program's parameters that got no slot (the slots ran out)
    uint32_t load_serial_ = 0;
    int program_ = -1;
    uint64_t values_hash_ = 0;
};

}  // namespace h3000
