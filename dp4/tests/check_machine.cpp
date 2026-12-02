// check_machine ROM_DIR: the DP/4 machine, JUCE-free.
//   1. configurations and unit presets loaded through the OS by program change, read back from its display;
//   2. the four inputs and outputs on the host's pair: what feeds inputs 3/4, which outputs are heard;
//   3. an impulse through the host at 48 kHz: the reverb is heard, at what level, for how long;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. live changes while audio runs: how long until the display shows them;
//   6. the hardware panel: > and SELECT load the next configuration and it is adopted, a unit's preset
//      from the panel, and the battery RAM across a reboot;
//   7. the analog model's hook (off in the plugin): it runs, allocates nothing and adds its latency.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dp4_machine.hpp"
#include "../plugin/dp4_panel.hpp"
#include "../core/analog_stage.hpp"
#include "../core/engine.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

const kit::MachineType& T() { return dp4plug::machine_type(); }
enum { PConfig, PPresetA, PPresetB, PPresetC, PPresetD, PInputs34, POutputs };

struct Run {
    std::vector<float> l, r;
};

// A fresh host at 48 kHz on `values` (the first params), then `seconds` of input: an impulse (0.5,
// both inputs) at sample 100, or noise for the first second.
Run render_with(const kit::RomSet& roms, std::vector<float> values, double seconds, bool noise = false) {
    kit_test::Params p(T().info);
    for (size_t i = 0; i < values.size(); i++) p.v[i].store(values[i]);
    kit::Host* hp = nullptr;
    kit_test::render(T(), roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    const int total = int(seconds * 48000);
    std::vector<float> in(size_t(total), 0.0f);
    uint32_t x = 1;
    if (noise)
        for (int i = 0; i < 48000 && i < total; i++) x = x * 1664525u + 1013904223u, in[size_t(i)] = 0.1f * (float(x >> 8) / 8388608.0f - 1.0f);
    else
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
// about its own steady level (the fixed-point loops can leave a few LSB of DC, which the unit's
// output coupling blocks).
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

    std::printf("1. configurations and presets by program change, read back from the display\n");
    {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        m->prepare(48000, 512);
        check(m->readouts().panel == "Select 4U Psets|cmp~pit~rev+ddl", "after a cold start: [" + m->readouts().panel + "]");
        struct Case {
            std::vector<float> v;   // config, preset A-D
            const char* want[5];
        };
        const char* own = "the configuration's";
        const char* none = "not in this configuration";
        const Case cases[] = {
            {{14, -1, -1, -1, -1}, {"14 Bloom Room", own, none, own, none}},
            {{0, -1, -1, -1, -1}, {"00 MonoInVocalSetup", own, none, none, none}},
            {{21, -1, -1, -1, -1}, {"21 Rm1 Rm2 Hall", own, own, own, none}},
            {{43, 54, 4, -1, -1}, {"43 4 Mono Reverbs", "54 Large Plate Rev", "04 Slam Plate", own, own}},
            {{43, -1, 4, -1, -1}, {"43 4 Mono Reverbs", own, "04 Slam Plate", own, own}},
            {{50, 3, 7, -1, -1}, {"50 Select 4U Psets", "03 PhaseFlange Verb", none, none, none}},
            {{51, 5, -1, 7, -1}, {"51 Select 2U Psets", "05 Horn Verb", none, "07 Phased Hall", none}},
        };
        for (auto& c : cases) {
            std::vector<float> v = {c.v[0], c.v[1], c.v[2], c.v[3], c.v[4], 1, 2};
            m->set_params(v);
            auto r = m->readouts();
            bool ok = r.status.empty();
            std::string got;
            for (int k = 0; k < 5; k++) {
                ok = ok && r.param[size_t(k)] == c.want[k];
                got += (k ? " / " : "") + r.param[size_t(k)];
            }
            char what[48];
            std::snprintf(what, sizeof what, "config %g, presets %g %g %g %g: ", double(c.v[0]), double(c.v[1]), double(c.v[2]),
                          double(c.v[3]), double(c.v[4]));
            check(ok, what + got + " display [" + r.panel + "]" + (r.status.empty() ? "" : " (" + r.status + ")"));
        }
        check(m->state().size() == 32768, "machine state = the 32 KB battery RAM");
    }

    std::printf("2. the four inputs and outputs on the host's pair (config 43, four mono reverbs, A>1 B>2 C>3 D>4)\n");
    {
        auto level = [&](float in34, float outs) {
            Run o = render_with(roms, {43, -1, -1, -1, -1, in34, outs}, 2.0, true);
            return std::max(peak(o.l), peak(o.r));
        };
        const float o12 = level(0, 0), o34_silent = level(0, 1), o34_fed = level(1, 1), mix = level(1, 2);
        char b[160];
        std::snprintf(b, sizeof b, "outputs 1/2 %.3f; outputs 3/4 with inputs 3/4 silent %.5f, fed %.3f; both pairs %.3f", double(o12),
                      double(o34_silent), double(o34_fed), double(mix));
        check(o12 > 0.01f && o34_silent < 1e-4f && o34_fed > 0.01f && mix > 0.01f, b);
        // 4U (config 3, one source): outputs 1/2 carry the unit, 3/4 are muted as on the DP/4+ board, and
        // "1/2 and 3/4" hears outputs 1/2 at full level rather than half.
        auto level4u = [&](float outs) {
            Run o = render_with(roms, {3, -1, -1, -1, -1, 1, outs}, 2.0, true);
            return std::max(peak(o.l), peak(o.r));
        };
        const float u12 = level4u(0), u34 = level4u(1), umix = level4u(2);
        std::snprintf(b, sizeof b, "config 3 (4U): outputs 1/2 %.3f; outputs 3/4 %.5f; both pairs %.3f", double(u12), double(u34),
                      double(umix));
        check(u12 > 0.01f && u34 < 1e-4f && std::fabs(umix - u12) < 1e-6f, b);
    }

    std::printf("3. an impulse through the host at 48 kHz\n");
    {
        struct Case {
            int config;
            double min_ring, max_ring;
        };
        const Case cases[] = {{14, 0.5, 15.0}, {21, 0.3, 15.0}, {43, 0.3, 15.0}};
        for (auto& c : cases) {
            Run o = render_with(roms, {float(c.config)}, 16.0);
            const float pk = std::max(peak(o.l), peak(o.r));
            const double rg = ring(o);
            char b[200];
            std::snprintf(b, sizeof b, "config %d: peak %.3f (L %.3f R %.3f), rung out (60 dB down or 4 LSB) %.2f s after the impulse",
                          c.config, double(pk), double(peak(o.l)), double(peak(o.r)), rg - 100.0 / 48000.0);
            check(pk > 0.01f && rg > c.min_ring && rg < c.max_ring, b);
        }
    }

    std::printf("4. the kit's checks\n");
    {
        Spec spec;
        spec.change_param = PConfig, spec.change_to = 21.0f, spec.settle_seconds = 3.0;   // Bloom Room -> Rm1 Rm2 Hall
        spec.panel_key = {{dp4plug::KeyRight, dp4plug::KeySelect}, PConfig, 3.0};     // > SELECT: configuration 15
        spec.panel_override = {{dp4plug::KeyRight, dp4plug::KeySelect}, PConfig, 21.0f, 3.0};   // the host sets 21 first
        // the longest decaying configuration (45 rings 11.2 s of the 30 s), and three that never stop
        spec.tail_settings = {{"config 45, The Pad Maker", {45}}, {"config 4, PitchSwept Chain", {4}},
                              {"config 40, DDL Plt Flanger", {40}}, {"config 49, Lunar Self-Gen", {49}}};
        spec.skip["latency"] = "no configuration is the input alone: each mixes its own direct sound with the effects";
        fails += run_standard_checks(t, roms, spec);
    }

    std::printf("5. live changes while audio runs\n");
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        auto run_until = [&](int param, const std::string& want, double max_s) {
            std::vector<float> z(256, 0.0f), ol(256), orr(256);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < int(max_s * 48000 / 256); k++) {
                host->process(zi, ol.data(), orr.data(), 256);
                if (k % 4 == 0) {
                    host->refresh_readouts();
                    auto r = host->readouts();
                    if (r.param[size_t(param)] == want && r.status.empty()) return (k + 1) * 256 / 48000.0;
                }
            }
            return -1.0;
        };
        p.v[PConfig].store(21.0f);
        host->sync();
        double s1 = run_until(PConfig, "21 Rm1 Rm2 Hall", 6);
        check(s1 > 0, "configuration 14 -> 21 shown after " + std::to_string(s1) + " s of audio");
        p.v[PConfig].store(43.0f);
        p.v[PPresetA].store(54.0f);
        host->sync();
        double s2 = run_until(PPresetA, "54 Large Plate Rev", 8);
        check(s2 > 0, "configuration 43 with preset 54 on unit A shown after " + std::to_string(s2) + " s of audio");
    }

    std::printf("6. the hardware panel\n");
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        run_audio(*host, 0.3);
        auto ps = host->panel();
        check(ps.alpha.substr(0, 16) == "Bloom      Room ", "the LCD: [" + ps.alpha + "]");
        check(ps.digits.size() == 2 && ps.digits[0] == 0x06 && ps.digits[1] == 0x66, "the digits show 1 4");
        press(*host, {dp4plug::KeyRight});
        run_audio(*host, 0.3);
        const std::string next = host->panel().alpha;
        press(*host, {dp4plug::KeySelect});
        run_audio(*host, 3.0);
        check(next.substr(0, 16) == "Kik Snr  Toms   " && host->panel().alpha.substr(0, 16) == "Kik Snr  Toms   ",
              ">: [" + next + "], SELECT: [" + host->panel().alpha + "]");
        check(adopt(*host, p) && std::lround(p.v[PConfig].load()) == 15, "adopted as the configuration parameter: 15");
        host->sync();
        run_audio(*host, 1.0);
        check(host->readouts().param[PConfig] == "15 Kik Snr Toms" && host->readouts().status.empty(),
              "and not loaded again: [" + host->readouts().param[PConfig] + "]");
        // unit A, the data knob down two presets, SELECT: unit A's preset set on the panel
        press(*host, {dp4plug::KeyA});
        press(*host, {dp4plug::KeyKnobDown, dp4plug::KeyKnobDown});
        run_audio(*host, 0.5);
        const std::string pick = host->panel().alpha;
        press(*host, {dp4plug::KeySelect});
        run_audio(*host, 3.0);
        check(pick.substr(16, 2) == "A:" && host->readouts().param[PPresetA] == "set on the panel" &&
                  host->readouts().param[PConfig] == "15 Kik Snr Toms",
              "A, knob down 2: [" + pick + "], SELECT: [" + host->panel().alpha + "], preset A: [" +
                  host->readouts().param[PPresetA] + "]");
        // the host's next setting loads over it: unit A back to the configuration's own
        p.v[PPresetB].store(4.0f);
        host->sync();
        run_audio(*host, 5.0);
        check(host->readouts().param[PPresetA] == "the configuration's" && host->readouts().param[PPresetB] == "04 Slam Plate",
              "the host sets preset B 4: A [" + host->readouts().param[PPresetA] + "], B [" + host->readouts().param[PPresetB] + "]");
        // the battery RAM as the session's machine state
        run_audio(*host, 0.6);
        std::string err;
        const std::string state = host->machine_state();
        check(state.size() == 32768, "machine state = the 32 KB battery RAM");
        auto m2 = t.boot(roms, state, &err);
        check(m2 != nullptr, "boots from that state");
        if (m2) {
            m2->prepare(48000, 512);
            check(m2->readouts().panel.rfind("Kik Snr  Toms", 0) == 0 || m2->readouts().panel.rfind("Slam Plate", 0) == 0,
                  "after a reboot with that state: [" + m2->readouts().panel + "]");
        }
    }

    std::printf("7. the analog model's hook (off in the plugin)\n");
    {
        auto run = [&](bool with, long* lat, long* allocs) {
            dp4::Engine e;
            dp4::AnalogModel a;
            if (with) e.set_analog(&a);
            e.boot(roms.bytes(0), roms.bytes(1), "");
            e.prepare(48000, 512);
            dp4::Target tg;
            tg.config = 43;
            e.set_target(tg);
            e.run_until_idle();
            *lat = e.latency();
            Run o{std::vector<float>(48000), std::vector<float>(48000)};
            std::vector<float> in(48000, 0.0f);
            in[100] = 0.5f;
            const long before = allocations.load();
            counting = true;
            for (int k = 0; k < 48000; k += 512) {
                const int n = std::min(512, 48000 - k);
                const float* ins[2] = {in.data() + k, in.data() + k};
                e.process(ins, o.l.data() + k, o.r.data() + k, n);
            }
            counting = false;
            *allocs = allocations.load() - before;
            return o;
        };
        long lat0 = 0, lat1 = 0, al0 = 0, al1 = 0;
        Run plain = run(false, &lat0, &al0), model = run(true, &lat1, &al1);
        bool finite = true, differs = false;
        for (size_t i = 0; i < plain.l.size(); i++) {
            finite = finite && std::isfinite(model.l[i]) && std::isfinite(model.r[i]);
            differs = differs || model.l[i] != plain.l[i];
        }
        check(finite && differs && al0 == 0 && al1 == 0, "with the model: finite, not the plain converters, no allocation (" +
                                                             std::to_string(al0) + ", " + std::to_string(al1) + ")");
        const long want = std::lround(65.14 * 48000.0 / dp4::kFs);
        check(lat1 - lat0 == want, "latency " + std::to_string(lat0) + " -> " + std::to_string(lat1) + " host samples (+" +
                                       std::to_string(want) + ": 65.14 machine samples)");
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
