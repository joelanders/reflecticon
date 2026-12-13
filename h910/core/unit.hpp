// Eventide H910 Harmonizer: the whole unit, streamed at kOs x fs one sub-sample at a time, so that the
// feedback loop closes sub-sample by sub-sample.
//
// A C++ port of the H910 research project's eventide-h910/emu/unit.py, statement for statement:
//   input (volts at the balanced input) -> HA920 input path (ha920.hpp) -> S/H and single-slope ADC -> HD910
//   slot logic (hd910.hpp) -> two multiplying DACs crossfaded by REFA / REFB -> summing amp and output filter
//   -> 303A expander -> OUT 1; IC4 (-1) -> OUT 2, the feedback node -> F.B. LEVEL / FEEDBACK -> IC0 summer.
//
// The front panel to the board lines (board_lines): the DELAY / PITCH CONTROL SELECT banks' contacts are
// illegible on the scan (T20, T21), so the mapping is INFERRED from what the board does with each line
// (core/SOURCE.md):
//   DELAY ONLY   DLY = 1 (pointer held at 0), FIN = FREF. 7.5 / 15 select output B and its ring: 7.5 -> 256
//                words, 15 -> 512, both -> 768; neither -> output A. 30 / 60 set output A's offset: 1024, 2048,
//                both 3072, neither 0. Every combination is then n x 256 samples (7.64 ms steps, 114.6 ms).
//   pitch modes  DLY = 0, FIN = the VCO at ratio x FREF. Output B at rest, ring 512: the one setting where the
//                splice is not heard. Extra delay: one of 30 / 60 -> 1024 samples, both -> 2048 ("30 + 30").
// Pitch control: MAN (MANUAL knob), A-F (the anti-feedback servo), KYBD (no keyboard connected: FIN = FREF,
// as the unit's missing-keyboard logic does), CV (the rear C.V. input).
//
// reset() allocates (the filter designs): not on the audio thread. set() and process() allocate nothing.
#pragma once
#include "ha920.hpp"
#include "hd910.hpp"
#include <algorithm>
#include <cmath>

namespace h910 {

constexpr int kOs = 4;   // analog sub-samples per sample period

enum Control { MAN, AF, KYBD, CV, NumControls };

// The front panel (and the rear C.V. input, and the HA920's F.B. PHASE slide switch), as the engine takes it.
struct Settings {
    bool delay_only = true;
    bool b75 = false, b15 = false, b30 = false, b60 = false;   // ADD'L DELAY buttons
    int control = MAN;                                        // PITCH CONTROL SELECT
    double manual = 0.5;   // MANUAL 0 (CCW) .. 1 (CW); 0.5 = ratio 1
    double af = 0.0;       // ANTI-FEEDBACK 0 .. 1
    double cv = 0.0;       // C.V. REMOTE, volts
    double level = 1.0;    // INPUT LEVEL (10K LOG), 1 = fully CW
    double feedback = 0;   // FEEDBACK (10K LIN)
    bool fb_invert = true; // F.B. PHASE as drawn (wiper into IC0's inverting input)
};

inline Lines board_lines(const Settings& s) {
    Lines l;
    if (s.delay_only) {
        l.dly = true;
        if (s.b75 || s.b15) l.ty = 0, l.a = (s.b75 && !s.b15) ? 1 : 0, l.b = (s.b75 && s.b15) ? 1 : 0;
        else l.ty = 1, l.a = 0, l.b = 0;
        if (s.b30 && s.b60) l.d = 0, l.c = 0, l.zd = 0;
        else if (s.b30) l.d = 1, l.c = 0, l.zd = 1;
        else if (s.b60) l.d = 1, l.c = 1, l.zd = 1;
        else l.d = 0, l.c = 0, l.zd = 1;
        return l;
    }
    l.dly = false, l.ty = 0, l.a = 0, l.b = 0, l.zd = 1;
    const int n = int(s.b30) + int(s.b60);
    l.d = n == 0 ? 0 : 1;
    l.c = n == 2 ? 1 : 0;
    return l;
}

// Delays as the board sets them, in samples (owner's manual: 7.5 / 15 / 30 / 60 ms legends; the board's
// steps are 256 samples = 7.64 ms). DELAY ONLY: output A or B, whichever the setting listens to. Pitch modes:
// the resting delay (output B, 512 samples) plus the ADD'L DELAY; the pointer then sweeps 0 .. 1023 more.
inline int delay_samples(const Settings& s) {
    if (s.delay_only) return 256 * (int(s.b75) + 2 * int(s.b15) + 4 * int(s.b30) + 8 * int(s.b60));
    return 512 + 1024 * (int(s.b30) + int(s.b60));
}

class Unit {
public:
    struct Levels {
        double comp_out = 0, hold = 0, out1 = 0;
        long adc_clip = 0;
        double refa_min = 0, refa_max = -10;
    };

    // Allocates (the filter designs): not on the audio thread.
    void reset(const Settings& s, const an::Calibration& cal, int os = kOs) {
        using namespace an;
        os_ = os;
        fs_ = kFs * os;
        dt_ = kTs / os;
        cal_ = cal;
        s_ = s;
        lines_ = board_lines(s);
        board_.reset(lines_);
        phase_ = 0.0;
        leg_.design({leg_section()}, fs_, kLegGain);
        compressor_.design(true, fs_, cal.tau, cal.ref_c);
        in_lpf_.design(input_lpf_sections(cal.hf_trim), fs_, kDiv);
        out_lpf_.design(output_sections(), fs_);
        expander_.design(false, fs_, cal.tau, cal.ref_e);
        ic4_.design({ic4_section()}, fs_, -1.0);
        trk_a_.reset(512.0);
        trk_b_.reset(512.0);
        refa_ = board_.ref_target();
        nref_ = rref_ = 0;
        ref_target_ = refa_;
        a_ref_ = std::exp(-dt_ / kRefTau);
        out2_ = 0.0;
        t_ = 0.0;
        j_ = 0;
        af_vint_ = v9_for(cal.manual, 1.0);
        af_vp_ = kAfVr;
        af_a_ = std::exp(-kTs / kAfTauAvg);
        vco_ratio_ = 1.0;
        hr_cycles_ = 0.0;
        hr_periods_ = 0;
        readout_ = 1.0;
        derive();
        if (s_.control == AF && !s_.delay_only) board_.afst();
        reset_levels();
    }

    // New front-panel settings (audio thread; no allocation). A board change takes effect at the next period.
    void set(const Settings& s) {
        const Settings was = s_;
        s_ = s;
        const Lines l = board_lines(s_);
        if (l != lines_) {
            lines_ = l;
            board_.set_lines(l);
        }
        derive();
        const bool af_now = s_.control == AF && !s_.delay_only, af_was = was.control == AF && !was.delay_only;
        if (af_now && !af_was) board_.afst();            // AFST: selecting A-F loads pointer bits 9:8 with 01 (held ~7 ms)
        else if (af_was && !af_now) board_.afst_end();   // deselecting it lifts AFST again
    }
    const Settings& settings() const { return s_; }

    // One analog sub-sample: x = volts at the input terminals; out1 = OUT 1, out2 = OUT 2 (volts).
    void process(double x, double& out1, double& out2) {
        double v = clip(g_level_ * leg_(x) + g_fb_ * out2_);   // IC1a, INPUT LEVEL, IC0 summer
        v = clip(compressor_(v));
        lv_.comp_out = std::max(lv_.comp_out, std::fabs(v));
        v = in_lpf_(v);                                         // divider and Sallen-Keys
        if (j_ == 0) {
            lv_.hold = std::max(lv_.hold, std::fabs(v));
            period(v);
        }
        const double t0 = t_ + j_ * dt_, t1 = t0 + dt_;
        const double ma = trk_a_.mean(t0, t1), mb = trk_b_.mean(t0, t1);
        while (rref_ < nref_ && ref_ev_[rref_ % kRefCap].t < t1) ref_target_ = ref_ev_[rref_++ % kRefCap].v;
        refa_ = ref_target_ + (refa_ - ref_target_) * a_ref_;
        const double refb = -10.0 - refa_;
        lv_.refa_min = std::min(lv_.refa_min, refa_);
        lv_.refa_max = std::max(lv_.refa_max, refa_);
        const double va = an::dac_volts(ma, refa_), vb = an::dac_volts(mb, refb);
        double y = vb + cal_.out_sign * va;
        y = clip(out_lpf_(y));
        y = clip(expander_(y));
        lv_.out1 = std::max(lv_.out1, std::fabs(y));
        out2_ = clip(ic4_(y));
        out1 = y, out2 = out2_;
        if (++j_ == os_) {
            j_ = 0;
            t_ += kTs;
        }
    }

    double readout() const { return readout_; }       // the PITCH RATIO readout (HR930), updated every 1000 periods
    double vco_ratio() const { return vco_ratio_; }   // FPLL / FREF this period
    const HD910& board() const { return board_; }
    const an::Calibration& calibration() const { return cal_; }
    const Levels& levels() const { return lv_; }
    void reset_levels() {
        lv_ = Levels{};
        clips_seen_ = 0;
    }
    long take_clips() {   // ADC words at either end since the last call
        const long c = lv_.adc_clip - clips_seen_;
        clips_seen_ = lv_.adc_clip;
        return c;
    }
    double gain_feedback() const { return g_fb_; }

private:
    static double clip(double v) { return v > an::kVrail ? an::kVrail : v < -an::kVrail ? -an::kVrail : v; }

    // A piecewise-constant value with change times appended in order; its mean over [t0, t1).
    struct StepTrack {
        static constexpr int kCap = 64;
        double v = 512;
        double et[kCap] = {}, ev[kCap] = {};
        long w = 0, r = 0;
        void reset(double v0) { v = v0, w = r = 0; }
        void add(double t, double x) {
            if (w - r >= kCap) r++;   // cannot happen: each period's events are used up within it
            et[w % kCap] = t, ev[w % kCap] = x;
            w++;
        }
        double mean(double t0, double t1) {
            double acc = 0.0, t = t0, vv = v;
            while (r < w && et[r % kCap] < t1) {
                const double te = et[r % kCap], ve = ev[r % kCap];
                if (te > t) {
                    acc += vv * (te - t);
                    t = te;
                }
                vv = ve;
                r++;
            }
            acc += vv * (t1 - t);
            v = vv;
            return acc / (t1 - t0);
        }
    };

    void derive() {
        using namespace an;
        g_level_ = level_gain(s_.level);
        g_fb_ = s_.feedback > 0 ? feedback_gain(s_.feedback, cal_.r_fb, s_.fb_invert) : 0.0;
        r_man_ = manual_ratio(cal_.manual, s_.manual);
        r_cv_ = cv_ratio(cal_.manual, s_.cv);
        kappa_ = af_kappa(s_.af);
    }

    // FPLL / FREF from the selected control (the VCO runs in DELAY ONLY too; FIN then takes FREF).
    double vco() const {
        switch (s_.control) {
            case MAN: return r_man_;
            case CV: return r_cv_;
            case AF: return an::vco_freq(cal_.manual, af_vint_) / kFs;
            default: return 1.0;   // KYBD with no keyboard: FIN = FREF (the missing-keyboard logic)
        }
    }

    // One sample period of the A.F. servo, FPLL = r_vco FREF, with the board's CHP. CHP's sense at IC9a is not
    // legible: taken as the one that holds the loop at unity (the other locks off unity with the pointer running).
    void af_step(double r_vco) {
        using namespace an;
        const double v_a = kAfVr;
        af_vp_ = 12.0 * kAfT * r_vco * kFs + (af_vp_ - 12.0 * kAfT * r_vco * kFs) * af_a_;
        const double v_pol = board_.chp() ? af_vint_ : (2 * v_a - af_vint_);
        const double v_w = v_a + kappa_ * (v_pol - v_a);
        const double i = (af_vp_ - v_a) / 10e3 + (v_w - v_a) / 6.8e3;
        const double v = af_vint_ - i * kTs / 0.1e-6;
        af_vint_ = v > kAfVmax ? kAfVmax : v < 0.0 ? 0.0 : v;
    }

    void fin_edges(double r, double* edges, int& n) {
        n = 0;
        const double ph = phase_;
        double k = std::floor(ph) + 1;
        while (k <= ph + r && n < HD910::kMaxEdges) {
            edges[n++] = (k - ph) / r * kTs;
            k += 1;
        }
        phase_ = r > 0 ? std::fmod(ph + r, 1.0) : ph;
    }

    void period(double v_hold) {
        const int word = adc_word(v_hold, an::kLsbV);
        if (word == 0 || word == kAdcMax) lv_.adc_clip++;
        const double r_vco = vco();
        vco_ratio_ = r_vco;
        double edges[HD910::kMaxEdges];
        int ne = 0;
        if (s_.delay_only || s_.control == KYBD) edges[0] = 0.0, ne = 1;
        else fin_edges(r_vco, edges, ne);
        HD910::Ltch ltch[2 * HD910::kMaxEdges];
        HD910::Ref refs[8];
        int nl = 0, nr = 0;
        board_.run_period(word, edges, ne, ltch, nl, refs, nr);
        for (int i = 0; i < nl; i++) {
            trk_a_.add(t_ + ltch[i].t, double(ltch[i].a2));
            trk_b_.add(t_ + ltch[i].t, double(ltch[i].b2));
        }
        for (int i = 0; i < nr; i++) {
            if (nref_ - rref_ >= kRefCap) rref_++;
            ref_ev_[nref_ % kRefCap] = {t_ + refs[i].t, refs[i].v};
            nref_++;
        }
        af_step(r_vco);
        hr_cycles_ += r_vco;
        if (++hr_periods_ == 1000) {   // HR930: FPLL / 10 counted over 1000 FREF periods
            readout_ = std::floor(hr_cycles_ / 10.0 + 1e-9) / 100.0;
            hr_cycles_ = 0.0;
            hr_periods_ = 0;
        }
    }

    int os_ = kOs;
    double fs_ = kFs * kOs, dt_ = kTs / kOs;
    an::Calibration cal_;
    Settings s_;
    Lines lines_;
    HD910 board_;
    double phase_ = 0;
    an::Chain leg_, in_lpf_, out_lpf_, ic4_;
    an::DbxCard compressor_, expander_;
    StepTrack trk_a_, trk_b_;
    static constexpr int kRefCap = 16;
    struct RefEv {
        double t, v;
    };
    RefEv ref_ev_[kRefCap] = {};
    long nref_ = 0, rref_ = 0;
    double refa_ = 0, ref_target_ = 0, a_ref_ = 0;
    double out2_ = 0, t_ = 0;
    int j_ = 0;
    double g_level_ = -1, g_fb_ = 0, r_man_ = 1, r_cv_ = 1, kappa_ = 0;
    double af_vint_ = 0, af_vp_ = 0, af_a_ = 0;
    double vco_ratio_ = 1, hr_cycles_ = 0, readout_ = 1;
    int hr_periods_ = 0;
    Levels lv_;
    long clips_seen_ = 0;
};

}  // namespace h910
