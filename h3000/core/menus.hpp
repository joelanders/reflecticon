// h3000::Menus: what the running algorithm's soft-key menus hold, learned by walking them with the
// unit's own OS on a HostSide (host_side.hpp), from the moment a program has loaded. JUCE-free.
//
// The H3000 has no parameter table a plugin could read: each algorithm's 6809 code (its xx01/xx02 record)
// draws its own menu pages and hands the OS one parameter at a time when a soft key is pressed
// (eventide-h3000 notes 2026-12-19-...-parameters). So the menus are walked the way a user would:
//
//   a page    line 2 of the LCD: four soft-key labels of 8 characters, each between ( ) or the
//             selection marks. PARAMETER steps through a menu's pages and comes back to the first.
//   a key     soft key k (OS code k, dispatched by $9040 through the RAM hooks $603C-$6042) does one of:
//               - selects a parameter: the OS's select routine $8EC3 copies its inline descriptor into the
//                 current-edit block ($6066-$6075: knob scaling, entry type $6068, max $606C, min $606E,
//                 the algorithm's two routines $6070/$6072, the value $6074; decimals $6099) and points the
//                 keypad at $91F8 ($6044); line 1 shows the name and value;
//               - opens a submenu: other labels on line 2 (one of its pages has "return", which goes back);
//               - toggles a setting shown in the label itself ("sust=off" -> "sust=on");
//               - does something else (a trigger, a tuner): left out.
//
// Each page's state (the OS's half of SRAM, 6000-6FFF, where the menu hooks and pointers live) is kept,
// so the machine can later select any parameter on a copy of the running unit (its values: SRAM
// 7000-7FFF and the battery RAM) and read what the unit would show. A value is printed by the OS's own
// knob step ($8E33: value - min in $6062, then the algorithm's routines redraw their part of line 1).
#pragma once
#include "host_side.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace h3000 {

// The LCD's characters as text: printable ASCII as is, the user glyphs (0-15) as `glyph`.
inline std::string lcd_chars(const uint8_t* p, int n, char glyph = '?') {
    std::string s;
    for (int i = 0; i < n; i++) {
        const uint8_t c = p[i];
        s += c >= 0x20 && c < 0x7F ? char(c) : c < 0x10 ? glyph : '?';
    }
    return s;
}
inline std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
// runs of spaces as one
inline std::string squeeze(const std::string& s) {
    std::string t;
    for (char c : s)
        if (c != ' ' || (!t.empty() && t.back() != ' ')) t += c;
    return trim(t);
}
// line 2's four soft-key labels (the 8 characters inside each 10-character cell)
inline std::array<std::string, 4> soft_labels(const uint8_t* ddram) {
    std::array<std::string, 4> l;
    for (int k = 0; k < 4; k++) l[size_t(k)] = trim(lcd_chars(ddram + 0x40 + 10 * k + 1, 8));
    return l;
}
// Line 1 from the selection mark on (the first user glyph: the OS marks the selected parameter's text
// with glyph 08), as UTF-8 with the unit's glyphs (board.cpp lcd_char_utf8); "" without a mark. `bar`:
// the text draws a position with a glyph or '*' (a pan or balance bar, when its value part has no digits).
inline std::string marked_text(const uint8_t* ddram, const uint8_t* cgram, bool* bar = nullptr) {
    int at = -1;
    for (int i = 0; i < 40 && at < 0; i++)
        if (ddram[i] < 0x10) at = i;
    if (bar) *bar = false;
    if (at < 0) return std::string();
    std::string s;
    bool mark = false;
    for (int i = at + 1; i < 40; i++) {
        const uint8_t c = ddram[i];
        mark = mark || c < 0x10 || c == '*';
        s += H3000Board::lcd_char_utf8(c, cgram);
    }
    if (bar) *bar = mark;
    return s;
}

struct Menus {
    struct Slot {
        enum Kind { Blank, Return, Param, Toggle, Submenu, Other } kind = Blank;
        std::string label;
        int target = -1;   // Param/Toggle: the parameter; Submenu: the menu
    };
    struct Page {
        std::array<std::string, 4> labels;
        std::array<Slot, 4> slot;
        int snap = -1;     // index into snaps: the OS's state with this page shown
    };
    struct Menu {
        std::vector<Page> pages;
        int parent = -1, parent_page = -1, parent_slot = -1;
        std::string label;   // the soft key that opens it ("" for the top)
        bool has_return = false;
    };
    struct Param {
        enum Kind { Number, List, Toggle, Bar } kind = Number;
        std::string name;    // what the row is called (the LCD's own name for it)
        std::string label;   // its soft key
        std::string where;   // the submenus it is in ("expert > eq"), "" at the top
        int menu = 0, page = 0, slot = 0;
        int min = 0, max = 0, value = 0, decimals = 0, entry = 0;
        uint16_t routine[2] = {};   // $6070/$6072
        std::string prefix;  // the fixed part of its line-1 text (the name, "predelay =")
        std::vector<std::string> names;   // List: the text for each value from min; Toggle: the labels in key order
        std::string text;    // the reading when the menus were walked
        int presses = 1;     // its key steps it on as it selects it (MULTI-SHIFT's "ldir=fwd", "fb1=lpit": the label
                             // is the value before the press): its value is read after a whole cycle of presses
    };

    int algorithm = -1;
    bool soft_functions = false;   // the program walked opened on its soft functions
    int function_menu = -1;        // add_functions: the soft functions' menu, and $603C while they are shown
    uint16_t function_hook = 0;
    std::vector<Menu> menus;
    std::vector<Param> params;
    std::vector<std::array<uint8_t, 0x1000>> snaps;   // SRAM 6000-6FFF per page

    static constexpr int kMaxListed = 400;   // a list of names is read out value by value up to this many

    // Walks the menus from the state `s` holds now (just after a load: the top menu's first page).
    // `s` is left as it came.
    bool build(HostSide& s, int alg) {
        algorithm = alg;
        menus.clear(), params.clear(), snaps.clear();
        HostSide::State top;
        s.save(top);
        HostSide::State start = top;   // a program opening on its soft functions: its menus' first page
        soft_functions = functions_first(s, &start);
        walk(s, start, -1, -1, -1, "", 0);
        s.restore(top);
        name_params();
        return !params.empty();
    }

    // s on a program's first screen: true if that is its soft functions (owner's manual p. 9: 541 ECHO RAMP's
    // "feedback = 85.00"), with *menus the state of its menus' first page. PARAMETER from the soft functions goes
    // to the menus' first page with line 2 only partly redrawn (651 OCTAVE FILTERS shows "delay freq feedback mix",
    // its soft functions' labels, over "delay freq q factor pan"), and the first screen never comes round again;
    // so the menus start at the page PARAMETER leads to just before the cycle closes: the first page, drawn whole.
    // s is left as it was.
    static bool functions_first(HostSide& s, HostSide::State* menus_top) {
        HostSide::State top;
        s.save(top);
        bool sf = false;
        std::vector<std::array<std::string, 4>> seen{soft_labels(s.ddram())};
        std::vector<HostSide::State> at(1);
        at[0] = top;
        for (int p = 1; p < 17; p++) {
            if (!s.key(HostSide::CParameter)) break;
            const auto l = soft_labels(s.ddram());
            // (the first press may leave the very same labels: a one-page menu, or soft functions whose labels
            // the first page's redraw does not touch, 651's and 678's: go on and see)
            const auto it = p == 1 ? seen.end() : std::find(seen.begin(), seen.end(), l);
            if (it != seen.end()) {
                if (it != seen.begin()) {
                    sf = true;
                    if (menus_top) *menus_top = at.back();
                }
                break;
            }
            seen.push_back(l);
            at.emplace_back();
            s.save(at.back());
        }
        s.restore(top);
        return sf;
    }

    // The running program's soft functions as a menu of their own after the walk's ("soft functions", parent
    // -1, one page; the driver reaches it with FUNCTION): per program, so on a copy of its algorithm's menus. s
    // holds the program's first screen. Each is a number the OS selects as it does a parameter (its own routines
    // $0EAE/$0EB9, the program's soft-key hooks in battery RAM: function_hook). false if it has none.
    bool add_functions(HostSide& s) {
        if (!functions_first(s, nullptr)) return false;
        HostSide::State top;
        s.save(top);
        const int m = int(menus.size());
        menus.push_back({});
        menus[size_t(m)].label = "soft functions";
        Page pg;
        pg.labels = soft_labels(s.ddram());
        pg.snap = keep_snap(s);
        function_menu = m;
        function_hook = s.peek16(0x603C);
        int n = 0;
        for (int k = 0; k < 4; k++) {
            Slot& sl = pg.slot[size_t(k)];
            sl.label = pg.labels[size_t(k)];
            sl.kind = sl.label.empty() ? Slot::Blank : Slot::Other;
            if (sl.label.empty()) continue;
            if (sl.label.size() > 2 && sl.label.front() == '-' && sl.label.back() == '-') continue;   // a trigger ("--ramp--")
            s.restore(top);
            s.poke16(0x6044, 0);
            if (!s.key(k + 1) || s.peek16(0x6044) != 0x91F8) continue;
            Param q;
            q.kind = Param::Number;
            q.label = sl.label;
            q.menu = m, q.page = 0, q.slot = k;
            q.max = int16_t(s.peek16(0x606C));
            q.min = int16_t(s.peek16(0x606E));
            q.value = int16_t(s.peek16(0x6074));
            q.entry = s.peek(0x6068) & 7;
            q.decimals = s.peek(0x6099);
            q.routine[0] = s.peek16(0x6070), q.routine[1] = s.peek16(0x6072);
            q.where = "soft functions";
            if (q.max <= q.min) continue;
            // its name: line 1's right half up to '=' (" feedback  =   85.00"), else its soft key
            const std::string line = function_line(s);
            const size_t eq = line.find('=');
            q.name = eq != std::string::npos ? squeeze(line.substr(0, eq)) : sl.label;
            if (q.name.empty()) q.name = sl.label;
            q.text = function_text(s);
            sl.kind = Slot::Param;
            sl.target = int(params.size());
            params.push_back(q);
            n++;
        }
        menus[size_t(m)].pages.push_back(pg);
        s.restore(top);
        if (n == 0) {
            menus.pop_back();
            function_menu = -1;
            return false;
        }
        return true;
    }
    // A soft function's line: line 1's right half (the program's name on the left)
    static std::string function_line(HostSide& s) { return lcd_chars(s.ddram() + 20, 20, ' '); }
    // its reading: what follows '=' there ("85.00")
    static std::string function_text(HostSide& s) {
        const std::string l = function_line(s);
        const size_t eq = l.find('=');
        return eq == std::string::npos ? std::string() : squeeze(l.substr(eq + 1));
    }

    // Selects parameter p on `s` (holding the live unit's values) the way its soft key does: its page's
    // menu state in, the key, then its line-1 text and value. false if the OS did not select it.
    bool select(HostSide& s, const Param& p) const {
        const Page& pg = menus[size_t(p.menu)].pages[size_t(p.page)];
        if (pg.snap < 0) return false;
        for (int i = 0; i < 0x1000; i++) s.poke(uint16_t(0x6000 + i), snaps[size_t(pg.snap)][size_t(i)]);
        if (p.kind == Param::Toggle) return true;
        s.poke16(0x6044, 0);
        if (!s.key(p.slot + 1)) return false;
        for (int n = 1; n < p.presses; n++)
            if (!s.key(p.slot + 1)) return false;
        return s.peek16(0x6044) == 0x91F8;
    }
    // After select(): the text the unit shows for value v (the OS's knob step from v), and the digits its
    // keypad takes for it ($609A, as the knob step formats them); `s` is changed. Stepped there twice: some
    // parameters' redraw prints the value the step before left (the 103 algorithm's "deglitch", a list of two:
    // once, its names came out one value behind, swapped on 103 and both alike on 238).
    static std::string show(HostSide& s, int v, std::string* digits = nullptr, bool* bar = nullptr) {
        s.poke16(0x6062, uint16_t(v + int16_t(s.peek16(0x615D))));
        s.call(0x8E33);
        s.poke16(0x6062, uint16_t(v + int16_t(s.peek16(0x615D))));
        s.call(0x8E33);
        if (digits) *digits = trim(lcd_chars_raw(s, 0x609A, 16));
        return marked_text(s.ddram(), s.cgram(), bar);
    }
    // The reading of a toggle on `s` (holding the live unit's values with p's page state in): the label it
    // would show, found by pressing it once (the next label in the cycle) and stepping back one
    std::string toggle_label(HostSide& s, const Param& p) const {
        HostSide::State keep;
        s.save(keep);
        std::string r;
        if (s.key(p.slot + 1)) {
            const std::string next = soft_labels(s.ddram())[size_t(p.slot)];
            const auto& n = p.names;
            for (size_t i = 0; i < n.size(); i++)
                if (n[i] == next) r = n[(i + n.size() - 1) % n.size()];
        }
        s.restore(keep);
        return r;
    }
    // A reading without the name: the parameter's text less its fixed prefix
    std::string value_text(const Param& p, const std::string& line) const {
        std::string t = line;
        if (!p.prefix.empty() && t.compare(0, p.prefix.size(), p.prefix) == 0) return squeeze(t.substr(p.prefix.size()));
        // the line spaced otherwise than when the menus were walked (ULTRA-TAP's "delay  1:     .1 mS"): its name
        // and ':' or '=' all the same
        // (spaces aside: "apdelay1" of "ap delay 1: 9.8mS")
        t = squeeze(t);
        size_t i = 0, k = 0;
        for (; i < t.size() && k < p.name.size(); i++) {
            if (t[i] == ' ') continue;
            while (k < p.name.size() && p.name[k] == ' ') k++;
            if (k == p.name.size() || t[i] != p.name[k]) break;
            k++;
        }
        while (k < p.name.size() && p.name[k] == ' ') k++;
        while (i < t.size() && t[i] == ' ') i++;
        if (k == p.name.size() && k > 0 && i < t.size() && (t[i] == ':' || t[i] == '=')) t = squeeze(t.substr(i + 1));
        return t;
    }

private:
    static std::string lcd_chars_raw(HostSide& s, uint16_t a, int n) {
        std::string t;
        for (int i = 0; i < n; i++) {
            const uint8_t c = s.peek(uint16_t(a + i));
            if (!c) break;
            t += c >= 0x20 && c < 0x7F ? char(c) : ' ';
        }
        return t;
    }
    int keep_snap(HostSide& s) {
        std::array<uint8_t, 0x1000> a;
        for (int i = 0; i < 0x1000; i++) a[size_t(i)] = s.peek(uint16_t(0x6000 + i));
        snaps.push_back(a);
        return int(snaps.size()) - 1;
    }
    bool is_ancestor_page(int m, const std::array<std::string, 4>& l) const {
        for (; m >= 0; m = menus[size_t(m)].parent)
            for (auto& pg : menus[size_t(m)].pages)
                if (pg.labels == l) return true;
        return false;
    }
    std::string where_of(int m) const {
        std::string w;
        for (; m >= 0 && !menus[size_t(m)].label.empty(); m = menus[size_t(m)].parent) w = menus[size_t(m)].label + (w.empty() ? "" : " > " + w);
        return w;
    }

    int walk(HostSide& s, const HostSide::State& at, int parent, int ppage, int pslot, const std::string& label, int depth) {
        const int m = int(menus.size());
        menus.push_back({});
        menus[size_t(m)].parent = parent, menus[size_t(m)].parent_page = ppage, menus[size_t(m)].parent_slot = pslot;
        menus[size_t(m)].label = label;
        // the pages: PARAMETER until a page comes back
        std::vector<HostSide::State> states(1);
        s.restore(at);
        states[0] = at;
        std::vector<std::array<std::string, 4>> pages{soft_labels(s.ddram())};
        for (int p = 1; p < 16; p++) {
            if (!s.key(HostSide::CParameter)) break;
            const auto l = soft_labels(s.ddram());
            // back to a page of its own, or out into the menu it came from (a submenu with no "return",
            // whose pages PARAMETER runs on into its parent's: MULTI-SHIFT's levels and expert)
            if (std::find(pages.begin(), pages.end(), l) != pages.end() || is_ancestor_page(parent, l)) break;
            pages.push_back(l);
            states.emplace_back();
            s.save(states.back());
        }
        for (size_t p = 0; p < pages.size(); p++) {
            Page pg;
            pg.labels = pages[p];
            s.restore(states[p]);
            pg.snap = keep_snap(s);
            menus[size_t(m)].pages.push_back(pg);
        }
        for (size_t p = 0; p < pages.size(); p++)
            for (int k = 0; k < 4; k++) {
                const std::string lab = pages[p][size_t(k)];
                Slot sl;
                sl.label = lab;
                if (lab.empty()) sl.kind = Slot::Blank;
                else if (lab == "return") sl.kind = Slot::Return, menus[size_t(m)].has_return = true;
                else classify(s, states[p], m, int(p), k, sl, depth);
                menus[size_t(m)].pages[p].slot[size_t(k)] = sl;
            }
        return m;
    }

    void classify(HostSide& s, const HostSide::State& at, int m, int p, int k, Slot& sl, int depth) {
        s.restore(at);
        const auto before = soft_labels(s.ddram());
        s.poke16(0x6044, 0);
        if (!s.key(k + 1)) {
            sl.kind = Slot::Other;
            return;
        }
        const auto after = soft_labels(s.ddram());
        int others = 0;
        for (int q = 0; q < 4; q++) others += q != k && after[size_t(q)] != before[size_t(q)];
        if (others > 0) {   // other labels: a submenu (unless it is a page we came from)
            if (depth >= 6 || is_ancestor_page(m, after)) {
                sl.kind = Slot::Other;
                return;
            }
            HostSide::State in;
            s.save(in);
            sl.kind = Slot::Submenu;
            sl.target = walk(s, in, m, p, k, sl.label, depth + 1);
            return;
        }
        const bool selected = s.peek16(0x6044) == 0x91F8 && !marked_text(s.ddram(), s.cgram()).empty();
        if (after[size_t(k)] != before[size_t(k)] && !selected && before[size_t(k)].find('=') == std::string::npos) {
            // a label that is not a setting's "name=value" (PATCH FACTORY's "--loud--"/"--soft--": the output 15 dB
            // down while patching, a monitoring aid the program does not keep)
            sl.kind = Slot::Other;
            return;
        }
        if (after[size_t(k)] != before[size_t(k)] && !selected) {   // the label itself changed: a toggle
            // the same setting on another page (MULTI-BAND's "--loud--" on every patching page): pressing this
            // key changes what that one's key does
            HostSide::State once;
            s.save(once);
            for (size_t i = 0; i < params.size(); i++) {
                const Param& o = params[i];
                if (o.kind != Param::Toggle || o.menu != m || o.names.size() < 2 || o.names[0] != before[size_t(k)] ||
                    o.names[1] != after[size_t(k)])
                    continue;
                auto press_other = [&](const HostSide::State& from) {
                    s.restore(from);
                    const Page& op = menus[size_t(m)].pages[size_t(o.page)];
                    for (int a = 0; a < 0x1000; a++) s.poke(uint16_t(0x6000 + a), snaps[size_t(op.snap)][size_t(a)]);
                    return s.key(o.slot + 1) ? soft_labels(s.ddram())[size_t(o.slot)] : std::string("?");
                };
                if (press_other(at) != press_other(once)) {
                    s.restore(once);
                    sl.kind = Slot::Toggle;
                    sl.target = int(i);
                    return;
                }
            }
            s.restore(once);
            Param t;
            t.kind = Param::Toggle;
            t.label = sl.label;
            t.menu = m, t.page = p, t.slot = k;
            t.names.push_back(before[size_t(k)]);
            std::string cur = after[size_t(k)];
            for (int n = 0; n < 8 && cur != before[size_t(k)]; n++) {
                t.names.push_back(cur);
                if (!s.key(k + 1)) break;
                cur = soft_labels(s.ddram())[size_t(k)];
            }
            t.value = 0;
            t.min = 0, t.max = int(t.names.size()) - 1;
            t.text = before[size_t(k)];
            t.where = where_of(m);
            sl.kind = Slot::Toggle;
            sl.target = int(params.size());
            params.push_back(t);
            return;
        }
        if (!selected) {
            sl.kind = Slot::Other;
            return;
        }
        Param q;
        q.label = sl.label;
        q.menu = m, q.page = p, q.slot = k;
        q.max = int16_t(s.peek16(0x606C));
        q.min = int16_t(s.peek16(0x606E));
        q.value = int16_t(s.peek16(0x6074));
        q.entry = s.peek(0x6068) & 7;
        q.decimals = s.peek(0x6099);
        q.routine[0] = s.peek16(0x6070), q.routine[1] = s.peek16(0x6072);
        q.text = marked_text(s.ddram(), s.cgram());
        q.where = where_of(m);
        {   // a key that steps its parameter on as it selects it: pressed on until the value comes round again
            HostSide::State once;
            s.save(once);
            int n = 1, last = q.value;
            for (; n <= 8; n++) {
                if (!s.key(k + 1) || s.peek16(0x6044) != 0x91F8) break;
                const int v = int16_t(s.peek16(0x6074));
                if (v == q.value) break;
                last = v;
            }
            if (n > 1 && n <= 8 && last != q.value) q.presses = n, q.value = last;
            s.restore(once);
        }
        if (q.max <= q.min) {   // a reading the knob cannot move (a tuner's note): not a setting
            sl.kind = Slot::Other;
            return;
        }
        // the same parameter on two keys of a menu (coarse and fine; MULTI-SHIFT's mix on two pages: the same
        // routines, range and text): one row, the first key
        for (int pp = 0; pp <= p; pp++)
            for (int j = 0; j < (pp < p ? 4 : k); j++) {
                const Slot& o = menus[size_t(m)].pages[size_t(pp)].slot[size_t(j)];
                if (o.kind != Slot::Param) continue;
                const Param& r = params[size_t(o.target)];
                if (r.routine[0] == q.routine[0] && r.routine[1] == q.routine[1] && r.min == q.min && r.max == q.max && r.text == q.text) {
                    sl.kind = Slot::Param;
                    sl.target = o.target;
                    return;
                }
            }
        // its texts across its range: a list of names, a bar, or numbers
        HostSide::State sel;
        s.save(sel);
        const int n = q.max - q.min + 1;
        std::vector<std::string> texts;
        bool bar = false;
        const int step = n <= kMaxListed ? 1 : (n + 63) / 64;
        for (int v = q.min; v <= q.max; v += step) {
            bool b = false;
            texts.push_back(show(s, v, nullptr, &b));
            bar = bar || b;
        }
        if (step > 1) texts.push_back(show(s, q.max));
        s.restore(sel);
        q.prefix = common_prefix(texts, q.text);
        // numbers: every text starts with one, but for an end or two the unit spells (a decay's infinity),
        // or nine in ten do (a table of times)
        int words = 0;
        bool digits_any = false;
        for (auto& t : texts) {
            const std::string v = value_text(q, t);
            words += !starts_number(v);
            for (char c : v) digits_any = digits_any || (c >= '0' && c <= '9');
        }
        const bool ends_only = !texts.empty() && words <= int(!starts_number(value_text(q, texts.front()))) + int(!starts_number(value_text(q, texts.back())));
        const bool numbers = words == 0 || (texts.size() > 16 && ends_only) || (texts.size() > 16 && words * 10 <= int(texts.size()));
        if (numbers) q.kind = Param::Number;
        else if (!digits_any && (bar || distinct(texts) * 2 < texts.size())) q.kind = Param::Bar;   // a picture of a position
        else if (step == 1) {
            q.kind = Param::List;
            for (auto& t : texts) q.names.push_back(value_text(q, t));
        } else {
            q.kind = Param::Number;
        }
        sl.kind = Slot::Param;
        sl.target = int(params.size());
        params.push_back(q);
    }

    static size_t distinct(std::vector<std::string> v) {
        std::sort(v.begin(), v.end());
        return size_t(std::unique(v.begin(), v.end()) - v.begin());
    }
    static bool starts_number(const std::string& v) {
        size_t i = 0;
        if (i < v.size() && (v[i] == '-' || v[i] == '+')) i++;
        return i < v.size() && ((v[i] >= '0' && v[i] <= '9') || (v[i] == '.' && i + 1 < v.size() && v[i + 1] >= '0' && v[i + 1] <= '9'));
    }
    // The part of the texts that stays put while the value changes, cut back to the end of a word and
    // its ':' or '=' (the name, "predelay =", "left pitch:"), or "" when the text has no fixed name.
    static std::string common_prefix(const std::vector<std::string>& texts, const std::string& first) {
        std::string c = first;
        for (auto& t : texts) {
            size_t i = 0;
            while (i < c.size() && i < t.size() && c[i] == t[i]) i++;
            c.resize(i);
        }
        const size_t colon = c.find_first_of(":=<");
        if (colon != std::string::npos) return c.substr(0, colon + 1);
        // a word that ends where the value starts ("loop feedback-100 %", "loop feedback  25 %")
        auto letter = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); };
        if (!c.empty() && letter(c.back())) {
            bool ends = true;
            for (auto& t : texts) ends = ends && (t.size() == c.size() || !letter(t[c.size()]));
            if (ends && c.find(' ') != std::string::npos) return c;
        }
        // no ':' or '=': up to the last space before the first change, if what stays holds a word
        const size_t sp = c.rfind(' ');
        if (sp == std::string::npos) return "";
        const std::string w = c.substr(0, sp + 1);
        for (char ch : w)
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) return w;
        return "";
    }

    // Row names: the LCD's own name for the parameter (its line-1 text before ':' or '=': "left delay",
    // "decay open"), or its soft key's label where line 1 has none; a toggle by its label's name part
    // ("sust" of "sust=off"). Where two would share a name, their soft keys' labels, then the submenu.
    void name_params() {
        for (auto& p : params) {
            std::string n;
            if (p.kind == Param::Toggle) {
                const size_t eq = p.label.find('=');
                n = eq == std::string::npos ? p.label : p.label.substr(0, eq);
                while (!n.empty() && n.front() == '-') n.erase(0, 1);
                while (!n.empty() && n.back() == '-') n.pop_back();
            } else {
                n = p.prefix;
                while (!n.empty() && (n.back() == ':' || n.back() == '=' || n.back() == '<' || n.back() == ' ')) n.pop_back();
                n = squeeze(n);
                if (n.empty() || n.size() < 2) n = p.label;
            }
            p.name = squeeze(n);
        }
        auto dups = [&](std::vector<int>& out) {
            std::map<std::string, std::vector<int>> by;
            for (size_t i = 0; i < params.size(); i++) by[params[i].name].push_back(int(i));
            out.clear();
            for (auto& [n, v] : by)
                if (v.size() > 1) out.insert(out.end(), v.begin(), v.end());
            return !out.empty();
        };
        std::vector<int> d;
        // toggles that share a name: by the first word of the page's first other row ("left", "right")
        if (dups(d))
            for (int i : d) {
                auto& p = params[size_t(i)];
                if (p.kind != Param::Toggle) continue;
                for (auto& o : params)
                    if (&o != &p && o.kind != Param::Toggle && o.menu == p.menu && o.page == p.page) {
                        const std::string w = o.name.substr(0, o.name.find(' '));
                        if (w != p.name) p.name = w + " " + p.name;
                        break;
                    }
            }
        if (dups(d))
            for (int i : d)
                if (params[size_t(i)].kind != Param::Toggle) params[size_t(i)].name = squeeze(params[size_t(i)].label);
        if (dups(d))
            for (int i : d) {
                auto& p = params[size_t(i)];
                const size_t gt = p.where.rfind("> ");
                const std::string last = gt == std::string::npos ? p.where : p.where.substr(gt + 2);
                if (!last.empty()) p.name = last + " " + p.name;
            }
        if (dups(d)) {
            std::map<std::string, int> seen;
            for (int i : d) {
                auto& p = params[size_t(i)];
                const int k = ++seen[p.name];
                if (k > 1) p.name += " " + std::to_string(k);
            }
        }
    }
};

}  // namespace h3000
