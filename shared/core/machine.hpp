// What a machine plugin provides to the kit, JUCE-free. One kit::Machine is one booted unit: the
// emulator behind a rate bridge, with its own control/audio hand-offs.
//
// Threads (kit::Host keeps to these):
//   control  boot (MachineType::boot), prepare(), set_params(), readouts(), presets(), state().
//            Never two at once (Host holds one mutex for all of them), never on the audio thread but in an
//            offline render (Host::render_block(), between process() calls), so none may wait for audio.
//            set_params() may run concurrently with process(): the machine hands its results to
//            the audio side itself (kit::Mailbox), and may take milliseconds (firmware runs).
//   audio    process(), and midi() before it for a machine that takes MIDI. Never blocks,
//            allocates or prints. Before the first prepare() it is not called.
// prepare() is never concurrent with process().
#pragma once
#include "panel.hpp"
#include "roms.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kit {

struct Param {
    enum Kind { Int, Choice, Bool, Float };
    std::string id, name;
    Kind kind = Int;
    float min = 0, max = 1, def = 0;
    std::vector<std::string> choices;   // Choice: the names (min = 0, max = size - 1)
    std::string unit;                   // Float/Int: shown after the value when no readout
    std::string help;                   // the editor's tooltip: what the control does (describe())
    std::string group, short_name;      // the editor's box for it, and its name there (group())
    int group_pos = 0;                  // its place in the box: the order group() lists them in
    std::string section;                // a sub-heading inside the box, drawn above the first of a run that shares it
    bool momentary = false;             // Bool: a push button, on while held (momentary())
    std::string button;                 // its label
    bool tempo_sync = false;            // a time (ms) or rate (Hz) the host tempo may set (tempo_sync())
    double sync_unit = 1;               // tempo_sync: real ms (or Hz) in one ms (or Hz) of the unit's own count
    float (*sync_code)(double ms, float by) = nullptr;   // tempo_sync on a coded time (tempo_sync_code())
    double (*sync_ms)(float code, float by) = nullptr;   // ... and the unit's ms a code gives, back again
    float (*sync_max)(float by) = nullptr;   // tempo_sync: the most the unit takes where a setting limits it (tempo_sync_max())
    std::string sync_by;                // ... the parameter whose value picks the code's table, or the limit (the program)
    bool sync_listed = false;           // tempo_sync on a time the machine lists itself (tempo_sync_listed())
    bool soft = false;                  // a slot the machine's setting gives its meaning (soft()): named by
                                        // Readouts::label
    bool hidden = false;                // a host parameter the editor never shows (one that does nothing on this computer)
    bool no_default = false;            // no value is a fitting default (a setting whose meaning is the loaded program's): double-click does not reset it
    bool listed = false;                // Int: its values are names the machine gives (Readouts::choices), such
                                        // as programs by name: a list, left out while there are none to show
    std::vector<std::string> choice_columns;   // Choice: its menu's columns, a heading per name (Columns)
};

// A box in the editor for related controls (a channel's), two boxes to a row in Info::groups order,
// the controls named shorter inside it, in the order listed: group(i.params, "Channel A", {{"delayA", "Delay"}, ...}).
inline void group(std::vector<Param>& params, const char* name,
                  std::initializer_list<std::pair<const char*, const char*>> members) {
    int pos = 0;
    for (auto& [id, short_name] : members) {
        for (auto& p : params)
            if (p.id == id) p.group = name, p.short_name = short_name, p.group_pos = pos;
        pos++;
    }
}

// Bool controls that are push buttons on the hardware, on while held: {{"id", "button label"}, ...}.
inline void momentary(std::vector<Param>& params, std::initializer_list<std::pair<const char*, const char*>> buttons) {
    for (auto& [id, label] : buttons)
        for (auto& p : params)
            if (p.id == id) p.momentary = true, p.button = label;
}

// Times in ms, or rates in Hz (one cycle per note), that may follow the host tempo: each gets a
// Sync menu (Free or a note value). `unit`: how many real ms (or Hz) one of the unit's own is, where
// its count is not a true millisecond: the DRE-2000's ms is 32 frames at 31,468.75 Hz, so
// unit = 32000 / 31468.75 (1.0169), and a quarter note at 120 BPM sets it to 492, which lasts 500 ms.
inline void tempo_sync(std::vector<Param>& params, std::initializer_list<const char*> ids, double unit = 1.0) {
    for (auto* id : ids)
        for (auto& p : params)
            if (p.id == id) p.tempo_sync = true, p.sync_unit = unit;
}

// Times the unit keeps as codes, not ms (a predelay knob's 16 steps, a firmware byte): `code(ms, by)`
// gives the code whose time comes nearest `ms`, in the unit's own ms (`unit` as tempo_sync's), where
// `by` is the value of the parameter `by_id` when the code's table depends on it (the program), 0 when
// none is named. `ms_of(code, by)` is the way back: the time a code gives.
inline void tempo_sync_code(std::vector<Param>& params, std::initializer_list<const char*> ids,
                            float (*code)(double ms, float by), double (*ms_of)(float code, float by),
                            const char* by_id = nullptr, double unit = 1.0) {
    tempo_sync(params, ids, unit);
    for (auto* id : ids)
        for (auto& p : params)
            if (p.id == id) p.sync_code = code, p.sync_ms = ms_of, p.sync_by = by_id ? by_id : "";
}

// Synced times the unit holds to less than the parameter's range on some values of the parameter `by_id`
// (a program's longest predelay, the memory fitted): `most(by)` gives the limit for its value.
inline void tempo_sync_max(std::vector<Param>& params, std::initializer_list<const char*> ids, float (*most)(float by),
                           const char* by_id) {
    for (auto* id : ids)
        for (auto& p : params)
            if (p.id == id) p.sync_max = most, p.sync_by = by_id;
}

// A soft slot that is a time in some of the machine's settings and not in others (the delay of one
// algorithm, the level of the next): its times come from the machine, as they stand now, through
// Readouts::Choice::sync_values and sync_times. While it lists none the slot is no time, its Sync menu
// goes, and a sync set on it goes off (the processor holds its value meanwhile, so nothing is sent); a
// sync set on it also goes off when the list changes (another algorithm in its unit). Synced values
// for these are worked out by the plugin's timer (the message thread), so a tempo change reaches them
// on its next tick (a tenth of a second), not the next block.
inline void tempo_sync_listed(Param& p) { p.tempo_sync = true, p.sync_listed = true; }

// The value a tempo-synced parameter takes for a note `beats` quarter notes long at `bpm`: a time
// (ms) is the note's length, a rate (Hz) one cycle per note, in the unit's own count (sync_unit, or
// `unit` where the machine's setting gives it: Readouts::sync_unit), or the code nearest that time
// (sync_code, given `by`, the value of sync_by); within the parameter's range and below `top` where
// the machine's setting sets a lower limit (Readouts::Choice::top, sync_max), whole for an Int or a Choice.
inline double synced_wanted(const Param& p, double bpm, double beats, double unit) {
    return (p.unit == "Hz" ? bpm / 60.0 / beats : 60000.0 / bpm * beats) / (unit > 0 ? unit : p.sync_unit);
}
inline double synced_top(const Param& p, float by, float top) {
    double hi = top >= p.min && top < p.max ? double(top) : double(p.max);
    if (p.sync_max) hi = std::clamp(double(p.sync_max(by)), double(p.min), hi);
    return hi;
}
inline float synced_value(const Param& p, double bpm, double beats, float by = 0, double unit = 0, float top = -1) {
    const double x = synced_wanted(p, bpm, beats, unit);
    float v = float(std::clamp(p.sync_code ? double(p.sync_code(x, by)) : x, double(p.min), synced_top(p, by, top)));
    if (p.kind == Param::Int || p.kind == Param::Choice) v = std::round(v);
    return v;
}
// Whether `x` lies past the ends lo and hi by more than the rounding to a step there (half of it: `lo_step`
// and `hi_step`, the steps next to each end).
inline bool past_ends(double x, double lo, double hi, double lo_step, double hi_step) {
    return x < lo - lo_step / 2 - 1e-6 || x > hi + hi_step / 2 + 1e-6;
}
// Whether the unit reaches the note at all: false where synced_value() stopped at the end of the range
// (the T2 of a DRE-2000 at 499 ms for a half note), not where it only rounded to the unit's nearest step.
inline bool synced_fits(const Param& p, double bpm, double beats, float by = 0, double unit = 0, float top = -1) {
    const double x = synced_wanted(p, bpm, beats, unit), lo = p.min, hi = synced_top(p, by, top);
    if (p.sync_code && p.sync_ms) {
        const double a = p.sync_ms(float(lo), by), b = p.sync_ms(float(hi), by);
        double up = 0, down = 0;   // the steps next to each end, past codes that give the end's own time (the DN780's ADT: a code pair a ms)
        for (double c = lo + 1; c <= hi && !(up > 0); c++) up = p.sync_ms(float(c), by) - a;
        for (double c = hi - 1; c >= lo && !(down > 0); c--) down = b - p.sync_ms(float(c), by);
        return !past_ends(x, a, b, up, down);
    }
    if (p.kind == Param::Int || p.kind == Param::Choice) return !past_ends(x, lo, hi, 1, 1);
    return !past_ends(x, lo, hi, lo * 0.01, hi * 0.01);   // a Float: within half a percent
}
// A listed time (tempo_sync_listed()): the index of the entry in `times` (rising) nearest `x`, or -1
// when there are none.
inline int nearest_listed(const std::vector<float>& times, double x) {
    if (times.empty()) return -1;
    const auto it = std::lower_bound(times.begin(), times.end(), float(x));
    if (it == times.begin()) return 0;
    if (it == times.end()) return int(times.size()) - 1;
    const int k = int(it - times.begin());
    return x - double(times[size_t(k - 1)]) <= double(times[size_t(k)]) - x ? k - 1 : k;
}
// Its value for a note, as synced_value()'s: the listed value whose time comes nearest the note's.
// NaN when it lists none.
inline float listed_value(const Param& p, const std::vector<float>& values, const std::vector<float>& times, double bpm,
                          double beats) {
    const double x = p.unit == "Hz" ? bpm / 60.0 / beats : 60000.0 / bpm * beats;
    const int k = values.size() == times.size() ? nearest_listed(times, x) : -1;
    return k < 0 ? std::nanf("") : values[size_t(k)];
}
// Whether the list reaches the note, as synced_fits(). A list of none has nothing to miss.
inline bool listed_fits(const Param& p, const std::vector<float>& times, double bpm, double beats) {
    const size_t n = times.size();
    if (n == 0) return true;
    const double x = p.unit == "Hz" ? bpm / 60.0 / beats : 60000.0 / bpm * beats;
    return !past_ends(x, times[0], times[n - 1], n > 1 ? double(times[1]) - times[0] : 0, n > 1 ? double(times[n - 1]) - times[n - 2] : 0);
}
// The listed entry a value stands for: the index of the value nearest `v` in `values` (rising), or -1.
inline int listed_entry(const std::vector<float>& values, float v) { return nearest_listed(values, v); }

// The code nearest `ms` in a table of the unit's own times, in code order (a helper for sync_code).
template <size_t N>
inline float nearest_code(const double (&ms_of)[N], double ms) {
    size_t best = 0;
    for (size_t i = 1; i < N; i++)
        if (std::abs(ms_of[i] - ms) < std::abs(ms_of[best] - ms)) best = i;
    return float(best);
}
// ... and the time of a code in it (for sync_ms).
template <size_t N>
inline double code_ms(const double (&ms_of)[N], float code) {
    return ms_of[size_t(std::clamp(int(std::lround(code)), 0, int(N) - 1))];
}

// Soft parameters: slots whose meaning the machine's current setting gives (an algorithm's parameter
// list, as on a unit with one knob and a parameter number). The editor names each by its
// Readouts::label and gives its box a wider name column; the host shows "label value" as its text
// while the value is the current one. Its host name stays the table's, as hosts key automation by it.
// With Info::hide_unused the slots the setting does not use (readout "") leave the editor; a slot whose
// values are names gets a list through Readouts::choices (`values` maps them onto a Float slot).
inline void soft(std::vector<Param>& params, std::initializer_list<const char*> ids) {
    for (auto* id : ids)
        for (auto& p : params)
            if (p.id == id) p.soft = true;
}

// Tooltips by parameter id, after the table: describe(i.params, {{"decay", "..."}, ...}).
inline void describe(std::vector<Param>& params, std::initializer_list<std::pair<const char*, const char*>> help) {
    for (auto& [id, text] : help)
        for (auto& p : params)
            if (p.id == id) p.help = text;
}

// A long list's menu in columns, as the unit groups its items (user and ROM banks, banks of 8, octaves,
// effect types): a heading per item, as many as there are items. Items with the same heading are shown
// together under it ("" = no heading), the headings in the order each first comes in the list, the items
// in theirs (grouped()); a list whose headings already run in blocks is shown as it is. Empty: the
// editor's own columns, as even as the screen's height needs.
using Columns = std::vector<std::string>;

// The order a menu shows a list with these headings in: the items gathered under their headings, the
// headings in the order each first comes (those `heads` names first, in its order: Info::column_order),
// each group's items in list order.
inline std::vector<size_t> grouped(const Columns& c, const Columns& heads = {}) {
    std::vector<size_t> order, first(c.size());
    order.reserve(c.size() + heads.size());
    for (const auto& h : heads)
        for (size_t k = 0; k < c.size(); k++)
            if (c[k] == h) order.push_back(k);
    if (!order.empty()) {   // the rest after them, as below
        std::vector<bool> placed(c.size());
        for (size_t k : order) placed[k] = true;
        std::vector<size_t> rest;
        for (size_t k : grouped(c))
            if (!placed[k]) rest.push_back(k);
        order.insert(order.end(), rest.begin(), rest.end());
        return order;
    }
    for (size_t k = 0; k < c.size(); k++) {
        first[k] = k;
        for (size_t j = 0; j < k; j++)
            if (c[j] == c[k]) {
                first[k] = first[j];
                break;
            }
    }
    for (size_t g = 0; g < c.size(); g++)
        if (first[g] == g)
            for (size_t k = g; k < c.size(); k++)
                if (first[k] == g) order.push_back(k);
    return order;
}

// Columns for n items, each column given by its first item and heading: columns(201, {{0, "User 00-49"},
// {51, "ROM 50-99"}, ...}), in item order.
inline Columns columns(size_t n, std::initializer_list<std::pair<size_t, std::string>> heads) {
    Columns c(n);
    std::string at;
    auto h = heads.begin();
    for (size_t k = 0; k < n; k++) {
        while (h != heads.end() && h->first <= k) at = h->second, ++h;
        c[k] = at;
    }
    return c;
}

struct Preset {
    std::string name;
    std::vector<float> values;   // plain values for the first values.size() params, in table order; NaN = leave it
    float mix = -1;              // the kit's wet/dry in % (e.g. 30 for an echo), < 0 = leave it
    std::string column;          // the presets menu's column it goes in, as Columns (a heading per preset)
    // The presets menu it goes in: "" the one menu most machines have. A machine whose presets name menus gets a
    // box for each, side by side in the order each name first comes, that name shown while it holds none of them.
    std::string menu;
    std::string shown;           // the box's text while the parameters hold it, where its name is not enough
};

// What the machine shows besides its parameters, refreshed after each set_params().
struct Readouts {
    // per parameter, in table order: the machine's own text for the value (e.g. the firmware's
    // display digits), "" = the parameter does nothing in this setting; only spaces = it is in use and
    // its control says it all (a switch), so nothing is shown beside it
    std::vector<std::string> param;
    // per parameter, in table order: a soft parameter's name in the current setting ("Decay"), or "" =
    // the table's (Param::short_name or name). Read only for Param::soft; may be left empty.
    std::vector<std::string> label;
    std::string panel;    // the front panel's display as text, or "" (for tests and logs; the editor does not show it)
    std::string status;   // a line for the user (program, warnings), or ""
    // Optional, per parameter in table order: what the editor offers for it now, where the machine
    // knows better than the parameter's fixed range (a firmware whose settings change with its
    // program). The same pointer while nothing in it changes, so the editor rebuilds only then.
    struct Choice {
        int top = -1;                     // the highest plain value that does anything now; -1: the parameter's max
        std::vector<std::string> names;   // a name for each plain value from the parameter's min: shown as a list
        std::vector<float> values;        // or, as long as names, the plain value each name stands for (a Float
                                          // slot whose range the setting maps onto: soft parameters)
        std::optional<std::string> section;   // the sub-heading over it now, in place of Param::section
        bool meter = false;   // a value the unit measures (a compressor's gain change): its readout alone, no control
        Columns columns;      // its menu's columns: a heading per name, or empty
        // a listed time (Param::sync_listed): each plain value it takes now and the real ms (Hz) that gives,
        // both rising; empty: it is no time now
        std::vector<float> sync_values, sync_times;
    };
    std::shared_ptr<const std::vector<Choice>> choices;
    // Optional, per parameter in table order: for a tempo-synced parameter whose step the machine's
    // setting decides (an algorithm whose delay counts 2 ms a step, another's 1), the real ms (or Hz)
    // in one step now; 0 or missing: Param::sync_unit; NaN: not known now (a memory is loading, which
    // may change it): the synced value waits as it is. A synced value also stays at or below its
    // Choice::top, so the unit is never asked for more than it takes. For a listed time
    // (Param::sync_listed) only NaN counts: its list is not known now, and Choice::sync_times is not
    // to be read.
    std::vector<double> sync_unit;
    // Optional, per parameter: the highest value a synced time takes now where Choice::top does not say it (a limit
    // of the unit's own that leaves the control its whole range: the DN780's predelay by room size); -1: none.
    std::vector<float> sync_top;
    // Info::units: how the processors are joined now, as shared/core/routing.hpp reads it ("In:A>B:Out"), or "" (no
    // drawing); per Units::Unit, what its card says where its program's list is not shown ("joined to C"), or "".
    std::string routing;
    std::vector<std::string> unit_notes;
};

class Machine {
public:
    virtual ~Machine() = default;

    // ---- control thread ----
    // Allocates. host_rate in Hz, max_block the host's largest block.
    virtual void prepare(int host_rate, int max_block) = 0;
    // All parameter values (plain), in table order; called with the full set whenever any changes,
    // and once before the machine is first heard.
    virtual void set_params(const std::vector<float>& values) = 0;
    // Host samples from input to output (rounded); valid after prepare().
    virtual long latency() const = 0;
    virtual Readouts readouts() const { return {}; }
    // true if the readouts change on their own (a machine set by typing keys shows the result only
    // once the firmware has taken them): the host then refreshes them every ~50 ms, not only after
    // set_params().
    virtual bool live_readouts() const { return false; }
    // How long the machine rings on after its input stops, in seconds, in the settings it now holds
    // (infinity: for good, e.g. a freeze). The plugin tells the host, which uses it for bounces and
    // for when to stop processing. Negative: no figure of its own, Info::tail_seconds stands.
    virtual double tail_seconds() const { return -1; }
    // Factory presets known once booted (e.g. read from the firmware's own table).
    virtual std::vector<Preset> presets() const { return {}; }
    // The next set_params() sets a preset (Host::apply_preset; `values` its Preset::values, NaN where it names
    // none). A machine whose settings hang together (a recall that also loads a chip) may take every value the
    // preset names as asked for, even one the host already held.
    virtual void preset_named(const std::vector<float>& /*values*/) {}
    // Machine state for the session beyond the parameters (e.g. battery RAM), handed back to boot.
    virtual std::string state() const { return {}; }

    // ---- hardware panel (panel.hpp; only for a machine whose Info::panel has elements) ----
    // A panel key went down or up (PanelElement::id of a Key). Holds and chords are the caller's:
    // every down gets its up, in any order, any number held at once. The machine queues it for
    // whichever thread runs the emulation and keeps a press down long enough for the firmware's
    // scan to see it, however short the click. Control thread (Host's worker).
    virtual void panel_key(int /*id*/, bool /*down*/) {}
    // A panel pot or switch that is not a host parameter (PanelInput::id), in its min..max.
    // Called with every input's value once after boot, then on each change. Control thread.
    virtual void panel_input(int /*id*/, float /*value*/) {}
    // What the panel shows now. Control thread; the Host's worker polls it ~30 times a second.
    virtual PanelState panel() const { return {}; }
    // What PanelState::adopt means for this machine.
    //   false  the machine already holds those settings (its firmware took the keys): the host
    //          writes them into its parameters and does not send them back, so nothing is retyped.
    //   true   the panel only asks for them: the machine takes a setting when it comes back
    //          through set_params(), so the host calls set_params() once it has adopted them.
    virtual bool adopt_through_params() const { return false; }
    // With adopt_through_params() false: the host has written PanelState::adopt into its parameters
    // (`values`, all of them, in table order) and will not send them through set_params(). A machine
    // that compares set_params() with what the host last sent, to tell the host's own moves, takes
    // these as what the host last sent, or it would hear the adopted values as edits the next time
    // set_params() comes (a memory chosen after it would load with the old one's settings).
    virtual void adopted(const std::vector<float>& /*values*/) {}

    // ---- audio thread ----
    // in: Info::inputs channel pointers (the host's channels mixed down when inputs = 1).
    // in and out may alias.
    virtual void process(const float* const* in, float* out_l, float* out_r, int n) = 0;
    // MIDI from the host (only for a machine whose Info::midi_input is set): one event's raw bytes
    // (a message, or a SysEx as the host gave it), `offset` host samples after the start of the
    // next process() call, which follows. Any number per block, in time order. A machine behind a
    // rate bridge stamps it with RateBridgeT::internal_time(offset) and keeps it in a kit::MidiQueue
    // (midi.hpp) for its render. Never blocks or allocates.
    virtual void midi(const uint8_t* /*bytes*/, int /*n*/, int /*offset*/) {}
};

struct Info {
    std::string name;          // shown in the editor
    std::string state_tag;     // root of the saved state; never change it after release
    std::string settings_name; // folder/file for remembered ROM paths (Application Support)
    std::string rom_env;       // environment variable naming a ROM folder, e.g. "DN780_ROMPATH"
    int inputs = 2;            // 1 = the host's input mixed to mono
    double tail_seconds = 5;
    std::vector<Param> params;
    std::vector<RomSpec> roms; // empty: the unit has no ROMs (the plugin boots it at once, no ROM button)
    std::string about;         // one or two lines for the editor (what it is, non-affiliation)
    PanelLayout panel;         // the front panel for hardware mode; no elements = easy mode only
    std::vector<std::string> groups;   // the editor's boxes in order (Param::group), two to a row
    std::string mix_group;             // the box for the kit's Mix control, if any
    bool own_mix = false;   // the unit mixes direct and effect itself (its own knobs): no kit Mix, one wet/dry
    // The unit is played from MIDI (notes, controllers): the plugin takes MIDI from the host and hands
    // it to Machine::midi(). Needs MIDI_INPUT in add_machine_plugin(...) as well (kit.cmake).
    bool midi_input = false;
    // The editor leaves out the controls whose readout is "" (the machine's way of saying a control
    // does nothing now, e.g. a setting the running program lacks) and the boxes left empty, instead
    // of dimming them; the layout follows as that changes.
    bool hide_unused = false;
    // The order of the headings in the machine's menus in columns (grouped()): those named here first, in
    // this order (the H3000's preset types), the rest after them as they first come. Empty: as they come.
    Columns column_order;
    // A window that holds still (with hide_unused, where the rows shown change with the program): the easy
    // controls' window is at least easy_min_w x easy_min_h points and never shrinks while it is open, its rows
    // at the top and the presets bar at its foot, so the presets' arrows stay put from one preset to the next.
    bool steady_window = false;
    int easy_min_w = 0, easy_min_h = 0;
    // Pages of boxes: buttons at the top choose one; a box whose name starts with a page's prefix
    // shows only on that page (its name shown without the prefix), the other boxes always.
    // With hide_unused, a page none of whose boxes has a row shown leaves the bar (a unit joined to
    // another), and the first page with rows is shown in its place.
    struct Page {
        std::string label, prefix;
    };
    std::vector<Page> pages;
    // Boxes as wide as two (Param::group names, prefix included): their rows run down the left half,
    // then the right, so one long list (an algorithm's parameters) reads in order. Such a box goes
    // under everything before it, the boxes after it under it.
    std::vector<std::string> wide_groups;
    // The columns a wide box runs down: 2, or 3 (three narrower ones, the window 1510 points wide: the H3000's
    // parameters, up to 45 to a page).
    int wide_columns = 2;
    // A unit of several processors joined by a routing (the DP/Pro's two ESPs, the DP/4's four units). In the easy
    // controls the box Units::group is a strip across the window over the page buttons: its first line (first_line,
    // else its first two rows); under it a card per processor, per_row to a line (its label, which shows its first
    // page; its program, Unit::runs's list, or where that is not shown Readouts::unit_notes; its Bypass and Solo
    // switches, each where its parameter is in use); beside these the routing drawn (Readouts::routing,
    // shared/core/routing.hpp), each processor dimmed while it is silenced (its Bypass on, or another's Solo on and
    // its own off); its other rows across the bottom, three to a line. Unit::bypass and solo are in no box. What
    // Bypass and Solo do is the machine's. Shown while a machine runs (without one the box is a box as any other).
    struct Units {
        std::string group;                    // the box (Param::group) that is the strip; Unit::runs belong to it
        std::vector<std::string> first_line;  // parameter ids on the first line (the kit's Mix: "mix"), or the box's first two rows
        int per_row = 2;                      // cards to a line
        struct Unit {
            std::string label, tag;           // on its card ("ESP-A") and in the routing ("A": one letter)
            std::string runs, bypass, solo;   // parameter ids: its program (a list), its Bypass and Solo (Bools)
            int page = -1;                    // the page (Info::pages index) its label shows; pages whose label starts
                                              // with its label are its own (its card is marked while one shows)
        };
        std::vector<Unit> units;
    };
    Units units;
};

struct MachineType {
    Info info;
    // A booted machine, or nullptr and *err. `state` is from a saved session (Machine::state), or "".
    std::unique_ptr<Machine> (*boot)(const RomSet& roms, const std::string& state, std::string* err) = nullptr;
};

}  // namespace kit
