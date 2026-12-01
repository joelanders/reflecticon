// check_machine FIRMWARE_DIR [--quick]: the V-Verb machine, JUCE-free. FIRMWARE_DIR holds the
// REV2496 v1.2 flash image (rev2496_1-2.bin, 512 KB). The firmware stays on your computer: this
// runs only there, never in CI.
//   1. power-on: the ARM boots from the flash image and boots the SHARC from the stream it sends;
//      the firmware's own power-on memories and routing, read back from its RAM;
//   2. memories and combis chosen by MIDI, before audio starts and while it runs: what the
//      firmware then holds, against the flash image's records; allocation while a load runs;
//   3. the interpreter against the translator (JIT): bit for bit, also when switched while running;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. the front panel: the LCD and LEDs the firmware drives, keys and encoders into its panel
//      chain, a memory chosen on the panel offered back to the host;
//   6. skipping the ARM's waiting loops (vv_system.cpp run_until) against running every step: the
//      same outputs, link words, LEDs, LCD, MIDI out, ARM state and RAM through power-on, loads,
//      MIDI and panel use;
//   7. engine A's settings by NRPN: read back from the firmware, set from the host, clamped by the
//      algorithm, adopted after a memory load and a panel edit, kept through a session, heard;
//   8. CPU use at 48 and 96 kHz, translated and interpreted.
// --quick leaves out 4.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/vverb_machine.hpp"
#include "../plugin/vverb_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include "../core/vverb_unit.hpp"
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

// a setting's host parameter index by id
int param_index(const kit::MachineType& t, const char* id) {
    for (size_t i = 0; i < t.info.params.size(); i++)
        if (t.info.params[i].id == id) return int(i);
    std::printf("  FAIL no parameter %s\n", id);
    std::exit(1);
}

// the firmware's own numbers for each setting parameter, from the machine's state ("vv2 A B 16=84 ...
// b16=73 ..."), by parameter index; the parameter's NRPN number is in its help text
std::map<size_t, int> fw_values(const kit::MachineType& t, kit::Machine& m) {
    std::map<std::pair<int, int>, size_t> idx;   // (engine, nrpn) -> parameter
    for (size_t i = 0; i < t.info.params.size(); i++) {
        const std::string& h = t.info.params[i].help;
        const size_t at = h.find("as NRPN ");
        if (at == std::string::npos) continue;
        idx[{h.rfind("Engine B", 0) == 0 ? 1 : 0, std::atoi(h.c_str() + at + 8)}] = i;
    }
    std::map<size_t, int> out;
    std::istringstream in(m.state());
    std::string tok;
    in >> tok >> tok >> tok;
    while (in >> tok) {
        const int e = tok[0] == 'b' ? 1 : 0;
        const size_t eq = tok.find('=');
        const auto it = idx.find({e, std::atoi(tok.c_str() + e)});
        if (eq != std::string::npos && it != idx.end()) out[it->second] = std::atoi(tok.c_str() + eq + 1);
    }
    return out;
}
std::string fw_str(const kit::MachineType& t, kit::Machine& m, int i) {
    const auto v = fw_values(t, m);
    const auto it = v.find(size_t(i));
    return it == v.end() ? std::string() : std::to_string(it->second);
}

// the host taking what the panel offers: adopted values written into v
bool take_offer(const kit::PanelState& p, std::vector<float>& v) {
    bool any = false;
    for (size_t i = 0; i < p.adopt.size() && i < v.size(); i++)
        if (!std::isnan(p.adopt[i])) v[i] = p.adopt[i], any = true;
    return any;
}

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
                            "audio started; core/SOURCE.md)\n", total);
        }
    }

    {
        // the delay algorithms (memories 9, 10, 160 among them) run their delay lines in the SDRAM
        // through DMA; once a line has gone round, a tap's address is made outside the SDRAM
        // (core/SOURCE.md A6). 10 s each, on A and on B: the DSP keeps running and the output is not silent.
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
        s.tail_preset_every = std::getenv("VVERB_ALL_TAILS") ? 1 : 25;   // 300-odd memories and combis
        // PRESET one detent clockwise, then OK: engine A loads memory 2, offered to the host
        s.panel_key = {{vverbplug::kEncoderIds + 1, vverbplug::KeyOk}, ProgA, 1.5};
        s.panel_override = {{vverbplug::kEncoderIds + 1, vverbplug::KeyOk}, ProgA, 50.0f, 1.5};
        s.skip["latency"] = "no memory is known to pass the input through unchanged (the kit's Mix gives the dry path)";
        fails += kit_test::run_standard_checks(t, roms, s);
    }

    std::printf("5. front panel\n");
    {
        using namespace vverbplug;
        auto v = defaults(t);
        v[Dsp] = 1;   // interpreted: the translator would allocate compiling memory 3's code (2.)
        std::string err;
        auto mm = t.boot(roms, "", &err);
        mm->prepare(48000, 512);
        mm->set_params(v);
        std::vector<float> z(512, 0.0f), ol(512), orr(512);
        const float* zi[2] = {z.data(), z.data()};
        long allocs = 0;
        auto play = [&](double sec) {
            for (int k = 0; k < int(sec * 48000 / 512); k++) {
                kit_test::allocations = 0;
                kit_test::counting = true;
                mm->process(zi, ol.data(), orr.data(), 512);
                kit_test::counting = false;
                allocs += kit_test::allocations;
            }
        };
        auto tap = [&](int id) {
            mm->panel_key(id, true);
            play(0.15);
            mm->panel_key(id, false);
            play(0.8);
        };
        auto dots = [](const kit::PanelState& p) {
            long n = 0;
            for (auto d : p.pixels) n += d;
            return n;
        };
        play(0.5);
        auto p0 = mm->panel();
        check(p0.valid && p0.pixels.size() == 128 * 64 && dots(p0) > 500 && dots(p0) < 128 * 64 - 500,
              "the LCD shows what the firmware drew (" + std::to_string(dots(p0)) + " dark dots of 8192)");
        check(p0.leds[LedEngineA] && !p0.leds[LedEngineB] && p0.leds[Led96], "LEDs: ENGINE A and 96 kHz lit, ENGINE B dark");
        tap(KeyEngineB);
        auto p1 = mm->panel();
        check(p1.leds[LedEngineB] && !p1.leds[LedEngineA] && p1.pixels != p0.pixels, "ENGINE B: its LED lights and the LCD changes");
        // PRESET one detent clockwise, then OK: engine B loads memory 3, and the panel offers it
        mm->panel_key(kEncoderIds + 1, true);
        mm->panel_key(kEncoderIds + 1, false);
        bool ok_lit = false;
        for (int k = 0; k < 20; k++) {
            play(0.05);
            ok_lit = ok_lit || mm->panel().leds[LedOk] != 0;
        }
        check(ok_lit, "a turned PRESET wheel lights OK / TAP (the memory waits for OK)");
        tap(KeyOk);
        play(1.5);
        auto r = mm->readouts();
        auto p2 = mm->panel();
        check(r.param[ProgB].rfind("3 ", 0) == 0, "PRESET + OK on engine B: the firmware holds memory 3 (" + r.param[ProgB] + ")");
        check(p2.adopt.size() >= 2 && p2.adopt[ProgB] == 3.0f && p2.adopt[ProgA] == 1.0f && p2.adopt_serial != 0,
              "and offers it to the host (memory B = 3)");
        take_offer(p2, v);   // the host takes it (memory B = 3, and engine A's settings as the firmware holds them)
        mm->set_params(v);
        play(0.3);
        check(mm->panel().adopt.empty(), "taken: nothing more offered");
        auto before = mm->panel().pixels;
        mm->panel_key(kEncoderIds + 40 + 1, true);   // EDIT A, two detents
        mm->panel_key(kEncoderIds + 40 + 1, false);
        mm->panel_key(kEncoderIds + 40 + 1, true);
        mm->panel_key(kEncoderIds + 40 + 1, false);
        play(0.5);
        check(mm->panel().pixels != before, "EDIT A turned: the LCD shows the new value");
        tap(KeyEdit);
        auto p3 = mm->panel();
        check(p3.leds[LedEdit] != 0, "EDIT: its LED lights");
        check(allocs == 0, "the audio thread allocated nothing for the panel (" + std::to_string(allocs) + ")");
        check(mm->readouts().status.empty(), "the DSP kept running");
    }

    std::printf("6. skipping the ARM's waiting loops changes nothing\n");
    {
        using vverb::Unit;
        const auto& flash = roms.bytes(0);
        Unit a, b;   // a skips, b runs every step
        b.sys.set_skip_idle(false);
        std::string err;
        const bool up = a.power_on(flash, true, &err) && b.power_on(flash, true, &err);
        check(up, "both units power on" + (up ? std::string() : ": " + err));
        auto same = [](Unit& x, Unit& y, bool full) {
            if (x.sys.now() != y.sys.now() || x.sys.link_words != y.sys.link_words || x.board.out_n != y.board.out_n ||
                x.board.spi_tx_count != y.board.spi_tx_count || x.sys.glue.leds != y.sys.glue.leds ||
                x.sys.lcd.writes != y.sys.lcd.writes || x.sys.uart_tx != y.sys.uart_tx)
                return false;
            for (size_t i = 0; i < x.board.out_n; i++)
                if (x.board.out_a[i] != y.board.out_a[i] || x.board.out_b[i] != y.board.out_b[i]) return false;
            if (!full) return true;
            vv_arm7_state sx, sy;
            vv_arm7_get_state(x.sys.cpu(), &sx);
            vv_arm7_get_state(y.sys.cpu(), &sy);
            return !std::memcmp(&sx, &sy, sizeof sx) && vv_arm7_icycles(x.sys.cpu()) == vv_arm7_icycles(y.sys.cpu()) &&
                   x.sys.sdram == y.sys.sdram && x.sys.sram == y.sys.sram && !std::memcmp(&x.sys.lcd, &y.sys.lcd, sizeof x.sys.lcd) &&
                   x.sys.log == y.sys.log;
        };
        long blocks = 0, differ = 0;
        uint32_t seed = 1;
        auto run2 = [&](double sec) {
            const int fpb = a.frames_per_block();
            for (int k = 0, n = int(sec * a.rate_hz() / fpb); k < n; k++) {
                a.board.in_n = b.board.in_n = size_t(fpb);
                for (int i = 0; i < fpb; i++) {
                    seed = seed * 1664525u + 1013904223u;
                    const uint32_t l = seed & 0xFFFFFF00u;
                    seed = seed * 1664525u + 1013904223u;
                    a.board.in_a[size_t(i)] = b.board.in_a[size_t(i)] = {l, seed & 0xFFFFFF00u};
                }
                a.board.in_pos = a.board.out_n = b.board.in_pos = b.board.out_n = 0;
                a.run_block();
                b.run_block();
                blocks++;
                if (!same(a, b, k % 512 == 0)) differ++;
            }
        };
        auto both = [&](auto f) { f(a), f(b); };
        if (up) {
            const bool boot_same = same(a, b, true);
            const uint64_t s0 = a.sys.skipped_steps, t0 = a.sys.now();
            run2(2);
            const double idle = 100.0 * double(a.sys.skipped_steps - s0) / double(a.sys.now() - t0);
            both([](Unit& u) { u.program(0, 160); });
            run2(3);
            both([](Unit& u) { u.program(1, 9); });
            run2(3);
            const uint8_t pc[] = {0xB0, 0, 0, 0xC0, 41};
            both([&](Unit& u) { u.midi(pc, sizeof pc); });
            run2(3);
            auto tap = [&](int key) {
                both([&](Unit& u) { u.key(key, true); });
                run2(0.1);
                both([&](Unit& u) { u.key(key, false); });
                run2(0.5);
            };
            tap(vverbplug::KeyEngineB);
            both([](Unit& u) { u.turn(0, 3); });
            run2(0.5);
            tap(vverbplug::KeyOk);
            run2(2);
            tap(vverbplug::KeyEdit);
            both([](Unit& u) { u.turn(4, 5); });
            run2(1);
            both([](Unit& u) { u.turn(4, -7); });
            run2(1);
            check(boot_same, "after power-on: the same ARM state, RAM, LCD and link words");
            check(differ == 0 && same(a, b, true),
                  "loads A 160 and B 9, a MIDI program change, ENGINE B, PRESET + 3, OK, EDIT, EDIT A turned: " +
                      std::to_string(blocks) + " DSP blocks, " + std::to_string(differ) + " differing");
            std::printf("       skipped %.0f %% of the ARM's steps with the unit idle, %.0f %% overall\n", idle,
                        100.0 * double(a.sys.skipped_steps) / double(a.sys.now()));
        }
    }

    std::printf("7. each engine's settings by NRPN\n");
    {
        using namespace vverbplug;
        const int decay = param_index(t, "decay"), density = param_index(t, "density"), spread = param_index(t, "spread"),
                  predelay = param_index(t, "predelay"), bdecay = param_index(t, "bDecay");
        auto v = defaults(t);
        v[Dsp] = 1;   // interpreted, so allocation counts mean the settings path
        std::string err;
        auto mm = t.boot(roms, "", &err);
        mm->prepare(48000, 512);
        mm->set_params(v);
        std::vector<float> z(512, 0.0f), ol(512), orr(512);
        const float* zi[2] = {z.data(), z.data()};
        long allocs = 0;
        auto play = [&](double sec) {
            for (int k = 0; k < int(sec * 48000 / 512); k++) {
                kit_test::allocations = 0;
                kit_test::counting = true;
                mm->process(zi, ol.data(), orr.data(), 512);
                kit_test::counting = false;
                allocs += kit_test::allocations;
            }
        };
        play(0.3);
        auto r = mm->readouts();
        {
            std::string all;
            for (size_t i = NumParams; i < r.param.size(); i++)
                if (!r.param[i].empty()) all += " " + t.info.params[i].id + "=" + r.param[i] + ";";
            std::printf("  readouts:%s\n", all.c_str());
        }
        check(fw_str(t, *mm, decay) == "84" && r.param[size_t(density)].empty(),
              "memory 1 (V-VERB): DECAY is 84 in the firmware, DENSITY (not in this algorithm) blank (" +
                  fw_str(t, *mm, decay) + ", '" + r.param[size_t(density)] + "')");
        check(r.param[size_t(decay)] == "3.71 s" && r.param[size_t(param_index(t, "hiFreq"))] == "4.28 kHz" &&
                  r.param[size_t(param_index(t, "erType"))] == "HALLWY" && r.param[size_t(param_index(t, "dry"))] == "-5.0 dB",
              "readouts are the display's text, from the firmware's own drawing code: DECAY '" + r.param[size_t(decay)] +
                  "', HI FREQ '" + r.param[size_t(param_index(t, "hiFreq"))] + "', ER TYPE '" +
                  r.param[size_t(param_index(t, "erType"))] + "', DRY '" + r.param[size_t(param_index(t, "dry"))] + "'");
        const std::string b0 = fw_str(t, *mm, bdecay);
        auto p = mm->panel();
        check(p.adopt.size() == t.info.params.size() && p.adopt[size_t(decay)] == 84.0f && std::isnan(p.adopt[size_t(density)]),
              "the firmware's values are offered to the host (DECAY 84; DENSITY left alone)");
        check(!b0.empty() && p.adopt[size_t(bdecay)] == std::stof(b0),
              "engine B (memory 2): its DECAY is " + b0 + " in the firmware (reads '" + r.param[size_t(bdecay)] + "') and is offered");
        take_offer(p, v);
        mm->set_params(v);
        play(0.3);
        check(mm->panel().adopt.empty(), "taken: nothing more offered, and nothing sent back");
        check(fw_str(t, *mm, decay) == "84", "  DECAY still 84");
        v[size_t(decay)] = 40;
        mm->set_params(v);
        play(0.3);
        check(fw_str(t, *mm, decay) == "40" && mm->panel().adopt.empty(),
              "the host sets DECAY 40: the firmware holds 40 (NRPN 16 on engine A's channel), and does not offer it back");
        v[size_t(predelay)] = 200;
        mm->set_params(v);
        play(0.5);
        p = mm->panel();
        check(fw_str(t, *mm, predelay) == "150" && p.adopt.size() > size_t(predelay) && p.adopt[size_t(predelay)] == 150.0f,
              "PRE-DELAY 200 on V-VERB (REV DLY, at most 150): the firmware clamps to 150, offered back");
        take_offer(p, v);
        mm->set_params(v);
        v[ProgA] = 2;
        mm->set_params(v);
        play(2.0);
        r = mm->readouts();
        p = mm->panel();
        check(r.param[ProgA].rfind("2 ", 0) == 0 && !r.param[size_t(spread)].empty() && r.param[size_t(density)].empty(),
              "memory 2 (CONCERT HALL) loaded: SPREAD reads " + r.param[size_t(spread)] + ", DENSITY blank");
        check(p.adopt.size() > size_t(decay) && fw_str(t, *mm, decay) != "" && p.adopt[size_t(decay)] == std::stof(fw_str(t, *mm, decay)) &&
                  r.param[size_t(decay)] == mm->readouts().param[size_t(bdecay)],
              "the memory's DECAY (" + fw_str(t, *mm, decay) + ", '" + r.param[size_t(decay)] + "') is offered, replacing the host's 40; it reads as engine B's, the same memory");
        take_offer(p, v);
        mm->set_params(v);
        play(0.3);
        // a panel edit on engine A: EDIT A two detents
        auto before = fw_values(t, *mm);
        mm->panel_key(kEncoderIds + 40 + 1, true);
        mm->panel_key(kEncoderIds + 40 + 1, false);
        mm->panel_key(kEncoderIds + 40 + 1, true);
        mm->panel_key(kEncoderIds + 40 + 1, false);
        play(0.8);
        auto after = fw_values(t, *mm);
        p = mm->panel();
        std::string moved;
        bool offered = false;
        for (auto& [i, a] : after)
            if (before.count(i) && before[i] != a) {
                moved += " " + t.info.params[i].id + " " + std::to_string(before[i]) + "->" + std::to_string(a) + " ('" +
                         mm->readouts().param[i] + "')";
                offered = offered || (i < p.adopt.size() && !std::isnan(p.adopt[i]) && p.adopt[i] == float(a));
            }
        check(!moved.empty() && offered, "EDIT A turned on engine A: the setting it moves is read back and offered:" + moved);
        take_offer(p, v);
        mm->set_params(v);
        v[size_t(decay)] = 33;
        mm->set_params(v);
        play(0.5);
        v[size_t(bdecay)] = 20;
        mm->set_params(v);
        play(0.5);
        r = mm->readouts();
        check(fw_str(t, *mm, bdecay) == "20" && fw_str(t, *mm, decay) == "33" && mm->panel().adopt.empty(),
              "the host sets engine B's DECAY 20 (NRPN 16 on engine B's channel): B holds 20, A keeps 33 (" +
                  fw_str(t, *mm, bdecay) + ", " + fw_str(t, *mm, decay) + "; '" + r.param[size_t(bdecay)] + "')");
        const std::string st = mm->state();
        auto m2 = t.boot(roms, st, &err);
        m2->prepare(48000, 512);
        m2->set_params(v);   // the session's host values, as a host restores them
        r = m2->readouts();
        check(fw_str(t, *m2, decay) == "33" && r.param[ProgA].rfind("2 ", 0) == 0 && fw_str(t, *m2, bdecay) == "20" &&
                  r.param[size_t(decay)].find(' ') != std::string::npos,
              "the session reopens with memory 2, DECAY 33 ('" + r.param[size_t(decay)] + "') and engine B's DECAY 20 before audio starts (state " +
                  std::to_string(st.size()) + " chars)");
        check(allocs == 0, "the audio thread allocated nothing for the settings (" + std::to_string(allocs) + ")");
        check(mm->readouts().status.empty(), "the DSP kept running");

        // heard: DECAY 10 against 100 on memory 1 (set before audio): 1 s of noise, then the tail
        // from 0.5 to 2.5 s after the input stops
        auto tail = [&](float d) {
            auto vv = defaults(t);
            auto m3 = t.boot(roms, "", &err);
            m3->prepare(48000, 512);
            m3->set_params(vv);
            vv[size_t(decay)] = d;
            m3->set_params(vv);
            std::mt19937 rng(5);
            std::normal_distribution<float> nd(0, 0.1f);
            std::vector<float> in(512);
            double e = 0;
            for (int k = 0; k < int(4.0 * 48000 / 512); k++) {
                const bool noise = k < int(48000 / 512);
                for (auto& x : in) x = noise ? nd(rng) : 0.0f;
                const float* ins[2] = {in.data(), in.data()};
                m3->process(ins, ol.data(), orr.data(), 512);
                if (k >= int(1.5 * 48000 / 512) && k < int(3.5 * 48000 / 512))
                    for (int i = 0; i < 512; i++) e += double(ol[size_t(i)]) * ol[size_t(i)] + double(orr[size_t(i)]) * orr[size_t(i)];
            }
            return e;
        };
        const double e10 = tail(10), e100 = tail(100);
        char line[140];
        std::snprintf(line, sizeof line, "DECAY 100 against 10 on memory 1: the tail 0.5-2.5 s after the input stops is %.1f dB louder",
                      10 * std::log10(e100 / std::max(e10, 1e-30)));
        check(e100 > e10 * 2, line);   // at least 3 dB
    }

    std::printf("8. CPU use (one thread, process() only, 10 s of noise, 512-sample blocks)\n");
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
