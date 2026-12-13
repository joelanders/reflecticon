// Eventide H910 Harmonizer: the HD910 digital board at time-slot level, from the technical manual's sheets
// T15-T18 and its T22 timing diagram.
//
// A C++ port of the H910 research project's eventide-h910/emu/hd910.py, statement for statement, so that it
// agrees with the Python model to rounding (h910/tests/check_machine.cpp, REF_FILE). core/SOURCE.md says which
// parts are read off the sheets and which are inferred.
//
// Clock (T15): 51.456 MHz -> /4 /16 /3 -> 4022 /8: 8 slots of 192 clocks, 1536 clocks = one sample period
// (T4 tunes the coil for TRIG = 33.5 kHz). Slot use (T15 decodes, T22):
//   slot 0  write output-A data into the B ring (gated)        slot 4  write-back (gated); INCB if no LTCHB
//   slot 2  output-B ring read, LTCHB (gated); DECB at start   slot 5  input sample write at the base address
//   slot 3  output-A read, LTCHA (gated)                       slots 6, 7  B and A reads again (gated)
// A FIN rising edge sets a synchronised "event pending" flag and gives LTCH, which moves both first-level
// latches to the DACs; IC46 takes the flag at the start of slots 2 and 6 and enables the reads that follow.
//
// Addressing (T16): base = 12-bit down counter 0xBFF .. 0 with a mod-3 counter preset from the C and D
// lines; a 10-bit up/down pointer p (INCB / DECB, cleared by DLY, bits 9:8 loaded with 01 by AFST); the sum
// base + p folded modulo 3K is output A's address; the ring slots force the top bits (the B ring at 0xC00),
// masked to 1024, 512 or 256 words by the A and B lines. A pointer wrap (RMP) starts the crossfade counter
// (IC47) that drives the REFA / REFB weighted-resistor DAC.
//
// Runs on the audio thread: fixed storage, no allocation.
#pragma once
#include <algorithm>
#include <cmath>

namespace h910 {

constexpr int kClkPerSample = 1536;
constexpr double kFosc = 33.5e3 * kClkPerSample;   // T4: TRIG = 33.5 kHz (theory text: "51.4 MHz")
constexpr double kFs = kFosc / kClkPerSample;
constexpr double kTs = 1.0 / kFs;
constexpr double kTslot = kTs / 8;

constexpr int kAdcMax = 1016;   // NRT releases the prescaler at the first QA fall after slot 0: 8 of 1024 clocks lost
constexpr int kAdcMid = 508;    // OFFSET trimmed for symmetrical clipping (T3 step 4)

// REFA weighted network (T17): bit 8 (Q9) .. bit 3 (Q4); the 820K is omitted in two-output units.
constexpr double kRefR[6] = {24.9e3, 50e3, 100e3, 200e3, 390e3, 820e3};
constexpr double kRefTau = 0.015e-6 * 10.56e3;   // RA trimmed so that all-ones gives -10 V: Rf = 10.56K

// The board lines the front panel sets (h910/core/unit.hpp, board_lines).
struct Lines {
    bool dly = true;   // DLY: pointer held at zero (DELAY ONLY)
    int zd = 1;        // ZD
    int c = 0, d = 0;  // delay-offset lines C, D (mod-3 preset)
    int a = 0, b = 0;  // ring-length lines A, B
    int ty = 1;        // TY: crossfade polarity, 1 = output A at rest
    bool operator==(const Lines& o) const { return dly == o.dly && zd == o.zd && c == o.c && d == o.d && a == o.a && b == o.b && ty == o.ty; }
    bool operator!=(const Lines& o) const { return !(*this == o); }
};

// The converter word for the AC voltage at the hold capacitor (volts), lsb volts per count.
inline int adc_word(double v_ac, double lsb) {
    const double n = std::floor(kAdcMid + v_ac / lsb);
    return n < 0 ? 0 : n > kAdcMax ? kAdcMax : int(n);
}

class HD910 {
public:
    static constexpr int kMaxEdges = 8;   // FIN edges in one period (the VCO stays under 3 x FREF)
    struct Ltch {
        double t;
        int a2, b2;
    };
    struct Ref {
        double t, v;
    };
    struct Stats {
        long events = 0, inc = 0, dec = 0, wraps = 0, runs = 0;
    };

    void reset(const Lines& l, bool two_output = false, double sync_delay = 0.3e-6) {
        std::fill(mem_, mem_ + 4096, 512);
        base_ = 0xBFF;
        ln_ = l;
        m_ = 2 * (1 - l.d) + l.c;   // as preset at LD with base = 0xBFF
        p_ = 0;
        flag_ = q46_ = ic18b_ = false;
        latch_a1_ = latch_b1_ = latch_a2_ = latch_b2_ = 512;
        ramp_run_ = false;
        ramp_ = 0;
        chp_ = 0;
        two_output_ = two_output;
        sync_delay_ = sync_delay;
        ref_target_ = ref_code_volts();
        n_ = 0;
        afst_hold_ = 0;
        stats_ = Stats{};
        n_carry_flags_ = n_carry_ltch_ = 0;
    }

    // Board inputs that can change while running.
    void set_lines(const Lines& l) {
        const int zd_was = ln_.zd;
        ln_ = l;
        if (n_ > 0 && zd_was && !ln_.zd) {
            // IC49 (T16) makes the base clock ZD xor DECA. Lines change here, between periods, where DECA (ADB) is
            // high, so ZD falling gives DOWN a rising edge: one extra base step. ZD rising gives a falling edge (no
            // step). Checked against the gate-level sim of the drawn boards (with DECA = Q5 and the ZD polarity
            // flipped it is the same).
            base_step();
        }
        if (ln_.dly) p_ = 0;
        if (n_ == 0) m_ = 2 * (1 - ln_.d) + ln_.c;   // before the first period: as if powered up with these lines
                                                     // (later the mod-3 counter takes D, C at its next LD only)
        ref_target_ = ref_code_volts();
    }
    // A.F. selected: IC34 loads 01 into pointer bits 9:8 and is held in load while AFST is low: .1 uF into 100K
    // to +12 V stays under the CMOS threshold (VDD / 2) for 100K x .1 uF x ln 2 = 6.93 ms = 232 sample periods.
    // Meanwhile a borrow or carry out of bits 7:0 is lost (the gate-level sim shows it).
    static constexpr int kAfstHold = 232;
    void afst(int hold = kAfstHold) {
        p_ = (p_ & 0xFF) | 0x100;
        afst_hold_ = hold;
    }
    void afst_end() { afst_hold_ = 0; }   // A.F. deselected: N_AF_STB goes back high and lifts AFST, ending any hold

    // Slots 0..7 of the next sample period. adc_word: the converter word written in slot 5 (the input held at
    // the start of this period). edges: FIN rising-edge times within this period, seconds from its start
    // (sorted). Fills the second-level latch updates (LTCH) and the REFA target changes; returns their counts.
    void run_period(int adc_word, const double* edges, int n_edges, Ltch* ltch, int& n_ltch, Ref* refs, int& n_refs) {
        constexpr double T = kTslot;
        n_ltch = n_refs = 0;
        double flags[2 * kMaxEdges + 4];
        int nf = 0;
        for (int i = 0; i < n_carry_flags_; i++) flags[nf++] = carry_flags_[i];
        for (int i = 0; i < n_edges; i++) flags[nf++] = edges[i] + sync_delay_;
        int fi = 0;
        auto take_flags = [&](double upto) {
            while (fi < nf && flags[fi] <= upto) {
                flag_ = true;
                fi++;
            }
        };
        struct Action {
            double t;
            int what;
        };
        Action actions[2 * kMaxEdges + 4 + 16];
        int na = 0;
        for (int i = 0; i < n_carry_ltch_; i++) actions[na++] = {carry_ltch_[i], kLtch};
        n_carry_ltch_ = 0;
        for (int i = 0; i < n_edges; i++) {
            const double tl = edges[i] + 0.16e-6;
            if (tl >= kTs) carry_ltch_[n_carry_ltch_++] = tl - kTs;
            else actions[na++] = {tl, kLtch};
        }
        static constexpr struct {
            int slot;
            double frac;
            int what;
        } kSlots[16] = {
            {0, 0.58, kWb0},     {1, 0.67, kClr46},   {2, 0.08, kClk46},   {2, 0.09, kDecb},
            {2, 0.60, kBread},   {3, 0.60, kAread},   {4, 0.58, kWb4},     {5, 0.00, kIncbEnd},
            {5, 0.01, kBaseZd1}, {5, 0.02, kClr18},   {5, 0.57, kInwrite}, {5, 0.67, kClr46},
            {6, 0.01, kBaseZd0}, {6, 0.08, kClk46},   {6, 0.60, kBread},   {7, 0.60, kAread},
        };
        for (auto& s : kSlots) actions[na++] = {s.slot * T + s.frac * T, s.what};
        // Stable sort by time (as the Python's sorted()), by insertion: std::stable_sort asks for a temporary
        // buffer on every call under libstdc++, and this runs on the audio thread.
        for (int i = 1; i < na; i++) {
            const Action a = actions[i];
            int j = i;
            for (; j > 0 && actions[j - 1].t > a.t; j--) actions[j] = actions[j - 1];
            actions[j] = a;
        }
        bool incb_pending = false;
        for (int k = 0; k < na; k++) {
            const double t = actions[k].t;
            take_flags(t);
            switch (actions[k].what) {
                case kLtch:
                    latch_a2_ = latch_a1_, latch_b2_ = latch_b1_;
                    ltch[n_ltch++] = {t, latch_a2_, latch_b2_};
                    break;
                case kClk46:
                    q46_ = flag_;
                    flag_ = false;
                    break;
                case kClr46: q46_ = false; break;
                case kDecb:
                    if (q46_ && ic18b_) decb();
                    break;
                case kBread:
                    if (q46_) {
                        stats_.events++;
                        latch_b1_ = mem_[addr_ring(false)];
                        ic18b_ = true;
                        ltchb_edge();
                        refs[n_refs++] = {t + 0.1 * T, ref_target_};
                    }
                    break;
                case kAread:
                    if (q46_) latch_a1_ = mem_[addr_a()];
                    break;
                case kWb0:
                case kWb4: {
                    const bool st = actions[k].what == kWb4;
                    if (q46_) mem_[addr_ring(st)] = latch_a1_;
                    if (st) incb_pending = !ic18b_;   // INCB low for the whole of slot 4
                    break;
                }
                case kIncbEnd:
                    if (incb_pending) {
                        incb();   // the 74C193 counts on UP's rising edge (slot 4 end)
                        incb_pending = false;
                    }
                    break;
                case kBaseZd1:
                    if (ln_.zd) base_step();
                    break;
                case kBaseZd0:
                    if (!ln_.zd) base_step();
                    break;
                case kClr18: ic18b_ = false; break;
                case kInwrite: mem_[base_] = adc_word; break;
            }
        }
        take_flags(kTs);
        n_carry_flags_ = 0;
        for (; fi < nf; fi++) carry_flags_[n_carry_flags_++] = flags[fi] - kTs;
        n_++;
        if (afst_hold_) afst_hold_--;
    }

    int pointer() const { return p_; }
    int chp() const { return chp_; }
    double ref_target() const { return ref_target_; }
    const Stats& stats() const { return stats_; }
    const Lines& lines() const { return ln_; }

private:
    enum { kLtch, kWb0, kClr46, kClk46, kDecb, kBread, kAread, kWb4, kIncbEnd, kBaseZd1, kClr18, kInwrite, kBaseZd0 };

    int sum(bool st) const {
        int p = p_;
        if (st && ln_.b) p |= 0x100;
        return (((m_ << 10) | (base_ & 0x3FF)) + p) & 0xFFF;
    }
    int addr_a() const {
        const int s = sum(false);
        return s >= 0xC00 ? s - 0xC00 : s;   // IC26 / IC29 fold: both top bits cleared
    }
    int addr_ring(bool st) const {
        const int s = sum(st);
        int a = 0xC00 | (s & 0xFF);
        if ((s & 0x100) && !ln_.a) a |= 0x100;
        if ((s & 0x200) && ln_.b) a |= 0x200;
        return a;
    }

    double ref_code_volts() const {
        const int n = ramp_;
        const int xc = ((n >> 9) & 1) ^ ln_.ty;
        double g = 0.0, g_all = 0.0;
        for (int i = 0; i < 6; i++) {
            if (two_output_ && i == 5) continue;
            const int bit = (n >> (8 - i)) & 1;
            g_all += 1.0 / kRefR[i];
            if (bit ^ xc) g += 1.0 / kRefR[i];
        }
        return -10.0 * g / g_all;   // REFA target (volts); REFB = -10 - REFA
    }
    void ltchb_edge() {
        if (ramp_run_) {
            ramp_ += 1;
            if (ramp_ >= 1024) {   // Q10 falls: IC45 set, IC47 reset and held
                ramp_ = 0;
                ramp_run_ = false;
            }
            ref_target_ = ref_code_volts();
        }
    }
    void rmp() {
        stats_.wraps++;
        if (!ramp_run_) stats_.runs++;
        ramp_run_ = true;   // IC45 cleared (a run in progress continues)
    }
    void decb() {
        if (ln_.dly) {
            // DLY only holds the three 74C193s cleared (T16). Their borrow outputs depend on the count and DOWN
            // alone, so a DECB still toggles CHP (IC32 borrow) and trips the through-zero detector (IC20 / IC19:
            // RMP); the count stays 0. In DELAY ONLY FIN = FREF, so this only happens around the switch-over.
            chp_ ^= 1;
            rmp();
            return;
        }
        stats_.dec++;
        if ((p_ & 0xF) == 0) chp_ ^= 1;   // IC45 FF1 toggles on the IC32 borrow
        if (p_ == 0) {
            p_ = 0x3FF;
            rmp();
        } else {
            p_ -= 1;
        }
        if (afst_hold_) p_ = (p_ & 0xFF) | 0x100;   // IC34 in load: the borrow out of bits 7:0 is lost
    }
    void incb() {
        if (ln_.dly) return;
        stats_.inc++;
        if ((p_ & 0xF) == 0xF) chp_ = 0;   // cleared by the IC32 carry
        if (p_ == 0x3FF) {
            p_ = 0;
            rmp();
        } else {
            p_ += 1;
        }
        if (afst_hold_) p_ = (p_ & 0xFF) | 0x100;   // IC34 in load: the carry out of bits 7:0 is lost
    }
    void base_step() {
        const int old = base_;
        if (old == 0) {
            base_ = 0xBFF;                   // LD: IC40 loads 0xB, IC38 / 39 roll to 0xFF
            m_ = 2 * (1 - ln_.d) + ln_.c;    // mod-3 preset from D, C
            return;
        }
        base_ = old - 1;
        if ((old & 0x3FF) == 0) {            // crossing a 1K boundary clocks the mod-3 counter
            static constexpr int next[4] = {2, 0, 1, 1};   // {0: 2, 2: 1, 1: 0, 3: 1}
            m_ = next[m_ & 3];
        }
    }

    int mem_[4096] = {};
    int base_ = 0xBFF, m_ = 2, p_ = 0;
    int afst_hold_ = 0;   // sample periods IC34 stays in load (AFST low)
    Lines ln_;
    bool flag_ = false, q46_ = false, ic18b_ = false;
    int latch_a1_ = 512, latch_b1_ = 512, latch_a2_ = 512, latch_b2_ = 512;
    bool ramp_run_ = false;
    int ramp_ = 0, chp_ = 0;
    bool two_output_ = false;
    double sync_delay_ = 0.3e-6, ref_target_ = 0;
    long n_ = 0;
    Stats stats_;
    double carry_flags_[2 * kMaxEdges + 4] = {};
    double carry_ltch_[kMaxEdges] = {};
    int n_carry_flags_ = 0, n_carry_ltch_ = 0;
};

}  // namespace h910
