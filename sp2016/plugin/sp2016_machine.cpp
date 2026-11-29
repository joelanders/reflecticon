#include "sp2016_machine.hpp"
#include "../core/sp2016.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>

namespace sp2016plug {
namespace {

// The program ROMs, one slot each, in this order; a program names its ROM file (ProgramDef::rom).
struct RomRow {
    const char* file;    // the name the core's program table uses
    const char* role;
    const char* sha256;
    const char* hint;    // a substring of the file name
};
const RomRow kRoms[] = {
    {"Room Reverb Plate Reverb.bin", "Room / Plate Reverb ROM",
     "4b60d774290b68ece9398647b7e0c5bb8fbfc73347a058c5b0aff615056b6a1a", "plate reverb"},
    {"Hi density plate.bin", "Hi Density Plate ROM",
     "4e3fdaf76ba65559ee43b9644adc05ab54c32322d82a93706b2bdc411173d5fe", "density"},
    {"Stereo Room.bin", "Stereo Room ROM",
     "ce18259e9add25ffbb5d08f7eb48fd8c32bb1eb6cbad63dba8c10f1a8a495f59", "stereo room"},
    {"Gated Reverb.bin", "Gated Reverb ROM",
     "5fbd6eb57c61be7885eda74a77900dc13a236e81e4227e98643182db802ecfab", "gated"},
    {"RMX Simulation plus.bin", "RMX Simulation + ROM",
     "b0f09935ed97535d8bf3df664dcc5b55c179072a9326f8400dc7261e7c079a7c", "rmx"},
    {"Multi tap delay.bin", "Multi Tap Delay ROM",
     "0f8327f64c034fbcb7718930a3e69e622de1da64d10d0910c7cc550033ed536a", "multi tap"},
};
constexpr int kNumRoms = int(sizeof kRoms / sizeof kRoms[0]);

// Parameter id prefixes, one per program in sp::programs() order.
const char* const kPrefix[] = {"room", "plate", "hdPlate", "stRoom", "gated", "rmx", "multiTap"};

// What the unit's display shows for each decay step, in seconds (the ROM's own lookup, decoded by
// the SP2016 project's tools/decay_display.py; note 2026-11-29-1932 there). Indexed by program.
const std::vector<double> kDecayShown[] = {
    {0.2, 0.6, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 7, 10},
    {0.2, 0.6, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 7, 10},
    {0.2, 0.4, 0.6, 0.8, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 7, 10, 15, 25, 50, 100},
    {0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1, 1.2, 1.4, 1.6, 1.8, 2, 2.2, 2.4, 2.6,
     2.8, 3, 3.2, 3.4, 3.6, 3.8, 4, 4, 4.5, 5, 6, 7, 8, 9, 10, 15, 30},
    {0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1, 1.2, 1.4, 1.6, 1.8, 2, 2.2, 2.4, 2.6,
     2.8, 3, 3.2, 3.4, 3.6, 3.8, 4, 4, 4.5, 5, 6, 7, 8, 9, 9.9},
    {},
    {},
};

// The wet output is quiet (peaks about 0.2 for a 0.7 input): this brings it near the input's level
// at the Output parameter's 0 dB.
constexpr double kMakeup = 4.0;

std::string camel(const char* name) {
    std::string s;
    bool up = true;
    for (const char* c = name; *c; c++) {
        if (*c == '-') continue;   // "Pre-delay" -> Predelay
        if (*c == ' ') { up = true; continue; }
        s += up ? char(std::toupper(*c)) : *c;
        up = false;
    }
    return s;
}

std::string fmt(const char* f, double v) {
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// Where each program's knobs start in the parameter table.
struct Table {
    std::vector<int> first;   // per program: index of its first knob
    int output = 0;           // the Output parameter
    int count = 0;
    Table() {
        int i = 1;   // 0 = program
        for (auto& p : sp::programs()) first.push_back(i), i += int(p.knobs.size());
        output = i;
        count = i + 1;
    }
};
const Table& table() {
    static const Table t;
    return t;
}

int rom_slot(const sp::ProgramDef& d) {
    for (int i = 0; i < kNumRoms; i++)
        if (std::string(kRoms[i].file) == d.rom) return i;
    return -1;
}

class Sp2016Machine final : public kit::Machine {
public:
    ~Sp2016Machine() override {
        delete pending_.load();
        delete retired_.load();
        delete cur_;
    }

    bool boot(const kit::RomSet& roms, std::string* err) {
        for (int i = 0; i < kNumRoms; i++)
            if (!roms_[i].parse(roms.bytes(size_t(i)))) {
                *err = std::string(kRoms[i].role) + ": not an SP2016 program ROM";
                return false;
            }
        m_ = std::make_unique<sp::Machine>();
        auto s = build(0, sp::default_knobs(0), err);
        if (!s) return false;
        cur_ = s.release();
        m_->use(cur_, true);
        prog_ = 0, knobs_ = cur_->knobs;
        return true;
    }

    void prepare(int host_rate, int max_block) override {
        bridge_.setup(host_rate, max_block, long(sp::FS), 1, 0.0, 2);
    }
    long latency() const override { return bridge_.latency(); }

    void set_params(const std::vector<float>& v) override {
        const Table& t = table();
        if (int(v.size()) < t.count) return;
        v_ = v;
        const auto& P = sp::programs();
        const int p = std::clamp(int(std::lround(v[0])), 0, int(P.size()) - 1);
        std::vector<int> k;
        for (size_t j = 0; j < P[size_t(p)].knobs.size(); j++) k.push_back(int(std::lround(v[size_t(t.first[size_t(p)]) + j])));
        gain_.store(float(kMakeup * std::pow(10.0, v[size_t(t.output)] / 20.0)), std::memory_order_relaxed);
        if (p == prog_ && k == knobs_) return;
        std::string err;
        auto s = build(p, k, &err);
        if (!s) return;   // keeps the last setup (a ROM handler failing is not expected for in-range knobs)
        prog_ = p, knobs_ = s->knobs;
        post(std::move(s));
    }

    kit::Readouts readouts() const override {
        const Table& t = table();
        kit::Readouts o;
        o.param.assign(size_t(t.count), "");
        if (prog_ < 0) return o;
        const sp::ProgramDef& d = sp::programs()[size_t(prog_)];
        o.param[0] = d.name;
        for (size_t j = 0; j < d.knobs.size(); j++) o.param[size_t(t.first[size_t(prog_)]) + j] = knob_text(prog_, int(j), knobs_[j]);
        o.param[size_t(t.output)] = fmt("%+.1f dB", v_.empty() ? 0.0 : v_[size_t(t.output)]);
        o.status = status(prog_);
        o.panel = std::string(d.name);
        for (size_t j = 0; j < d.knobs.size(); j++) o.panel += std::string("   ") + d.knobs[j].name + " " + knob_text(prog_, int(j), knobs_[j]);
        return o;
    }

    // The unit's programs at settings picked off their decay displays (ours: the unit's own memories
    // are not modelled). Each sets the program and its knobs; the others stay at their defaults.
    std::vector<kit::Preset> presets() const override {
        struct Row {
            const char* name;
            int program;
            std::vector<int> knobs;   // that program's, in table order
            float mix;
        };
        const std::vector<Row> rows = {
            {"Small room 0.6 s", 0, {1, 0, 4}, 25},
            {"Room 2 s", 0, {4, 390, 4}, 25},
            {"Plate 1.5 s", 1, {3, 0}, 25},
            {"Plate 3 s", 1, {6, 780, }, 25},
            {"Dense plate 4 s", 2, {10, 400}, 25},
            {"Huge plate 15 s", 2, {14, 0}, 30},
            {"Stereo room 1.4 s", 3, {10, 9, 4, 12, 4, 4, 4, 8, 2, 0}, 25},
            {"Stereo hall 3.4 s", 3, {20, 9, 4, 40, 4, 4, 4, 8, 2, 0}, 25},
            {"Dark hall 5 s", 3, {26, 9, 4, 30, 4, 4, 2, 4, 2, 0}, 25},
            {"Long gate 2.4 s", 4, {15, 1, 4, 4, 4, 8}, 30},
            {"RMX simulation", 5, {6, 0, 39}, 30},
            {"Multi tap", 6, {}, 30},
        };
        const Table& t = table();
        std::vector<float> def;
        for (auto& p : make_info_params()) def.push_back(p.def);
        std::vector<kit::Preset> out;
        for (const Row& r : rows) {
            kit::Preset p;
            p.name = r.name;
            p.values = def;
            p.values[0] = float(r.program);
            for (size_t j = 0; j < r.knobs.size(); j++) p.values[size_t(t.first[size_t(r.program)]) + j] = float(r.knobs[j]);
            p.mix = r.mix;
            out.push_back(std::move(p));
        }
        return out;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        if (!bridge_.ready() || !m_) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        // a new setup from the control thread, once the last one it replaced has been collected
        if (!retired_.load(std::memory_order_acquire)) {
            if (sp::Setup* s = pending_.exchange(nullptr, std::memory_order_acq_rel)) {
                m_->use(s, s->program != cur_->program);   // a program change starts from silence
                retired_.store(cur_, std::memory_order_release);
                cur_ = s;
            }
        }
        sp::Machine* m = m_.get();
        bridge_.process(in, out_l, out_r, n, [m](const float* const* x, float* l, float* r, int count) {
            m->process(x[0], x[1], l, r, count);
        });
        const float g1 = gain_.load(std::memory_order_relaxed), g0 = gain_now_;
        for (int i = 0; i < n; i++) {
            const float g = g0 + (g1 - g0) * float(i + 1) / float(n);
            out_l[i] *= g, out_r[i] *= g;
        }
        gain_now_ = g1;
    }

    static std::vector<kit::Param> make_info_params();

private:
    std::unique_ptr<sp::Setup> build(int p, const std::vector<int>& knobs, std::string* err) const {
        const int slot = rom_slot(sp::programs()[size_t(p)]);
        if (slot < 0) {
            *err = "no ROM for this program";
            return nullptr;
        }
        auto s = std::make_unique<sp::Setup>();
        if (!sp::build(roms_[slot], p, knobs, *s, *err)) return nullptr;
        return s;
    }

    // Control thread: hand a setup to the audio thread. Frees the one the audio thread last retired,
    // and one posted earlier that it never took.
    void post(std::unique_ptr<sp::Setup> s) {
        delete retired_.exchange(nullptr, std::memory_order_acq_rel);
        delete pending_.exchange(s.release(), std::memory_order_acq_rel);
    }

    static double decay_shown(int p, int v) {
        const auto& t = kDecayShown[p];
        return t.empty() ? 0.0 : t[size_t(std::clamp(v, 0, int(t.size()) - 1))];
    }

    // Pre-delay in ms, by the knob's unit: samples at the machine rate, or steps of 40 samples.
    static double predelay_ms(const sp::Knob& k, int v) {
        const std::string u = k.unit;
        if (u == "samples") return v * 1000.0 / sp::FS;
        if (u == "ms") return v * 40 * 1000.0 / sp::FS;
        return 0;
    }

    static std::string knob_text(int p, int j, int v) {
        const sp::Knob& k = sp::programs()[size_t(p)].knobs[size_t(j)];
        const std::string name = k.name, unit = k.unit;
        if (name == "Decay" && unit == "rmx") return fmt("%.0f ms", (v + 2) * 25.0);
        if (name == "Decay") return fmt("%g s", decay_shown(p, v));
        if (unit == "samples" || unit == "ms") return fmt("%.0f ms", predelay_ms(k, v));
        if (name == "Mono input") return v ? "on" : "off";
        if (name == "Room size") return fmt("%.0f (no effect yet)", v);
        return fmt("%.0f", v);
    }

    static std::string status(int p) {
        switch (p) {
        case 4: return "The gate is held open: this is the program's reverb without its gate.";
        case 5: return "Reverse mode only.";
        case 6: return "Fixed settings: the program's taps at their defaults.";
        default: return "";
        }
    }

    sp::Rom roms_[kNumRoms];
    std::unique_ptr<sp::Machine> m_;
    kit::RateBridgeT<32> bridge_;
    // the setup the audio thread runs (cur_), one waiting for it, and one it has finished with
    sp::Setup* cur_ = nullptr;                    // audio thread
    std::atomic<sp::Setup*> pending_{nullptr};    // control -> audio
    std::atomic<sp::Setup*> retired_{nullptr};    // audio -> control
    std::atomic<float> gain_{float(kMakeup)};
    float gain_now_ = float(kMakeup);             // audio thread
    // control thread
    int prog_ = -1;
    std::vector<int> knobs_;
    std::vector<float> v_;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string&, std::string* err) {
    if (!roms.complete()) {
        *err = "program ROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<Sp2016Machine>();
    if (!m->boot(roms, err)) return nullptr;
    return m;
}

std::vector<kit::Param> Sp2016Machine::make_info_params() {
    using K = kit::Param;
    const auto& P = sp::programs();
    std::vector<std::string> names;
    for (auto& p : P) names.push_back(p.name);
    std::vector<kit::Param> ps;
    ps.push_back({"program", "Program", K::Choice, 0, float(P.size() - 1), 0, names, ""});
    for (size_t i = 0; i < P.size(); i++)
        for (auto& k : P[i].knobs) {
            const std::string name = k.name;
            K p{kPrefix[i] + camel(k.name), std::string(P[i].name) + " " + name, name == "Mono input" ? K::Bool : K::Int,
                float(k.lo), float(k.hi), float(k.def), {}, ""};
            ps.push_back(p);
        }
    ps.push_back({"output", "Output", K::Float, -24, 24, 0, {}, "dB"});
    return ps;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon SP2016";
    i.state_tag = "SP2016KIT";
    i.settings_name = "ReflecticonSP2016";
    i.rom_env = "SP2016_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 60;   // fixed (shared/README.md, Tails): covers every decay step but the 100 s plate
    i.params = Sp2016Machine::make_info_params();
    // one box per program, its knobs under their own names
    const auto& P = sp::programs();
    for (auto& p : i.params) {
        for (size_t k = 0; k < P.size(); k++) {
            const std::string pre = kPrefix[k];
            if (p.id.compare(0, pre.size(), pre) == 0 && p.id.size() > pre.size() && std::isupper(p.id[pre.size()])) {
                p.group = P[k].name;
                p.short_name = p.name.substr(std::string(P[k].name).size() + 1);
                p.short_name[0] = char(std::toupper(p.short_name[0]));
            }
        }
    }
    int pos = 0;
    for (auto& p : i.params)
        if (!p.group.empty()) p.group_pos = pos++;
    kit::group(i.params, "Program", {{"program", "Program"}, {"output", "Output"}});
    i.groups = {"Program"};
    for (auto& p : P)
        if (!p.knobs.empty()) i.groups.push_back(p.name);
    i.mix_group = "Program";
    for (auto& p : i.params) {
        if (p.id == "program")
            p.help = "The program: the unit ran one program ROM at a time. Changing it starts from silence.";
        else if (p.id == "output")
            p.help = "The reverb's level. The Mix control blends in the dry signal.";
        else if (p.short_name == "Decay")
            p.help = "Reverb time, in the steps the unit offers; the readout is what its display showed.";
        else if (p.short_name == "Pre-delay")
            p.help = "Delay before the reverb starts.";
        else if (p.short_name == "Room size")
            p.help = "Room size: has no effect in this emulation yet.";
        else if (p.short_name == "Mono input")
            p.help = "Feeds the left and right inputs summed to mono.";
        else if (!p.group.empty())
            p.help = "The program's own control, in the unit's steps. Only the selected program's controls do anything.";
    }
    for (int r = 0; r < kNumRoms; r++)
        i.roms.push_back({kRoms[r].role, {4096}, {{kRoms[r].sha256, kRoms[r].file}}, {kRoms[r].hint}});
    i.about = "An emulation of a 1980s digital effects processor, running its own program ROMs. Bring your own "
              "program ROM images (4 KB, binary). Not affiliated with or endorsed by the maker.";
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace sp2016plug
