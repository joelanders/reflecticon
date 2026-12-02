// check_machine ROM_DIR: the DP/2 machine, JUCE-free.
//   1. programs loaded through the OS by program change, read back from its display;
//   2. an impulse through the host at 48 kHz: the reverb is heard, at what level, for how long;
//   3. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   4. a live program change while audio runs: how long until the display shows it;
//   5. the hardware panel: NEXT and the data knob on the keys, adopting what they set, SYSTEM/MIDI and
//      back, and the battery RAM across a reboot;
//   6. the easy controls: the preset menu, the units' parameter slots (named from the catalog of every
//      algorithm, across all 100 programs and at once on a program change; values alone; set through
//      the OS and heard, offered back after a load; GainChange shown as a meter), bypass and its mode
//      (dry or silent, heard; a program load keeps it), the INPUT and OUTPUT pots, no allocation while
//      they change, and a saved session keeping the edits.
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
    int algorithm(int n, int u) const {
        const uint8_t* r = n < 50 ? reinterpret_cast<const uint8_t*>(bat.data()) + 0x2000 + 0x09F6 + 0x57 * n
                                  : u27.data() + 0x18 * 0x2000 + 0x09F6 + 0x57 * (n - 50);
        return r[17 + 0x22 * u];
    }
    // unit u's slot k (0-22) in program n: its label, "" past the algorithm's entries
    std::string label(int n, int u, int k) const {
        const dp2::CatalogAlgorithm* A = catalog.algorithm(algorithm(n, u));
        return A && k + 1 <= A->used ? A->entry[size_t(k + 1)].label : std::string();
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
        spec.panel_key = {{dp2plug::KeyNext}, 0, 1.5};                              // NEXT: program 3
        spec.panel_override = {{dp2plug::KeyNext}, 0, 30.0f, 1.5};                  // and the host sets 30 first
        // the longest decaying program (69 rings 21.3 s of the 30 s), and the two that hold for good
        spec.tail_settings = {{"program 69, Delay & Reverb 2", {69}}, {"program 56, 30th St. Station", {56}},
                              {"program 90, Blazing Phaser", {90}}};
        spec.skip["latency"] = "no program is the input alone: every preset mixes its own direct sound with the effect "
                               "(the unit's own direct path is 2 samples at 35.7 kHz, private project check 3)";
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
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        run_audio(*host, 0.3);
        auto ps = host->panel();
        check(ps.alpha.substr(0, 16) == "Versatile Hall  ", "the LCD: [" + ps.alpha + "]");
        check(ps.digits.size() == 2 && ps.digits[0] == 0x3f && ps.digits[1] == 0x5b, "the digits show 0 2");
        press(*host, {dp2plug::KeyNext});
        press(*host, {dp2plug::KeyNext});
        run_audio(*host, 1.5);
        check(host->panel().alpha.substr(0, 16) == "Tube Plate      ", "NEXT twice: [" + host->panel().alpha + "]");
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

    std::printf("6. the easy controls\n");
    {
        const int a01 = param("a01"), a03 = param("a03"), a05 = param("a05"), b01 = param("b01"), b03 = param("b03");
        const int b14 = param("b14"), b15 = param("b15"), byA = param("aBypass"), byB = param("bBypass");
        const int mdA = param("aMode"), mdB = param("bMode");
        const int in = param("input"), out = param("output");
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
        auto slots = [&](const kit::Readouts& r, int first) {
            std::string s;
            for (int k = 0; k < 23; k++)
                if (!r.param[size_t(first + k)].empty())
                    s += (s.empty() ? "" : " | ") + r.label[size_t(first + k)] + " " + r.param[size_t(first + k)];
            return s;
        };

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
            int odd = 0, named = 0;
            size_t longest_label = 0, longest_value = 0;
            std::string first_odd, spot, lv;
            for (int n = 0; n < 100; n++) {
                m->set_params(vals(n));
                const auto r = m->readouts();
                for (int u = 0; u < 2; u++) {
                    std::set<std::string> names;
                    for (int k = 0; k < 23; k++) {
                        const size_t i = size_t((u ? b01 : a01) + k);
                        const std::string& x = r.param[i];
                        const std::string l = i < r.label.size() ? r.label[i] : std::string(), want = ref.label(n, u, k);
                        const bool ok = l == want && x.empty() == want.empty() && x.find('=') == std::string::npos &&
                                        (x.empty() || names.insert(l).second);
                        if (!ok && !odd++)
                            first_odd = std::to_string(n) + " " + char('A' + u) + std::to_string(k + 1) + " [" + l + "] [" + x + "], the catalog [" + want + "]";
                        if (!x.empty()) named++;
                        longest_label = std::max(longest_label, l.size());
                        if (x.size() > longest_value) longest_value = x.size(), lv = x;
                    }
                }
                auto at = [&](int i) { return " [" + r.label[size_t(i)] + " " + r.param[size_t(i)] + "]"; };
                if (n == 6) spot += at(b01 + 8) + at(b01 + 5);
                if (n == 26) spot += at(b01 + 10);
                if (n == 35) spot += at(b01 + 12);
                if (n == 36) spot += at(b01 + 3);
                if (n == 46) spot += at(a03) + at(a01 + 6);
                if (n == 68) spot += at(a03) + at(a01 + 3);
            }
            check(odd == 0 && spot == " [Noise Gate Off Below -75dB] [GainChange (meter)] [LowPass Fc 16 K] [Slapback 101 ms] "
                                      "[Vc1 Fine +06] [Vc1 Semi +12] [Vc2 Semi -12] [MultiTap 1 Time 750ms] [MultiTap 1 Level 76]",
                  "all 100 programs' " + std::to_string(named) + " slots in use named as the catalog names them, values alone, none alike in a unit:" + spot +
                      (odd ? " (" + std::to_string(odd) + " not, first " + first_odd + ")" : ""));
            std::printf("    longest label %zu, longest value %zu [%s] in the 100 programs\n", longest_label, longest_value, lv.c_str());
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
                for (int k = 0; k < 23; k++) {
                    const size_t i = size_t((u ? b01 : a01) + k);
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
            std::printf("    program 2, unit A: %s\n    unit B: %s\n", slots(r2, a01).c_str(), slots(r2, b01).c_str());
            check(r2.label[size_t(a01)] == "Mix" && r2.param[size_t(a01)] == "99" && r2.label[size_t(a03)] == "Decay" &&
                      r2.param[size_t(a03)] == "2.15 sec" && r2.label[size_t(b03)] == "Decay" && r2.param[size_t(b03)] == "0.90 sec",
                  "program 2: A1 [" + r2.label[size_t(a01)] + " " + r2.param[size_t(a01)] + "], A3 [" + r2.label[size_t(a03)] + " " +
                      r2.param[size_t(a03)] + "], B3 [" + r2.label[size_t(b03)] + " " + r2.param[size_t(b03)] + "]");
            bool blank = !r2.param[size_t(b14)].empty();
            for (int k = b15; k < b01 + 23; k++) blank = blank && r2.param[size_t(k)].empty();
            check(blank, "unit B's Small Plate has 14 entries: B14 [" + r2.param[size_t(b14)] + "], B15-B23 blank");
            bool named = true;
            for (int k = a01; k < b01 + 23; k++) named = named && r2.param[size_t(k)].empty() == r2.label[size_t(k)].empty();
            const auto r69 = set(*h, p, {{0, 69.0f}});
            std::printf("    program 69, unit A: %s\n    unit B: %s\n", slots(r69, a01).c_str(), slots(r69, b01).c_str());
            for (int k = a01; k < b01 + 23; k++) named = named && r69.param[size_t(k)].empty() == r69.label[size_t(k)].empty();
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
        // GainChange (program 26's expander on B, entry 5) is a meter: shown as one, nothing set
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
            const int b05 = param("b05");
            const auto r26 = set(*h, p, {{0, 26.0f}});
            const auto rg = set(*h, p, {{b05, 0.3f}});
            check(r26.label[size_t(b05)] == "GainChange" && r26.param[size_t(b05)] == "(meter)" && rg.param[size_t(b05)] == r26.param[size_t(b05)] &&
                      rg.status.empty(),
                  "program 26, B5 [" + r26.label[size_t(b05)] + " " + r26.param[size_t(b05)] + "]; moved: [" + rg.param[size_t(b05)] + "], status [" +
                      rg.status + "]");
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
            const Out o6 = noise_of({{out, 6.0f}}), ooff = noise_of({{out, -60.0f}}), i6 = noise_of({{in, 6.0f}}), ioff = noise_of({{in, -60.0f}});
            std::snprintf(b, sizeof b, "OUTPUT +6 dB [%s]: %+.2f dB; off [%s]: %s", o6.r.param[size_t(out)].c_str(), db(o6.rms_l, base.rms_l),
                          ooff.r.param[size_t(out)].c_str(), ooff.rms_l == 0 && ooff.rms_r == 0 ? "silent" : "not silent");
            check(std::abs(db(o6.rms_l, base.rms_l) - 6.0) < 0.01 && ooff.rms_l == 0 && ooff.rms_r == 0, b);
            std::snprintf(b, sizeof b, "INPUT +6 dB [%s]: %+.2f dB; off [%s]: %+.1f dB (the unit's own noise)", i6.r.param[size_t(in)].c_str(),
                          db(i6.rms_l, base.rms_l), ioff.r.param[size_t(in)].c_str(), db(ioff.rms_l, base.rms_l));
            check(std::abs(db(i6.rms_l, base.rms_l) - 6.0) < 0.5 && db(ioff.rms_l, base.rms_l) < -40, b);
        }

        // while audio runs: slots, bypass and a pot change without allocating, one SysEx message at a
        // time (no "Receive Error" on the display); then the session's state brings the edits back
        {
            Params p(t.info);
            auto h = live(p);
            run_audio(*h, 0.5);
            set(*h, p, {{a03, 0.9f}, {a05, 0.25f}, {b03, 0.2f}, {b01, 0.6f}, {byB, 1.0f}, {mdB, 1.0f}, {in, 3.0f}});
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
