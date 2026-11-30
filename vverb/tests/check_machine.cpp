// check_machine FIRMWARE_DIR [--quick]: the V-Verb machine, JUCE-free. FIRMWARE_DIR holds the
// REV2496 v1.2 flash image (rev2496_1-2.bin, 512 KB). The firmware stays on your computer: this
// runs only there, never in CI.
//   1. power-on: the ARM boots from the flash image and boots the SHARC from the stream it sends;
//      the firmware's own power-on memories and routing, read back from its RAM;
//   2. memories and combis chosen by MIDI, before audio starts and while it runs: what the
//      firmware then holds, against the flash image's records; allocation while a load runs;
//   3. the interpreter against the translator (JIT): bit for bit, also when switched while running;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. CPU use at 48 and 96 kHz, translated and interpreted.
// --quick leaves out 4.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/vverb_machine.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

enum P { ProgA, ProgB, Combi, Inputs, Output, Dsp, NumParams };

double thread_cpu() {
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

std::vector<float> defaults(const kit::MachineType& t) {
    std::vector<float> v;
    for (auto& p : t.info.params) v.push_back(p.def);
    return v;
}

// A machine driven directly (no Host): prepared at `rate`, given `v`, then `seconds` of noise in
// 512-sample blocks. at(k, m, v): called before block k, may change v (then set_params is called).
template <class At>
std::vector<float> run(const kit::MachineType& t, const kit::RomSet& roms, int rate, std::vector<float> v, double seconds,
                       At at, double* cpu = nullptr, long* allocs = nullptr) {
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::printf("  FAIL boot: %s\n", err.c_str());
        std::exit(1);
    }
    m->prepare(rate, 512);
    m->set_params(v);
    const int n = 512, blocks = int(seconds * rate / n);
    std::vector<float> in(n), out;
    std::mt19937 rng(11);
    std::normal_distribution<float> nd(0, 0.05f);
    std::vector<float> ol(n), orr(n);
    double c = 0;
    long a = 0;
    for (int k = 0; k < blocks; k++) {
        if (at(k, *m, v)) m->set_params(v);
        for (auto& x : in) x = nd(rng);
        const float* ins[2] = {in.data(), in.data()};
        kit_test::allocations = 0;
        kit_test::counting = true;
        const double c0 = thread_cpu();
        m->process(ins, ol.data(), orr.data(), n);
        c += thread_cpu() - c0;
        kit_test::counting = false;
        a += kit_test::allocations;
        out.insert(out.end(), ol.begin(), ol.end());
        out.insert(out.end(), orr.begin(), orr.end());
    }
    if (cpu) *cpu = c / seconds;
    if (allocs) *allocs = a;
    return out;
}

auto none = [](int, kit::Machine&, std::vector<float>&) { return false; };

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s FIRMWARE_DIR [--quick]\n", argv[0]);
        return 2;
    }
    const bool quick = argc > 2 && !std::strcmp(argv[2], "--quick");
    const auto& t = vverbplug::machine_type();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("firmware: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };

    std::printf("1. power-on\n");
    std::unique_ptr<kit::Machine> m;
    {
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        m = t.boot(roms, "", &err);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(m != nullptr, "boots from the flash image" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        std::printf("       boot, DSP boot and the power-on loads took %.2f s here\n", sec);
        m->prepare(48000, 512);
        m->set_params(defaults(t));
        auto r = m->readouts();
        std::printf("       %s\n", r.panel.c_str());
        check(r.param[ProgA] == "1 V-VERB" && r.param[ProgB] == "2 CONCERT HALL",
              "the firmware restored memory 1 on A and 2 on B (read from its RAM; names from the flash)");
        check(r.panel.find("routing 0") != std::string::npos && r.panel.find("96000 Hz") != std::string::npos,
              "routing 0 and the 96 kHz clock, the settings v1.2's flash image holds");
    }

    std::printf("2. memories and combis by MIDI\n");
    {
        auto v = defaults(t);
        v[ProgA] = 50;
        v[ProgB] = 120;
        m->set_params(v);   // before audio: loaded here, on this thread
        auto r = m->readouts();
        check(r.param[ProgA] == "50 VINTAGE 250" && r.param[ProgB] == "120 EXCITINGHALL",
              "before audio: A 50 and B 120 are loaded when set_params returns (" + r.param[ProgA] + ", " + r.param[ProgB] + ")");
        v[Combi] = 2;
        m->set_params(v);
        r = m->readouts();
        std::printf("       combi: %s\n       firmware: %s\n", r.param[Combi].c_str(), r.panel.c_str());
        check(r.param[ProgA].rfind("98 ", 0) == 0 && r.param[ProgB].rfind("16 ", 0) == 0 && r.panel.find("routing 6") != std::string::npos,
              "combi 2: the firmware holds the combi record's memories (A 98, B 16) and routing (6)");
        v[Combi] = 0;
        m->set_params(v);
        r = m->readouts();
        check(r.param[ProgA].rfind("50 ", 0) == 0 && r.param[ProgB].rfind("120 ", 0) == 0,
              "combi back to 0: A 50 and B 120 again (" + r.panel + ")");
    }
    {
        // while audio runs: the audio thread sends the MIDI; the firmware takes it in audio time.
        // Memories with other algorithms than the power-on ones run SHARC code not run before.
        for (int interp = 0; interp < 2; interp++) {
            auto v = defaults(t);
            v[Dsp] = float(interp);
            std::string err;
            auto mm = t.boot(roms, "", &err);
            mm->prepare(48000, 512);
            mm->set_params(v);
            std::vector<float> z(512, 0.0f), ol(512), orr(512);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < 20; k++) mm->process(zi, ol.data(), orr.data(), 512);
            std::string got;
            long total = 0;
            bool all = true;
            for (int prog : {50, 120, 160, 200, 30}) {
                v[ProgA] = float(prog);
                mm->set_params(v);
                long allocs = 0;
                double worst = 0;
                for (int k = 0; k < int(3.0 * 48000 / 512); k++) {
                    kit_test::allocations = 0;
                    kit_test::counting = true;
                    const double c0 = thread_cpu();
                    mm->process(zi, ol.data(), orr.data(), 512);
                    worst = std::max(worst, thread_cpu() - c0);
                    kit_test::counting = false;
                    allocs += kit_test::allocations;
                }
                const auto ro = mm->readouts();
                const std::string r = ro.param[ProgA] + (ro.status.empty() ? "" : " [" + ro.status + "]");
                all = all && ro.status.empty() && r.rfind(std::to_string(prog) + " ", 0) == 0;
                char line[160];
                std::snprintf(line, sizeof line, "\n         %-18s %5ld allocations, slowest 512-sample block %.1f ms CPU (%.1f ms of audio)", r.c_str(),
                              allocs, worst * 1e3, 512 * 1e3 / 48000);
                got += line;
                total += allocs;
            }
            check(all, std::string(interp ? "interpreted" : "translated") + ": A 50, 120, 160, 200, 30 by MIDI while audio runs, "
                                                                        "3 s each; the firmware holds each" + got);
            if (interp) check(total == 0, "  and the audio thread allocated nothing");
            else
                std::printf("  info the audio thread allocated %ld times (the translator compiling SHARC code first run after "
                            "audio started; NOTES.md)\n", total);
        }
    }

    {
        // the delay algorithms (memories 9, 10, 160 among them) run their delay lines in the SDRAM
        // through DMA; once a line has gone round, a tap's address is made outside the SDRAM
        // (NOTES.md A6). 10 s each, on A and on B: the DSP keeps running and the output is not silent.
        std::string got;
        bool all = true;
        for (int engine = 0; engine < 2; engine++)
            for (int prog : {9, 10, 160}) {
                auto v = defaults(t);
                v[engine ? ProgB : ProgA] = float(prog);
                std::string status;
                auto out = run(t, roms, 48000, v, 10.0, [&](int k, kit::Machine& mm, std::vector<float>&) {
                    if (k == int(10.0 * 48000 / 512) - 1) status = mm.readouts().status;
                    return false;
                });
                double e = 0;
                for (size_t i = out.size() / 2; i < out.size(); i++) e += double(out[i]) * out[i];
                all = all && status.empty() && e > 1e-6;
                got += std::string("\n         ") + (engine ? "B " : "A ") + std::to_string(prog) + (status.empty() ? ": running" : ": " + status) +
                       (e > 1e-6 ? "" : ", silent");
            }
        check(all, "delay memories 9, 10 and 160 on each engine, 10 s of noise: the DSP keeps running" + got);
    }

    std::printf("3. interpreter = translator\n");
    {
        auto v = defaults(t);
        v[ProgA] = 50;   // not the power-on memory: code translated while running
        auto jit = run(t, roms, 48000, v, 3.0, none);
        v[Dsp] = 1;
        auto ip = run(t, roms, 48000, v, 3.0, none);
        double e = 0;
        for (float x : jit) e += double(x) * x;
        check(e > 1e-6, "the output is not silent");
        check(jit == ip, "3 s of noise through A 50 / B 2: translated and interpreted outputs equal, bit for bit");
        v[Dsp] = 0;
        auto sw = run(t, roms, 48000, v, 3.0, [](int k, kit::Machine&, std::vector<float>& vv) {
            if (k == 100 || k == 200) { vv[Dsp] = k == 100 ? 1.0f : 0.0f; return true; }
            return false;
        });
        check(sw == ip, "switched to the interpreter and back while running: the same output");
    }

    if (!quick) {
        kit_test::Spec s;
        s.change_param = ProgA;
        s.change_to = 50;
        s.settle_seconds = 3.0;   // the firmware loads the memory in about a second of unit time
        s.tail_settings = {{"A 50 VINTAGE 250, B 120", {50, 120}}};
        s.skip["latency"] = "no memory is known to pass the input through unchanged (the kit's Mix gives the dry path)";
        fails += kit_test::run_standard_checks(t, roms, s);
    }

    std::printf("5. CPU use (one thread, process() only, 10 s of noise, 512-sample blocks)\n");
    for (int rate : {48000, 96000})
        for (int interp = 0; interp < 2; interp++) {
            auto v = defaults(t);
            v[Dsp] = float(interp);
            double cpu = 0;
            run(t, roms, rate, v, 10.0, none, &cpu);
            std::printf("       host %d Hz, %s: %.1f %% of one core (the unit runs at its own 96 kHz)\n", rate,
                        interp ? "interpreted" : "translated ", 100 * cpu);
        }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
