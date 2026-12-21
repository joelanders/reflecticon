// tc2290::Engine: the TC 2290 (unit.hpp) running live, as a plugin needs it: a rate bridge from the
// host's rate to the unit's 128 kHz, a key driver that types the host's settings on the unit's own
// panel keys, reading back what the firmware holds, and the panel published for any thread.
//
// The settings live in the firmware, so a change is typed (the RMX16 engine's pattern): set_target()
// posts the newest wanted settings from the control thread (a Mailbox); the driver on the audio thread
// compares them with what the firmware's RAM says it holds and types one panel section at a time,
// reading back after each. A different preset asked for with nothing else changed is recalled on its
// keys (PRESET n n ENTER) and its settings are offered to the host (Panel::adopt) rather than typed
// over. Before audio starts, run_until_idle() types on the calling thread instead. A key from the
// hardware panel stops the driver until the keys are quiet; then what the panel set is offered to the
// host.
//
// Where the firmware keeps each setting (version 28.12) was found by changing it on the keys and
// comparing the RAM before and after, and from its preset-recall routine at E40A (core/SOURCE.md).
// The battery RAM (all of the 8 KB HM6264: presets, the unit's own settings) is the machine state.
#pragma once
#include "unit.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/panel.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include "../../shared/core/seqlock.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace tc2290 {

// Panel key ids: 100 + 10 * row + column of the key matrix (KEYROW0-5 x PB0-7), as the front panel
// drawing (schematics p38) numbers them; 142 (LEARN) is wired to its own line (P20), not the matrix.
// Names from the owner's manual, chapter 5.
enum Key : int {
    KDelayOn = 101,                                                          // INPUT
    KFbUp = 111, KFbDown = 104, KFbInv = 154, KFbSelect = 124,               // FEEDBACK
    KOutUp = 114, KOutDown = 134, KDlyInv = 144, KOutSelect = 130,           // OUTPUT VOLUMES
    KSpeedUp = 110, KDepthUp = 100, KSpeedDown = 120, KDepthDown = 150,      // MODULATION
    KWave = 140, KModSelect = 135,
    KPanMod = 105, KPanRoute = 145,                                          // PAN: MOD, DELAY-DIRECT
    KDynMod = 115, KReverse = 155,                                           // DYN: MOD, REVERSE
    KDelayUp = 125, KDelayDown = 153, KDelayMod = 143, KSample = 152, KLearn = 142,   // DELAY
    KPreset = 147, KStore = 157,                                             // PRESET
    KKeyA = 116, KKeyB = 106, KMidiChannel = 156, KMidiEnable = 146,         // ASSIGN, MIDI
    KExtChange = 136, KSpecial = 126,                                        // EXT. EFFECTS, SPEC
    KEnter = 137, KPoint = 132                                               // the keyboard
};
inline int digit_key(int d) {
    static const int k[10] = {133, 123, 122, 127, 103, 102, 107, 113, 112, 117};
    return k[((d % 10) + 10) % 10];
}

// The modulation section's three parameter sets, in its SELECT order.
enum ModSet : int { SetDelay = 0, SetPan = 1, SetDyn = 2 };

// The settings typed as parameters: one preset's worth (the threshold specials, the external effects
// and the global specials stay as the preset and the panel left them).
struct Target {
    int preset = 80;         // 0-99
    int delay10 = 10230;     // tenths of a millisecond: 0.1 ms steps below 100 ms, whole ms above
    int feedback = 0;        // 0-99 %
    int hicut = 0;           // the firmware's order: 0 = 33 kHz (off), 1 = 8, 2 = 4, 3 = 2 kHz
    int locut = 0;           // 0 = 0 (off), 1 = 0.1, 2 = 0.2, 3 = 0.4 kHz
    bool fb_inv = false;
    int dly_vol = 99, dir_vol = 99, total = 85, pan = 99;   // OUTPUT VOLUMES: DELAY, DIRECT, DELAY+DIRECT, PAN
    bool dly_inv = false;
    int pan_route = 0;       // PAN DELAY-DIRECT: 0 neither lit, 1 DELAY, 2 DIRECT, 3 both
    int speed[3] = {40, 50, 200};   // per set, hundredths of a hertz (10-1000)
    int depth[3] = {35, 99, 35};    // per set, 0-99 %
    int wave[3] = {0, 0, 3};        // per set: 0 SINE, 1 RAND, 2 ENV, 3 TRIG
    bool dly_mod = false, pan_mod = false, dyn_mod = false, reverse = false;
    bool on = true;          // DELAY ON

    bool fields_equal(const Target& o) const {
        for (int s = 0; s < 3; s++)
            if (speed[s] != o.speed[s] || depth[s] != o.depth[s] || wave[s] != o.wave[s]) return false;
        return delay10 == o.delay10 && feedback == o.feedback && hicut == o.hicut && locut == o.locut &&
               fb_inv == o.fb_inv && dly_vol == o.dly_vol && dir_vol == o.dir_vol && total == o.total &&
               pan == o.pan && dly_inv == o.dly_inv && pan_route == o.pan_route && dly_mod == o.dly_mod &&
               pan_mod == o.pan_mod && dyn_mod == o.dyn_mod && reverse == o.reverse && on == o.on;
    }
    bool operator==(const Target& o) const { return preset == o.preset && fields_equal(o); }
    bool operator!=(const Target& o) const { return !(*this == o); }
    // a delay the unit can hold: whole ms from 100 ms, 0.1 ms below; 0-1023 ms
    static int legal_delay10(double ms) {
        ms = std::clamp(ms, 0.0, 1023.0);
        return ms >= 99.95 ? int(std::lround(ms)) * 10 : int(std::lround(ms * 10.0));
    }
    // speeds as the display holds them: 0.10-0.99 Hz in hundredths, 1.0-9.9 in tenths, 10
    static int legal_speed(double hz) {
        hz = std::clamp(hz, 0.1, 10.0);
        if (hz < 0.995) return std::clamp(int(std::lround(hz * 100.0)), 10, 99);
        if (hz < 9.95) return int(std::lround(hz * 10.0)) * 10;
        return 1000;
    }
};

// The panel as the machine's thread last saw it.
struct Panel {
    bool valid = false, stopped = false, busy = false;
    uint8_t bcd[8] = {};     // the 4511 byte per scan phase (two digits)
    uint8_t led[8] = {};     // the LED column byte per scan phase (1 = lit)
    int driver_key = 0;      // the key the driver holds now, or 0
    Target cur;              // what the firmware holds (read from its RAM)
    bool have_cur = false;
    Target adopt;            // settings for the host to take (a recall, or the panel)
    uint32_t adopt_serial = 0;
    uint8_t fbk_code = 0xFF; // the feedback VCA's code as the firmware last set it (the tail)
    float meter_db = -200;   // the input after INPUT GAIN, peak since the last publish (dB of full scale)
};

class Engine {
public:
    static constexpr int kBattery = kRamSize;

    // Not concurrent with process(). battery: a saved RAM image, or nullptr for a cleared one (the
    // firmware then writes its factory presets and shows error 13 until the first key).
    bool boot(const uint8_t* rom, size_t n, const uint8_t* battery = nullptr, size_t battery_len = 0) {
        if (!u_.load(rom, n)) return false;
        if (battery && battery_len == size_t(kBattery)) std::memcpy(u_.bus.sram.data(), battery, kBattery);
        else std::fill(u_.bus.sram.begin(), u_.bus.sram.end(), uint8_t(0));
        u_.power();
        t_ = 0;
        stopped_ = false;
        for (long i = 0; i < long(2.8 * kRate); i++)
            if (!step(0)) return false;
        if (u_.led(47)) {   // ERR: a cleared RAM's "factory presets restored"; any key goes on
            press_now(digit_key(0));
            for (long i = 0; i < long(0.6 * kRate); i++)
                if (!step(0)) return false;
        }
        Target got;
        have_cur_ = read_settings(got);
        cur_ = got;
        snapshot_battery();
        publish();
        return !stopped_;
    }

    void prepare(int host_rate, int max_block) { bridge_.setup(host_rate, max_block, kRate, 1, 0.0, 1); }
    long latency() const { return bridge_.latency(); }

    void set_target(const Target& t) { mailbox_.post(t); }
    // the level into the unit (its INPUT GAIN), as a gain on the plugin's full scale
    void set_input_gain(float g) { gain_.store(g, std::memory_order_relaxed); }

    // A raw panel key (Key ids), from one control thread at a time.
    void panel_key(int id, bool down) { keyq_.push(id, down); }

    // Not concurrent with process(): types the newest target on this thread (silent input, output
    // dropped) until the driver is idle, at most max_seconds of machine time.
    void run_until_idle(double max_seconds = 20.0) {
        if (mailbox_.take(next_)) have_next_ = true;
        const long n = long(max_seconds * kRate);
        for (long i = 0; i < n; i++) {
            if (!step(0)) break;
            if ((i & 255) == 0 && idle()) break;
        }
        snapshot_battery();
        publish();
    }

    Panel panel() const { return pub_.read(); }
    std::string battery() const {
        std::string out(size_t(kBattery), '\0');
        bat_.read_bytes(out.data());
        return out;
    }

    // ---- audio thread ----
    void process(const float* in, float* out_l, float* out_r, int n) {
        if (!bridge_.ready()) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        if (mailbox_.take(next_)) have_next_ = true;
        u_.input_gain = gain_.load(std::memory_order_relaxed);
        const float* ins[1] = {in};
        bridge_.process(ins, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                float a = x[0][i];
                if (!std::isfinite(a)) a = 0.0f;
                peak_ = std::max(peak_, float(std::fabs(a) * u_.input_gain));
                double ol = 0, orr = 0;
                if (!step(a, &ol, &orr)) {
                    l[i] = r[i] = 0.0f;
                    continue;
                }
                l[i] = float(ol);
                r[i] = float(orr);
            }
        });
        publish();
    }

private:
    // ---- one 128 kHz sample on whichever thread owns the machine ----
    bool step(float in, double* l = nullptr, double* r = nullptr) {
        if (stopped_) return false;
        if ((t_ & 127) == 0) {
            panel_tick();
            drive();
        }
        double a, b;
        if (!u_.step(double(in), a, b)) {
            stopped_ = true;
            return false;
        }
        if (l) *l = a, *r = b;
        t_++;
        return true;
    }

    void apply_key(int id, bool down) {
        if (id == KLearn) {
            u_.bus.learn_key = down;
            return;
        }
        const int rc = id - 100, row = rc / 10, col = rc % 10;
        if (rc < 0 || row > 5 || col > 7) return;
        if (down) u_.bus.keys[row] |= uint8_t(1 << col);
        else u_.bus.keys[row] &= uint8_t(~(1 << col));
    }
    void press_now(int id) {   // boot only: a 100 ms press
        apply_key(id, true);
        for (long i = 0; i < long(0.1 * kRate); i++) step(0);
        apply_key(id, false);
    }

    // ---- reading the firmware's RAM (28.12) ----
    uint8_t ram(uint16_t a) const { return u_.bus.sram[size_t(a - 0x4000)]; }
    bool read_settings(Target& o) const {
        o.preset = ram(0x5555);   // the preset last recalled or stored, binary
        if (o.preset > 99) return false;
        // the live settings block (the preset's layout from $4060): delay ms, bit 15 = tenths
        const int dh = ram(0x4060), dl = ram(0x4061);
        const int dv = (dh & 0x7F) << 8 | dl;
        o.delay10 = (dh & 0x80) ? dv : dv * 10;
        o.feedback = ram(0x4062);
        o.dly_vol = ram(0x4063);
        o.dir_vol = ram(0x4064);
        o.total = ram(0x4065);
        o.pan = ram(0x4066);
        for (int s = 0; s < 3; s++) {
            o.speed[s] = ram(uint16_t(0x4067 + 2 * s)) << 8 | ram(uint16_t(0x4068 + 2 * s));
            o.depth[s] = ram(uint16_t(0x406D + s));
            o.wave[s] = ram(uint16_t(0x558A + s)) & 3;
        }
        // the working copies the recall routine unpacks the preset's flag bytes into
        o.hicut = ram(0x5581) & 3;
        o.locut = ram(0x5582) & 3;
        o.pan_route = ram(0x5585) & 3;
        o.dly_mod = ram(0x558E) != 0;
        o.pan_mod = ram(0x558F) != 0;
        o.dyn_mod = ram(0x5590) != 0;
        o.dly_inv = ram(0x5591) != 0;
        o.fb_inv = ram(0x5592) != 0;
        o.on = ram(0x5593) != 0;
        o.reverse = ram(0x5594) != 0;
        return o.delay10 <= 10230 && o.feedback <= 99;
    }
    int fb_select() const { return ram(0x5583) & 3; }    // 0 LEVEL, 1 HIGH, 2 LOW
    int out_select() const { return ram(0x5584) & 3; }   // 0 DELAY, 1 DIRECT, 2 DELAY+DIRECT, 3 PAN
    int mod_select() const { return ram(0x558D) & 3; }   // 0 DELAY, 1 PAN, 2 DYN (bit 7: a display flag)

    // ---- the key driver ----
    // The firmware scans one key row per 400 Hz timer tick, 7 phases: a key is seen every 17.5 ms.
    // A 50 ms gap (under three scans) lost the next key at a third of the phases tried; 70 ms never.
    // Held 4 scans and released 5, with margin. After a recall the firmware rewrites every setting
    // and the latches: 500 ms, as the RMX16's driver allows a program load. Readback 150 ms after the
    // last key (the firmware writes the RAM within one main-loop pass of ENTER).
    enum : int { kHold = kRate * 70 / 1000, kGap = kRate * 90 / 1000, kLoad = kRate * 500 / 1000,
                 kSettle = kRate * 150 / 1000, kOfferWait = kRate * 3 / 2 };
    struct Press {
        int id;
        bool load;   // a preset recall: wait kLoad after it
    };
    void add(int id, bool load = false) {
        if (nkeys_ < kMaxKeys) keys_[nkeys_++] = {id, load};
    }
    void add_number(int up_key, int v, int decimals) {   // the section's up key, the digits, ENTER
        add(up_key);
        char b[12];
        if (decimals == 0) std::snprintf(b, sizeof b, "%d", v);
        else if (decimals == 1) std::snprintf(b, sizeof b, "%d.%d", v / 10, v % 10);
        else std::snprintf(b, sizeof b, ".%02d", v);
        for (const char* s = b; *s; s++) add(*s == '.' ? int(KPoint) : digit_key(*s - '0'));
        add(KEnter);
    }
    void add_cycle(int key, int from, int to, int n) {   // a key that steps a list of n forward
        for (int k = ((to - from) % n + n) % n; k > 0; k--) add(key);
    }

    // One section of the panel typed per pass; the next pass reads back first, so a section's select
    // state (which of its values the up/down keys change) is always the firmware's own.
    enum Section : int {
        SNone, SRecall, SDelay, SFeedback, SHiCut, SLoCut, SFbInv, SDlyVol, SDirVol, STotal, SPan, SDlyInv,
        SPanRoute, SSpeed0, SSpeed1, SSpeed2, SDepth0, SDepth1, SDepth2, SWave0, SWave1, SWave2,
        SDlyMod, SPanMod, SDynMod, SReverse, SOn
    };
    static Section first_difference(const Target& c, const Target& T) {
        if (c.preset != T.preset) return SRecall;
        if (c.delay10 != T.delay10) return SDelay;
        if (c.feedback != T.feedback) return SFeedback;
        if (c.hicut != T.hicut) return SHiCut;
        if (c.locut != T.locut) return SLoCut;
        if (c.fb_inv != T.fb_inv) return SFbInv;
        if (c.dly_vol != T.dly_vol) return SDlyVol;
        if (c.dir_vol != T.dir_vol) return SDirVol;
        if (c.total != T.total) return STotal;
        if (c.pan != T.pan) return SPan;
        if (c.dly_inv != T.dly_inv) return SDlyInv;
        if (c.pan_route != T.pan_route) return SPanRoute;
        for (int s = 0; s < 3; s++) {
            if (c.speed[s] != T.speed[s]) return Section(SSpeed0 + s);
            if (c.depth[s] != T.depth[s]) return Section(SDepth0 + s);
            if (c.wave[s] != T.wave[s]) return Section(SWave0 + s);
        }
        if (c.dly_mod != T.dly_mod) return SDlyMod;
        if (c.pan_mod != T.pan_mod) return SPanMod;
        if (c.dyn_mod != T.dyn_mod) return SDynMod;
        if (c.reverse != T.reverse) return SReverse;
        if (c.on != T.on) return SOn;
        return SNone;
    }

    // Plan the keys from what the firmware holds (cur_) to T, for the first section that differs.
    void plan(const Target& T) {
        nkeys_ = key_i_ = 0;
        phase_ = 0;
        phase_t_ = t_;
        typing_ = T;
        const Target& c = cur_;
        section_ = have_cur_ ? first_difference(c, T) : SRecall;
        switch (section_) {
        case SRecall:
            offer_after_ = have_cur_ && T.fields_equal(c);
            add(KPreset);
            add(digit_key(T.preset / 10));
            add(digit_key(T.preset % 10));
            add(KEnter, true);
            break;
        case SDelay:
            if (T.delay10 >= 1000) add_number(KDelayUp, T.delay10 / 10, 0);
            else add_number(KDelayUp, T.delay10, 1);
            break;
        case SFeedback:
            add_cycle(KFbSelect, fb_select(), 0, 3);
            add_number(KFbUp, T.feedback, 0);
            break;
        case SHiCut:
            add_cycle(KFbSelect, fb_select(), 1, 3);
            add_cycle(KFbDown, c.hicut, T.hicut, 4);   // down steps 33 > 8 > 4 > 2 kHz
            break;
        case SLoCut:
            add_cycle(KFbSelect, fb_select(), 2, 3);
            add_cycle(KFbUp, c.locut, T.locut, 4);     // up steps 0 > 0.1 > 0.2 > 0.4 kHz
            break;
        case SFbInv: add(KFbInv); break;
        case SDlyVol: case SDirVol: case STotal: case SPan: {
            const int want = section_ - SDlyVol;   // the select's order: DELAY, DIRECT, DELAY+DIRECT, PAN
            add_cycle(KOutSelect, out_select(), want, 4);
            add_number(KOutUp, want == 0 ? T.dly_vol : want == 1 ? T.dir_vol : want == 2 ? T.total : T.pan, 0);
            break;
        }
        case SDlyInv: add(KDlyInv); break;
        case SPanRoute: add_cycle(KPanRoute, c.pan_route, T.pan_route, 4); break;
        case SSpeed0: case SSpeed1: case SSpeed2: {
            const int s = section_ - SSpeed0, v = T.speed[s];
            add_cycle(KModSelect, mod_select(), s, 3);
            if (v >= 1000) add_number(KSpeedUp, 10, 0);
            else if (v >= 100) add_number(KSpeedUp, v / 10, 1);
            else add_number(KSpeedUp, v, 2);
            break;
        }
        case SDepth0: case SDepth1: case SDepth2: {
            const int s = section_ - SDepth0;
            add_cycle(KModSelect, mod_select(), s, 3);
            add_number(KDepthUp, T.depth[s], 0);
            break;
        }
        case SWave0: case SWave1: case SWave2: {
            const int s = section_ - SWave0;
            add_cycle(KModSelect, mod_select(), s, 3);
            add_cycle(KWave, c.wave[s], T.wave[s], 4);
            break;
        }
        case SDlyMod: add(KDelayMod); break;
        case SPanMod: add(KPanMod); break;
        case SDynMod: add(KDynMod); break;
        case SReverse: add(KReverse); break;
        case SOn: add(KDelayOn); break;
        case SNone: break;
        }
    }
    // the section just typed now holds what was wanted
    bool section_done(const Target& g) const {
        const Target& T = typing_;
        switch (section_) {
        case SRecall: return g.preset == T.preset;
        case SDelay: return g.delay10 == T.delay10;
        case SFeedback: return g.feedback == T.feedback;
        case SHiCut: return g.hicut == T.hicut;
        case SLoCut: return g.locut == T.locut;
        case SFbInv: return g.fb_inv == T.fb_inv;
        case SDlyVol: return g.dly_vol == T.dly_vol;
        case SDirVol: return g.dir_vol == T.dir_vol;
        case STotal: return g.total == T.total;
        case SPan: return g.pan == T.pan;
        case SDlyInv: return g.dly_inv == T.dly_inv;
        case SPanRoute: return g.pan_route == T.pan_route;
        case SSpeed0: case SSpeed1: case SSpeed2: return g.speed[section_ - SSpeed0] == T.speed[section_ - SSpeed0];
        case SDepth0: case SDepth1: case SDepth2: return g.depth[section_ - SDepth0] == T.depth[section_ - SDepth0];
        case SWave0: case SWave1: case SWave2: return g.wave[section_ - SWave0] == T.wave[section_ - SWave0];
        case SDlyMod: return g.dly_mod == T.dly_mod;
        case SPanMod: return g.pan_mod == T.pan_mod;
        case SDynMod: return g.dyn_mod == T.dyn_mod;
        case SReverse: return g.reverse == T.reverse;
        case SOn: return g.on == T.on;
        case SNone: return true;
        }
        return true;
    }

    bool idle() const {
        return nkeys_ == 0 && !verify_pending_ &&
               (!have_next_ || (have_cur_ && next_ == cur_) || (give_up_ && next_ == gave_up_) || holding());
    }
    // A recall asked for with nothing else changed offers the preset's settings to the host; until the
    // host answers (it sends them back, or anything new), the target that asked is not typed over them.
    bool holding() const { return offer_wait_ && next_ == held_; }

    void drive() {
        if (nkeys_) {   // typing: down kHold, up, then kGap (kLoad after a recall's ENTER)
            const Press& k = keys_[key_i_];
            const long dt = long(t_ - phase_t_);
            if (phase_ == 0) {
                apply_key(k.id, true);
                phase_ = 1;
                phase_t_ = t_;
            } else if (phase_ == 1 && dt >= kHold) {
                apply_key(k.id, false);
                phase_ = 2;
                phase_t_ = t_;
            } else if (phase_ == 2 && dt >= (k.load ? kLoad : kGap)) {
                phase_ = 0;
                if (++key_i_ >= nkeys_) {
                    nkeys_ = 0;
                    verify_pending_ = true;
                    phase_t_ = t_;
                }
            }
            return;
        }
        if (verify_pending_) {
            if (long(t_ - phase_t_) < kSettle) return;
            verify_pending_ = false;
            Target got;
            const bool ok = read_settings(got);
            if (ok) cur_ = got;
            have_cur_ = ok;
            if (ok && section_done(got)) {
                tries_ = 0;
                if (section_ == SRecall && offer_after_) offer(got);   // the preset's settings go to the host
            } else if (++tries_ >= 3) {
                gave_up_ = typing_;
                give_up_ = true;
            }
            return;
        }
        if (offer_wait_ && (!(next_ == held_) || long(t_ - offer_t_) >= kOfferWait)) offer_wait_ = false;
        if (!have_next_) return;
        if (reread_) {   // after the panel was used: start from what the firmware holds
            if (!manual_quiet()) return;
            Target got;
            have_cur_ = read_settings(got);
            if (have_cur_) cur_ = got;
            reread_ = false;
        }
        if (have_cur_ && next_ == cur_) {
            offer_wait_ = false;
            return;
        }
        if (holding()) return;
        if (give_up_) {
            if (next_ == gave_up_) return;
            give_up_ = false;
            tries_ = 0;
        }
        plan(next_);
    }
    void offer(const Target& t) {
        adopt_ = t;
        adopt_serial_++;
        offer_wait_ = true;
        offer_t_ = t_;
        held_ = next_;
    }

    // ---- the panel's own keys (hardware mode) ----
    enum : int { kMinHold = kRate * 100 / 1000, kQuiet = kRate * 600 / 1000 };
    bool manual_quiet() const { return !keyq_.any_held() && long(t_ - keyq_.last_at()) >= kQuiet; }
    void panel_tick() {
        const bool any = keyq_.poll(t_, kMinHold, [this](int id, bool down) { apply_key(id, down); });
        if (any) {   // the user has the panel: stop typing, then offer what the keys set
            if (nkeys_ && phase_ == 1) apply_key(keys_[key_i_].id, false);
            nkeys_ = 0;
            verify_pending_ = give_up_ = offer_wait_ = false;
            have_next_ = false;
            tries_ = 0;
            reread_ = adopt_due_ = true;
        }
        if (adopt_due_ && (t_ & 8191) == 0 && manual_quiet() && !entry_open()) {
            Target got;
            if (read_settings(got)) {
                adopt_due_ = false;
                if (!(have_cur_ && got == cur_ && adopt_serial_)) {
                    adopt_ = got;   // offered without holding: the host's answer is its own business
                    adopt_serial_++;
                }
                cur_ = got;
                have_cur_ = true;
            }
        }
        if ((t_ & 65535) == 0) snapshot_battery();
    }
    // a value being entered on the keypad (the display flashes until ENTER): not finished yet
    bool entry_open() const {
        const int k = keyq_.last_key();
        if (k == KPreset || k == KPoint) return true;
        for (int d = 0; d < 10; d++)
            if (k == digit_key(d)) return true;
        return false;
    }

    void snapshot_battery() { bat_.write_bytes(u_.bus.sram.data()); }

    void publish() {
        Panel p;
        std::memcpy(p.bcd, u_.bus.disp_bcd, 8);
        std::memcpy(p.led, u_.bus.disp_led, 8);
        p.driver_key = nkeys_ && phase_ == 1 ? keys_[key_i_].id : 0;
        p.cur = cur_;
        p.have_cur = have_cur_;
        p.adopt = adopt_;
        p.adopt_serial = adopt_serial_;
        p.busy = !idle();
        p.stopped = stopped_;
        p.fbk_code = u_.bus.cv[CvFbk];
        p.meter_db = peak_ > 0 ? 20.0f * std::log10(peak_) : -200.0f;
        peak_ = 0;
        p.valid = true;
        pub_.write(p);
    }

    static constexpr int kMaxKeys = 24;

    Unit u_;
    uint64_t t_ = 0;
    bool stopped_ = false;
    float peak_ = 0;

    kit::Mailbox<Target> mailbox_;
    Target next_, cur_, typing_, gave_up_, adopt_, held_;
    bool have_next_ = false, have_cur_ = false, verify_pending_ = false, give_up_ = false, offer_after_ = false;
    Section section_ = SNone;
    int tries_ = 0;
    Press keys_[kMaxKeys] = {};
    int nkeys_ = 0, key_i_ = 0, phase_ = 0;
    uint64_t phase_t_ = 0;
    bool offer_wait_ = false;
    uint64_t offer_t_ = 0;
    uint32_t adopt_serial_ = 0;
    bool reread_ = false, adopt_due_ = false;

    std::atomic<float> gain_{1.0f};
    kit::PanelKeyQueue<64> keyq_;
    kit::SeqlockBytes<kBattery> bat_;
    // 64 taps per phase: at 128 kHz inside, 32 measured -0.78 dB at 15 kHz and 57 dB alias rejection at a
    // 44.1 kHz host; 64 measure -0.01 dB and 86 dB.
    kit::RateBridgeT<64> bridge_;
    kit::Seqlock<Panel> pub_;
};

}  // namespace tc2290
