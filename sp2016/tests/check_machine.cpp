// check_machine ROM_DIR: the SP2016 machine, JUCE-free.
//   1. the core through the plugin's path: every program's impulse response at its defaults, from the
//      machine directly at 39,051 Hz, equals sp::Machine's own (load_rom, select);
//   2. readouts: the decay display for every step of every program;
//   3. an impulse through the host at 48 kHz in every program: the reverb is heard, at what level;
//      a longer decay rings longer; a program change starts from silence;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. knob changes while audio runs take no allocation on the audio thread, and keep the tail.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/sp2016_machine.hpp"
#include "../core/sp2016.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

const kit::MachineType& T() { return sp2016plug::machine_type(); }

int param(const std::string& id) {
    const auto& ps = T().info.params;
    for (size_t i = 0; i < ps.size(); i++)
        if (ps[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id.c_str());
    std::exit(2);
}

struct Run {
    std::vector<float> l, r;
};

// An impulse (0.5, both inputs) at sample 100 through a fresh host at 48 kHz.
Run impulse(const kit::RomSet& roms, kit_test::Params& p, double seconds) {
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

// Seconds until the output stays 60 dB under its peak (10 ms windows).
double ring(const Run& o) {
    const float ref = std::max(peak(o.l), peak(o.r));
    size_t last = 0;
    for (size_t i = 0; i < o.l.size(); i++)
        if (std::max(std::fabs(o.l[i]), std::fabs(o.r[i])) > ref * 1e-3f) last = i;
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
    const auto& P = sp::programs();

    std::printf("1. the core: the plugin's path (build, use) against sp::Machine's own\n");
    for (size_t p = 0; p < P.size(); p++) {
        size_t slot = 0;
        for (; slot < t.info.roms.size(); slot++)
            if (t.info.roms[slot].known[0].label == P[p].rom) break;
        sp::Machine a, b;
        a.load_rom(roms.bytes(slot));
        a.select(int(p));
        sp::Rom rom;
        rom.parse(roms.bytes(slot));
        sp::Setup s;
        std::string err;
        const bool built = sp::build(rom, int(p), sp::default_knobs(int(p)), s, err);
        b.use(&s, true);
        const int n = 20000;
        std::vector<float> in(n, 0.0f), al(n), ar(n), bl(n), br(n);
        in[0] = 0.5f;
        a.process(in.data(), in.data(), al.data(), ar.data(), n);
        b.process(in.data(), in.data(), bl.data(), br.data(), n);
        check(built && al == bl && ar == br && peak(al) > 0, std::string(P[p].name) + ": identical, peak " + std::to_string(peak(al)));
    }

    std::printf("2. readouts\n");
    {
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.05, [](int) { return 512; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        const int prog = param("program");
        struct D {
            int program;
            const char* id;
            int step;
            const char* shown;
        };
        const D ds[] = {{0, "roomDecay", 0, "0.2 s"},     {0, "roomDecay", 11, "10 s"},   {1, "plateDecay", 3, "1.5 s"},
                        {2, "hdPlateDecay", 17, "100 s"}, {3, "stRoomDecay", 9, "1.2 s"}, {3, "stRoomDecay", 33, "30 s"},
                        {4, "gatedDecay", 20, "3.4 s"},   {5, "rmxDecay", 6, "200 ms"},   {3, "stRoomPredelay", 24, "25 ms"},
                        {0, "roomPredelay", 3905, "100 ms"}};
        for (const D& d : ds) {
            p.v[size_t(prog)].store(float(d.program));
            p.v[size_t(param(d.id))].store(float(d.step));
            h->sync();
            const auto o = h->readouts();
            const std::string got = o.param[size_t(param(d.id))];
            check(got == d.shown, std::string(d.id) + " " + std::to_string(d.step) + ": " + got);
        }
        p.v[size_t(prog)].store(0.0f);
        h->sync();
        check(h->readouts().param[size_t(param("plateDecay"))].empty(), "another program's knob reads blank");
        p.v[size_t(prog)].store(4.0f);
        h->sync();
        std::printf("       Gated Reverb: %s | %s\n", h->readouts().panel.c_str(), h->readouts().status.c_str());
    }

    std::printf("3. an impulse through the host at 48 kHz\n");
    {
        long lat = 0;
        {
            kit_test::Params p(t.info);
            kit::Host* hp = nullptr;
            kit_test::render(t, roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
            lat = std::unique_ptr<kit::Host>(hp)->latency();
        }
        std::printf("       latency %ld samples (the rate bridge)\n", lat);
        for (size_t pi = 0; pi < P.size(); pi++) {
            kit_test::Params p(t.info);
            p.v[size_t(param("program"))].store(float(pi));
            const Run o = impulse(roms, p, 4.0);
            const float pk = std::max(peak(o.l), peak(o.r));
            check(pk > 0.02f && pk < 1.0f, std::string(P[pi].name) + ": peak " + std::to_string(pk) + " for 0.5 in, rings " +
                                                std::to_string(ring(o)) + " s");
        }
        // decay 3 (1.5 s) against decay 8 (4 s) in the room
        kit_test::Params p(t.info);
        p.v[size_t(param("roomDecay"))].store(3.0f);
        const double r3 = ring(impulse(roms, p, 8.0));
        p.v[size_t(param("roomDecay"))].store(8.0f);
        const double r8 = ring(impulse(roms, p, 8.0));
        check(r8 > r3 * 1.6, "Room Reverb decay 1.5 s then 4 s: rings " + std::to_string(r3) + " s then " + std::to_string(r8) + " s");
        // pre-delay 100 ms moves the reverb's start by 100 ms
        p.v[size_t(param("roomDecay"))].store(3.0f);
        auto first = [&](const Run& o) {
            const float ref = std::max(peak(o.l), peak(o.r));
            for (size_t i = 0; i < o.l.size(); i++)
                if (std::max(std::fabs(o.l[i]), std::fabs(o.r[i])) > ref * 0.05f) return double(i);
            return -1.0;
        };
        const double f0 = first(impulse(roms, p, 1.0));
        p.v[size_t(param("roomPredelay"))].store(3905.0f);
        const double f1 = first(impulse(roms, p, 1.0));
        check(std::fabs((f1 - f0) / 48.0 - 100.0) < 1.0, "pre-delay 100 ms moves the reverb by " + std::to_string((f1 - f0) / 48.0) + " ms");
    }

    std::printf("4. ");
    {
        kit_test::Spec spec;
        spec.change_param = param("roomDecay"), spec.change_to = 11.0f;
        auto at = [&](int program, std::vector<std::pair<const char*, float>> kv, const char* name) {
            kit_test::Setting s{name, {}};
            for (auto& q : t.info.params) s.values.push_back(q.def);
            s.values[size_t(param("program"))] = float(program);
            for (auto& [id, v] : kv) s.values[size_t(param(id))] = v;
            return s;
        };
        spec.tail_settings = {   // every program's longest decay
            at(0, {{"roomDecay", 11}, {"roomPredelay", 19500}}, "Room 10 s, pre-delay 500 ms"),
            at(1, {{"plateDecay", 11}}, "Plate 10 s"),
            at(2, {{"hdPlateDecay", 16}}, "Hi Density Plate 50 s"),   // 100 s rings past the 60 s tail (shared/README.md, Tails)
            at(3, {{"stRoomDecay", 33}, {"stRoomPredelay", 300}}, "Stereo Room 30 s, pre-delay 300"),
            at(4, {{"gatedDecay", 20}}, "Gated Reverb 3.4 s"),
            at(5, {{"rmxDecay", 58}, {"rmxPredelay", 4000}}, "RMX longest"),
            at(6, {}, "Multi Tap"),
        };
        spec.tail_settle = 0.2;
        spec.dry = std::nullopt;
        spec.skip = {{"latency", "the output is the reverb alone: no setting passes the input through"}};
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf("5. knob changes while audio runs\n");
    {
        kit_test::Params p(t.info);
        p.v[size_t(param("program"))].store(3.0f);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        std::vector<float> in(256, 0.0f), l(256), r(256);
        const float* ins[2] = {in.data(), in.data()};
        in[0] = 0.5f;
        h->process(ins, l.data(), r.data(), 256);
        in[0] = 0.0f;
        for (int i = 0; i < 40; i++) h->process(ins, l.data(), r.data(), 256);
        float after = 0;
        long allocs = 0;
        for (int step = 0; step < 20; step++) {
            p.v[size_t(param("stRoomDecay"))].store(float(5 + step));
            p.v[size_t(param("stRoomHighRolloff"))].store(float(step % 16));
            h->sync();   // the control thread builds the program's words
            kit_test::allocations = 0;
            kit_test::counting = true;
            h->process(ins, l.data(), r.data(), 256);
            kit_test::counting = false;
            allocs += kit_test::allocations.load();
            after = std::max(after, peak(l));
        }
        check(allocs == 0, "taking 20 knob changes allocated " + std::to_string(allocs) + " times on the audio thread");
        check(after > 1e-4f, "the tail rings on through 20 knob changes: peak " + std::to_string(after));
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
