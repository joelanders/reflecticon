// check_machine ROM_DIR: the H3000 machine, JUCE-free.
//
// The editor's size is checked by the kit's shot tool, not here (it needs JUCE). Every page with a button and the
// hardware view must fit 1512 x 900 pt on every ROM program, with the row names present (a program loads in 2-4 s
// and its menus are walked after that: hence the 8 s wait), and with no ROMs; each exits 1 if not:
//   H3000_ROMPATH=ROM_DIR h3000_editor_shot fit presets wait=8
//   env -u H3000_ROMPATH CFFIXED_USER_HOME="$(mktemp -d)" h3000_editor_shot fit
// (h3000_editor_shot: build-dir/h3000/h3000_editor_shot_artefacts/Release/h3000_editor_shot)
//
//   1. boot from an erased battery RAM: the OS's reset, program 100 running, the 325 ROM programs listed;
//   2. a program loaded from the host's Program parameter (typed on the keys), heard: 102 DUAL SHIFT turns a
//      1 kHz sine into 2 kHz on the left and 1.5 kHz on the right (its default +1200 / +700 cents);
//   3. a program typed on the panel's keys (PROGRAM 2 0 9 ENT), offered to the host;
//   4. MIDI: a note played into 676 GUITAR-ESQUE (STRING MODELLER, silent without notes) makes it sound;
//   5. the battery RAM across a reboot (the running program comes back);
//   6. the running program's parameters (the soft slots): named and read as the unit's display shows them;
//      a host change typed on the unit (soft key, keypad, ENT), seen in the OS's battery RAM and on its LCD,
//      and heard (102's right pitch to 0 cents: the right output at the input's frequency); one in a submenu
//      and a toggle; an edit on the panel's keys and one with the knob offered back to the host; a session
//      (battery RAM and host values) restored with nothing retyped; another program's parameters;
//   7. in kit::Host's order (set_params, then readouts and the panel, then audio; adopted every 0.1 s as
//      kit::Processor adopts): a program the host chooses is never adopted back to the old one while it loads, nor a
//      slot the host moves back to its old value; a program that is not in the ROMs does not hold up the next load;
//   8. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/h3000_machine.hpp"
#include "../plugin/h3000_panel.hpp"
#include "../core/engine.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

const kit::MachineType& T() { return h3000plug::machine_type(); }
int index_of(const std::string& id) {
    const auto& p = T().info.params;
    for (size_t i = 0; i < p.size(); i++)
        if (p[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id.c_str());
    std::exit(2);
}
std::vector<float> defaults() {
    std::vector<float> v;
    for (auto& p : T().info.params) v.push_back(p.def);
    return v;
}
// seconds of audio at 48 kHz: a sine of `hz` at `amp` on both inputs (0 = silence); the outputs kept if asked
void run(kit::Machine& m, double seconds, double hz = 0, float amp = 0.3f, std::vector<float>* kl = nullptr,
         std::vector<float>* kr = nullptr) {
    const int B = 480;
    std::vector<float> in(B), l(B), r(B);
    static long at = 0;
    for (long k = 0; k < long(seconds * 48000 / B); k++) {
        for (auto& x : in) x = hz > 0 ? amp * float(std::sin(2.0 * 3.14159265358979 * hz * double(at++) / 48000.0)) : 0.0f;
        const float* ins[2] = {in.data(), in.data()};
        m.process(ins, l.data(), r.data(), B);
        if (kl) kl->insert(kl->end(), l.begin(), l.end());
        if (kr) kr->insert(kr->end(), r.begin(), r.end());
    }
}
bool busy(const kit::Machine& m) {   // the driver at work: typing, or a program loading without the keys
    const std::string& s = m.readouts().status;
    return s.find("typing") != std::string::npos || s.find("loading") != std::string::npos;
}
double settle(kit::Machine& m, double limit = 10.0) {
    double t = 0;
    run(m, 0.05), t += 0.05;
    while (busy(m) && t < limit) run(m, 0.05), t += 0.05;
    return t;
}
double rms(const std::vector<float>& x, size_t from = 0) {
    double s = 0;
    for (size_t i = from; i < x.size(); i++) s += double(x[i]) * x[i];
    return x.size() > from ? std::sqrt(s / double(x.size() - from)) : 0;
}
// frequency from upward zero crossings over the last half of x (48 kHz)
double freq(const std::vector<float>& x) {
    const size_t a = x.size() / 2;
    long first = -1, last = -1, n = 0;
    for (size_t i = a + 1; i < x.size(); i++)
        if (x[i - 1] < 0 && x[i] >= 0) {
            if (first < 0) first = long(i);
            last = long(i), n++;
        }
    return n > 1 ? 48000.0 * double(n - 1) / double(last - first) : 0;
}
// the soft slot (parameter index) whose row the machine names `label` now, or -1
int slot_named(const kit::Machine& m, const std::string& label) {
    const auto r = m.readouts();
    for (size_t i = 0; i < r.label.size() && i < r.param.size(); i++)
        if (r.label[i] == label && !r.param[i].empty()) return int(i);
    return -1;
}
// a slot's value for raw value `raw` of a parameter whose range (the OS's $606E..$606C) is min..max
float norm(int raw, int min, int max) { return float(raw - min) / float(max - min); }
void press(kit::Machine& m, int key) {
    m.panel_key(key, true);
    run(m, 0.08);
    m.panel_key(key, false);
    run(m, 0.12);
}
int program_index(const kit::Machine& m, const std::string& prefix) {
    const auto pr = m.presets();
    for (size_t i = 0; i < pr.size(); i++)
        if (pr[i].name.rfind(prefix, 0) == 0) return int(i);
    return -1;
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
    const int Program = index_of("program"), Bypass = index_of("bypass");

    std::printf("1. cold start\n");
    std::string err;
    auto m = t.boot(roms, "", &err);
    check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
    if (!m) return 1;
    m->prepare(48000, 512);
    const auto pr = m->presets();
    check(pr.size() == 325, "325 ROM programs (" + std::to_string(pr.size()) + ")");
    if (pr.size() == 325)
        check(pr[0].name == "100 Diatonic Shift" && pr[2].name == "102 Dual Shift" && pr.back().name.rfind("747 ", 0) == 0,
              "named by number: " + pr[0].name + ", " + pr[2].name + ", " + pr.back().name);
    {
        const auto r = m->readouts();
        check(r.param[size_t(Program)] == "100 Diatonic Shift", "the OS's reset loads 100: " + r.param[size_t(Program)]);
        check(r.panel.rfind("100 ", 0) == 0, "the LCD shows it: " + r.panel.substr(0, 40));
        check(r.param[size_t(Bypass)] == "off", "processing (the relay energised)");
    }

    std::printf("2. a program from the host, heard\n");
    const int p102 = program_index(*m, "102 "), p209 = program_index(*m, "209 "), p676 = program_index(*m, "676 ");
    {
        auto v = defaults();
        v[size_t(Program)] = float(p102);
        m->set_params(v);   // before audio: typed on the control thread
        const auto r = m->readouts();
        check(r.param[size_t(Program)] == "102 Dual Shift", "loaded before audio: " + r.param[size_t(Program)]);
        std::vector<float> l, r2;
        run(*m, 2.0, 1000.0, 0.3f, &l, &r2);
        const double fl = freq(l), fr = freq(r2);
        char b[160];
        std::snprintf(b, sizeof b, "1 kHz in: L %.1f Hz (+1200 cents), R %.1f Hz (+700), rms %.3f / %.3f", fl, fr, rms(l), rms(r2));
        check(std::abs(fl - 2000.0) < 5.0 && std::abs(fr - 1498.3) < 5.0 && rms(l) > 0.01, b);
    }

    std::printf("3. a program typed on the panel\n");
    {
        const auto before = m->panel().adopt_serial;
        for (int k : {h3000::KProgram, h3000::KNum2, h3000::KNum0, h3000::KNum9, h3000::KEnt}) {
            m->panel_key(k, true);
            run(*m, 0.08);
            m->panel_key(k, false);
            run(*m, 0.12);
        }
        run(*m, 3.0);
        const auto st = m->panel();
        check(st.adopt_serial != before && st.adopt.size() > size_t(Program) && int(st.adopt[size_t(Program)]) == p209,
              "209 offered to the host (" + std::to_string(st.adopt.empty() ? -1 : int(st.adopt[size_t(Program)])) + ")");
        check(m->readouts().param[size_t(Program)] == "209 Bright Room", "running: " + m->readouts().param[size_t(Program)]);
    }

    std::printf("4. MIDI\n");
    {
        auto v = defaults();
        v[size_t(Program)] = float(p676);
        m->set_params(v);
        settle(*m);
        check(m->readouts().param[size_t(Program)].rfind("676 ", 0) == 0, "676 loaded: " + m->readouts().param[size_t(Program)]);
        std::vector<float> quiet, note;
        run(*m, 0.5, 0, 0, &quiet);
        const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x90, 60, 0};
        m->midi(on, 3, 0);
        run(*m, 0.5, 0, 0, &note);
        m->midi(off, 3, 0);
        run(*m, 0.5);
        char b[120];
        std::snprintf(b, sizeof b, "silent without a note (rms %.5f), sounds with C4 (rms %.4f)", rms(quiet), rms(note));
        check(rms(quiet) < 1e-3 && rms(note) > 3e-3, b);
    }

    std::printf("5. the battery RAM across a reboot\n");
    {
        auto v = defaults();
        v[size_t(Program)] = float(p209);
        m->set_params(v);
        settle(*m);
        run(*m, 1.0);
        const std::string bat = m->state();
        auto m2 = t.boot(roms, bat, &err);
        check(m2 != nullptr, "boots from the saved battery RAM");
        if (m2) {
            m2->prepare(48000, 512);
            check(m2->readouts().param[size_t(Program)] == "209 Bright Room", "209 back: " + m2->readouts().param[size_t(Program)]);
        }
        // the four master levels ($0284-$0287: in, in, out, out, signed dB): the reset's -8 dB, and the levels of a
        // session from before the output gain ("H3"), which had none of its 16 dB
        const size_t masters = 0x284, tag = bat.size() - 4;
        check(bat.compare(tag, 2, "H4") == 0 && bat.compare(masters, 4, std::string(4, char(-8))) == 0,
              "saved as H4, the masters at the reset's -8 dB");
        auto level = [&](const char* tagged, int in, int out) {   // 102 at 1 kHz: out over in, dB
            std::string s = bat;
            s.replace(tag, 2, tagged);
            s[masters] = s[masters + 1] = char(in), s[masters + 2] = s[masters + 3] = char(out);
            auto a = t.boot(roms, s, &err);
            if (!a) return -999.0;
            a->prepare(48000, 512);
            auto w = defaults();
            w[size_t(Program)] = float(p102);
            a->set_params(w);
            settle(*a);
            std::vector<float> l;
            run(*a, 1.0, 1000.0, 0.1f);
            run(*a, 0.5, 1000.0, 0.1f, &l);
            return 20.0 * std::log10(std::max(rms(l), 1e-9) / (0.1 / std::sqrt(2.0)));
        };
        const double now = level("H4", -8, -8), old0 = level("H3", 0, 0), old3 = level("H3", 0, -3), old8 = level("H3", -8, -8);
        char b[200];
        std::snprintf(b, sizeof b, "levels in/out: H4 -8/-8 %.1f dB; H3 0/0 %.1f, 0/-3 %.1f, -8/-8 %.1f", now, old0, old3, old8);
        check(std::abs(now) < 3.0 && std::abs(old0 - now) < 0.5 && std::abs(old3 - now + 3.0) < 0.5 && std::abs(old8 - now + 16.0) < 1.0, b);   // (8-bit level steps, half a dB down there)
    }

    std::printf("6. the running program's parameters\n");
    {
        std::vector<float> v = defaults();
        v[size_t(Program)] = float(p102);
        m->set_params(v);
        settle(*m);
        run(*m, 1.0);
        auto r = m->readouts();
        // DUAL SHIFT's menus (eventide-h3000 notes 2026-12-19-1519): 16 parameters, ranges as the OS's descriptors
        int named = 0, shown = 0;
        std::string some;
        for (size_t i = 0; i < r.label.size(); i++)
            if (T().info.params[i].soft) {
                named += !r.label[i].empty();
                shown += !r.param[i].empty();
                if (!r.label[i].empty() && named <= 5) some += (some.empty() ? "" : ", ") + r.label[i] + " " + r.param[i];
            }
        check(named == 16 && shown == 16, "102 DUAL SHIFT: 16 parameters named as its display names them (" + std::to_string(named) +
                                              "): " + some);
        const int lp = slot_named(*m, "left pitch"), rp = slot_named(*m, "right pitch"), ld = slot_named(*m, "left delay");
        const int sust = slot_named(*m, "sust"), src = slot_named(*m, "source"), low = slot_named(*m, "low note");
        check(lp >= 0 && rp >= 0 && ld >= 0 && sust >= 0 && src >= 0 && low >= 0, "left pitch, right pitch, left delay, sust, source, low note");
        if (lp < 0 || rp < 0 || ld < 0 || sust < 0 || src < 0 || low < 0) return 1;
        check(r.param[size_t(lp)] == "1200 cents, [2.000:1]" && r.param[size_t(rp)] == "700 cents, [1.498:1]",
              "read from the OS's RAM as the display prints them: left pitch " + r.param[size_t(lp)] + ", right pitch " + r.param[size_t(rp)]);
        {
            const auto& ch = *r.choices;
            check(ch[size_t(low)].names.size() == 47 && ch[size_t(sust)].names == std::vector<std::string>{"off", "on"} &&
                      ch[size_t(src)].names.empty(),
                  "lists where the unit shows names (low note: " + std::to_string(ch[size_t(low)].names.size()) + " ranges, sust off/on), " +
                      "a number for source (" + r.param[size_t(src)] + ")");
        }

        // the host's right pitch to 0 cents (-2400..1200): typed, in the battery RAM (the running program's record,
        // right pitch at 0x31-0x32) and on the LCD, and heard
        auto host = v;
        auto adopt_into = [&](std::vector<float>& h) {
            const auto st = m->panel();
            for (size_t i = 0; i < st.adopt.size() && i < h.size(); i++)
                if (!std::isnan(st.adopt[i])) h[i] = st.adopt[i];
            m->adopted(h);
        };
        adopt_into(host);
        host[size_t(rp)] = norm(0, -2400, 1200);
        m->set_params(host);
        const double typed = settle(*m, 20.0);
        run(*m, 0.5);
        r = m->readouts();
        const std::string bat = m->state();
        const int nv = int16_t(uint8_t(bat[0x31]) << 8 | uint8_t(bat[0x32]));
        check(r.param[size_t(rp)] == "0 cents, [1.000:1]" && nv == 0,
              "right pitch typed in " + std::to_string(typed).substr(0, 4) + " s: reads " + r.param[size_t(rp)] + ", battery RAM " +
                  std::to_string(nv));
        check(r.panel.find("right pitch:     0 cents") != std::string::npos, "the LCD shows it: " + r.panel.substr(0, 40));
        {
            std::vector<float> l, rr;
            run(*m, 2.0, 1000.0, 0.3f, &l, &rr);
            char b[120];
            std::snprintf(b, sizeof b, "heard: 1 kHz in, L %.1f Hz (+1200 cents), R %.1f Hz (0 cents)", freq(l), freq(rr));
            check(std::abs(freq(l) - 2000.0) < 5.0 && std::abs(freq(rr) - 1000.0) < 5.0, b);
        }

        // in a submenu (expert: source 5..95) and a toggle (sust): typed, the menus left at the top again
        host[size_t(src)] = norm(30, 5, 95);
        host[size_t(sust)] = 1.0f;
        m->set_params(host);
        settle(*m, 30.0);
        run(*m, 0.5);
        r = m->readouts();
        check(r.param[size_t(src)] == "30" && r.param[size_t(sust)] == "on",
              "expert > source 30, sust on: " + r.param[size_t(src)] + ", " + r.param[size_t(sust)] + "; the menus back at the top: " +
                  r.panel.substr(41, 40));
        check(r.panel.find("expert") != std::string::npos || r.panel.find("levels") != std::string::npos, "back on the top menu's pages");

        // on the panel: left delay's soft key (the top menu's first page: l coarse, l fine, l delay, l fdback), 1 2 0
        // ENT; then the knob, 5 counts up: each offered to the host
        for (int k = 0; k < 6 && m->readouts().panel.find("(l delay )") == std::string::npos; k++) press(*m, h3000::KParameter);
        auto offered = [&](int slot) {
            const auto st = m->panel();
            return slot < int(st.adopt.size()) && !std::isnan(st.adopt[size_t(slot)]) ? st.adopt[size_t(slot)] : -1.0f;
        };
        for (int k : {h3000::KSoft3, h3000::KNum1, h3000::KNum2, h3000::KNum0, h3000::KEnt}) press(*m, k);
        run(*m, 1.5);
        const float o1 = offered(ld);
        check(std::abs(o1 - norm(120, 0, 500)) < 1e-4f && m->readouts().param[size_t(ld)] == "120 mS",
              "left delay typed on the panel (soft key, 1 2 0, ENT) offered to the host: " + std::to_string(o1) + ", reads " +
                  m->readouts().param[size_t(ld)]);
        adopt_into(host);
        for (int k = 0; k < 5; k++) press(*m, h3000::kKnobUp);
        run(*m, 1.5);
        const float o2 = offered(ld);
        const std::string knob_reading = m->readouts().param[size_t(ld)];
        check(o2 > o1 + 1e-4f && knob_reading != "120 mS", "the knob, 5 counts up: offered " + std::to_string(o2) + " (" + knob_reading + ")");
        {   // a host that writes what the panel offered back as ordinary values (no adopted() call): the machine
            // must still know them for its own and type nothing
            const auto st = m->panel();
            for (size_t i = 0; i < st.adopt.size() && i < host.size(); i++)
                if (!std::isnan(st.adopt[i])) host[i] = st.adopt[i];
        }
        m->set_params(host);
        run(*m, 0.5);
        check(!busy(*m), "the offered values, written back by the host, are not typed back");
        m->adopted(host);

        // a session: the battery RAM and the host's values, restored, nothing retyped
        const std::string saved = m->state();
        const auto before = m->readouts();
        auto m2 = t.boot(roms, saved, &err);
        check(m2 != nullptr, "a session's battery RAM boots");
        if (m2) {
            m2->prepare(48000, 512);
            const auto first = m2->readouts();
            m2->set_params(host);
            settle(*m2, 20.0);
            run(*m2, 1.0);
            const auto r2 = m2->readouts();
            bool same = true, kept = true;
            for (int i : {lp, rp, ld, sust, src}) same = same && r2.param[size_t(i)] == before.param[size_t(i)];
            for (int i : {lp, rp, ld, src}) kept = kept && first.param[size_t(i)] == before.param[size_t(i)];
            check(same && kept, "restored: right pitch " + r2.param[size_t(rp)] + ", left delay " + r2.param[size_t(ld)] + ", source " +
                                    r2.param[size_t(src)] + " from the battery RAM; sust " + r2.param[size_t(sust)] +
                                    " typed again (the OS keeps it in SRAM: " + first.param[size_t(sust)] + " at boot)");
        }

        // another program: its own parameters, and what it loads offered to the host
        const int p116 = program_index(*m, "116 ");
        host[size_t(Program)] = float(p116);
        m->set_params(host);
        settle(*m);
        run(*m, 1.5);
        r = m->readouts();
        const int iw = slot_named(*m, "image width"), lsh = slot_named(*m, "l shiftmode");
        check(iw >= 0 && lsh >= 0 && slot_named(*m, "sust") < 0,
              "116 MULTI-SHIFT: image width, l shiftmode (" + (lsh >= 0 ? r.param[size_t(lsh)] : std::string("?")) + "), no sust");
        const auto st = m->panel();
        int offers = 0;
        for (size_t i = 0; i < st.adopt.size(); i++) offers += T().info.params[i].soft && !std::isnan(st.adopt[i]);
        check(offers > 10, "its values offered to the host: " + std::to_string(offers) + " parameters");
    }

    std::printf("7. in kit::Host's order\n");
    {
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        uint32_t seen = 0;
        // adopts as kit::Processor::adoptPanelSettings: on a new adopt_serial, the non-NaN values; returns what
        // parameter `watch` was set to by an adoption (NaN: none)
        auto adopt = [&](int watch) {
            const auto ps = h->panel();
            float got = std::nanf("");
            if (ps.adopt_serial == seen || ps.adopt.empty()) return got;
            seen = ps.adopt_serial;
            h->adopt([&] {
                for (size_t i = 0; i < ps.adopt.size() && i < p.v.size(); i++)
                    if (!std::isnan(ps.adopt[i]) && std::abs(ps.adopt[i] - p.v[i].load()) > 1e-6f) {
                        if (int(i) == watch) got = ps.adopt[i];
                        p.v[i].store(ps.adopt[i]);
                    }
            });
            return got;
        };
        auto watch = [&](int param, float want, double seconds) {   // the adoptions of `param` other than `want`
            int wrong = 0;
            for (int k = 0; k < int(seconds * 10); k++) {
                kit_test::run_audio(*h, 0.1);
                const float a = adopt(param);
                if (!std::isnan(a) && std::abs(a - want) > 1e-4f) wrong++;
            }
            return wrong;
        };
        watch(-1, 0, 3);
        int flips = 0;
        for (const char* to : {"102 ", "210 ", "117 ", "542 ", "102 "}) {
            const float idx = float(program_index(*m, to));
            p.v[size_t(Program)].store(idx);
            h->sync();
            flips += watch(Program, idx, 6);
        }
        check(flips == 0 && h->readouts().param[size_t(Program)].rfind("102 ", 0) == 0,
              "five programs chosen by the host, none adopted back to the program before (" + std::to_string(flips) + ")");
        int bounces = 0;
        std::string reads;
        for (const char* name : {"left pitch", "left mix"}) {
            const auto lab = h->readouts().label;
            int i = -1;
            for (size_t j = 0; j < lab.size(); j++)
                if (lab[j] == name) i = int(j);
            if (i < 0) { bounces++; continue; }
            const float v0 = p.v[size_t(i)].load(), v1 = v0 > 0.5f ? v0 - 0.15f : v0 + 0.15f;
            p.v[size_t(i)].store(v1);
            h->sync();
            bounces += watch(i, v1, 5);
            bounces += std::abs(p.v[size_t(i)].load() - v1) > 1e-4f;
            reads += std::string(reads.empty() ? "" : ", ") + name + " " + h->readouts().param[size_t(i)];
        }
        check(bounces == 0, "slots moved by the host on 102 not adopted back to their old values (" + reads + ")");
    }
    {   // a session saved after a load the host has not adopted yet: restored, the host's old slot values (the
        // program before's) are not typed into it
        auto a = t.boot(roms, "", &err);
        if (a) {
            a->prepare(48000, 512);
            auto v = defaults();
            auto take = [&] {
                const auto st = a->panel();
                for (size_t i = 0; i < st.adopt.size() && i < v.size(); i++)
                    if (!std::isnan(st.adopt[i])) v[i] = st.adopt[i];
                a->adopted(v);
            };
            v[size_t(Program)] = float(program_index(*a, "102 "));
            a->set_params(v);
            settle(*a), run(*a, 1.5), take(), run(*a, 0.5), take();
            v[size_t(Program)] = float(program_index(*a, "209 "));
            a->set_params(v);
            settle(*a), run(*a, 1.5);   // 209 runs; its values offered, not adopted
            const std::string saved = a->state();
            auto b = t.boot(roms, saved, &err);
            if (b) {
                b->prepare(48000, 512);
                const auto before = b->readouts();
                b->set_params(v);
                run(*b, 0.3);
                const bool typing = busy(*b);
                settle(*b), run(*b, 1.0);
                const auto after = b->readouts();
                int moved = 0;
                for (size_t i = 2; i < after.param.size(); i++) moved += after.param[i] != before.param[i];
                check(!typing && moved == 0 && after.param[size_t(Program)].rfind("209 ", 0) == 0,
                      "a session saved before the host adopted a load's values: restored on " + after.param[size_t(Program)] +
                          ", nothing typed (" + std::to_string(moved) + " rows changed)");
            }
        }
    }
    {   // a program the ROMs do not hold (113 without BROM2; the host's list cannot choose it, so straight on the
        // engine): the driver gives up and leaves its screen, and the next load goes through
        std::vector<uint8_t> rb[4];
        for (size_t i = 0; i < 4; i++) rb[i] = roms.bytes(i);
        h3000::Roms r;
        r.os = rb[0].data(), r.os_len = rb[0].size();
        for (int i = 0; i < 3; i++) r.effect[i] = rb[size_t(i + 1)].data(), r.effect_len[i] = rb[size_t(i + 1)].size();
        h3000::Engine e;
        if (e.boot(r)) {
            e.prepare(48000, 480);
            std::vector<float> z(480), l(480), rr(480);
            const float* ins[2] = {z.data(), z.data()};
            std::string got;
            uint32_t serial = 0;
            for (int want : {113, 209}) {
                h3000::Target tg;
                tg.program = want, tg.serial = ++serial;
                e.set_target(tg);
                double s = 0;
                for (; s < 30; s += 0.01) {
                    e.process(ins, l.data(), rr.data(), 480);
                    const auto sn = e.snapshot();
                    if (sn.done_serial == serial && !sn.busy) break;
                }
                const auto sn = e.snapshot();
                got += std::to_string(want) + ": " + (sn.gave_up ? "gave up" : "loaded") + " in " + std::to_string(int(s + 0.5)) + " s, running " +
                       std::to_string(sn.program) + "; ";
                if (want == 209) check(sn.program == 209 && !sn.gave_up, "a load after one that could not be: " + got);
            }
        }
    }

    std::printf("8. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = Program, spec.change_to = float(p102), spec.settle_seconds = 4.0;
        spec.names_settle = 4.0;
        spec.tail_settle = 4.0;
        spec.tail_preset_every = 25;
        spec.panel_key = {{h3000::KProgram, h3000::KNum2, h3000::KNum0, h3000::KNum9, h3000::KEnt}, Program, 4.0};
        spec.panel_override = {{h3000::KProgram, h3000::KNum2, h3000::KNum0, h3000::KNum9, h3000::KEnt}, Program, float(p102), 4.0};
        auto dry = defaults();
        dry[size_t(Bypass)] = 1;
        spec.dry = dry;
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
