// check_machine ROM_DIR: the DP/2 machine, JUCE-free.
//   1. programs loaded through the OS by program change, read back from its display;
//   2. an impulse through the host at 48 kHz: the reverb is heard, at what level, for how long;
//   3. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   4. a live program change while audio runs: how long until the display shows it;
//   5. the hardware panel: NEXT and the data knob on the keys, adopting what they set, SYSTEM/MIDI and
//      back, and the battery RAM across a reboot.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dp2_machine.hpp"
#include "../plugin/dp2_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

const kit::MachineType& T() { return dp2plug::machine_type(); }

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
            m->set_params({float(c.program)});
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

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
