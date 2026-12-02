// check_machine ROM_DIR: the DP/2 machine, JUCE-free.
//
// The editor's size is checked by the kit's shot tool, not here (it needs JUCE). Every page with a button and
// the hardware view must fit 1512 x 900 pt, for every program and with no ROMs; each exits 1 if not:
//   DP2_ROMPATH=ROM_DIR dp2_editor_shot fit=1512x900 sweep=program:0:99
//   env -u DP2_ROMPATH CFFIXED_USER_HOME="$(mktemp -d)" dp2_editor_shot fit=1512x900
// (dp2_editor_shot: build-dir/dp2/dp2_editor_shot_artefacts/Release/dp2_editor_shot)
//
//   1. programs loaded through the OS by program change, read back from its display;
//   2. an impulse through the host at 48 kHz: the reverb is heard, at what level, for how long;
//   3. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   4. a live program change while audio runs: how long until the display shows it;
//   5. the hardware panel: its keys, LEDs and pots against the ids the machine knows; a program picked as
//      on the unit (the data knob, then SELECT), adopting it, SYSTEM/MIDI and back, EDIT and the knob,
//      and the battery RAM across a reboot; the rear panel's footswitch codes (as the OS assigns them, then
//      reassigned on their SYSTEM/MIDI pages); the "1 src" and "2 src" LEDs;
//   6. the easy controls: the preset menu and the Program list (the 100 names the unit holds), the
//      units' parameter slots (named from the catalog of every algorithm, whose entries all fit the 24
//      slots, the 24th, FuzzBox's alone, seen working through a battery copy that puts it in a program;
//      across all 100 programs and at once on a program change; values alone; set through the OS
//      and heard, offered back after a load; GainChange, a live meter the page drawer cannot read,
//      hidden; the entries whose values are names as lists, their names the OS's own and each name
//      setting the value it stands for; the rows every setting has never blank, unit B's bypass rows
//      hidden while one 2U algorithm runs on both units), a configuration from the panel (CONFIG,
//      SELECT, the knob, SELECT) and WRITE/CANCEL, bypass and its mode (dry or silent, heard; a program
//      load keeps it), the latency the host is told (an impulse with both units bypassed after the boot, at
//      three rates), the INPUT 1, INPUT 2 and OUTPUT pots (input 2 heard on a stereo configuration, a
//      pot move keeping a configuration from the panel), no allocation while they change, and a saved
//      session keeping the edits. Every catalog label is from the OS's words (none empty or numbered).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dp2_machine.hpp"
#include "../plugin/dp2_panel.hpp"
#include "../core/catalog.h"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <set>

namespace {

const kit::MachineType& T() { return dp2plug::machine_type(); }

int param(const char* id) {
    const auto& ps = T().info.params;
    for (size_t i = 0; i < ps.size(); i++)
        if (ps[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id);
    std::exit(2);
}
// The units' slots: k = 0-23 is entry k + 1, ids a01-a24 / b01-b24 (24 comes after the rest of the ids).
constexpr int kS = 24;
int S(int u, int k) {
    static const std::vector<int> ix = [] {
        std::vector<int> v;
        for (int uu = 0; uu < 2; uu++)
            for (int kk = 0; kk < kS; kk++) {
                char id[8];
                std::snprintf(id, sizeof id, "%c%02d", uu ? 'b' : 'a', kk + 1);
                v.push_back(param(id));
            }
        return v;
    }();
    return ix[size_t(u * kS + k)];
}
// Parameter i as a slot: its unit and k, or false.
bool slot_of(int i, int* u, int* k) {
    for (int uu = 0; uu < 2; uu++)
        for (int kk = 0; kk < kS; kk++)
            if (S(uu, kk) == i) return *u = uu, *k = kk, true;
    return false;
}
std::vector<int> all_slots() {
    std::vector<int> v;
    for (int u = 0; u < 2; u++)
        for (int k = 0; k < kS; k++) v.push_back(S(u, k));
    return v;
}
// Every parameter at its default, the program set.
std::vector<float> vals(int program) {
    std::vector<float> v;
    for (auto& p : T().info.params) v.push_back(p.def);
    v[0] = float(program);
    return v;
}

struct Run {
    std::vector<float> l, r;
};

// An impulse (0.5, both inputs) at sample 100 through a fresh host at 48 kHz on `program`.
Run impulse(const kit::RomSet& roms, int program, double seconds) {
    kit_test::Params p(T().info);
    p.v[0].store(float(program));
    kit::Host* hp = nullptr;
    kit_test::render(T(), roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    const int total = int(seconds * 48000);
    std::vector<float> in(size_t(total), 0.0f);
    in[100] = 0.5f;
    Run o{std::vector<float>(size_t(total)), std::vector<float>(size_t(total))};
    for (int a = 0; a < total; a += 512) {
        const int n = std::min(512, total - a);
        const float* ins[2] = {in.data() + a, in.data() + a};
        h->process(ins, o.l.data() + a, o.r.data() + a, n);
    }
    return o;
}

float peak(const std::vector<float>& x, size_t from = 0, size_t to = SIZE_MAX) {
    float m = 0;
    for (size_t i = from; i < std::min(to, x.size()); i++) m = std::max(m, std::fabs(x[i]));
    return m;
}

// Seconds until the output stays 60 dB under its peak, or under 4 LSB of the unit's 16-bit output,
// about its own steady level: the fixed-point loops leave a few LSB of DC once they have had a signal
// (5-9 LSB on programs 0, 2 and 30), which the unit's output coupling blocks and no tail covers.
double ring(const Run& o) {
    const float ref = std::max(peak(o.l), peak(o.r)), floor = std::max(ref * 1e-3f, 4.0f / 32768.0f);
    auto dc = [](const std::vector<float>& x) {
        const size_t from = x.size() - std::min(x.size(), size_t(48000));
        double s = 0;
        for (size_t i = from; i < x.size(); i++) s += x[i];
        return float(s / double(x.size() - from));
    };
    const float dl = dc(o.l), dr = dc(o.r);
    size_t last = 0;
    for (size_t i = 0; i < o.l.size(); i++)
        if (std::max(std::fabs(o.l[i] - dl), std::fabs(o.r[i] - dr)) > floor) last = i;
    return double(last) / 48000.0;
}

// What the slots should be named: a catalog made here from the ROMs, as the machine makes its own, and
// each program's algorithms from its record (0-49 in the battery RAM at $2000+$9F6+$57n, 50-99 in the
// code EPROM's bank $18; the name, then unit A's value block, then B's, each beginning with its algorithm).
struct Reference {
    std::vector<uint8_t> u28, u27;
    std::string bat;
    std::unique_ptr<dp2::PageReader> reader;
    dp2::Catalog catalog;
    Reference(const kit::RomSet& roms, const std::string& battery) : u28(roms.bytes(0)), u27(roms.bytes(1)), bat(battery) {
        reader = std::make_unique<dp2::PageReader>(u28.data(), u27.data());
        catalog.build(*reader, reinterpret_cast<const uint8_t*>(bat.data()));
    }
    const uint8_t* block(int n, int u) const {
        const uint8_t* r = n < 50 ? reinterpret_cast<const uint8_t*>(bat.data()) + 0x2000 + 0x09F6 + 0x57 * n
                                  : u27.data() + 0x18 * 0x2000 + 0x09F6 + 0x57 * (n - 50);
        return r + 17 + 0x22 * u;
    }
    int algorithm(int n, int u) const { return block(n, u)[0]; }
    const dp2::CatalogEntry* entry(int n, int u, int k) const {
        const dp2::CatalogAlgorithm* A = catalog.algorithm(algorithm(n, u));
        return A && k + 1 <= A->used ? &A->entry[size_t(k + 1)] : nullptr;
    }
    // unit u's slot k in program n, its page drawn at each value from lo to hi with the rest of the
    // program as it is (both units' value blocks from its record)
    std::vector<std::string> texts(int n, int u, int k, int lo, int hi) const {
        std::vector<std::string> o;
        reader->load(reinterpret_cast<const uint8_t*>(bat.data()));
        reader->use_block(0, block(n, 0));
        reader->use_block(1, block(n, 1));
        for (int v = lo; v <= hi; v++) {
            dp2::PageReader::Field f;
            o.push_back(reader->use_value(u, k + 1, v) && reader->field(u, k + 1, &f) ? f.value : "?");
        }
        return o;
    }
    // the same for the units as the battery holds them (what the OS has loaded)
    std::vector<std::string> texts_now(int u, int k, int lo, int hi) const {
        std::vector<std::string> o;
        reader->load(reinterpret_cast<const uint8_t*>(bat.data()));
        for (int v = lo; v <= hi; v++) {
            dp2::PageReader::Field f;
            o.push_back(reader->use_value(u, k + 1, v) && reader->field(u, k + 1, &f) ? f.value : "?");
        }
        return o;
    }
    // unit u's slot k (0-23) in program n: its label, "" past the algorithm's entries and for a meter
    // (not drawn live: hidden)
    std::string label(int n, int u, int k) const {
        const dp2::CatalogEntry* e = entry(n, u, k);
        return e && e->kind != dp2::CatalogEntry::Meter ? e->label : std::string();
    }
    bool meter(int n, int u, int k) const {
        const dp2::CatalogEntry* e = entry(n, u, k);
        return e && e->kind == dp2::CatalogEntry::Meter;
    }
    // one 2U algorithm on both units: unit B's algorithm has no entries of its own
    bool joined(int n) const {
        const dp2::CatalogAlgorithm *A = catalog.algorithm(algorithm(n, 0)), *B = catalog.algorithm(algorithm(n, 1));
        return A && A->used > 0 && (!B || B->used == 0);
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR\n", argv[0]);
        return 2;
    }
    const auto& t = T();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("ROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    using namespace kit_test;

    std::printf("1. programs by program change, read back from the display\n");
    {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        m->prepare(48000, 512);
        check(m->readouts().panel == "1 Src: Mono In|A:dry ~ B:dry", "after a cold start: [" + m->readouts().panel + "]");
        struct Case {
            int program;
            const char* want;
        };
        // factory copies in the user slots after a cold start (0-29), then ROM presets (30-99)
        const Case cases[] = {{2, "02 Versatile Hall"}, {0, "00 Best Small Space"}, {29, "29 Tight Pop Drums"},
                              {30, "30 Drums in Big Rm"}, {75, "75 Parallel Rooms"},  {99, "99 Old Tape Echo"}};
        for (auto& c : cases) {
            m->set_params(vals(c.program));
            auto r = m->readouts();
            check(r.param[0] == c.want && r.status.empty(),
                  "program " + std::to_string(c.program) + ": [" + r.param[0] + "] display [" + r.panel + "]" +
                      (r.status.empty() ? "" : " (" + r.status + ")"));
        }
        check(m->state().size() == 32768, "machine state = the 32 KB battery RAM");
    }

    std::printf("2. an impulse through the host at 48 kHz\n");
    {
        struct Case {
            int program;
            double min_ring, max_ring;
        };
        const Case cases[] = {{2, 1.0, 11.0}, {0, 0.2, 11.0}, {30, 0.3, 11.0}};
        for (auto& c : cases) {
            Run o = impulse(roms, c.program, 12.0);
            const float pk = std::max(peak(o.l), peak(o.r));
            const double rg = ring(o);
            char b[160];
            std::snprintf(b, sizeof b, "program %d: peak %.3f (L %.3f R %.3f), rung out (60 dB down or 4 LSB) %.2f s after the impulse", c.program,
                          double(pk), double(peak(o.l)), double(peak(o.r)), rg - 100.0 / 48000.0);
            check(pk > 0.01f && rg > c.min_ring && rg < c.max_ring, b);
        }
    }

    std::printf("3. the kit's checks\n");
    {
        Spec spec;
        spec.change_param = 0, spec.change_to = 30.0f, spec.settle_seconds = 2.0;   // Versatile Hall -> Drums in Big Rm
        spec.panel_key = {{dp2plug::KeyKnobUp, dp2plug::KeySelect}, 0, 1.5};          // knob up, SELECT: program 3
        spec.panel_override = {{dp2plug::KeyKnobUp, dp2plug::KeySelect}, 0, 30.0f, 1.5};   // and the host sets 30 first
        // the longest decaying program (69 rings 21.3 s of the 30 s), and the two that hold for good
        spec.tail_settings = {{"program 69, Delay & Reverb 2", {69}}, {"program 56, 30th St. Station", {56}},
                              {"program 90, Blazing Phaser", {90}}};
        spec.skip["latency"] = "its dry setting goes in at the boot, where the DP/2 keeps the OS's own bypass and Mix until the "
                               "host moves them, and no program is dry by itself (none has both Mix entries at 00); section 6 "
                               "runs the same test with both units bypassed by the host after the boot";
        fails += run_standard_checks(t, roms, spec);
    }

    std::printf("4. a live program change while audio runs\n");
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        auto run_until = [&](const std::string& want, double max_s) {
            std::vector<float> z(256, 0.0f), ol(256), orr(256);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < int(max_s * 48000 / 256); k++) {
                host->process(zi, ol.data(), orr.data(), 256);
                if (k % 4 == 0) {
                    host->refresh_readouts();
                    auto r = host->readouts();
                    if (r.param[0] == want && r.status.empty()) return (k + 1) * 256 / 48000.0;
                }
            }
            return -1.0;
        };
        p.v[0].store(45.0f);
        host->sync();
        double s1 = run_until("45 Airplane Hangar", 5);
        check(s1 > 0, "program 2 -> 45 shown after " + std::to_string(s1) + " s of audio");
        p.v[0].store(1.0f);
        host->sync();
        double s2 = run_until("01 Luscious Plate", 5);
        check(s2 > 0, "program 45 -> 1 shown after " + std::to_string(s2) + " s of audio");
    }

    std::printf("5. the hardware panel\n");
    {
        // the layout's controls against the codes the OS answers to (dp2_panel.hpp) and the parameters
        const kit::PanelLayout L = dp2plug::dp2_layout();
        const std::set<int> keys{dp2plug::KeySelect, dp2plug::KeyEdit, dp2plug::KeySystem, dp2plug::KeyA, dp2plug::KeyB,
                                 dp2plug::KeyConfig, dp2plug::KeyLeft, dp2plug::KeyRight, dp2plug::KeyWrite, dp2plug::KeyCancel};
        const std::set<int> leds{-1, dp2plug::LedEdit, dp2plug::LedSelect, dp2plug::LedConfig, dp2plug::LedSystem, dp2plug::LedUnitA,
                                 dp2plug::LedUnitB, dp2plug::LedOneSrc, dp2plug::LedTwoSrc, dp2plug::LedBypassA, dp2plug::LedBypassB};
        std::set<int> keys_seen;
        std::set<std::string> pots_seen;
        int odd = 0, encoders = 0;
        std::string first;
        for (const auto& e : L.elements) {
            bool ok = true;
            if (e.kind == kit::PanelElement::Key) ok = keys.count(e.id) && keys_seen.insert(e.id).second;
            if (e.kind == kit::PanelElement::Encoder) {
                ok = e.id == dp2plug::KeyKnobDown;
                encoders++;
            }
            if (e.kind == kit::PanelElement::Led) ok = leds.count(e.id) > 0;
            if (e.kind == kit::PanelElement::Pot) {
                ok = false;
                for (auto& q : t.info.params) ok = ok || q.id == e.param;
                pots_seen.insert(e.param);
            }
            if (!ok && !odd++) first = "element kind " + std::to_string(int(e.kind)) + " id " + std::to_string(e.id) + " [" + e.param + "]";
        }
        check(odd == 0 && keys_seen == keys && encoders == 1 && pots_seen == std::set<std::string>{"input1", "input2", "output"},
              "the panel: " + std::to_string(keys_seen.size()) + " keys, each a code the OS answers to; the data entry knob (20/21); LEDs the OS's; pots " +
                  "input1, input2, output, each a parameter" + (odd ? " (" + std::to_string(odd) + " odd, first " + first + ")" : ""));
    }
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        run_audio(*host, 0.3);
        auto ps = host->panel();
        check(ps.alpha.substr(0, 16) == "Versatile Hall  ", "the LCD: [" + ps.alpha + "]");
        check(ps.digits.size() == 2 && ps.digits[0] == 0x3f && ps.digits[1] == 0x5b, "the digits show 0 2");
        press(*host, {dp2plug::KeyKnobUp, dp2plug::KeyKnobUp});
        const std::string browsed = host->panel().alpha;
        press(*host, {dp2plug::KeySelect});
        run_audio(*host, 1.5);
        check(browsed.substr(0, 16) == "Tube Plate      " && host->panel().alpha.substr(0, 16) == "Tube Plate      ",
              "the knob up twice: [" + browsed + "], SELECT: [" + host->panel().alpha + "]");
        check(adopt(*host, p) && std::lround(p.v[0].load()) == 4, "adopted as the program parameter: 4");
        host->sync();
        run_audio(*host, 1.0);
        check(host->readouts().param[0] == "04 Tube Plate" && host->readouts().status.empty(),
              "and not loaded again: [" + host->readouts().param[0] + "]");
        press(*host, {dp2plug::KeySystem});
        run_audio(*host, 0.5);
        const std::string sys = host->panel().alpha;
        press(*host, {dp2plug::KeySelect});
        run_audio(*host, 0.5);
        check(sys != host->panel().alpha && host->panel().alpha.substr(0, 16) == "Tube Plate      ",
              "SYS/MIDI: [" + sys + "], SELECT back: [" + host->panel().alpha + "]");
        // EDIT, right to the mix, the data knob down: the OS takes the second detent (it ignores the
        // first after a pause, as the private project's debugger shows too)
        press(*host, {dp2plug::KeyEdit});
        run_audio(*host, 0.5);
        const std::string edit = host->panel().alpha;
        press(*host, {dp2plug::KeyRight});
        press(*host, {dp2plug::KeyKnobDown, dp2plug::KeyKnobDown, dp2plug::KeyKnobDown});
        run_audio(*host, 0.5);
        check(edit.find("Mix=99") != std::string::npos && host->panel().alpha.find("Mix=97") != std::string::npos,
              "EDIT: [" + edit + "], right, knob down 3 detents: [" + host->panel().alpha + "]");
        press(*host, {dp2plug::KeySelect});
        run_audio(*host, 1.0);
        // the battery RAM as the session's machine state
        run_audio(*host, 0.6);
        std::string err;
        const std::string state = host->machine_state();
        check(state.size() == 32768, "machine state = the 32 KB battery RAM");
        auto m2 = t.boot(roms, state, &err);
        check(m2 != nullptr, "boots from that state");
        if (m2) {
            m2->prepare(48000, 512);
            check(m2->readouts().panel.rfind("Tube Plate", 0) == 0, "after a reboot with that state: [" + m2->readouts().panel + "]");
        }
    }

    // the footswitch contacts (rear panel, not drawn): as the OS's SYSTEM/MIDI pages assign them (1-R Increment
    // Preset, 2-L Decrement Song and 2-R Increment Song, song 1 = preset 00, 1-L DP2 Controller: nothing seen),
    // then 1-L and 2-L set to Increment Preset on their pages (31, 33): their codes step
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        run_audio(*host, 0.3);
        auto top = [&] { return host->panel().alpha.substr(0, 16); };
        std::string seen;
        auto step = [&](int code, const char* name) {
            press(*host, {code}, 0.15, 0.6);
            seen += std::string(" ") + name + " [" + top() + "]";
            return top();
        };
        const std::string r1 = step(dp2plug::Footswitch1R, "1-R"), l1 = step(dp2plug::Footswitch1L, "1-L"),
                          l2 = step(dp2plug::Footswitch2L, "2-L");
        step(dp2plug::Footswitch1R, "1-R");
        const std::string r2 = step(dp2plug::Footswitch2R, "2-R");
        // 1-L (DP2 Controller: nothing seen) and 2-L (Decrement Song) set to Increment Preset on their pages
        press(*host, {dp2plug::KeySystem});
        for (int k = 0; k < 45 && top() != "Footswitch 1-L ="; k++) press(*host, {dp2plug::KeyRight});
        for (int k = 0; k < 10 && host->panel().alpha.substr(16) != "Increment Preset"; k++) press(*host, {dp2plug::KeyKnobUp}, 0.05, 0.15);
        const std::string page1 = host->panel().alpha;
        for (int k = 0; k < 4 && top() != "Footswitch 2-L ="; k++) press(*host, {dp2plug::KeyRight});
        for (int k = 0; k < 10 && host->panel().alpha.substr(16) != "Increment Preset"; k++) press(*host, {dp2plug::KeyKnobDown}, 0.05, 0.15);
        const std::string page2 = host->panel().alpha;
        press(*host, {dp2plug::KeySelect});
        run_audio(*host, 0.5);
        const std::string before = host->panel().alpha;
        press(*host, {dp2plug::Footswitch1L}, 0.15, 0.6);
        const std::string after_l1 = host->panel().alpha;
        press(*host, {dp2plug::Footswitch2L}, 0.15, 0.6);
        const std::string after_l2 = host->panel().alpha;
        seen += "; [" + page1 + "] [" + page2 + "], then 1-L [" + after_l1 + "], 2-L [" + after_l2 + "] from [" + before + "]";
        check(r1 == "Oldtime Plate   " && l1 == r1 && l2 == "Best Small Space" && r2 == "Best Small Space" &&
                  page1 == "Footswitch 1-L =Increment Preset" && page2 == "Footswitch 2-L =Increment Preset" && after_l1 != before &&
                  after_l2 != after_l1,
              "footswitch codes 14, 6, 15, 7 (1-L, 1-R, 2-L, 2-R):" + seen);
    }

    // the "1 src" and "2 src" LEDs: 11 on a 1-source configuration (program 2's), 10 once configuration 2
    // ("Select 1U Preset", A and B apart) is loaded from the panel
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        run_audio(*host, 0.3);
        const auto one = host->panel();
        press(*host, {dp2plug::KeyConfig, dp2plug::KeySelect, dp2plug::KeyKnobUp, dp2plug::KeyKnobUp, dp2plug::KeySelect});
        run_audio(*host, 1.5);
        const auto two = host->panel();
        check(one.leds[dp2plug::LedOneSrc] && !one.leds[dp2plug::LedTwoSrc] && two.alpha.rfind("Select 1U Preset", 0) == 0 &&
                  two.leds[dp2plug::LedTwoSrc] && !two.leds[dp2plug::LedOneSrc],
              "src LEDs: program 2 [" + one.alpha + "] 11 " + std::to_string(one.leds[dp2plug::LedOneSrc]) + " 10 " +
                  std::to_string(one.leds[dp2plug::LedTwoSrc]) + "; configuration 2 [" + two.alpha + "] 11 " +
                  std::to_string(two.leds[dp2plug::LedOneSrc]) + " 10 " + std::to_string(two.leds[dp2plug::LedTwoSrc]));
    }

    std::printf("6. the easy controls\n");
    {
        const int a01 = param("a01"), a03 = param("a03"), a05 = param("a05"), b01 = param("b01"), b03 = param("b03");
        const int b14 = param("b14"), byA = param("aBypass"), byB = param("bBypass");
        const int mdA = param("aMode"), mdB = param("bMode");
        const int in1 = param("input1"), in2 = param("input2"), out = param("output");
        int list_program = -1;   // the program with the longest list
        // a host whose machine is installed and set, before any audio
        auto live = [&](Params& p) {
            kit::Host* hp = nullptr;
            render(t, roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
            std::unique_ptr<kit::Host> h(hp);
            h->refresh_readouts();
            return h;
        };
        auto set = [&](kit::Host& h, Params& p, std::vector<std::pair<int, float>> to) {
            for (auto& [i, v] : to) p.v[size_t(i)].store(v);
            h.sync();
            h.refresh_readouts();
            h.refresh_panel();
            return h.readouts();
        };
        auto slots = [&](const kit::Readouts& r, int u) {
            std::string s;
            for (int k = 0; k < kS; k++)
                if (!r.param[size_t(S(u, k))].empty())
                    s += (s.empty() ? "" : " | ") + r.label[size_t(S(u, k))] + " " + r.param[size_t(S(u, k))];
            return s;
        };
        const std::vector<int> every_slot = all_slots();

        // the preset menu: the 100 programs under the names the unit loads them by
        {
            std::string err;
            auto m = t.boot(roms, "", &err);
            m->prepare(48000, 512);
            const auto pr = m->presets();
            check(pr.size() == 100, "the preset menu: " + std::to_string(pr.size()) + " programs");
            if (pr.size() == 100) {
                bool named = true;
                for (auto [n, name] : {std::pair<int, const char*>{0, "00 Best Small Space"}, {2, "02 Versatile Hall"},
                                       {29, "29 Tight Pop Drums"}, {30, "30 Drums in Big Rm"}, {45, "45 Airplane Hangar"},
                                       {69, "69 Delay & Reverb 2"}, {99, "99 Old Tape Echo"}})
                    named = named && pr[size_t(n)].name == name && pr[size_t(n)].values == std::vector<float>{float(n)};
                check(named, "named as the display names them: [" + pr[0].name + "] [" + pr[2].name + "] ... [" + pr[99].name + "]");
                bool same = true;
                std::string seen;
                for (int n : {0, 31, 49, 50, 77, 99}) {   // the RAM half and the ROM half, against what a load shows
                    m->set_params(vals(n));
                    same = same && m->readouts().param[0] == pr[size_t(n)].name;
                    seen += " [" + m->readouts().param[0] + "]";
                }
                check(same, "each the name a load shows:" + seen);
            }
            // every program's slots named as the catalog names its algorithms' entries, each with its value
            // alone (or a meter), hidden past the algorithm's entries, no two alike in a unit
            const Reference ref(roms, m->state());
            {   // every algorithm's entries (before the modulators' eight a longer list ends with) get a slot
                int most = 0, most_alg = -1, algs = 0, most_last = 0;
                for (int a = 0; a < dp2::PageReader::kAlgorithms; a++)
                    if (const dp2::CatalogAlgorithm* A = ref.catalog.algorithm(a)) {
                        algs++;
                        most_last = std::max(most_last, A->last);
                        if (A->used > most) most = A->used, most_alg = a;
                    }
                const dp2::CatalogAlgorithm* M = ref.catalog.algorithm(most_alg);
                // every label from the OS's own words: none empty, none the catalog's last resort (its entry
                // number put on a label still like another's), so no row goes by a made-up name
                int entries = 0, unnamed = 0;
                std::string first_unnamed;
                for (int a = 0; a < dp2::PageReader::kAlgorithms; a++)
                    if (const dp2::CatalogAlgorithm* A = ref.catalog.algorithm(a))
                        for (int e = 1; e <= A->used && e < int(A->entry.size()); e++) {
                            entries++;
                            const dp2::CatalogEntry& x = A->entry[size_t(e)];
                            if ((x.numbered || x.label.empty()) && !unnamed++)
                                first_unnamed = A->name + " entry " + std::to_string(e) + " [" + x.label + "]";
                        }
                check(entries > 0 && unnamed == 0, "all " + std::to_string(entries) + " entries of the " + std::to_string(algs) +
                                                       " algorithms named from the OS's words: none empty, none given its entry number" +
                                                       (unnamed ? " (" + std::to_string(unnamed) + " not, first " + first_unnamed + ")" : ""));
                check(algs > 0 && most <= kS, "every algorithm's entries fit the 24 slots: the most any of the " + std::to_string(algs) +
                                                  " algorithms has is " + std::to_string(most) + " (" + (M ? M->name : std::string("-")) +
                                                  "; the longest list with the modulators' entries is " + std::to_string(most_last) + ")");
            }
            int odd = 0, named = 0, meters = 0, joined = 0, program_odd = 0;
            size_t longest_label = 0, longest_value = 0;
            std::string first_odd, spot, lv;
            // the lists: a slot has names when its entry's values are names, the names its page draws for
            // each value with the program as it is, the values the slot's plain value for each; the same
            // pointer exactly while the names stay
            int list_odd = 0, list_slots = 0, fixed_blank = 0, pointer_odd = 0, pointers = 0, longest_prog = -1, longest_slot = -1;
            size_t longest_list = 0;
            std::string first_list_odd, longest_names;
            std::set<std::pair<int, int>> list_entries;
            std::vector<std::vector<std::string>> last_names;
            const void* last_lists = nullptr;
            const size_t np = t.info.params.size();
            for (int n = 0; n < 100; n++) {
                m->set_params(vals(n));
                const auto r = m->readouts();
                for (int i : {0, byA, mdA, in1, in2, out}) fixed_blank += r.param[size_t(i)].empty();
                const bool two = ref.joined(n);   // unit B's bypass rows hidden: A's bypass the pair
                joined += two;
                for (int i : {byB, mdB}) fixed_blank += r.param[size_t(i)].empty() != two;
                if (!r.choices || r.choices->size() != np) {
                    if (!list_odd++) first_list_odd = std::to_string(n) + ": no list for each parameter";
                    continue;
                }
                std::vector<std::vector<std::string>> now;
                for (auto& c : *r.choices) now.push_back(c.names);
                const void* lists = r.choices.get();
                if (n > 0 && (now == last_names) != (lists == last_lists)) pointer_odd++;
                pointers += n == 0 || lists != last_lists;
                last_names = now, last_lists = lists;
                {   // the Program list: the 100 names the unit holds, the readout the program's own
                    const kit::Readouts::Choice& ch = (*r.choices)[0];
                    bool ok = ch.names.size() == pr.size() && ch.values.empty() && size_t(n) < ch.names.size() && r.param[0] == ch.names[size_t(n)];
                    for (size_t k = 0; ok && k < pr.size(); k++) ok = ch.names[k] == pr[k].name;
                    program_odd += !ok;
                }
                for (size_t i = 1; i < np; i++) {
                    int u = 0, k = 0;
                    const bool slot = slot_of(int(i), &u, &k);
                    const dp2::CatalogEntry* c = slot ? ref.entry(n, u, k) : nullptr;
                    const kit::Readouts::Choice& ch = (*r.choices)[i];
                    if (!c || c->names.empty()) {
                        if (!ch.names.empty() || !ch.values.empty())
                            if (!list_odd++) first_list_odd = std::to_string(n) + " " + t.info.params[i].id + ": a list where the catalog has none";
                        continue;
                    }
                    list_slots++;
                    list_entries.insert({ref.algorithm(n, u), k + 1});
                    const auto want = ref.texts(n, u, k, c->min, c->max);
                    bool ok = ch.names == want && ch.names == c->names && ch.values.size() == ch.names.size() &&
                              std::find(ch.names.begin(), ch.names.end(), r.param[i]) != ch.names.end();
                    for (size_t j = 0; ok && j < ch.values.size(); j++) ok = ch.values[j] == float(j) / float(c->max - c->min);
                    if (!ok && !list_odd++) {
                        first_list_odd = std::to_string(n) + " " + t.info.params[i].id + " [" + r.label[i] + " " + r.param[i] + "]:";
                        for (auto& x : ch.names) first_list_odd += " [" + x + "]";
                        first_list_odd += ", drawn:";
                        for (auto& x : want) first_list_odd += " [" + x + "]";
                    }
                    if (ch.names.size() > longest_list) {
                        longest_list = ch.names.size(), longest_prog = n, longest_slot = int(i), longest_names.clear();
                        for (auto& x : ch.names) longest_names += " [" + x + "]";
                    }
                }
                for (int u = 0; u < 2; u++) {
                    std::set<std::string> names;
                    for (int k = 0; k < kS; k++) {
                        const size_t i = size_t(S(u, k));
                        const std::string& x = r.param[i];
                        const std::string l = i < r.label.size() ? r.label[i] : std::string(), want = ref.label(n, u, k);
                        meters += ref.meter(n, u, k) && l.empty() && x.empty();
                        const bool ok = l == want && x.empty() == want.empty() && x.find('=') == std::string::npos &&
                                        (x.empty() || names.insert(l).second);
                        if (!ok && !odd++)
                            first_odd = std::to_string(n) + " " + char('A' + u) + std::to_string(k + 1) + " [" + l + "] [" + x + "], the catalog [" + want + "]";
                        if (!x.empty()) named++;
                        longest_label = std::max(longest_label, l.size());
                        if (x.size() > longest_value) longest_value = x.size(), lv = x;
                    }
                }
                auto at = [&](int i) {
                    return " [" + (r.label[size_t(i)].empty() && r.param[size_t(i)].empty() ? std::string("hidden") : r.label[size_t(i)] + " " + r.param[size_t(i)]) + "]";
                };
                if (n == 6) spot += at(b01 + 8) + at(b01 + 5);
                if (n == 26) spot += at(b01 + 10);
                if (n == 35) spot += at(b01 + 12);
                if (n == 36) spot += at(b01 + 3);
                if (n == 46) spot += at(a03) + at(a01 + 6);
                if (n == 68) spot += at(a03) + at(a01 + 3);
            }
            check(odd == 0 && spot == " [Noise Gate Off Below -75dB] [hidden] [LowPass Fc 16 K] [Slapback 101 ms] "
                                      "[Vc1 Fine +06] [Vc1 Semi +12] [Vc2 Semi -12] [MultiTap 1 Time 750ms] [MultiTap 1 Level 76]",
                  "all 100 programs' " + std::to_string(named) + " slots in use named as the catalog names them, values alone, none alike in a unit, " +
                      std::to_string(meters) + " meters hidden:" + spot +
                      (odd ? " (" + std::to_string(odd) + " not, first " + first_odd + ")" : ""));
            std::printf("    longest label %zu, longest value %zu [%s] in the 100 programs\n", longest_label, longest_value, lv.c_str());
            check(list_odd == 0 && list_slots > 0 && fixed_blank == 0 && pointer_odd == 0,
                  "lists: " + std::to_string(list_slots) + " slots in the 100 programs (" + std::to_string(list_entries.size()) +
                      " entries) list their values' names as the OS draws them, with the rest of the program as it is; the longest " +
                      std::to_string(longest_list) + " names (program " + std::to_string(longest_prog) + ", " +
                      (longest_slot >= 0 ? t.info.params[size_t(longest_slot)].id : std::string("-")) + "):" + longest_names +
                      "; " + std::to_string(pointers) + " lists made, the same pointer exactly while the names stay" +
                      (pointer_odd ? " (" + std::to_string(pointer_odd) + " not)" : "") +
                      "; program, A's bypass and mode, the inputs and output never blank, B's hidden on the " + std::to_string(joined) +
                      " programs with one 2U algorithm on both units" + (fixed_blank ? " (" + std::to_string(fixed_blank) + " odd)" : "") +
                      (list_odd ? " (" + std::to_string(list_odd) + " odd, first " + first_list_odd + ")" : ""));
            list_program = longest_prog;
            check(program_odd == 0, "the Program list: the preset menu's 100 names, the readout the loaded program's" +
                                        (program_odd ? " (" + std::to_string(program_odd) + " programs not)" : std::string()));
        }

        // a list's name picked: the slot set to the value the name stands for, through the OS, and shown as
        // that name (program 86's Left/Right LFO and Delay vs Quality; the longest list the programs hold).
        // Program 86's first pick that moves anything sets A8 back to the host's value from before it
        // adopted the load's offer (0, Out-of-Phase): the machine must see the adoption to take it.
        {
            Params p(t.info);
            auto h = live(p);
            int picked = 0, wrong = 0;
            std::string seen, first_wrong;
            std::vector<int> programs{86};
            if (list_program >= 0 && list_program != 86) programs.push_back(list_program);
            for (int n : programs) {
                const auto r = set(*h, p, {{0, float(n)}});
                adopt(*h, p);
                h->sync();
                if (!r.choices) {
                    wrong++;
                    continue;
                }
                const auto lists = r.choices;   // the program's lists, kept while its algorithms stay
                seen += " " + std::to_string(n) + ":";
                for (int i : every_slot) {
                    const auto& ch = (*lists)[size_t(i)];
                    if (ch.names.empty()) continue;
                    seen += " " + r.label[size_t(i)] + " [" + r.param[size_t(i)] + "]";
                    for (size_t k = ch.names.size(); k-- > 0;) {   // from the end, so the first pick moves it
                        const auto rk = set(*h, p, {{i, ch.values[k]}});
                        picked++;
                        if (rk.param[size_t(i)] != ch.names[k] || !rk.status.empty() || rk.choices != lists)
                            if (!wrong++)
                                first_wrong = std::to_string(n) + " " + t.info.params[size_t(i)].id + " picked [" + ch.names[k] + "], shows [" +
                                              rk.param[size_t(i)] + "] (" + rk.status + ")";
                    }
                }
            }
            check(wrong == 0 && picked >= 4, std::to_string(picked) + " names picked, each set through the OS and shown as itself:" + seen +
                                                 (wrong ? " (" + std::to_string(wrong) + " not, first " + first_wrong + ")" : ""));
        }

        // a list whose names are more than its algorithm's: 3.6 sec DDL 2U's DelaySet names the controllers
        // as the system pages assign them. The configuration from the panel as on the unit (CONFIG, SELECT,
        // the knob to it, SELECT), then DP2 Controller1 moved on its system page: the list names the new
        // source at once. On the way: one 2U algorithm on both units hides unit B's rows (its bypass is A's),
        // and WRITE's copy page is left with CANCEL.
        {
            Params p(t.info);
            kit::Host* hp = nullptr;
            render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
            std::unique_ptr<kit::Host> h(hp);
            run_audio(*h, 0.3);
            auto until = [&](int key, const std::string& lead, int most) {
                for (int k = 0; k < most && h->panel().alpha.rfind(lead, 0) != 0; k++) {
                    press(*h, {key});
                    run_audio(*h, 0.5);
                }
                return h->panel().alpha.rfind(lead, 0) == 0;
            };
            press(*h, {dp2plug::KeyConfig, dp2plug::KeySelect});
            run_audio(*h, 0.5);
            const bool config = until(dp2plug::KeyKnobUp, "3.6 Sec Delay 2U", 50);
            press(*h, {dp2plug::KeySelect});
            run_audio(*h, 1.5);
            h->refresh_readouts();
            const auto r0 = h->readouts();
            {
                int b_shown = 0, a_shown = 0;
                for (int k = 0; k < kS; k++) b_shown += !r0.param[size_t(S(1, k))].empty(), a_shown += !r0.param[size_t(S(0, k))].empty();
                b_shown += !r0.param[size_t(byB)].empty() + !r0.param[size_t(mdB)].empty();
                check(config && b_shown == 0 && a_shown > 0 && r0.param[size_t(byA)] == " " && r0.param[size_t(mdA)] == " " &&
                          r0.param[0] == " " && r0.status == "a configuration from the panel: 3.6 Sec Delay 2U",
                      "one 2U algorithm on both units [" + r0.panel + "]: A's " + std::to_string(a_shown) + " slots and bypass rows shown, " +
                          std::to_string(b_shown) + " of B's rows (the Unit B page leaves); status [" + r0.status + "]");
                press(*h, {dp2plug::KeyWrite});
                run_audio(*h, 0.5);
                const std::string copy = h->panel().alpha;
                press(*h, {dp2plug::KeyCancel});
                run_audio(*h, 0.5);
                check(copy.rfind("Copy to", 0) == 0 && h->panel().alpha.rfind("3.6 Sec Delay 2U", 0) == 0,
                      "WRITE: [" + copy + "], CANCEL: [" + h->panel().alpha + "]");
            }
            int ds = -1;
            for (int i : every_slot)
                if (r0.label[size_t(i)] == "DelaySet") ds = i;
            const Reference ref0(roms, h->machine_state());
            press(*h, {dp2plug::KeySystem});
            run_audio(*h, 0.5);
            const bool page = until(dp2plug::KeyRight, "DP2 Controller1=", 40);
            const std::string before = h->panel().alpha;
            press(*h, {dp2plug::KeyKnobUp, dp2plug::KeyKnobUp});   // the OS takes the second detent
            run_audio(*h, 1.0);
            const std::string after = h->panel().alpha;
            press(*h, {dp2plug::KeySelect});
            run_audio(*h, 1.5);
            h->refresh_readouts();
            const auto r1 = h->readouts();
            const Reference ref1(roms, h->machine_state());
            bool ok = config && page && ds >= 0 && before != after && r0.choices && r1.choices;
            std::string n0, n1;
            if (ok) {
                const auto& c0 = (*r0.choices)[size_t(ds)];
                const auto& c1 = (*r1.choices)[size_t(ds)];
                int u = 0, k = 0;
                slot_of(ds, &u, &k);
                const int lo = 0, hi = int(c1.names.size()) - 1;
                n0 = c0.names.size() > 1 ? c0.names[1] : "", n1 = c1.names.size() > 1 ? c1.names[1] : "";
                ok = c0.names.size() == 9 && c1.names.size() == 9 && n0 == "Cntrl-1 Foot Control#004" && n1 != n0 &&
                     n1.rfind("Cntrl-1 ", 0) == 0 && c0.names == ref0.texts_now(u, k, lo, hi) && c1.names == ref1.texts_now(u, k, lo, hi) &&
                     r1.choices != r0.choices && std::find(c1.names.begin(), c1.names.end(), r1.param[size_t(ds)]) != c1.names.end() &&
                     std::equal(c1.names.begin() + 2, c1.names.end(), c0.names.begin() + 2);
            }
            check(ok, "3.6 sec DDL 2U from the panel (" + std::string(config ? "found" : "not found") + "), " +
                          (ds >= 0 ? t.info.params[size_t(ds)].id : std::string("no DelaySet")) + " [" + (ds >= 0 ? r0.param[size_t(ds)] : "") +
                          "] name 1 [" + n0 + "]; [" + before + "] -> [" + after + "]: name 1 [" + n1 + "], the rest the same, a new list");
        }

        // a program change while audio runs: its names and values at once, from its record, before the OS
        // has loaded it; the same once it has
        {
            Params p(t.info);
            kit::Host* hp = nullptr;
            render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
            std::unique_ptr<kit::Host> h(hp);
            run_audio(*h, 0.3);
            const Reference ref(roms, h->machine_state());
            p.v[0].store(26.0f);
            h->sync();
            h->refresh_readouts();
            const auto now = h->readouts();
            run_audio(*h, 3.0);
            h->refresh_readouts();
            const auto later = h->readouts();
            int differ = 0;
            std::string first;
            for (int u = 0; u < 2; u++)
                for (int k = 0; k < kS; k++) {
                    const size_t i = size_t(S(u, k));
                    const std::string want = ref.label(26, u, k);
                    if (now.label[i] != want || later.label[i] != want || now.param[i] != later.param[i] || now.param[i].empty() != want.empty())
                        if (!differ++)
                            first = std::string(1, char('A' + u)) + std::to_string(k + 1) + " [" + now.label[i] + " " + now.param[i] + "] then [" +
                                    later.label[i] + " " + later.param[i] + "], the catalog [" + want + "]";
                }
            const auto menu = h->presets();
            check(differ == 0 && menu.size() == 100 && now.param[0] == menu[26].name && now.status.rfind("loading program 26", 0) == 0 && later.status.empty() &&
                      later.param[0] == now.param[0],
                  "program 2 -> 26 while audio runs: at once [" + now.param[0] + "] (" + now.status + ") A3 [" + now.label[size_t(a03)] + " " +
                      now.param[size_t(a03)] + "] B3 [" + now.label[size_t(b03)] + " " + now.param[size_t(b03)] + "]; loaded: the same" +
                      (differ ? " (" + std::to_string(differ) + " differ, first " + first + ")" : ""));
        }

        // the slots: the OS's own edit pages, per program; blank past the algorithm's entries
        {
            Params p(t.info);
            auto h = live(p);
            const auto r2 = h->readouts();
            std::printf("    program 2, unit A: %s\n    unit B: %s\n", slots(r2, 0).c_str(), slots(r2, 1).c_str());
            check(r2.label[size_t(a01)] == "Mix" && r2.param[size_t(a01)] == "99" && r2.label[size_t(a03)] == "Decay" &&
                      r2.param[size_t(a03)] == "2.15 sec" && r2.label[size_t(b03)] == "Decay" && r2.param[size_t(b03)] == "0.90 sec",
                  "program 2: A1 [" + r2.label[size_t(a01)] + " " + r2.param[size_t(a01)] + "], A3 [" + r2.label[size_t(a03)] + " " +
                      r2.param[size_t(a03)] + "], B3 [" + r2.label[size_t(b03)] + " " + r2.param[size_t(b03)] + "]");
            bool blank = !r2.param[size_t(b14)].empty();
            for (int k = 14; k < kS; k++) blank = blank && r2.param[size_t(S(1, k))].empty();
            check(blank, "unit B's Small Plate has 14 entries: B14 [" + r2.param[size_t(b14)] + "], B15-B24 blank");
            bool named = true;
            for (int k : every_slot) named = named && r2.param[size_t(k)].empty() == r2.label[size_t(k)].empty();
            const auto r69 = set(*h, p, {{0, 69.0f}});
            std::printf("    program 69, unit A: %s\n    unit B: %s\n", slots(r69, 0).c_str(), slots(r69, 1).c_str());
            for (int k : every_slot) named = named && r69.param[size_t(k)].empty() == r69.label[size_t(k)].empty();
            check(named, "every slot in use named, every slot named in use");
            const auto r0 = set(*h, p, {{0, 0.0f}});
            check(r0.param[size_t(a03)] == "0.61 sec" && r0.param[size_t(a03)] != r2.param[size_t(a03)],
                  "the readouts change with the program: program 0, A3 [" + r0.param[size_t(a03)] + "]");
            // a host program change: the loaded values are offered back, to adopt as the plugin does
            const bool offered = adopt(*h, p);
            h->sync();
            check(offered && std::abs(p.v[size_t(a03)].load() - 18.0f / 127.0f) < 1e-6f && std::abs(p.v[size_t(a01)].load() - 1.0f) < 1e-6f,
                  "and offered back after the load: A1 " + std::to_string(p.v[size_t(a01)].load()) + ", A3 " +
                      std::to_string(p.v[size_t(a03)].load()) + " (18 of 0-127)");
            // values set through the OS: A's decay to the top, A's LF decay to the bottom (signed), B's decay
            const double tail0 = h->tail();
            const auto r = set(*h, p, {{a03, 1.0f}});
            const double tail1 = h->tail();
            const auto rs = set(*h, p, {{a05, 0.0f}, {b03, 0.5f}});
            check(r.param[size_t(a03)] != r0.param[size_t(a03)] && r.status.empty() && rs.status.empty() &&
                      rs.param[size_t(a05)].rfind("-", 0) == 0 && rs.param[size_t(b03)] != r0.param[size_t(b03)],
                  "set through the OS: A3 [" + r.param[size_t(a03)] + "], A5 [" + rs.param[size_t(a05)] + "], B3 [" +
                      r0.param[size_t(b03)] + "] -> [" + rs.param[size_t(b03)] + "], display [" + rs.panel + "]");
            check(tail0 < 0 && std::isinf(tail1), "the tail: the kit's 30 s as loaded, endless once edited (the digits show --): " +
                                                      std::to_string(tail0) + " -> " + std::to_string(tail1) + " [" + rs.panel + "]");
            const auto rk = set(*h, p, {{param("b23"), 0.7f}});   // program 0's unit B has 22 entries: nothing to set
            check(rk.status.empty() && rk.param[size_t(param("b23"))].empty() && rk.param[size_t(param("b22"))] == rs.param[size_t(param("b22"))],
                  "a slot past the algorithm's entries changes nothing: B22 [" + rk.param[size_t(param("b22"))] + "], B23 blank");
        }

        // the bypass mode belongs to the configuration: a program load keeps it, and offers nothing for it;
        // GainChange (program 26's expander on B) is a live meter the page drawer cannot read: hidden, and
        // its slot moved sets nothing
        {
            Params p(t.info);
            auto h = live(p);
            const auto r0 = h->readouts();
            const auto rk = set(*h, p, {{mdA, 1.0f}});
            const auto rl = set(*h, p, {{0, 0.0f}});
            const auto offer = h->panel().adopt;   // the load offers the new program's slots, not the mode
            const bool mode_offered = size_t(mdA) < offer.size() && !std::isnan(offer[size_t(mdA)]);
            adopt(*h, p);
            h->sync();
            // the mode shows nothing beside its menu; it shows when the unit is bypassed: A silent, B dry
            const auto rb = set(*h, p, {{byA, 1.0f}, {byB, 1.0f}});
            const auto& mc = t.info.params[size_t(mdA)].choices;
            check(mc == std::vector<std::string>{"bypass (dry)", "kill (silent)"} && r0.param[size_t(mdA)] == " " && r0.param[size_t(mdB)] == " " &&
                      rk.param[size_t(mdA)] == " " && rk.status.empty() && rk.panel.rfind("Versatile Hall|A:REV", 0) == 0 &&
                      rl.param[size_t(byA)] == " " && rb.param[size_t(byA)] == "silent" && rb.param[size_t(byB)] == "dry" && !mode_offered &&
                      p.v[size_t(mdA)].load() == 1.0f && rl.param[0] == "00 Best Small Space",
                  "bypass mode [" + mc[0] + "] [" + mc[1] + "], readout [" + r0.param[size_t(mdA)] + "]: A set to kill, back on [" + rk.panel +
                      "]; after program 0, A and B bypassed: [" + rb.param[size_t(byA)] + "] [" + rb.param[size_t(byB)] + "] (" +
                      (mode_offered ? "the mode offered" : "the mode not offered") + ")");
            set(*h, p, {{byA, 0.0f}, {byB, 0.0f}});
            // set on the panel instead (CONFIG, EDIT, four pages right, the knob, SELECT, A): offered to the host
            {
                Params q(t.info);
                auto g = live(q);
                run_audio(*g, 0.3);
                press(*g, {dp2plug::KeyConfig, dp2plug::KeyEdit, dp2plug::KeyRight, dp2plug::KeyRight, dp2plug::KeyRight,
                           dp2plug::KeyRight});
                press(*g, {dp2plug::KeyKnobUp, dp2plug::KeyKnobUp, dp2plug::KeySelect, dp2plug::KeyA});   // up again: k stays k
                run_audio(*g, 2.0);
                const bool got = adopt(*g, q);
                g->sync();
                run_audio(*g, 0.5);
                g->refresh_readouts();
                const auto rq = g->readouts();
                check(got && q.v[size_t(mdA)].load() == 1.0f && q.v[size_t(mdB)].load() == 0.0f && rq.param[0] == "02 Versatile Hall" &&
                          rq.status.empty(),
                      "set on the panel: offered A mode " + std::to_string(q.v[size_t(mdA)].load()) + " [" +
                          t.info.params[size_t(mdA)].choices[size_t(q.v[size_t(mdA)].load())] + "], program [" + rq.param[0] + "], display [" +
                          rq.panel + "]");
            }
            const auto r26 = set(*h, p, {{0, 26.0f}});
            adopt(*h, p);
            h->sync();
            const Reference ref(roms, h->machine_state());
            int gc = -1;
            for (int u = 0; u < 2 && gc < 0; u++)
                for (int k = 0; k < kS && gc < 0; k++)
                    if (ref.meter(26, u, k) && ref.entry(26, u, k)->label == "GainChange") gc = S(u, k);
            bool ok = gc >= 0;
            std::string seen = "no GainChange";
            if (ok) {
                const auto before = h->readouts();
                const auto rg = set(*h, p, {{gc, 0.3f}});
                ok = r26.label[size_t(gc)].empty() && r26.param[size_t(gc)].empty() && rg.param == before.param && rg.status.empty();
                seen = t.info.params[size_t(gc)].id + " [" + r26.label[size_t(gc)] + "|" + r26.param[size_t(gc)] + "]; moved: the readouts " +
                       (rg.param == before.param ? "the same" : "changed") + ", status [" + rg.status + "]";
            }
            check(ok, "program 26's GainChange (a meter): hidden, " + seen);
        }

        // entry 24: only FuzzBox (algorithm 82) has one, Gate Release Time, after its GainChange (23, a meter).
        // No factory program uses it and the panel dials 1U presets, not algorithms, so it is put in user
        // program 1's unit A in a copy of the battery RAM (the rest of the block as it was): slot a24 is
        // named, shows its value, and sets it through the OS; a23 is hidden
        {
            std::string err;
            auto m0 = t.boot(roms, "", &err);
            m0->prepare(48000, 512);
            std::string bat = m0->state();
            bat[size_t(0x2000 + 0x09F6 + 0x57 * 1 + 17)] = char(82);
            Params p(t.info);
            kit::Host h(t, p.ptrs());
            h.prepare(48000, 512);
            h.install(t.boot(roms, bat, &err));
            run_audio(h, 0.5);
            const auto r = set(h, p, {{0, 1.0f}});
            run_audio(h, 3.0);
            adopt(h, p);
            h.sync();
            run_audio(h, 0.5);
            const int a24 = S(0, 23), a23 = S(0, 22);
            h.refresh_panel();
            const std::string shown = h.panel().alpha;   // the program's screen (an edit shows its page)
            const auto r0 = h.readouts();
            const auto r1 = set(h, p, {{a24, 1.0f}});
            run_audio(h, 1.0);
            const auto r1b = h.readouts();
            const auto r2 = set(h, p, {{a24, 0.5f}});
            run_audio(h, 1.0);
            const auto r2b = h.readouts();
            check(a24 == int(t.info.params.size()) - 2 && shown.compare(16, 5, "A:DST") == 0 && r0.label[size_t(a24)] == "Gate Release Time" &&
                      r0.label[size_t(a23)].empty() && r0.param[size_t(a23)].empty() && r1b.param[size_t(a24)] == "10.0s" &&
                      r2b.param[size_t(a24)] == "500ms" && r1b.status.empty() && r2b.status.empty(),
                  "entry 24 (FuzzBox in user program 1's unit A, " + shown.substr(16, 16) + "): a24 [" + r0.label[size_t(a24)] + " " +
                      r0.param[size_t(a24)] + "], set to the top [" + r1b.param[size_t(a24)] + "], the middle [" + r2b.param[size_t(a24)] +
                      "]; a23 (GainChange) [" + r0.label[size_t(a23)] + "|" + r0.param[size_t(a23)] + "]; a24 and b24 the last two ids" +
                      (r.status.empty() ? "" : " (" + r.status + ")"));
            (void)r1, (void)r2;
        }

        // heard: program 2's hall with A's decay at the top rings longer
        {
            auto ring_of = [&](std::vector<std::pair<int, float>> to, std::string* readout) {
                Params p(t.info);
                auto h = live(p);
                const auto r = set(*h, p, to);
                if (readout) *readout = r.param[size_t(a03)];
                const int total = 14 * 48000;
                std::vector<float> x(size_t(total), 0.0f);
                x[100] = 0.5f;
                Run o{std::vector<float>(size_t(total)), std::vector<float>(size_t(total))};
                for (int a = 0; a < total; a += 512) {
                    const float* ins[2] = {x.data() + a, x.data() + a};
                    h->process(ins, o.l.data() + a, o.r.data() + a, std::min(512, total - a));
                }
                return ring(o);
            };
            std::string d0, d1;
            const double g0 = ring_of({}, &d0), g1 = ring_of({{a03, 1.0f}}, &d1);
            char b[160];
            std::snprintf(b, sizeof b, "program 2's hall rings %.2f s at [%s], %.2f s at [%s]", g0, d0.c_str(), g1, d1.c_str());
            check(g1 > g0 * 1.5, b);
        }

        // bypass and the pots, on a second of noise
        {
            struct Out {
                double rms_l, rms_r;
                kit::Readouts r;
                std::string lcd;
            };
            auto noise_of = [&](std::vector<std::pair<int, float>> to) {
                Params p(t.info);
                auto h = live(p);
                Out o;
                o.r = set(*h, p, to);
                const int total = 48000;
                std::mt19937 rng(11);
                std::normal_distribution<float> nd(0, 0.02f);
                const size_t len = size_t(total);
                std::vector<float> xl(len), xr(len), l(len), r(len);
                for (int i = 0; i < total; i++) xl[size_t(i)] = nd(rng), xr[size_t(i)] = nd(rng);
                for (int a = 0; a < total; a += 512) {
                    const float* ins[2] = {xl.data() + a, xr.data() + a};
                    h->process(ins, l.data() + a, r.data() + a, std::min(512, total - a));
                }
                double el = 0, er = 0;
                for (int i = total / 2; i < total; i++) el += double(l[size_t(i)]) * l[size_t(i)], er += double(r[size_t(i)]) * r[size_t(i)];
                o.rms_l = std::sqrt(el / (total / 2)), o.rms_r = std::sqrt(er / (total / 2));
                h->refresh_panel();
                o.lcd = h->panel().alpha;
                return o;
            };
            auto db = [](double a, double b) { return 20 * std::log10((a + 1e-12) / (b + 1e-12)); };
            const Out base = noise_of({}), byp = noise_of({{byA, 1.0f}}), both = noise_of({{byA, 1.0f}, {byB, 1.0f}});
            const Out kmode = noise_of({{mdA, 1.0f}}), kill = noise_of({{mdA, 1.0f}, {byA, 1.0f}});
            char b[240];
            std::snprintf(b, sizeof b, "bypass: A [%s] %+.1f / %+.1f dB, A and B [%s %s] %+.1f / %+.1f dB against both on",
                          byp.r.param[size_t(byA)].c_str(), db(byp.rms_l, base.rms_l), db(byp.rms_r, base.rms_r),
                          both.r.param[size_t(byA)].c_str(), both.r.param[size_t(byB)].c_str(), db(both.rms_l, base.rms_l),
                          db(both.rms_r, base.rms_r));
            check(base.r.param[size_t(byA)] == " " && byp.r.param[size_t(byA)] == "dry" && byp.r.param[size_t(byB)] == " " &&
                      both.r.param[size_t(byB)] == "dry" && std::abs(db(byp.rms_l, base.rms_l)) + std::abs(db(byp.rms_r, base.rms_r)) > 0.5,
                  b);
            // kill: A's output gone (B's hall alone is quieter than both), against bypass's dry signal (louder);
            // the mode alone changes nothing heard; the panel back on the program, A selected
            std::snprintf(b, sizeof b, "kill: A [%s, %s] %+.1f / %+.1f dB against both on; the mode alone [%s] %+.1f dB; display [%.32s]",
                          kill.r.param[size_t(byA)].c_str(), kill.r.param[size_t(mdA)].c_str(), db(kill.rms_l, base.rms_l), db(kill.rms_r, base.rms_r),
                          kmode.r.param[size_t(byA)].c_str(), db(kmode.rms_l, base.rms_l), kill.lcd.c_str());
            check(kill.r.param[size_t(byA)] == "silent" && kmode.r.param[size_t(byA)] == " " && db(kill.rms_l, base.rms_l) < -1.0 &&
                      db(kill.rms_r, base.rms_r) < -1.0 && db(kill.rms_l, byp.rms_l) < -3.0 && std::abs(db(kmode.rms_l, base.rms_l)) < 0.3 &&
                      kill.lcd.rfind("Versatile Hall", 0) == 0 && kill.lcd.compare(16, 5, "A:REV") == 0,
                  b);
            const Out o6 = noise_of({{out, 6.0f}}), ooff = noise_of({{out, -60.0f}}), i6 = noise_of({{in1, 6.0f}}), ioff = noise_of({{in1, -60.0f}});
            const Out i2off = noise_of({{in2, -60.0f}});
            std::snprintf(b, sizeof b, "OUTPUT +6 dB [%s]: %+.2f dB; off [%s]: %s", o6.r.param[size_t(out)].c_str(), db(o6.rms_l, base.rms_l),
                          ooff.r.param[size_t(out)].c_str(), ooff.rms_l == 0 && ooff.rms_r == 0 ? "silent" : "not silent");
            check(std::abs(db(o6.rms_l, base.rms_l) - 6.0) < 0.01 && ooff.rms_l == 0 && ooff.rms_r == 0, b);
            std::snprintf(b, sizeof b, "INPUT 1 +6 dB [%s]: %+.2f dB; off [%s]: %+.1f dB (the unit's own noise); INPUT 2 off [%s]: %+.2f dB "
                          "(program 2 is 1 Src: Mono In, input 1 alone)",
                          i6.r.param[size_t(in1)].c_str(), db(i6.rms_l, base.rms_l), ioff.r.param[size_t(in1)].c_str(), db(ioff.rms_l, base.rms_l),
                          i2off.r.param[size_t(in2)].c_str(), db(i2off.rms_l, base.rms_l));
            check(std::abs(db(i6.rms_l, base.rms_l) - 6.0) < 0.5 && db(ioff.rms_l, base.rms_l) < -40 && std::abs(db(i2off.rms_l, base.rms_l)) < 0.1, b);
        }

        // the latency the host is told: both units bypassed by the host after the boot pass the input dry, and
        // an impulse comes out where the host is told (the kit's own latency check, section 3, cannot set this up)
        {
            std::string seen;
            bool ok = true;
            for (int rate : {44100, 48000, 96000}) {
                Params p(t.info);
                p.v[0].store(69.0f);   // Delay & Reverb 2: a 3-sample dry path, as 68 of the 100 programs
                kit::Host h(t, p.ptrs());
                std::string err;
                h.prepare(rate, 512);
                h.install(t.boot(roms, "", &err));
                run_audio(h, 3.0);
                p.v[size_t(byA)].store(1.0f), p.v[size_t(byB)].store(1.0f);
                run_audio(h, 1.5);
                const int total = rate / 2, at = rate / 10;
                const size_t len = size_t(total);
                std::vector<float> in(len, 0.0f), l(len, 0.0f), r(len, 0.0f);
                in[size_t(at)] = 0.5f;
                for (int a = 0; a < total; a += 512) {
                    const float* ins[2] = {in.data() + a, in.data() + a};
                    h.process(ins, l.data() + a, r.data() + a, std::min(512, total - a));
                }
                int pk = 0;
                for (int i = 0; i < total; i++)
                    if (std::fabs(l[size_t(i)]) + std::fabs(r[size_t(i)]) > std::fabs(l[size_t(pk)]) + std::fabs(r[size_t(pk)])) pk = i;
                h.refresh_readouts();
                const auto ro = h.readouts();
                ok = ok && std::abs(pk - at - int(h.latency())) <= 1 && ro.param[size_t(byA)] == "dry" && ro.param[size_t(byB)] == "dry";
                seen += " " + std::to_string(rate) + " Hz: peak " + std::to_string(pk - at) + ", told " + std::to_string(h.latency()) + ";";
            }
            check(ok, "latency: program 69 with both units bypassed by the host after the boot, an impulse on both inputs:" + seen +
                          " (told: the rate bridge and the dry path's mean, 2.5 machine samples)");
        }

        // INPUT 2 heard: 1 Src: Stereo In (the configuration after the first, both units dry) from the panel,
        // noise on the right input alone; the pot moved keeps the configuration (it is not the OS's)
        {
            Params p(t.info);
            kit::Host* hp = nullptr;
            render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
            std::unique_ptr<kit::Host> h(hp);
            run_audio(*h, 0.3);
            press(*h, {dp2plug::KeyConfig, dp2plug::KeySelect, dp2plug::KeyKnobUp, dp2plug::KeySelect});
            run_audio(*h, 1.5);
            const std::string cfg = h->panel().alpha;
            std::mt19937 rng(5);
            std::normal_distribution<float> nd(0, 0.02f);
            auto level = [&](float g2, double* left) {
                p.v[size_t(in2)].store(g2);
                h->sync();
                const int total = 48000;
                const size_t len = size_t(total);
                std::vector<float> zl(len, 0.0f), xr(len), l(len), r(len);
                for (auto& x : xr) x = nd(rng);
                for (int a = 0; a < total; a += 256) {
                    const float* ins[2] = {zl.data() + a, xr.data() + a};
                    h->process(ins, l.data() + a, r.data() + a, std::min(256, total - a));
                }
                double el = 0, er = 0;
                for (int i = total / 2; i < total; i++) el += double(l[size_t(i)]) * l[size_t(i)], er += double(r[size_t(i)]) * r[size_t(i)];
                if (left) *left = 10 * std::log10(el / (total / 2) + 1e-30);
                return 10 * std::log10(er / (total / 2) + 1e-30);
            };
            double l0 = 0;
            const double r0 = level(0.0f, &l0), r6 = level(6.0f, nullptr), roff = level(-60.0f, nullptr);
            h->refresh_panel();
            const std::string after = h->panel().alpha;
            char b[260];
            std::snprintf(b, sizeof b, "INPUT 2 on [%.16s], the right input alone: right out %.1f dBFS (left %.0f), +6 dB %+.2f dB, off %+.1f dB; "
                          "after the pot moves [%.16s]", cfg.c_str(), r0, l0, r6 - r0, roff - r0, after.c_str());
            check(cfg.rfind("1 Src: Stereo In", 0) == 0 && after.rfind("1 Src: Stereo In", 0) == 0 && r0 > -50 && std::abs(r6 - r0 - 6.0) < 0.5 &&
                      roff - r0 < -20, b);
        }

        // while audio runs: slots, bypass and a pot change without allocating, one SysEx message at a
        // time (no "Receive Error" on the display); then the session's state brings the edits back
        {
            Params p(t.info);
            auto h = live(p);
            run_audio(*h, 0.5);
            set(*h, p, {{a03, 0.9f}, {a05, 0.25f}, {b03, 0.2f}, {b01, 0.6f}, {byB, 1.0f}, {mdB, 1.0f}, {in1, 3.0f}, {in2, -3.0f}});
            std::vector<float> z(256, 0.0f), ol(256), orr(256);
            const float* zi[2] = {z.data(), z.data()};
            bool error_seen = false;
            allocations = 0;
            for (int k = 0; k < int(3.0 * 48000 / 256); k++) {
                counting = true;
                h->process(zi, ol.data(), orr.data(), 256);
                counting = false;
                if (k % 16 == 0) {
                    h->refresh_panel();
                    error_seen = error_seen || h->panel().alpha.find("Error") != std::string::npos;
                }
            }
            check(allocations == 0, "slots, bypass, its mode and a pot changed while audio runs: no allocation on the audio thread");
            h->refresh_readouts();
            const auto r = h->readouts();
            check(!error_seen && r.status.empty(), "the OS took them one at a time: no SysEx error shown, status [" + r.status + "]");
            run_audio(*h, 0.6);   // the battery RAM copy is half a second old at most
            const std::string state = h->machine_state();
            Params q(t.info);
            for (size_t i = 0; i < p.v.size(); i++) q.v[i].store(p.v[i].load());
            kit::Host g(t, q.ptrs());
            std::string err;
            g.prepare(48000, 512);
            g.install(t.boot(roms, state, &err));
            g.refresh_readouts();
            const auto rr = g.readouts();
            bool same = rr.param[0] == r.param[0];
            std::string differ;
            for (int k = 0; k < int(r.param.size()); k++)
                if (rr.param[size_t(k)] != r.param[size_t(k)] || rr.label[size_t(k)] != r.label[size_t(k)])
                    same = false, differ += " " + t.info.params[size_t(k)].id + " [" + r.label[size_t(k)] + " " + r.param[size_t(k)] + "] -> [" +
                                            rr.label[size_t(k)] + " " + rr.param[size_t(k)] + "]";
            // and offers the host what it does not hold already, as after a load: A1 (the host here never
            // took the first offer: 0 against the unit's 99), not A3 (0.9 is the unit's 114 of 0-127) nor
            // B's bypass, nor the program
            g.refresh_panel();
            const auto ga = g.panel().adopt;
            auto off = [&](int i) { return ga.size() > size_t(i) ? ga[size_t(i)] : std::nanf(""); };
            const bool back = std::abs(off(a01) - 1.0f) < 1e-6f && std::isnan(off(a03)) && std::isnan(off(byB)) && std::isnan(off(mdB)) &&
                              std::isnan(off(0));
            check(back, "and offers the host what it does not hold: A1 " + std::to_string(off(a01)) + ", A3 " + std::to_string(off(a03)) +
                            ", B bypass " + std::to_string(off(byB)) + ", B mode " + std::to_string(off(mdB)) + ", program " +
                            std::to_string(off(0)));
            check(same && rr.status.empty(), "a session saved and reopened keeps the edits: A3 [" + rr.param[size_t(a03)] + "], A5 [" +
                                                 rr.param[size_t(a05)] + "], B1 [" + rr.param[size_t(b01)] + "], B3 [" +
                                                 rr.param[size_t(b03)] + "], B bypass [" + rr.param[size_t(byB)] + "], B mode [" +
                                                 rr.param[size_t(mdB)] + "]" + differ +
                                                 (rr.status.empty() ? "" : " (" + rr.status + ")"));
        }
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
