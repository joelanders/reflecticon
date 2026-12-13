// check_machine ROM_DIR: the TC 2290 machine, JUCE-free.
//   1. the factory presets 80-99: each recalled on its own keys, its settings read back from the
//      firmware against the plugin's preset table (and the names);
//   2. typed settings, every kind of parameter, read back from the firmware's RAM;
//   3. echoes: preset 80 at 100 ms is one repeat at equal strength, opposite in phase left and right
//      (the owner's manual, 5.5); panned with DELAY + DIRECT at 50, in phase; FEEDBACK 50 % repeats;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. a live change while audio runs, and a preset chosen alone coming back as parameters;
//   6. the hardware panel: keys, adopting what they set, the battery RAM across a reboot.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/tc2290_machine.hpp"
#include "../plugin/tc2290_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

// parameter indices (tc2290_machine.cpp's table order)
enum P {
    Preset, Delay, Feedback, HiCut, LoCut, FbInv, DelayVol, DirectVol, TotalVol, Pan, DelayInv, PanRoute,
    DlySpeed, DlyDepth, DlyWave, PanSpeed, PanDepth, PanWave, DynSpeed, DynDepth, DynWave,
    DlyMod, PanMod, DynMod, Reverse, DelayOn, Input, NumParams
};

// Runs a Hann-windowed 1 kHz burst (8 cycles, amplitude 0.3) through a host at 48 kHz and returns the
// correlation gains of the left and right outputs at `delay_ms` after it (and the host's latency).
struct Echo {
    double l = 0, r = 0;
};
Echo echo_at(kit::Host& h, double delay_ms) {
    const int rate = 48000, n = rate * 6 / 10, at = rate / 20;
    const int m = 8 * rate / 1000;
    std::vector<float> in(static_cast<size_t>(n), 0.0f), l(static_cast<size_t>(n)), r(static_cast<size_t>(n)), tpl(static_cast<size_t>(m));
    double e = 0;
    for (int k = 0; k < m; k++) {
        const double ph = double(k) / rate * 1000.0;
        tpl[size_t(k)] = float(0.3 * 0.5 * (1 - std::cos(2 * M_PI * ph / 8.0)) * std::sin(2 * M_PI * ph));
        in[size_t(at + k)] = tpl[size_t(k)];
        e += double(tpl[size_t(k)]) * tpl[size_t(k)];
    }
    for (int a = 0; a < n; a += 256) {
        const float* ins[2] = {in.data() + a, in.data() + a};
        h.process(ins, l.data() + a, r.data() + a, std::min(256, n - a));
    }
    Echo best;
    const long centre = at + long(h.latency()) + long(std::lround(delay_ms * rate / 1000.0));
    for (long s = centre - 24; s <= centre + 24; s++) {   // the largest correlation within +-0.5 ms
        double a = 0, b = 0;
        for (int k = 0; k < m && s + k < n; k++) a += l[size_t(s + k)] * tpl[size_t(k)], b += r[size_t(s + k)] * tpl[size_t(k)];
        a /= e, b /= e;
        if (std::fabs(a) + std::fabs(b) > std::fabs(best.l) + std::fabs(best.r)) best = {a, b};
    }
    return best;
}
double db(double g) { return 20.0 * std::log10(std::fabs(g) + 1e-12); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR\n", argv[0]);
        return 2;
    }
    const auto& t = tc2290plug::machine_type();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("ROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    char b[256];

    std::printf("1. the factory presets, recalled on the keys and read back\n");
    {
        using namespace kit_test;
        Params p(t.info);
        kit::Host* hp = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        std::string err;
        auto m = t.boot(roms, "", &err);
        const auto table = m->presets();
        check(table.size() == 20, "20 factory presets in the plugin's list");
        int same = 0;
        for (size_t j = 1; j <= table.size(); j++) {   // 81 .. 99, then 80 (the default, so not first)
            const size_t i = j % table.size();
            p.v[Preset].store(float(80 + i));   // the preset alone: recalled, then offered
            h->sync();
            run_audio(*h, 1.8);
            const auto off = h->panel().adopt;
            bool eq = off.size() == table[i].values.size();
            std::string diff;
            for (size_t k = 0; eq && k < off.size(); k++)
                if (std::fabs(off[k] - table[i].values[k]) > 1e-3f) {
                    eq = false;
                    std::snprintf(b, sizeof b, " %s: firmware %g, table %g", t.info.params[k].id.c_str(), double(off[k]),
                                  double(table[i].values[k]));
                    diff = b;
                }
            same += eq;
            if (!eq) check(false, table[i].name + diff);
            adopt(*h, p);
            h->sync();
            run_audio(*h, 0.3);
        }
        check(same == 20, std::to_string(same) + " of 20 factory presets match the firmware's own settings");
        check(table.size() == 20 && table[0].name == "80 Long Delay" && table[19].name == "99 Flanger III",
              "named from the manual: [" + (table.empty() ? std::string() : table[0].name + "] .. [" + table.back().name) + "]");
    }

    std::printf("2. typed settings, read back from the firmware\n");
    {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        m->prepare(48000, 512);
        std::vector<float> v;
        for (auto& prm : t.info.params) v.push_back(prm.def);
        struct Case {
            std::vector<std::pair<int, float>> set;
            std::vector<std::pair<int, const char*>> want;
        };
        const Case cases[] = {
            {{}, {{Preset, "80 Long Delay"}, {Delay, "1023 ms"}, {Feedback, "0 %"}, {HiCut, "33 kHz"}, {TotalVol, "85"}}},
            {{{Delay, 300.0f}}, {{Delay, "300 ms"}}},
            {{{Delay, 10.34f}}, {{Delay, "10.3 ms"}}},
            {{{Delay, 0.0f}}, {{Delay, "0.0 ms"}}},
            {{{Feedback, 50}, {HiCut, 1}, {LoCut, 2}, {FbInv, 1}}, {{Feedback, "50 %"}, {HiCut, "4 kHz"}, {LoCut, "0.2 kHz"}}},
            {{{DelayVol, 70}, {DirectVol, 60}, {TotalVol, 90}, {DelayInv, 1}}, {{DelayVol, "70"}, {DirectVol, "60"}, {TotalVol, "90"}}},
            {{{Pan, 20}}, {{Pan, ""}, {PanRoute, "none"}}},   // no panning without DELAY or DIRECT lit: the pan row says nothing
            {{{PanRoute, 3}}, {{Pan, "20"}, {PanRoute, "DELAY + DIRECT"}}},
            {{{DlySpeed, 2.5f}, {PanSpeed, 0.15f}, {DynSpeed, 10.0f}}, {{DlySpeed, "2.5 Hz"}, {PanSpeed, "0.15 Hz"}, {DynSpeed, "10 Hz"}}},
            {{{DlySpeed, 3.14f}}, {{DlySpeed, "3.1 Hz"}}},
            {{{DlyDepth, 77}, {PanDepth, 0}, {DynDepth, 99}}, {{DlyDepth, "77 %"}, {PanDepth, "0 %"}, {DynDepth, "99 %"}}},
            {{{DlyWave, 1}, {PanWave, 2}, {DynWave, 0}}, {{DlyWave, "RAND"}, {PanWave, "ENV"}, {DynWave, "SINE"}}},
            {{{DlyMod, 1}, {PanMod, 1}, {DynMod, 1}, {Reverse, 1}, {DelayOn, 0}}, {{DlyMod, " "}, {DelayOn, " "}}},
            {{{Input, -6.0f}}, {{Input, "-6.0 dB"}}},
        };
        for (auto& c : cases) {
            for (auto& [k, x] : c.set) v[size_t(k)] = x;
            m->set_params(v);
            auto r = m->readouts();
            std::string got, want;
            for (auto& [k, w] : c.want) {
                got += "[" + r.param[size_t(k)] + "]";
                want += "[" + std::string(w) + "]";
            }
            check(got == want && r.status.empty(), "want " + want + " got " + got + (r.status.empty() ? "" : " (" + r.status + ")"));
        }
        auto r = m->readouts();
        // each section shows what its select last picked: FEEDBACK the low cut (0.2, its point a LED),
        // OUTPUT the pan, MODULATION the DYN set's depth
        check(r.panel == "DLY 0  PRE 80  FB 2  OUT 20  MOD 99", "the display: [" + r.panel + "]");
        // presets other than the factory's: 0-79 recalled by number
        v[Preset] = 12;
        m->set_params(v);
        check(m->readouts().param[Preset] == "12", "preset 12: [" + m->readouts().param[Preset] + "]");
    }

    std::printf("3. echoes\n");
    {
        using namespace kit_test;
        Params p(t.info);
        p.v[Delay].store(100.0f);
        kit::Host* hp = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        run_audio(*h, 0.5);
        Echo e = echo_at(*h, 100.0);
        std::snprintf(b, sizeof b, "preset 80 at 100 ms: one repeat, L %+.3f (%.1f dB), R %+.3f (%.1f dB)", e.l, db(e.l), e.r, db(e.r));
        check(e.l * e.r < 0 && std::fabs(db(e.l) - db(e.r)) < 0.5 && db(e.l) > -14 && db(e.l) < -7, std::string(b) + ", opposite phase");
        Echo e2 = echo_at(*h, 200.0);
        std::snprintf(b, sizeof b, "FEEDBACK 0: no second repeat (%.1f dB)", db(std::fabs(e2.l) + std::fabs(e2.r)));
        check(db(std::fabs(e2.l) + std::fabs(e2.r)) < -50, b);
        p.v[PanRoute].store(3.0f);
        p.v[Pan].store(50.0f);
        h->sync();
        run_audio(*h, 2.5);
        e = echo_at(*h, 100.0);
        std::snprintf(b, sizeof b, "PAN DELAY + DIRECT at 50: L %+.3f, R %+.3f", e.l, e.r);
        check(e.l * e.r > 0 && std::fabs(db(e.l) - db(e.r)) < 1.0, std::string(b) + ", in phase");
        p.v[Feedback].store(50.0f);
        h->sync();
        run_audio(*h, 2.0);
        const Echo r1 = echo_at(*h, 100.0);
        // echo_at plays a new burst each time: the second repeat of this one comes 200 ms after it
        Params q(t.info);
        for (size_t i = 0; i < q.v.size(); i++) q.v[i].store(p.v[i].load());
        kit::Host* hq = nullptr;
        render(t, roms, q, 48000, 0.2, [](int) { return 256; }, &hq);
        std::unique_ptr<kit::Host> g(hq);
        run_audio(*g, 0.5);
        const Echo r2 = echo_at(*g, 200.0);
        const double step = db(std::fabs(r1.l) + std::fabs(r1.r)) - db(std::fabs(r2.l) + std::fabs(r2.r));
        std::snprintf(b, sizeof b, "FEEDBACK 50 %%: the second repeat %.1f dB under the first (the VCA law: 14.4)", step);
        check(std::fabs(step - 14.4) < 1.0, b);
    }

    std::printf("3b. the unit's own wet / dry: DIRECT, DELAY and TOTAL volumes (preset 80, delay 100 ms)\n");
    {
        using namespace kit_test;
        auto measure = [&](int param, float value, Echo& dry, Echo& wet) {
            Params p(t.info);
            p.v[Delay].store(100.0f);
            if (param >= 0) p.v[size_t(param)].store(value);
            kit::Host* hp = nullptr;
            render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
            std::unique_ptr<kit::Host> h(hp);
            run_audio(*h, 0.5);
            dry = echo_at(*h, 0.0);
            run_audio(*h, 0.3);
            wet = echo_at(*h, 100.0);
        };
        auto lvl = [](const Echo& e) { return db(std::fabs(e.l) + std::fabs(e.r)); };
        Echo d0, w0, d1, w1;
        measure(-1, 0, d0, w0);
        std::snprintf(b, sizeof b, "as it comes: dry %.1f dB, repeat %.1f dB", lvl(d0), lvl(w0));
        check(lvl(d0) > -12 && lvl(w0) > -12, b);
        measure(DirectVol, 0, d1, w1);
        std::snprintf(b, sizeof b, "DIRECT 0: dry %.1f dB, repeat %.1f dB (fully wet)", lvl(d1), lvl(w1));
        check(lvl(d1) < -60 && std::fabs(lvl(w1) - lvl(w0)) < 0.5, b);
        measure(DelayVol, 0, d1, w1);
        std::snprintf(b, sizeof b, "DELAY 0: dry %.1f dB, repeat %.1f dB (dry only)", lvl(d1), lvl(w1));
        check(lvl(w1) < -60 && std::fabs(lvl(d1) - lvl(d0)) < 0.5, b);
        measure(TotalVol, 0, d1, w1);
        std::snprintf(b, sizeof b, "TOTAL 0: dry %.1f dB, repeat %.1f dB (silence)", lvl(d1), lvl(w1));
        check(lvl(d1) < -60 && lvl(w1) < -60, b);
        {
            // DELAY 0 ms, fully wet: the board writes each nibble before it reads one at the same address, so with
            // the read page = the write page it plays what it has just written (the gate-level check's F3; reading
            // first gave the ring's oldest bits, about 1 s old)
            Params p(t.info);
            p.v[Delay].store(0.0f);
            p.v[DirectVol].store(0.0f);
            kit::Host* hp = nullptr;
            render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
            std::unique_ptr<kit::Host> h(hp);
            run_audio(*h, 0.5);
            const Echo e = echo_at(*h, 0.0);
            std::snprintf(b, sizeof b, "DELAY 0 ms, DIRECT 0: the wet signal %.1f dB at no delay (not a second late)", lvl(e));
            check(lvl(e) > -12, b);
        }
    }

    std::printf("4. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = Delay, spec.change_to = 300.0f, spec.settle_seconds = 2.0;   // 1023 -> 300 ms, typed
        spec.names_settle = 1.5;
        spec.panel_key = {{147, 123, 133, 137}, Preset, 1.5};          // PRESET 1 0 ENTER: preset 10
        spec.panel_override = {{147, 123, 133, 137}, Preset, 85.0f, 1.5};   // and the host sets 85 first
        std::vector<float> dry;
        for (auto& prm : t.info.params) dry.push_back(prm.def);
        dry[DelayVol] = 0;   // the direct path only: it goes round the converter, analog to the outputs
        spec.dry = dry;
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf("5. a live change while audio runs\n");
    {
        using namespace kit_test;
        Params p(t.info);
        kit::Host* hp = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        auto run_until = [&](int param, const std::string& want, double max_s) {
            for (int k = 0; k < int(max_s / 0.05); k++) {
                run_audio(*h, 0.05);
                auto r = h->readouts();
                if (r.param[size_t(param)] == want && r.status.empty()) return 0.05 * (k + 1);
            }
            return -1.0;
        };
        p.v[Delay].store(250.0f);
        h->sync();
        double s1 = run_until(Delay, "250 ms", 4);
        check(s1 > 0, "delay 1023 -> 250 ms shown after " + std::to_string(s1) + " s of audio");
        p.v[Feedback].store(40.0f);
        p.v[DlyMod].store(1.0f);
        p.v[DlyDepth].store(60.0f);
        h->sync();
        double s2 = run_until(DlyDepth, "60 %", 8);
        check(s2 > 0 && h->readouts().param[Feedback] == "40 %", "three changes at once, typed one section at a time: shown after " +
                                                                     std::to_string(s2) + " s");
        // a preset chosen alone: recalled, its settings offered back to the host
        p.v[Preset].store(86.0f);
        h->sync();
        run_audio(*h, 2.0);
        const bool took = adopt(*h, p);
        h->sync();
        run_audio(*h, 1.0);
        check(took && std::lround(p.v[Delay].load() * 10) == 100 && std::lround(p.v[Feedback].load()) == 50 &&
                  h->readouts().param[Preset] == "86 Flanger I",
              "preset 86 alone: its settings came back (delay " + std::to_string(p.v[Delay].load()) + ", feedback " +
                  std::to_string(p.v[Feedback].load()) + "), readout [" + h->readouts().param[Preset] + "]");
        // and kept: not typed back over by the host's old values
        run_audio(*h, 1.0);
        check(h->readouts().param[Delay] == "10.0 ms", "and kept: [" + h->readouts().param[Delay] + "]");
    }

    std::printf("6. the hardware panel\n");
    {
        using namespace kit_test;
        Params p(t.info);
        kit::Host* hp = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        run_audio(*h, 0.5);
        press(*h, {125, 102, 133, 133, 137});   // DELAY up (opens entry), 5 0 0 ENTER
        run_audio(*h, 1.5);
        auto ps = h->panel();
        check(ps.digits.size() == tc2290plug::kPanelDigits && ps.leds.size() == tc2290plug::kPanelLeds, "panel sizes");
        std::string got = h->readouts().panel;
        check(got.rfind("DLY 500", 0) == 0, "DELAY 5 0 0 ENTER on the keys: [" + got + "]");
        check(adopt(*h, p) && std::lround(p.v[Delay].load()) == 500, "adopted as the delay parameter");
        h->sync();
        run_audio(*h, 1.0);
        check(h->readouts().panel == got, "and not typed back (the display stays)");
        press(*h, {145, 145, 145});   // PAN DELAY-DIRECT three steps: both lit
        run_audio(*h, 1.5);
        ps = h->panel();
        check(ps.leds[12] == 255 && ps.leds[2] == 255, "PAN DELAY-DIRECT x3: both its LEDs lit");
        check(adopt(*h, p) && std::lround(p.v[PanRoute].load()) == 3, "adopted: Pan Delay-Direct = DELAY + DIRECT");
        h->sync();
        p.v[Feedback].store(30.0f);   // easy mode again: the driver types from what the firmware holds
        h->sync();
        double t_easy = -1;
        for (int k = 0; k < 40 && t_easy < 0; k++) {
            run_audio(*h, 0.2);
            if (h->readouts().param[Feedback] == "30 %" && h->readouts().param[PanRoute] == "DELAY + DIRECT") t_easy = 0.2 * (k + 1);
        }
        check(t_easy > 0, "easy mode after the panel: feedback 30 typed, shown after " + std::to_string(t_easy) + " s");
        // PRESET STORE into 7, recall 80, recall 7: the panel's settings come back
        press(*h, {147, 113, 157});   // PRESET 7 STORE
        run_audio(*h, 1.0);
        press(*h, {147, 112, 133, 137});   // PRESET 8 0 ENTER
        run_audio(*h, 1.5);
        const bool moved = h->readouts().panel.rfind("DLY 1023", 0) == 0;
        press(*h, {147, 113, 137});   // PRESET 7 ENTER
        run_audio(*h, 1.5);
        check(moved && h->readouts().panel.rfind("DLY 500  PRE 07", 0) == 0, "STORE 7, recall 80, recall 7: [" + h->readouts().panel + "]");
        run_audio(*h, 1.0);   // the battery copy is made every 0.5 s
        const std::string state = h->machine_state();
        check(state.size() == 8192, "machine state = the 8 KB battery RAM");
        std::string err;
        Params p2(t.info);
        kit::Host h2(t, p2.ptrs());
        h2.prepare(48000, 256);
        h2.install(t.boot(roms, state, &err));
        run_audio(h2, 0.5);
        press(h2, {147, 113, 137});
        run_audio(h2, 1.5);
        check(h2.readouts().panel.rfind("DLY 500  PRE 07", 0) == 0, "after a reboot with that state, PRESET 7: [" + h2.readouts().panel + "]");
        // the PPM: the firmware's own LEDs (11 -20, 21 -10, 31 -3, 41 0, 51 +3) from the peak detector
        auto bar = [&] {
            const auto lit = h2.panel().leds;
            std::string s;
            for (int k : {11, 21, 31, 41, 51}) s += lit[size_t(k)] ? '#' : '.';
            return s;
        };
        run_audio(h2, 0.5);
        const std::string quiet = bar();
        run_sine(h2, 0.5, 0.25f);
        const std::string mid = bar();
        run_sine(h2, 0.5, 1.12f);
        const std::string full = bar();
        check(quiet == "....." && mid == "##..." && full == "#####",
              "the PPM: silence [" + quiet + "], -12 dB FS [" + mid + "], +1 dB over full scale [" + full + "] (want ....., ##..., #####)");
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
