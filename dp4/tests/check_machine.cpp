// check_machine ROM_DIR: the DP/4 machine, JUCE-free.
//   1. configurations and unit presets loaded through the OS by program change, read back from its display;
//   2. the four inputs and outputs on the host's pair: what feeds inputs 3/4, which outputs are heard;
//   3. an impulse through the host at 48 kHz: the reverb is heard, at what level, for how long;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. live changes while audio runs: how long until the display shows them;
//   6. the hardware panel: > and SELECT load the next configuration and it is adopted, a unit's preset
//      from the panel, and the battery RAM across a reboot;
//   7. the analog model's hook (off in the plugin): it runs, allocates nothing and adds its latency;
//   8. the preset menu, the units' parameter slots (named and read per preset as the catalog and the OS's pages
//      say, renamed at once on a program change, a change heard, adopted after a load),
//      bypass, the input and output levels, no allocation on the audio thread, and edits kept across a
//      session save and restore.
// check_machine ROM_DIR [SECTIONS]: SECTIONS (e.g. "18") runs only those.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dp4_machine.hpp"
#include "../plugin/dp4_panel.hpp"
#include "../core/analog_stage.hpp"
#include "../core/catalog.h"
#include "../core/engine.hpp"
#include "../core/pagereader.h"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

const kit::MachineType& T() { return dp4plug::machine_type(); }
enum { PConfig, PPresetA, PPresetB, PPresetC, PPresetD, PInputs34, POutputs, PInput, POutput, PBypassA };
int param(const char* id) {
    for (size_t i = 0; i < T().info.params.size(); i++)
        if (T().info.params[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id);
    std::exit(2);
}
constexpr size_t kState = 32768 + 16;   // the battery RAM and the driver's trailer (Engine::battery)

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

// The kit's tail check runs every entry of Machine::presets(): 250 here, about 45 minutes. This type is the
// DP/4 with its menu cut to every tenth entry (or the entries DP4_TAIL_PRESETS="first-last" names, to run
// the lot in slices), for that check alone.
class MenuSample final : public kit::Machine {
public:
    explicit MenuSample(std::unique_ptr<kit::Machine> m) : m_(std::move(m)) {}
    void prepare(int r, int b) override { m_->prepare(r, b); }
    void set_params(const std::vector<float>& v) override { m_->set_params(v); }
    long latency() const override { return m_->latency(); }
    kit::Readouts readouts() const override { return m_->readouts(); }
    bool live_readouts() const override { return m_->live_readouts(); }
    double tail_seconds() const override { return m_->tail_seconds(); }
    std::vector<kit::Preset> presets() const override {
        const auto all = m_->presets();
        int first = 0, last = int(all.size()) - 1, step = 10;
        if (const char* r = std::getenv("DP4_TAIL_PRESETS")) std::sscanf(r, "%d-%d", &first, &last), step = 1;
        std::vector<kit::Preset> out;
        for (int i = std::max(0, first); i <= last && i < int(all.size()); i += step) out.push_back(all[size_t(i)]);
        return out;
    }
    std::string state() const override { return m_->state(); }
    void panel_key(int id, bool down) override { m_->panel_key(id, down); }
    void panel_input(int id, float v) override { m_->panel_input(id, v); }
    kit::PanelState panel() const override { return m_->panel(); }
    bool adopt_through_params() const override { return m_->adopt_through_params(); }
    void process(const float* const* in, float* l, float* r, int n) override { m_->process(in, l, r, n); }

private:
    std::unique_ptr<kit::Machine> m_;
};
const kit::MachineType& menu_sample() {
    static const kit::MachineType t{T().info, [](const kit::RomSet& roms, const std::string& state, std::string* err) {
                                        auto m = T().boot(roms, state, err);
                                        return m ? std::unique_ptr<kit::Machine>(new MenuSample(std::move(m))) : nullptr;
                                    }};
    return t;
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
    const char* only = argc > 2 ? argv[2] : nullptr;
    auto want = [&](int n) { return !only || std::strchr(only, '0' + n); };
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    using namespace kit_test;

    std::printf("1. configurations and presets by program change, read back from the display\n");
    if (want(1)) {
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
        const char* inA = "part of A";   // a unit joined to the one before it
        const char* inC = "part of C";
        const Case cases[] = {
            {{14, -1, -1, -1, -1}, {"14 Bloom Room", own, inA, own, inC}},
            {{0, -1, -1, -1, -1}, {"00 MonoInVocalSetup", own, inA, inA, inA}},
            {{21, -1, -1, -1, -1}, {"21 Rm1 Rm2 Hall", own, own, own, inC}},
            {{43, 54, 4, -1, -1}, {"43 4 Mono Reverbs", "54 Large Plate Rev", "04 Slam Plate", own, own}},
            {{43, -1, 4, -1, -1}, {"43 4 Mono Reverbs", own, "04 Slam Plate", own, own}},
            {{50, 3, 7, -1, -1}, {"50 Select 4U Psets", "03 PhaseFlange Verb", inA, inA, inA}},
            {{51, 5, -1, 7, -1}, {"51 Select 2U Psets", "05 Horn Verb", inA, "07 Phased Hall", inC}},
        };
        for (auto& c : cases) {
            std::vector<float> v(T().info.params.size());
            for (size_t i = 0; i < v.size(); i++) v[i] = T().info.params[i].def;
            for (int k = 0; k < 5; k++) v[size_t(k)] = c.v[k];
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
        check(m->state().size() == kState, "machine state = the 32 KB battery RAM and the driver's trailer");
    }

    std::printf("2. the four inputs and outputs on the host's pair (config 43, four mono reverbs, A>1 B>2 C>3 D>4)\n");
    if (want(2)) {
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
        // "1/2 and 3/4" is the board's sum, each pair at unity (as with nothing in Output 3): sample by sample
        {
            const Run a = render_with(roms, {43, -1, -1, -1, -1, 1, 0}, 2.0, true), c = render_with(roms, {43, -1, -1, -1, -1, 1, 1}, 2.0, true),
                      sum = render_with(roms, {43, -1, -1, -1, -1, 1, 2}, 2.0, true);
            float worst = 0, top = 0;
            for (size_t i = 0; i < sum.l.size() && i < a.l.size() && i < c.l.size(); i++) {
                worst = std::max({worst, std::fabs(sum.l[i] - (a.l[i] + c.l[i])), std::fabs(sum.r[i] - (a.r[i] + c.r[i]))});
                top = std::max({top, std::fabs(sum.l[i]), std::fabs(sum.r[i])});
            }
            std::snprintf(b, sizeof b, "config 43, both pairs = outputs 1/2 + outputs 3/4: worst difference %.2g (peak %.3f)", double(worst), double(top));
            check(top > 0.01f && worst < 1e-6f, b);
        }
    }

    std::printf("3. an impulse through the host at 48 kHz\n");
    if (want(3)) {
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
    if (want(4)) {
        Spec spec;
        spec.change_param = PConfig, spec.change_to = 21.0f, spec.settle_seconds = 3.0;   // Bloom Room -> Rm1 Rm2 Hall
        spec.panel_key = {{dp4plug::KeyRight, dp4plug::KeySelect}, PConfig, 3.0};     // > SELECT: configuration 15
        spec.panel_override = {{dp4plug::KeyRight, dp4plug::KeySelect}, PConfig, 21.0f, 3.0};   // the host sets 21 first
        // the longest decaying configuration (45 rings 11.2 s of the 30 s), and three that never stop; and the
        // two menu presets that never stop (all 250 entries: DP4_TAIL_PRESETS=0-249)
        spec.tail_settings = {{"config 45, The Pad Maker", {45}}, {"config 4, PitchSwept Chain", {4}},
                              {"config 40, DDL Plt Flanger", {40}}, {"config 49, Lunar Self-Gen", {49}},
                              {"4U 24, Vintage Tube Amp", {50, 24}}, {"2U 67, Blazing Phaser", {51, 67}}};
        spec.skip["latency"] = "no configuration is the input alone: each mixes its own direct sound with the effects";
        spec.skip["tail"] = "run next on every tenth entry of the 250-entry preset menu (all of them take about 45 minutes)";
        fails += run_standard_checks(t, roms, spec);
        std::printf("-- the reported tail covers the ring (the defaults, the settings above, every tenth menu entry)\n");
        fails += run_tail_check(menu_sample(), roms, spec.tail_settings, spec.tail_settle);
    }

    std::printf("5. live changes while audio runs\n");
    if (want(5)) {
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
    if (want(6)) {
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
        check(state.size() == kState, "machine state = the 32 KB battery RAM and the driver's trailer");
        auto m2 = t.boot(roms, state, &err);
        check(m2 != nullptr, "boots from that state");
        if (m2) {
            m2->prepare(48000, 512);
            check(m2->readouts().panel.rfind("Kik Snr  Toms", 0) == 0 || m2->readouts().panel.rfind("Slam Plate", 0) == 0,
                  "after a reboot with that state: [" + m2->readouts().panel + "]");
        }
    }

    std::printf("7. the analog model's hook (off in the plugin)\n");
    if (want(7)) {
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

    std::printf("8. the preset menu, the units' parameters, bypass and levels\n");
    if (want(8)) {
        const int a03 = param("slotA03"), b01 = param("slotB01"), byA = param("bypassA"), byB = param("bypassB"), moA = param("modeA");
        auto host_at = [&](Params& p, const std::string& state = "") {
            auto h = std::make_unique<kit::Host>(t, p.ptrs());
            std::string err;
            h->prepare(48000, 512);
            h->install(t.boot(roms, state, &err));
            return h;
        };
        long audio_allocs = 0;
        // audio with allocation counted on this (the audio) thread only: the host's control calls are not
        auto audio = [&](kit::Host& h, double seconds, const std::vector<float>* in = nullptr, Run* out = nullptr) {
            const int total = int(seconds * 48000);
            std::vector<float> z(512, 0.0f), ol(512), orr(512);
            if (out) out->l.assign(size_t(total), 0.0f), out->r.assign(size_t(total), 0.0f);
            for (int a = 0; a < total; a += 512) {
                const int n = std::min(512, total - a);
                const float* x = in ? in->data() + a : z.data();
                const float* ins[2] = {x, x};
                const long before = allocations.load();
                counting = true;
                h.process(ins, out ? out->l.data() + a : ol.data(), out ? out->r.data() + a : orr.data(), n);
                counting = false;
                audio_allocs += allocations.load() - before;
            }
            h.refresh_readouts();
            h.refresh_panel();
        };
        // audio until the readout of `prm` satisfies `ok`, at most `most` seconds; the seconds it took or -1
        auto until = [&](kit::Host& h, int prm, auto ok, double most = 6.0) {
            for (int k = 0; k < int(most / 0.05); k++) {
                audio(h, 0.05);
                auto r = h.readouts();
                if (ok(r.param[size_t(prm)]) && r.status.empty()) return (k + 1) * 0.05;
            }
            return -1.0;
        };
        auto impulse = [&](kit::Host& h, double seconds) {
            std::vector<float> in(size_t(seconds * 48000), 0.0f);
            in[100] = 0.5f;
            Run o;
            audio(h, seconds, &in, &o);
            return o;
        };
        auto rms = [](const std::vector<float>& x, size_t from, size_t to) {
            double e = 0;
            for (size_t i = from; i < to && i < x.size(); i++) e += double(x[i]) * x[i];
            return std::sqrt(e / double(std::max<size_t>(1, std::min(to, x.size()) - from)));
        };
        std::vector<float> noise(size_t(48000 * 2), 0.0f);
        {
            uint32_t x = 7;
            for (auto& v : noise) x = x * 1664525u + 1013904223u, v = 0.1f * (float(x >> 8) / 8388608.0f - 1.0f);
        }

        auto slot = [&](int u, int k) {
            char id[8];
            std::snprintf(id, sizeof id, "slot%c%02d", 'A' + u, k + 1);
            return param(id);
        };
        // the slots of all four units, labels and readouts, as one string
        auto slots_of = [&](const kit::Readouts& r) {
            std::string o;
            for (int u = 0; u < 4; u++)
                for (int k = 0; k < 16; k++) {
                    const size_t i = size_t(slot(u, k));
                    o += (i < r.label.size() ? r.label[i] : "?") + "=" + r.param[i] + ";";
                }
            return o;
        };

        // The slots per preset: every factory 1U preset (50-99, config 43's unit A, and a few on unit D), some
        // 2U (config 51, units A and C) and 4U (config 50, unit A). Each slot up to the algorithm's last field
        // is named as the catalog names the field (built here on its own from the OS's tables) and reads the
        // value as the OS's page prints it; the slots after it, and those of units that are not separate, are
        // hidden (readout ""). Each word of a name is on the field's own page.
        {
            std::string err;
            auto m = t.boot(roms, "", &err);
            const std::vector<uint8_t> os = roms.bytes(0), data = roms.bytes(1);
            dp4::PageReader pr(os.data(), data.data());
            dp4::Catalog cat;
            const std::string st0 = m ? m->state() : std::string();
            const bool built = m && st0.size() == kState && cat.build(pr, reinterpret_cast<const uint8_t*>(st0.data()));
            struct Case {
                int config, unit, preset;
            };
            std::vector<Case> cases;
            for (int n = 50; n < 100; n++) cases.push_back({43, 0, n});
            for (int n : {50, 63, 77, 99}) cases.push_back({43, 3, n});
            for (int n = 50; n < 100; n += 7) cases.push_back({51, 0, n}), cases.push_back({51, 2, n + 3 < 100 ? n + 3 : 50});
            for (int n = 50; n < 100; n += 6) cases.push_back({50, 0, n});
            int units = 0, named = 0, hidden = 0, bad = 0;
            size_t longest_label = 0, longest_value = 0;
            std::string first_bad, ll, lv;
            auto squash = [](const char* x) {
                std::string o;
                for (; *x; x++)
                    if (*x != ' ' && *x != '|') o += char(std::tolower(static_cast<unsigned char>(*x)));
                return o;
            };
            for (const Case& c : cases) {
                if (!built) break;
                std::vector<float> v(t.info.params.size());
                for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
                v[0] = float(c.config);
                v[size_t(1 + c.unit)] = float(c.preset);
                m->set_params(v);
                const kit::Readouts r = m->readouts();
                const std::string st = m->state();
                pr.load(reinterpret_cast<const uint8_t*>(st.data()));
                const int sep = dp4::Catalog::units_of(dp4::Catalog::config_arrangement(reinterpret_cast<const uint8_t*>(st.data()), data.data(), c.config));
                char what[64];
                std::snprintf(what, sizeof what, "config %d unit %c preset %d", c.config, 'A' + c.unit, c.preset);
                for (int u = 0; u < 4; u++) {
                    const auto un = pr.unit(u);
                    const dp4::Catalog::Algorithm* al = (sep >> u & 1) && un.ok ? cat.algorithm(un.algorithm) : nullptr;
                    units += al != nullptr;
                    for (int k = 0; k < 16; k++) {
                        const size_t i = size_t(slot(u, k));
                        std::string want_label, want_value, why;
                        dp4::PageReader::Field f;
                        if (al && k + 1 <= un.last && k + 1 <= al->last && pr.field(u, k + 1, &f)) {
                            want_label = al->field[k + 1].label;
                            want_value = f.read_only ? "(meter)" : f.reading;
                            if (want_value.empty()) want_value = " ";
                            const std::string page = squash(f.lcd);
                            size_t a = 0;
                            while (a < want_label.size()) {
                                size_t b = want_label.find(' ', a);
                                if (b == std::string::npos) b = want_label.size();
                                const std::string w = want_label.substr(a, b - a);
                                const bool digits = w.find_first_not_of("0123456789") == std::string::npos;
                                if (!w.empty() && w[0] != '(' && !digits && page.find(squash(w.c_str())) == std::string::npos)
                                    why = " (\"" + w + "\" not on its page [" + f.lcd + "])";
                                a = b + 1;
                            }
                            named++;
                            if (want_label.size() > longest_label) longest_label = want_label.size(), ll = want_label;
                            if (want_value.size() > longest_value) longest_value = want_value.size(), lv = want_value;
                        } else {
                            hidden++;
                        }
                        const std::string got_label = i < r.label.size() ? r.label[i] : "?";
                        if (got_label != want_label || r.param[i] != want_value || !why.empty()) {
                            if (!bad++)
                                first_bad = std::string(what) + ", unit " + char('A' + u) + " slot " + std::to_string(k + 1) + ": [" + got_label +
                                            "] [" + r.param[i] + "], the catalog and the page [" + want_label + "] [" + want_value + "]" + why;
                        }
                    }
                }
            }
            // every algorithm, fields 1-16 (one unit's box): each named, no two alike (the kit's soft check
            // asks it of the slots in use; this asks it of every algorithm a unit can run)
            int algs = 0, dup = 0;
            std::string dups;
            for (int a = 0; built && a < dp4::PageReader::kAlgorithms; a++) {
                const dp4::Catalog::Algorithm* al = cat.algorithm(a);
                if (!al) continue;
                algs++;
                for (int f = 1; f <= std::min(16, al->last); f++)
                    for (int g = 1; g < f; g++)
                        if (!al->field[f].label[0] || std::strcmp(al->field[f].label, al->field[g].label) == 0) {
                            if (!dup++) dups = std::string(al->name) + " fields " + std::to_string(g) + " and " + std::to_string(f) + " [" + al->field[f].label + "]";
                        }
            }
            check(algs == 62 && dup == 0, std::to_string(algs) + " algorithms in the catalog, fields 1-16: every one named, none alike" +
                                              (dup ? " (" + std::to_string(dup) + " alike, first " + dups + ")" : ""));
            check(built && bad == 0 && units > int(cases.size()) && named > 16 * int(cases.size()) / 2,
                  std::to_string(cases.size()) + " presets (50 1U on A, 4 on D, 2U, 4U): " + std::to_string(named) + " slots named as the catalog "
                  "and read as the OS's pages, " + std::to_string(hidden) + " hidden; longest name " + std::to_string(longest_label) + " [" + ll +
                  "], value " + std::to_string(longest_value) + " [" + lv + "]" + (bad ? "; " + std::to_string(bad) + " wrong, first " + first_bad : ""));
        }

        // the menu: names from the unit's tables
        {
            Params p(t.info);
            auto h = host_at(p);
            h->sync();
            const auto ps = h->presets();
            auto name = [&](size_t i) { return i < ps.size() ? ps[i].name : std::string("(none)"); };
            const bool values = ps.size() == 250 && ps[53].values == std::vector<float>{50, 3, -1, -1, -1} &&
                                ps[155].values == std::vector<float>{51, 5, -1, -1, -1} && ps[14].values == std::vector<float>{14, -1, -1, -1, -1};
            check(ps.size() == 250 && name(0) == "00 MonoInVocalSetup" && name(14) == "14 Bloom Room" && name(53) == "4U 03 PhaseFlange Verb" &&
                      name(155) == "2U 05 Horn Verb" && name(157) == "2U 07 Phased Hall" && values,
                  "the preset menu: " + std::to_string(ps.size()) + " (50 configurations, 4U and 2U presets 0-99): [" + name(0) + "] [" +
                      name(14) + "] [" + name(49) + "] [" + name(53) + "] [" + name(100) + "] [" + name(155) + "] [" + name(249) + "]");
            // chosen from the menu as the editor does (the first five parameters), with audio running
            audio(*h, 0.2);   // live: the menu's change comes while audio runs
            const std::string before_menu = slots_of(h->readouts());
            for (int k = 0; k < 5; k++) p.v[size_t(k)].store(ps[53].values[size_t(k)]);
            h->sync();
            // named at once, from the catalog and the records, before the driver has even taken the change
            h->refresh_readouts();
            const kit::Readouts r_at_once = h->readouts();
            const std::string at_once = slots_of(r_at_once);
            const double s = until(*h, PPresetA, [](const std::string& r) { return r == "03 PhaseFlange Verb"; });
            auto r = h->readouts();
            check(s > 0 && r.param[PConfig] == "50 Select 4U Psets" && r.label[size_t(a03)] == "Decay" && r.param[size_t(a03)] == "2.81 sec" &&
                      r.param[size_t(b01)].empty() && r.param[size_t(byB)].empty() && r.param[size_t(byA)] == " ",
                  "4U 03 from the menu, after " + std::to_string(s) + " s: [" + r.param[PConfig] + "] [" + r.param[PPresetA] +
                      "], A's parameter 3 [" + r.label[size_t(a03)] + "] [" + r.param[size_t(a03)] + "], B's parameter 1 [" + r.param[size_t(b01)] +
                      "] (unit B is part of the 4U unit), bypass A [" + r.param[size_t(byA)] + "] B [" + r.param[size_t(byB)] + "]");
            check(r_at_once.status == "loading..." && at_once == slots_of(r) && at_once != before_menu,
                  "named and read at once, " + std::string(r_at_once.status) + ": all 64 slots as after the load " +
                      (at_once == slots_of(r) ? "(the same)" : "[" + at_once + "] against [" + slots_of(r) + "]"));
            // the loaded values offered to the host, as the editor adopts them
            audio(*h, 0.3);
            const bool adopted = adopt(*h, p);
            check(adopted && std::fabs(p.v[size_t(a03)].load() - 84.0f / 127.0f) < 1e-4f,
                  "the loaded values adopted: A's parameter 3 = " + std::to_string(p.v[size_t(a03)].load()) + " (84 of 0-127)");
            // and nothing is sent back: the readout stays
            h->sync();
            audio(*h, 0.5);
            check(h->readouts().param[size_t(a03)] == "2.81 sec", "after adopting, still [" + h->readouts().param[size_t(a03)] + "]");
        }

        // the slots follow the preset; a change is heard; bypass; save and restore
        {
            Params p(t.info);
            p.v[PConfig].store(43);
            p.v[PInputs34].store(0);
            p.v[POutputs].store(0);   // outputs 1/2: unit A on the left
            auto h = host_at(p);
            h->sync();
            audio(*h, 0.5);
            adopt(*h, p);
            const std::string r0 = h->readouts().param[size_t(a03)], l0 = h->readouts().label[size_t(a03)];
            const std::string slots43 = slots_of(h->readouts());
            p.v[PPresetA].store(54);
            h->sync();
            h->refresh_readouts();
            const std::string at_once54 = slots_of(h->readouts()), status54 = h->readouts().status;
            until(*h, PPresetA, [](const std::string& r) { return r == "54 Large Plate Rev"; });
            const std::string r54 = h->readouts().param[size_t(a03)], l54 = h->readouts().label[size_t(a03)];
            check(l0 == "Decay" && r0 == "0.75 sec" && l54 == "Decay" && r54.find(" sec") != std::string::npos &&
                      h->readouts().label[size_t(a03 - 2)] == "Mix" && h->readouts().label[size_t(a03 - 1)] == "Volume",
                  "A's parameter 3: config 43 [" + l0 + "] [" + r0 + "], with preset 54 on A [" + l54 + "] [" + r54 + "]; parameters 1-2 [" +
                      h->readouts().label[size_t(a03 - 2)] + "] [" + h->readouts().label[size_t(a03 - 1)] + "]");
            check(status54 == "loading..." && at_once54 == slots_of(h->readouts()) && at_once54 != slots43,
                  "preset 54 on A: its names and values at once (" + status54 + "), as after the load" +
                      (at_once54 == slots_of(h->readouts()) ? std::string() : " [" + at_once54 + "] against [" + slots_of(h->readouts()) + "]"));
            p.v[PPresetA].store(-1);
            h->sync();
            h->refresh_readouts();
            const std::string at_once43 = slots_of(h->readouts());
            // an adopt straight after the change, before the driver has even taken it: none of preset 54's
            // values may come with it, or they go out as edits with the next change (round 7: the host's
            // worker could adopt them before the next RAM copy, and Mix and Ref1 changed with the decay)
            {
                h->refresh_panel();
                const kit::PanelState ps = h->panel();
                int stale = 0;
                for (int k = 0; k < 16; k++) {
                    const size_t i = size_t(a03 - 2 + k);   // slotA01-slotA16
                    stale += i < ps.adopt.size() && !std::isnan(ps.adopt[i]);
                }
                check(stale == 0, "right after preset A back to the configuration's: " + std::to_string(stale) +
                                      " of unit A's slots still offered with preset 54's values");
                adopt(*h, p);
            }
            until(*h, PPresetA, [](const std::string& r) { return r == "the configuration's"; });
            check(at_once43 == slots43 && slots_of(h->readouts()) == slots43,
                  "back to the configuration's preset: config 43's names and values at once and after the load" +
                      (at_once43 == slots43 ? std::string() : " [" + at_once43 + "] against [" + slots43 + "]"));
            audio(*h, 0.3);
            adopt(*h, p);
            const Run before = impulse(*h, 6.0);
            const double ring0 = ring(Run{before.l, std::vector<float>(before.l.size(), 0.0f)});
            const double tail0 = h->tail();
            // Room Decay up: 0.75 s -> 3.44 s (100 of 0-127)
            const long allocs0 = audio_allocs;
            p.v[size_t(a03)].store(100.0f / 127.0f);
            h->sync();
            const double s = until(*h, a03, [&](const std::string& r) { return r != r0; });
            const std::string r1 = h->readouts().param[size_t(a03)];
            const Run after = impulse(*h, 6.0);
            const double ring1 = ring(Run{after.l, std::vector<float>(after.l.size(), 0.0f)});
            check(s > 0 && r1 == "3.44 sec" && ring1 > 2.0 * ring0 + 0.5,
                  "A's parameter 3 to 100/127: [" + r1 + "] after " + std::to_string(s) + " s; an impulse on output 1 rings " +
                      std::to_string(ring0) + " s before, " + std::to_string(ring1) + " s after");
            // the edited preset reports an endless tail (an edit can take a decay far past the fixed figure)
            const double tail1 = h->tail();
            check(tail0 < 0 && std::isinf(tail1), "the reported tail: " + std::to_string(tail0) + " before the edit (the fixed figure), " +
                                                      std::to_string(tail1) + " after (endless)");
            // bypass A: the key twice (select, bypass), as the panel would
            const Run on = [&] { Run o; audio(*h, 1.0, &noise, &o); return o; }();
            // config 43 kills all four units on a bypass (its (b)ypass (k)ill fields), adopted as the bypass mode
            audio(*h, 0.3);
            adopt(*h, p);
            check(p.v[size_t(moA)].load() == 1.0f && h->readouts().param[size_t(moA)] == " " && h->readouts().param[size_t(byA)] == " ",
                  "config 43's bypass mode for A adopted: " + std::to_string(p.v[size_t(moA)].load()) + " [" + h->readouts().param[size_t(moA)] +
                      "], bypass A [" + h->readouts().param[size_t(byA)] + "] (spaces: in use, nothing to add)");
            p.v[size_t(byA)].store(1);
            h->sync();
            const double sb = until(*h, byA, [](const std::string& r) { return r == "silent"; });
            const Run off = [&] { Run o; audio(*h, 1.0, &noise, &o); return o; }();
            const double lv_on = rms(on.l, 24000, 48000), lv_off = rms(off.l, 24000, 48000);
            // the mode to bypass while A is bypassed: the OS applies it at once, and only the dry signal passes
            p.v[size_t(moA)].store(0);
            h->sync();
            const double sm = until(*h, byA, [](const std::string& r) { return r == "dry"; });
            // a 1 kHz tone (white noise would lose what lies above the unit's 17.9 kHz Nyquist)
            std::vector<float> tone(48000);
            for (size_t i = 0; i < tone.size(); i++) tone[i] = 0.1f * float(std::sin(2.0 * M_PI * 1000.0 * double(i) / 48000.0));
            const Run dry = [&] { Run o; audio(*h, 1.0, &tone, &o); return o; }();
            const double lv_dry = rms(dry.l, 24000, 48000), lv_in = rms(tone, 24000, 48000);
            const std::string mode_r = h->readouts().param[size_t(moA)];
            p.v[size_t(byA)].store(0);
            h->sync();
            const double sb2 = until(*h, byA, [](const std::string& r) { return r == " "; });
            char b[320];
            std::snprintf(b, sizeof b, "bypass A: \"silent\" after %.2f s, output 1 %.3g against %.3g with unit A on; mode to bypass: "
                          "\"dry\" after %.2f s [%s], output 1 %.4g for %.4g in at 1 kHz (%+.2f dB); blank again after %.2f s",
                          sb, lv_off, lv_on, sm, mode_r.c_str(), lv_dry, lv_in, 20 * std::log10(lv_dry / lv_in), sb2);
            check(sb > 0 && sb2 > 0 && sm > 0 && lv_off < 0.01 * lv_on && mode_r == " " &&
                      std::fabs(20 * std::log10(lv_dry / lv_in)) < 0.1, b);
            check(audio_allocs == allocs0 && audio_allocs == 0,
                  "no allocation on the audio thread through loads, the edit and bypass (" + std::to_string(audio_allocs) + ")");
            // the session: saved and restored on the same settings, the edit is still there (not loaded again)
            audio(*h, 0.6);
            adopt(*h, p);
            const std::string state = h->machine_state();
            auto g = host_at(p, state);
            g->sync();
            audio(*g, 1.5);
            auto r = g->readouts();
            g->refresh_panel();
            const kit::PanelState gp = g->panel();
            const bool mode_kept = (size_t(moA) >= gp.adopt.size() || std::isnan(gp.adopt[size_t(moA)])) && p.v[size_t(moA)].load() == 0.0f;
            check(state.size() == kState && r.param[size_t(a03)] == r1 && r.label[size_t(a03)] == l0 && r.param[PConfig] == "43 4 Mono Reverbs" &&
                      mode_kept && r.param[size_t(moA)] == " " && r.status.empty(),
                  "saved and restored: A's parameter 3 [" + r.label[size_t(a03)] + "] [" + r.param[size_t(a03)] + "], A's bypass mode " +
                      (mode_kept ? "kept (nothing offered)" : "not kept") + ", [" + r.param[PConfig] + "]");
            // an edit on the panel: EDIT (unit A's page last edited: Room Decay), the data knob up twice; adopted
            press(*g, {dp4plug::KeyEdit});
            const std::string page = g->panel().alpha;
            press(*g, {dp4plug::KeyKnobUp, dp4plug::KeyKnobUp});
            audio(*g, 1.5);
            const bool offered = adopt(*g, p);
            const std::string r2 = g->readouts().param[size_t(a03)];
            check(offered && r2 != r1 && std::fabs(p.v[size_t(a03)].load() - 102.0f / 127.0f) < 1e-4f,
                  "EDIT [" + page + "], knob up 2: A's parameter 3 [" + r2 + "], adopted as " + std::to_string(p.v[size_t(a03)].load()));
        }

        // the levels: plain gain around the converters
        {
            auto level = [&](float in_db, float out_db) {
                Params p(t.info);
                p.v[PConfig].store(43);
                p.v[PInputs34].store(0);
                p.v[POutputs].store(0);
                p.v[PInput].store(in_db);
                p.v[POutput].store(out_db);
                auto h = host_at(p);
                h->sync();
                Run o;
                audio(*h, 2.0, &noise, &o);
                return rms(o.l, 48000, 96000);
            };
            const double l0 = level(0, 0), lo = level(0, 6.0206f), li = level(6.0206f, 0), loff = level(-60, 0), ooff = level(0, -60);
            char b[240];
            std::snprintf(b, sizeof b, "output 1, noise in: output +6.02 dB x%.4f, input +6.02 dB x%.4f; input at its stop %.2g, output at its stop %.2g "
                          "(levels %.4f); ranges up to %+.2f / %+.2f dB", lo / l0, li / l0, loff, ooff, l0, double(t.info.params[PInput].max),
                          double(t.info.params[POutput].max));
            // the input at its stop leaves the unit's own residue (a few LSB from its fixed-point loops, as in ring())
            check(std::fabs(lo / l0 - 2.0) < 0.002 && std::fabs(li / l0 - 2.0) < 0.05 && loff < 4.0 / 32768 && ooff == 0.0, b);
        }
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
