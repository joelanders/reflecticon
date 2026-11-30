#include "vverb_machine.hpp"
#include "../core/vverb_unit.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace vverbplug {
namespace {

enum P { ProgA, ProgB, Combi, Inputs, Output, Dsp, NumParams };
enum InputsChoice { InA, InAB };
enum OutputChoice { OutA, OutB, OutAB };

// The DSP's audio words: 32-bit two's complement, full scale 2^31 (an input of 0x20000000 is a
// quarter of full scale). The converters are 24-bit [assumed from the unit's 24-bit/96 kHz
// specification]: an input sample keeps its top 24 bits, as a 24-bit ADC would deliver it.
constexpr double kFull = 2147483648.0;
inline uint32_t to_word(float x) {
    const double v = std::clamp(double(x), -1.0, 1.0 - 1.0 / 8388608.0) * kFull;
    return uint32_t(int32_t(std::floor(v / 256.0)) * 256);
}
inline float from_word(uint32_t w) { return float(double(int32_t(w)) / kFull); }

// What the control thread asks for; the thread running the unit sends it to the firmware as MIDI.
struct Want {
    int prog[2] = {1, 2};
    int combi = 0;
    bool interpret = false;
    bool operator==(const Want& o) const {
        return prog[0] == o.prog[0] && prog[1] == o.prog[1] && combi == o.combi && interpret == o.interpret;
    }
};

// The firmware's current memories and routing, read from its RAM after each block (observation).
struct Seen {
    uint32_t single[2] = {0, 0};
    uint32_t routing = 0;
};

class VVerbMachine final : public kit::Machine {
public:
    bool boot(const std::vector<uint8_t>& flash, std::string* err) {
        unit_ = std::make_unique<vverb::Unit>();
        if (!unit_->power_on(flash, true, err, kPowerOnQuietMs)) return false;
        jit_built_ = unit_->jit_active();
        for (int n = 1; n <= 200; n++) {
            names_[0][size_t(n)] = unit_->single_name(n);
            names_[1][size_t(n)] = unit_->combi_name(n);
        }
        // the combis' contents as the flash holds them: words 0 and 1 the memories for A and B
        // (1-200), word 10 the routing (the firmware's c0002e1c reads them; NOTES.md)
        for (int n = 1; n <= 200; n++) {
            const size_t rec = 0x5c000 + size_t((n - 1) / 50) * 0x1000 + size_t((n - 1) % 50) * 0x50;
            auto word = [&](int i) {
                uint32_t v;
                std::memcpy(&v, &flash[rec + size_t(4 * i)], 4);
                return v;
            };
            combi_[size_t(n)] = {word(0), word(1), word(10)};
        }
        read_seen();
        sent_.prog[0] = int(seen_.single[0]);
        sent_.prog[1] = int(seen_.single[1]);
        sent_.combi = 0;
        published_.store(seen_pack(seen_));
        return true;
    }

    void prepare(int host_rate, int max_block) override {
        const int fpb = unit_->frames_per_block();
        bridge_.setup(host_rate, max_block, unit_->rate_hz(), 1, 0.0, 2);
        const size_t cap = size_t(bridge_.max_internal() + 4 * fpb + 64);
        for (auto& f : in_fifo_) f.assign(cap, 0u);
        for (auto& f : out_fifo_) f.assign(cap, 0.0f);
        in_n_ = 0;
        out_n_ = size_t(fpb);   // a block's worth of silence first: a block needs its whole input
        latency_ = bridge_.latency_exact() + double(fpb) * host_rate / unit_->rate_hz();
    }
    long latency() const override { return std::lround(latency_); }
    bool live_readouts() const override { return true; }   // a combi changes the memories and routing

    void set_params(const std::vector<float>& v) override {
        v_ = v;
        Want w;
        w.prog[0] = std::clamp(int(std::lround(v[ProgA])), 1, 200);
        w.prog[1] = std::clamp(int(std::lround(v[ProgB])), 1, 200);
        w.combi = std::clamp(int(std::lround(v[Combi])), 0, 200);
        w.interpret = v[Dsp] > 0.5f || !jit_built_;
        inputs_.store(int(std::lround(v[Inputs])), std::memory_order_relaxed);
        output_.store(int(std::lround(v[Output])), std::memory_order_relaxed);
        want_ = w;
        // Before the first block the control thread still owns the unit: the settings are sent and
        // the unit runs until the firmware has loaded them, so a session opens already set up. Once
        // audio runs, the audio thread sends them and the load is heard as the unit does it.
        int owner = Free;
        if (owner_.compare_exchange_strong(owner, Control, std::memory_order_acq_rel)) {
            send(w, true);
            published_.store(seen_pack(seen_));
            owner_.store(Free, std::memory_order_release);
        } else {
            mail_.post(w);
        }
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        if (v_.size() < NumParams) return o;
        const Seen s = seen_unpack(published_.load());
        auto mem = [&](uint32_t n) {
            char b[64];
            std::snprintf(b, sizeof b, "%u %s", n, n >= 1 && n <= 200 ? names_[0][n].c_str() : "?");
            return std::string(b);
        };
        o.param[ProgA] = mem(s.single[0]);
        o.param[ProgB] = mem(s.single[1]);
        const int c = want_.combi;
        if (c == 0) o.param[Combi] = "none";
        else if (names_[1][size_t(c)].empty()) o.param[Combi] = std::to_string(c) + " (empty)";
        else {
            char cb[96];
            const CombiRec& r = combi_[size_t(c)];
            std::snprintf(cb, sizeof cb, "%d %s (A %u, B %u, routing %u)", c, names_[1][size_t(c)].c_str(), r.a, r.b, r.routing);
            o.param[Combi] = cb;
        }
        o.param[Inputs] = want_inputs() == InA ? "A" : "A and B";
        static const char* outs[] = {"A", "B", "A + B"};
        o.param[Output] = outs[std::clamp(want_output(), 0, 2)];
        o.param[Dsp] = !jit_built_ ? "interpreter (no native code here)" : want_.interpret ? "interpreter" : "native code";
        char b[160];
        std::snprintf(b, sizeof b, "A %s   B %s   routing %u   %d Hz", mem(s.single[0]).c_str(), mem(s.single[1]).c_str(),
                      s.routing, unit_->rate_hz());
        o.panel = b;
        if (failed_.load()) o.status = std::string("The DSP emulation stopped: ") + fail_msg_.data();
        return o;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int owner = Free;
        if (!audio_ && !owner_.compare_exchange_strong(owner, Audio, std::memory_order_acq_rel)) {
            std::fill(out_l, out_l + n, 0.0f);   // the control thread is still loading the settings
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_ = true;
        Want w;
        if (mail_.take(w)) send(w, false);
        bridge_.process(in, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int count) { render(x, l, r, count); });
        published_.store(seen_pack(seen_), std::memory_order_relaxed);
    }

private:
    static constexpr double kPowerOnQuietMs = 2000;   // the firmware's power-on loads come in two bursts 1.3 s apart (NOTES.md)
    static constexpr double kLoadQuietMs = 500;
    enum { Free, Control, Audio };

    int want_inputs() const { return inputs_.load(std::memory_order_relaxed); }
    int want_output() const { return output_.load(std::memory_order_relaxed); }

    // Send what differs from what the firmware was last sent. A combi sets both engines and the
    // routing; leaving the combis (0) sends both engines' memories again. settle: run the unit here
    // until each load is done (the control thread, before audio starts).
    void send(const Want& w, bool settle) {
        if (w.interpret != sent_.interpret || settle) unit_->board.core.jit_run = !w.interpret;
        auto load = [&](int engine, int number) {
            unit_->program(engine, number);
            if (settle) {
                try {
                    unit_->settle(kLoadQuietMs, 10000);
                } catch (std::exception& e) {
                    fail(e.what());
                }
            }
        };
        if (w.combi != sent_.combi) {
            if (w.combi > 0) load(2, w.combi);
            else load(0, w.prog[0]), load(1, w.prog[1]);
        } else {
            for (int e = 0; e < 2; e++)
                if (w.prog[e] != sent_.prog[e]) load(e, w.prog[e]);
        }
        sent_ = w;
        read_seen();
    }

    void read_seen() {
        seen_.single[0] = unit_->sys.r32(kSingleA);
        seen_.single[1] = unit_->sys.r32(kSingleB);
        seen_.routing = unit_->sys.r32(kRouting);
    }
    static uint64_t seen_pack(const Seen& s) {
        return uint64_t(s.single[0] & 0xFFFF) | uint64_t(s.single[1] & 0xFFFF) << 16 | uint64_t(s.routing & 0xFFFF) << 32;
    }
    static Seen seen_unpack(uint64_t p) {
        Seen s;
        s.single[0] = uint32_t(p & 0xFFFF);
        s.single[1] = uint32_t(p >> 16 & 0xFFFF);
        s.routing = uint32_t(p >> 32 & 0xFFFF);
        return s;
    }

    void fail(const char* what) {
        if (failed_.load()) return;
        std::snprintf(fail_msg_.data(), fail_msg_.size(), "%s", what);
        failed_.store(true);
    }

    // `count` frames at the unit's rate: inputs into the FIFO, a DSP block whenever a block's worth
    // is there, outputs from the FIFO (a block of silence ahead, so it never runs dry).
    void render(const float* const* x, float* l, float* r, int count) {
        vverb::Unit& u = *unit_;
        const int fpb = u.frames_per_block();
        const bool to_b = want_inputs() == InAB;
        const size_t cap = in_fifo_[0].size();
        for (int i = 0; i < count && in_n_ < cap; i++) {
            in_fifo_[0][in_n_] = to_word(x[0][i]);
            in_fifo_[1][in_n_] = to_word(x[1][i]);
            in_n_++;
        }
        size_t used = 0;
        while (in_n_ - used >= size_t(fpb)) {
            sh::Board& b = u.board;
            b.in_n = size_t(fpb);
            for (int i = 0; i < fpb; i++) {
                const uint32_t wl = in_fifo_[0][used + size_t(i)], wr = in_fifo_[1][used + size_t(i)];
                b.in_a[size_t(i)] = {wl, wr};
                b.in_b[size_t(i)] = to_b ? std::array<uint32_t, 2>{wl, wr} : std::array<uint32_t, 2>{0u, 0u};
            }
            b.in_pos = b.out_n = 0;
            used += size_t(fpb);
            if (!failed_.load(std::memory_order_relaxed)) {
                try {
                    u.run_block();
                } catch (std::exception& e) {
                    fail(e.what());
                }
            }
            const int out = want_output();
            const size_t got = failed_.load(std::memory_order_relaxed) ? size_t(fpb) : b.out_n;
            for (size_t i = 0; i < got && out_n_ < cap; i++) {
                float ol = 0, orr = 0;
                if (!failed_.load(std::memory_order_relaxed)) {
                    if (out != OutB) ol += from_word(b.out_a[i][0]), orr += from_word(b.out_a[i][1]);
                    if (out != OutA) ol += from_word(b.out_b[i][0]), orr += from_word(b.out_b[i][1]);
                }
                out_fifo_[0][out_n_] = ol;
                out_fifo_[1][out_n_] = orr;
                out_n_++;
            }
        }
        if (used) {
            for (auto& f : in_fifo_) std::copy(f.begin() + long(used), f.begin() + long(in_n_), f.begin());
            in_n_ -= used;
        }
        read_seen();
        const size_t give = std::min(size_t(count), out_n_);
        std::copy(out_fifo_[0].begin(), out_fifo_[0].begin() + long(give), l);
        std::copy(out_fifo_[1].begin(), out_fifo_[1].begin() + long(give), r);
        std::fill(l + give, l + count, 0.0f);
        std::fill(r + give, r + count, 0.0f);
        for (auto& f : out_fifo_) std::copy(f.begin() + long(give), f.begin() + long(out_n_), f.begin());
        out_n_ -= give;
    }

    // the firmware's current memories and routing (v1.2 RAM; NOTES.md)
    static constexpr uint32_t kSingleA = 0xC0200680, kSingleB = 0xC0200684, kRouting = 0xC020081C;

    std::unique_ptr<vverb::Unit> unit_;
    bool jit_built_ = false;
    std::array<std::array<std::string, 201>, 2> names_;   // [single | combi][1..200]
    struct CombiRec {
        uint32_t a = 0, b = 0, routing = 0;
    };
    std::array<CombiRec, 201> combi_{};
    kit::RateBridge bridge_;
    double latency_ = 0;
    std::array<std::vector<uint32_t>, 2> in_fifo_;
    std::array<std::vector<float>, 2> out_fifo_;
    size_t in_n_ = 0, out_n_ = 0;
    std::vector<float> v_;
    Want want_, sent_;
    Seen seen_;
    kit::Mailbox<Want> mail_;
    std::atomic<int> owner_{Free};
    bool audio_ = false;
    std::atomic<int> inputs_{InAB}, output_{OutAB};
    std::atomic<uint64_t> published_{0};
    std::atomic<bool> failed_{false};
    std::array<char, 200> fail_msg_{};
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string&, std::string* err) {
    auto m = std::make_unique<VVerbMachine>();
    if (!m->boot(roms.bytes(0), err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon V-Verb";
    i.state_tag = "VVERBKIT";
    i.settings_name = "ReflecticonVVerb";
    i.rom_env = "VVERB_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 30;
    using K = kit::Param;
    i.params = {
        {"progA", "Engine A memory", K::Int, 1, 200, 1, {}, ""},
        {"progB", "Engine B memory", K::Int, 1, 200, 2, {}, ""},
        {"combi", "Combi", K::Int, 0, 200, 0, {}, ""},
        {"inputs", "Inputs", K::Choice, 0, 1, InAB, {"A", "A and B"}, ""},
        {"output", "Output", K::Choice, 0, 2, OutAB, {"A", "B", "A + B"}, ""},
        {"dsp", "DSP emulation", K::Choice, 0, 1, 0, {"Native code", "Interpreter"}, ""},
    };
    kit::group(i.params, "Memories", {{"progA", "Engine A"}, {"progB", "Engine B"}, {"combi", "Combi"}});
    kit::group(i.params, "In / Out", {{"inputs", "Inputs"}, {"output", "Output"}, {"dsp", "DSP"}});
    i.groups = {"Memories", "In / Out"};
    i.mix_group = "In / Out";
    kit::describe(i.params, {
        {"progA",
         "The memory (1-200) engine A plays, chosen as the unit chooses it from MIDI. Its name is read from your flash image. Loading takes the unit about a second, muted, as on the hardware."},
        {"progB",
         "The memory (1-200) engine B plays."},
        {"combi",
         "A combi (1-200) sets both engines' memories and the routing between them, from your flash image. 0: none; going back to 0 loads the two memories above again (the routing stays as the combi left it)."},
        {"inputs",
         "Which of the DSP's two stereo inputs get the plugin's input: A only, or A and B (both engines hear it in the parallel routings)."},
        {"output",
         "Which of the DSP's two stereo outputs the plugin plays: A, B, or the two added together (outside the unit)."},
        {"dsp",
         "How the unit's DSP program runs: translated to native code (less CPU) or interpreted. The sound is the same, bit for bit. Native code needs an Apple silicon or other 64-bit ARM computer and a host that allows it."},
    });
    i.roms = {
        {"flash image (512 KB)", {524288}, {{"51dc201ea23a9467524285261b3563e46421d54b42b448b0860be8f753eee8e3", "v1.2"}}, {"rev2496", "2496"}},
    };
    i.about = "An emulation of a 2000s digital reverb running its own control firmware and DSP program. "
              "Bring your own v1.2 flash image. Not affiliated with or endorsed by the maker.";
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace vverbplug
