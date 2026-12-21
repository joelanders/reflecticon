// h3000::Engine: the whole H3000 (board.hpp: the 68A09 host with its OS, the three TMS32010 PELs, the
// delay memory, the converters and the analog path) as a streaming stereo effect at the host's rate.
// JUCE-free, so tests drive it the way the plugin does.
//
// The unit runs whole on the audio thread, as the DVP-1 does: the OS loads the PELs, answers the
// panel and MIDI and moves their parameters while audio runs, so nothing can be computed ahead.
// Programs go in through the OS's own load routine, parameters the way a user's do, on the unit's
// own keys; both come back from the OS's own battery RAM:
//
//   control thread   set_target() posts the wanted program and bypass with a serial number.
//   audio thread     process() runs the unit at 44.1 kHz behind the kit's rate bridge. Between
//                    actions its driver reads the OS's state and makes the next move towards the
//                    target: the program loaded by the OS's own code, called from its main loop as a
//                    MIDI program change is (H3000Board::request_load; no keys, about 1 s), or if
//                    that has not landed in kDirectMs, typed: PROGRAM, the number's digits, ENT (as the
//                    owner's manual loads a program, p. 8); then BYPASS if the relay is not where the
//                    target wants it. Each step is checked against the battery RAM (the running program's
//                    record id at 0000-0001) and the relay latch before the next; a step that gets
//                    nowhere in three tries gives up on that target.
//   either           snapshot(): the display, the running program and the relay, published by the
//                    audio side through a seqlock.
//
// Whenever nothing is pending, the running program and the relay are published as Snapshot::adopt
// for the host's parameters: a program chosen on the panel or by MIDI comes back to the host.
//
// Parameter edits: set_edits() posts, per slot, a parameter of the running program to set, where it is in
// the program's soft-key menus (menus.hpp, walked on the control thread) and the raw value. With no
// program or bypass target pending, the driver works through them one at a time as a user would: it
// reads the soft-key labels on line 2 to know which menu page is up, goes there (PARAMETER steps a
// menu's pages, a submenu's key goes down, "return" goes up), presses the parameter's soft key, checks
// on the OS's current-edit block that it is the one ($6070/$6072 its routines; the key's cell marked),
// then types the value on the keypad ('-', digits, '.') and ENT, until $6074 holds it. A toggle's key is
// pressed until its label reads as wanted. An edit that has not landed in kEditSteps moves is dropped.
//
// image(): a copy of the host side's RAM and display (HostImage), every 46 ms of machine time, for the
// control thread to read the parameters through the OS's own code (HostSide); load_image(): the copy
// taken once each newly running program has its first screen up (the top of its menus).
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead.
//
// Hardware mode: panel_key() queues a raw key (8 * row + column bit of the $8057/$8056 scan) for the
// thread that runs the unit, held at least kMinHold; ids kKnobDown / kKnobUp turn the knob one count
// (two quadrature steps 4 ms apart, the way the OS's NMI routine $94CF counts them). A panel key stops
// the driver and drops its target.
//
// MIDI: midi() stamps each event with the internal sample it lands on and the render hands its bytes
// to the 6850 ACIA at that sample (H3000Board::midi_in, paced at 320 us a byte).
//
// The battery RAM (U55, 8 KB: the running program, user programs, the unit's setup) is copied out
// every half second for the session (battery()); boot() restores it, or starts from an erased one
// and answers the OS's "Reset the Operating System?" with YES, as a unit with a flat battery would.
//
// Converters: the plugin's +-1.0 is the converters' full scale (an assumption); the output is the
// analog path's (board.hpp model_analog_out: emphasis, the Murata filters, the DAC reconstruction,
// the output MDACs and the bypass relay), in the same units.
#pragma once
#include "board.hpp"
#include "host_side.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/midi.hpp"
#include "../../shared/core/panel.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include "../../shared/core/seqlock.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace h3000 {

constexpr long kRate = 44100;              // the PELs' sample clock (36.6912 MHz / 832)
constexpr double kFilterHz = 20000.0;      // the Murata filters' corner (analog-path note), for the rate bridge
constexpr int ms(double v) { return int(v * double(kRate) / 1000.0 + 0.5); }

// Panel keys: 8 * row + column bit, as the OS's scan $8FC6 reads them ($8057 row 0-5, $8056 bits 0, 1, 4, 5).
enum Key {
    KDot = 0, KMinus = 1, KBypass = 2, KNum0 = 4, KEnt = 5,
    KSoft2 = 8, KSoft4 = 9, KSoft3 = 12, KSoft1 = 13,
    KProgram = 16, KParameter = 17, KFunction = 20, KLevels = 21,
    KNum1 = 24, KNum3 = 25, KNum2 = 28, KUp = 29,
    KNum7 = 32, KNum9 = 33, KNum8 = 36, KCxl = 37,
    KNum4 = 40, KNum6 = 41, KNum5 = 44, KDown = 45,
    kKnobDown = 64, kKnobUp = 65,   // the knob, one OS count anticlockwise / clockwise
    kNumKeyIds = 66
};
inline int digit_key(int d) {
    static const int k[10] = {KNum0, KNum1, KNum2, KNum3, KNum4, KNum5, KNum6, KNum7, KNum8, KNum9};
    return k[std::clamp(d, 0, 9)];
}

// A program's number and the record id the OS keeps for it (battery RAM 0000-0001): algorithms 100-1xx are
// their header record 64xx + n - 100 << 8; presets 200-799 are C8xx-CAxx with 200 * (hi - C7) + lo.
inline int program_of_id(uint16_t id) {
    const int hi = id >> 8, lo = id & 0xFF;
    if (lo == 0 && hi >= 0x64 && hi < 0x64 + 100) return 100 + hi - 0x64;
    if (hi >= 0xC8 && hi <= 0xCA && lo < 200) return 200 * (hi - 0xC7) + lo;
    return -1;
}

struct Roms {
    const uint8_t* os = nullptr;     // U53, 64 KB
    size_t os_len = 0;
    const uint8_t* effect[3] = {};   // the effect sockets the OS pages in (BP5:4 = 0, 1, 2)
    size_t effect_len[3] = {};
    const uint8_t (*prom_a)[32] = nullptr, (*prom_b)[32] = nullptr;   // the PEL boot PROMs, or null (the model of the loader)
};

struct Target {
    int program = -1;   // program number, -1 = leave
    int bypass = -1;    // 1 = bypassed (relay released), 0 = processed, -1 = leave
    uint32_t serial = 0;
};

// Parameter edits (set_edits()): the menus as the engine's driver finds its way through them, and per
// slot the parameter and value wanted. A slot is done when its serial is.
constexpr int kEditSlots = 80;
constexpr int kNavPages = 48, kNavMenus = 16;
struct Edit {
    int8_t menu = -1, page = -1, key = -1;   // where its soft key is; menu -1: no edit in this slot
    bool toggle = false;
    char label[9] = {};                      // a toggle: the label wanted
    int16_t value = 0;                       // a parameter: the raw value ($6074)
    int8_t decimals = 0;                     // how the keypad takes it ($6099)
    uint16_t routine[2] = {};                // its routines ($6070/$6072): the parameter, once selected
    uint32_t serial = 0;
};
struct Edits {
    uint32_t post = 0;   // which posting this is (set_edits): the snapshot's edits_taken says the engine has it
    int program = -1;    // the running program these are for: dropped if another runs
    int pages = 0, menus = 0;
    char label[kNavPages][4][9] = {};          // each menu page's soft-key labels
    int8_t page_menu[kNavPages] = {};          // and its menu
    int8_t page_index[kNavPages] = {};         // and its place in that menu
    int8_t parent[kNavMenus] = {}, parent_page[kNavMenus] = {}, parent_key[kNavMenus] = {};   // menu 0: the top
    int8_t function_menu = -1;   // the program's soft functions (FUNCTION shows them), -1: none
    uint16_t function_hook = 0;  // $603C while they are shown (their labels may be on another page too)
    Edit edit[kEditSlots];
};

struct Snapshot {
    bool valid = false;
    uint8_t lcd[80] = {};            // the two 40-character lines' codes
    uint8_t cgram[8][8] = {};        // the user glyphs
    // The input bargraphs (board.bar_leds / bar_duty): per segment 0 dark .. 255, left 0-9 then right 10-19,
    // bottom first. An LM3915 fed with audio lights a segment only on the peaks of each cycle (at most about
    // half the time), so the duty is shown doubled and any lit segment at least at 96 to stay visible.
    uint8_t bars[20] = {};
    int program = -1;                // the running program's number (-1: none yet, or not one of 100-799)
    bool bypassed = false;           // the relay ($80A1 = 0)
    bool busy = false;               // the driver is working on a target
    bool loading = false;            // ... loading a program without the keys (H3000Board::request_load)
    int driver_key = -1;             // the panel key the driver holds now
    uint32_t done_serial = 0;
    bool gave_up = false;
    int adopt_program = -1;
    int adopt_bypass = -1;
    uint32_t adopt_serial = 0;
    uint32_t edits_gave_up = 0;      // edits dropped, counted
    uint32_t edits_taken = 0;        // the last Edits::post the driver has taken (its edits are then in busy)
    uint64_t midi_dropped = 0, midi_overruns = 0;
    uint64_t bus_conflicts = 0, bad_ops = 0;
};

class Engine {
public:
    Engine() : b_(std::make_unique<H3000Board>()) {}
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    static constexpr size_t kBattery = H3000Board::kNvramSize;

    // ---- control thread ----
    // Boots the unit: from `battery` (a saved U55 image) or, without one, from an erased battery RAM,
    // answering the OS's reset question. Runs the power-up here (4 s of machine time, 8 s from erased).
    bool boot(const Roms& r, const uint8_t* battery = nullptr, size_t battery_len = 0) {
        H3000Board& b = *b_;
        if (!r.os || !b.set_os(r.os, r.os_len)) return false;
        for (int i = 0; i < 3; i++)
            if (r.effect[i] && !b.set_effect(i, r.effect[i], r.effect_len[i])) return false;
        const bool restored = battery && battery_len == kBattery;
        if (restored) b.set_nvram(battery, battery_len);
        b.dsp.log_conflicts = false;
        b.power_on();
        if (r.prom_a && r.prom_b) b.dsp.set_boot_proms(r.prom_a, r.prom_b);
        // the power-up runs without the analog model (it only shapes the sound); it goes on for audio
        b.model_analog_in = b.model_analog_out = false;
        t_ = 0;
        if (restored) {
            run_silent(4.0);
        } else {
            // erased RAM: the OS asks "Reset the Operating System ?" when FUNCTION is held at power-on; YES
            // (soft key 2) twice, as the skeleton note's cold start (eventide-h3000 notes 2026-12-17-2320)
            key_raw(KFunction, true);
            run_silent(0.4);
            key_raw(KFunction, false);
            run_silent(1.6);
            for (int k = 0; k < 2; k++) {
                key_raw(KSoft2, true);
                run_silent(0.4);
                key_raw(KSoft2, false);
                run_silent(1.6);
            }
            run_silent(3.0);
            // the master levels (LEVELS, owner's manual p. 9) from the reset's -8 dB to 0 dB, on the unit's own
            // keys: with both at 0 dB a program at unity is unity in -> out (a unit's own gain around its level
            // attenuators is not known; the user sets them, as on a unit). The knob turns two counts a dB, and the
            // OS holds a master at 0 dB at most.
            auto press = [&](int k) {
                key_raw(k, true);
                run_silent(0.15);
                key_raw(k, false);
                run_silent(0.35);
            };
            for (int page = 0; page < 2; page++) {   // the inputs, then the outputs
                press(KLevels);
                for (int i = 0; i < 20; i++) {
                    knob(1);
                    run_silent(0.05);
                }
                run_silent(0.3);
            }
            // then 100 loaded again, for its first screen (a key from the levels page leaves part of it on line 2)
            for (int k : {int(KProgram), int(KNum1), int(KNum0), int(KNum0), int(KEnt)}) press(k);
            run_silent(3.0);
        }
        b.model_analog_in = b.model_analog_out = true;
        snapshot_battery();
        offer_state();
        publish();
        // a session's battery RAM may run a user program (not one of the ROMs' 100-799): the OS running it will do
        const uint16_t id = running_id();
        return b.cpu.bad_ops == 0 && (program_of_id(id) >= 0 || (restored && id != 0 && id != 0xFFFF && load_done()));
    }

    std::string battery() const {
        std::string out(kBattery, '\0');
        bat_.read_bytes(&out[0]);
        return out;
    }

    void panel_key(int id, bool down) { keyq_.push(id, down); }
    void set_target(const Target& t) { mailbox_.post(t); }
    void set_edits(const Edits& e) { edits_mb_.post(e); }
    HostImage image() const { return img_.read(); }
    HostImage load_image() const { return load_img_.read(); }

    void prepare(int host_rate, int max_block) {
        bridge_.setup(host_rate, max_block, kRate, 1, kFilterHz, 2);
        host_rate_ = host_rate;
    }
    // the rate bridge, plus the analog model's look-ahead (H3000Board::kOutLatency samples at 44.1 kHz)
    long latency() const {
        return bridge_.latency() + std::lround(double(H3000Board::kOutLatency) * double(host_rate_) / double(kRate));
    }

    // Not concurrent with process(): runs the driver on this thread (silent input) until it is idle.
    void run_until_idle(double max_seconds = 30.0) {
        take_target();
        const long n = long(max_seconds * double(kRate));
        for (long i = 0; i < n; i += kChunk) {
            render_chunk(nullptr, nullptr, nullptr, nullptr, kChunk);
            // idle, and the running program's first screen copied for the control thread's menus (load_image())
            if (!have_next_ && !drv_active() && !verify_pending_ && !edit_pending() && ed_home_ <= 0 &&
                (load_prog_ == program_of_id(running_id()) || program_of_id(running_id()) < 0))
                break;
        }
        take_images(!have_next_ && !drv_active() && !verify_pending_ && !edit_pending() && ed_home_ <= 0);
        snapshot_battery();
        publish();
    }

    Snapshot snapshot() const { return pub_.read(); }

    // ---- audio thread ----
    void midi(const uint8_t* bytes, int n, int offset) { midiq_.push(bridge_.internal_time(offset), bytes, n); }

    void process(const float* const* in, float* out_l, float* out_r, int n) {
        if (!bridge_.ready()) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        take_target();
        bridge_.process(in, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int count) {
            const double t0 = double(bridge_.rendered());
            int done = 0;
            midiq_.pop_before(t0 + count, [&](double t, const uint8_t* bytes, int nb) {
                const int at = std::clamp(int(std::lround(t - t0)), done, count);
                while (done < at) {
                    const int m = std::min(at - done, kChunk);
                    render_chunk(x[0] + done, x[1] + done, l + done, r + done, m);
                    done += m;
                }
                b_->midi_in(bytes, size_t(nb));
                touched_at_ = t_;   // a controller may move a parameter: not the program moving it itself
            });
            while (done < count) {
                const int m = std::min(count - done, kChunk);
                render_chunk(x[0] + done, x[1] + done, l + done, r + done, m);
                done += m;
            }
        });
        publish();
    }

    // For tests: the board itself (only from the thread that runs it).
    H3000Board& board() { return *b_; }
    uint64_t samples() const { return t_; }

private:
    static constexpr int kChunk = 32;                               // samples between driver ticks (0.73 ms)
    // Keys are held 60 ms with 60 ms between them: the OS scans the keys from its main loop and acts on a key
    // once its code has been the same on two scans (checked: every program number typed at this rate loaded).
    static constexpr int kHold = ms(60), kGap = ms(60);
    static constexpr int kMinHold = ms(60), kQuiet = ms(400);
    static constexpr int kKnobStep = ms(4);                         // a quadrature step: >= 2 NMIs at 689 Hz
    static constexpr int kMaxTries = 3;
    static constexpr int kTargetMs = 15000;   // the longest one target is worked on (a load takes 2-4 s)
    static constexpr int kEditSteps = 48;

    // ---- the unit, one sample at a time ----
    void run_silent(double seconds) {
        const long n = long(seconds * double(kRate));
        for (long i = 0; i < n; i += kChunk) render_chunk(nullptr, nullptr, nullptr, nullptr, int(std::min<long>(kChunk, n - i)));
    }
    void render_chunk(const float* in_l, const float* in_r, float* out_l, float* out_r, int m) {
        tick();
        H3000Board& b = *b_;
        for (int i = 0; i < m; i++) {
            int16_t x[2] = {0, 0};
            if (in_l) {
                x[0] = to_word(in_l[i]);
                x[1] = to_word(in_r[i]);
            }
            b.run_sample(x);
            b.dsp.left_out.clear();
            b.dsp.right_out.clear();
            if (out_l) {
                out_l[i] = b.analog_out[0] * (1.0f / 32768.0f);
                out_r[i] = b.analog_out[1] * (1.0f / 32768.0f);
            }
            t_++;
            if (knob_left_ && t_ >= knob_next_) knob_step();
        }
    }
    static int16_t to_word(float v) {
        if (!(v == v)) return 0;
        const float s = std::clamp(v * 32768.0f, -32768.0f, 32767.0f);
        return int16_t(std::lrint(s));
    }
    void key_raw(int id, bool down) {
        touched_at_ = t_;
        if (id == kKnobDown || id == kKnobUp) {
            if (down) knob(id == kKnobUp ? 1 : -1);
            return;
        }
        if (id >= 0 && id < 48) b_->press(id >> 3, id & 7, down);
    }
    // One OS count: two quadrature steps, 11 -> 01 -> 00 clockwise (the table at $951E), 11 -> 10 -> 00 back.
    void knob(int dir) {
        knob_dir_ = dir;
        knob_left_ += 2;
        if (knob_next_ < t_) knob_next_ = t_;
    }
    void knob_step() {
        static const int cw[4] = {3, 1, 0, 2};
        knob_pos_ = (knob_pos_ + knob_dir_ + 4) % 4;
        b_->set_knob(cw[knob_pos_]);
        touched_at_ = t_;
        knob_left_--;
        knob_next_ = t_ + uint64_t(kKnobStep);
    }

    uint16_t running_id() const { return uint16_t(b_->nvram()[0] << 8 | b_->nvram()[1]); }
    bool bypassed() const { return !(b_->bits & 0x02); }

    // ---- the driver ----
    struct Act {
        int key;
        int hold, gap;
        int tries = 0;   // presses again after one the screen did not answer
        bool watch = false;   // a program-load key: held until the screen answers it
    };
    static bool keypad_key(int k) {
        if (k == KDot || k == KMinus) return true;
        for (int d = 0; d < 10; d++)
            if (k == digit_key(d)) return true;
        return false;
    }
    bool drv_active() const { return act_at_ < act_n_; }
    uint64_t lcd_hash() const {
        const uint8_t* d = b_->lcd_ddram();
        uint64_t h = 1469598103934665603ull;
        for (int i = 0; i < 40; i++) h = (h ^ d[i]) * 1099511628211ull, h = (h ^ d[0x40 + i]) * 1099511628211ull;
        return h;
    }

    void take_target() {
        if (edits_mb_.take(ed_)) ed_cur_ = -1, edits_taken_ = ed_.post;
        Target t;
        if (mailbox_.take(t)) {
            next_ = t;
            have_next_ = true;
            tries_ = 0;
            last_step_ = -1;
            sel_waits_ = 0;
            escapes_ = 0;
            direct_ = 0;
            cxl_tries_ = 0;
            const int run = program_of_id(running_id());
            slow_ = run >= 0 && run < 800 && slow_for_[run] ? slow_for_[run] : 1;
            target_at_ = t_;
        }
    }

    void tick() {
        const bool any = keyq_.poll(t_, kMinHold, [this](int id, bool down) { key_raw(id, down); });
        if (any) {   // the user has the panel: stop typing, drop the target
            if (holding_ >= 0) key_raw(holding_, false), holding_ = -1;
            act_n_ = act_at_ = 0;
            typed_ = false;   // the screen is the user's now
            b_->cancel_load();
            verify_pending_ = false;
            if (have_next_) finish(false, false);
            for (int k = 0; k < kEditSlots; k++) ed_done_[k] = ed_.edit[k].serial;
            ed_home_ = 0;
        }
        if ((t_ % uint64_t(ms(500))) < uint64_t(kChunk)) snapshot_battery();
        drive();
        const bool quiet = !have_next_ && !drv_active() && !verify_pending_ && !edit_pending() && ed_home_ <= 0 && manual_quiet() &&
                           !b_->load_call_busy() && !loading_screen();
        if ((t_ & 1023) < uint64_t(kChunk) && quiet) offer_state();
        if ((t_ & 2047) < uint64_t(kChunk)) take_images(quiet);
    }
    // The copies for the control thread: the latest, and the first after each newly running program's
    // screen has been up for 300 ms
    void take_images(bool quiet) {
        const int cur = program_of_id(running_id());
        im_.take(*b_);
        im_.program = cur;
        im_.quiet = quiet;
        im_.at = t_;
        im_.touched_at = touched_at_;
        // every load the OS makes, the running program again included (its ENT discards edits): its "Loading
        // Program" screen, or a call of ours back. (A MIDI program change shows no screen; MIDI bytes touch.)
        const bool ld = loading_screen();
        if ((ld && !was_loading_) || b_->direct_loads != direct_seen_) loads_++;
        was_loading_ = ld, direct_seen_ = b_->direct_loads;
        im_.loads = loads_;
        im_.serial = ++img_serial_;
        img_.write(im_);
        // (a load without the keys shows no "Loading Program" screen: the old program's stays up until it is done)
        if (cur == load_prog_ || cur < 0 || !load_done() || drv_active() || verify_pending_ || b_->load_call_busy()) {
            load_seen_ = 0;
            return;
        }
        if (!load_seen_) load_seen_ = t_;
        if (t_ - load_seen_ < uint64_t(ms(300))) return;
        load_prog_ = cur;
        load_seen_ = 0;
        im_.serial = ++load_serial_;
        load_img_.write(im_);
    }
    bool manual_quiet() const { return !keyq_.any_held() && t_ - keyq_.last_at() >= uint64_t(kQuiet); }

    void drive() {
        if (drv_active()) {
            if (t_ < act_until_) return;
            Act& a = acts_[act_at_];
            if (holding_ < 0) {   // press
                key_raw(a.key, true);
                holding_ = a.key;
                act_until_ = t_ + uint64_t(a.hold);
                pressed_at_ = t_;
                pressed_lcd_ = lcd_hash();
            } else if (a.watch && lcd_hash() == pressed_lcd_ && t_ - pressed_at_ < uint64_t(ms(kMaxHoldMs))) {
                // held until the screen shows the OS took it: while some programs run (652 PSYCHO-PANNER, 223 GATED
                // REVERB with a signal) the OS scans its keys slowly and a short press is lost
                act_until_ = t_ + uint64_t(ms(5));
            } else {              // release, then the gap
                key_raw(holding_, false);
                holding_ = -1;
                // as long a gap as the OS took to see the press, so it sees the release too (a digit typed twice)
                act_until_ = t_ + (a.watch ? std::max(uint64_t(a.gap), t_ - pressed_at_) : uint64_t(a.gap));
                // a keypad key the screen never answered was taken for the one before it, still held (the second 5
                // of 558 while 557 runs with a signal in): press it again after the gap, up to twice
                // (only on the program selection screen, which shows every digit: a value typed for a parameter is not
                // shown until ENT)
                if (a.watch && lcd_hash() == pressed_lcd_ && keypad_key(a.key) && selected_program() != -1 && a.tries < 2) {
                    a.tries++;
                    act_until_ = t_ + uint64_t(ms(kMaxHoldMs));
                    return;
                }
                act_at_++;
                if (!drv_active()) {
                    verify_pending_ = true;
                    verify_at_ = t_ + uint64_t(settle_);
                }
            }
            return;
        }
        if (verify_pending_) {
            // a program load: wait for the OS to have the new record id and its screen drawn, up to settle_, then
            // 200 ms more with that screen up (the OS draws the parameter line after the program line)
            if (want_program_ >= 0 && program_of_id(running_id()) == want_program_ && load_done() && !b_->load_call_busy()) {
                if (!loaded_at_) loaded_at_ = t_;
                if (t_ - loaded_at_ < uint64_t(ms(200))) return;
            } else if (t_ < verify_at_) {
                return;
            }
            verify_pending_ = false;
            loaded_at_ = 0;
        }
        if (!have_next_) {
            drive_edit();
            return;
        }
        const int cur = program_of_id(running_id());
        const bool prog_ok = next_.program < 0 || cur == next_.program;
        const bool byp_ok = next_.bypass < 0 || (next_.bypass != 0) == bypassed();
        if (prog_ok && byp_ok) {
            finish(false);
            return;
        }
        if (t_ - target_at_ > uint64_t(ms(kTargetMs))) {   // going round without getting there: leave the screen, give up
            b_->cancel_load();
            act_n_ = act_at_ = 0;
            plan(KCxl);
            plan(KCxl);
            settle_ = ms(400);
            finish(true);
            return;
        }
        act_n_ = act_at_ = 0;
        want_program_ = -1;
        int step;
        watching_ = !prog_ok;
        if (!prog_ok) {
            // As the owner's manual loads a program (p. 8): PROGRAM shows "Selected Program : [nnn] NAME"; the digits
            // choose one; ENT loads it (no Load soft key needed: panel-keys note). Each step reads the screen first:
            // the OS takes a while to find a program's name in the ROMs, and an ENT before the soft-key line is
            // back is lost; PROGRAM pressed on that screen goes on to "Current Edit".
            const int sel = selected_program();
            // First without the keys: the board runs the OS's own load (H3000Board::request_load, the path a
            // MIDI program change takes from the main loop), from a screen that is not the selection screen
            // (keys typed there would be left half done: CXL first). A load that has not landed in kDirectMs
            // (the OS never back at its main loop, or a program the ROMs lack) is typed as the manual does.
            if (direct_ == 0 && sel != -1) {
                if (++cxl_tries_ > 2) {   // the screen stays (keys scanned slowly): type on it instead
                    direct_ = 2;
                } else {
                    plan(KCxl);
                    settle_ = ms(400);
                    return;
                }
            }
            if (direct_ == 0) {
                direct_ = 1;
                touched_at_ = t_;
                b_->request_load(next_.program);
                want_program_ = next_.program;
                loaded_at_ = 0;
                verify_pending_ = true;
                verify_at_ = t_ + uint64_t(ms(kDirectMs));
                return;
            }
            if (direct_ == 1 && b_->load_call_running()) {
                // started late (a busy main loop) and still running: keys typed now would reach the OS inside its
                // load and load the program again when it is back. Wait for it, as far as kTargetMs allows.
                verify_pending_ = true;
                verify_at_ = t_ + uint64_t(ms(200));
                return;
            }
            if (direct_ == 1) {
                b_->cancel_load();
                direct_ = 2;
                want_program_ = -1;
            }
            // digits typed and the selection is not that number: keys were lost (the OS scans its keys slowly while
            // some programs run: 652 PSYCHO-PANNER), so type slower from now on for this target
            if (last_step_ == 2 && sel != next_.program && sel != -1 && slow_ < 8) {
                slow_ *= 2;
                if (cur >= 0 && cur < 800) slow_for_[cur] = uint8_t(slow_);   // and from the start next time
            }
            if (sel == next_.program && program_screen_ready()) {
                plan(KEnt);
                settle_ = ms(2500);
                want_program_ = next_.program;
                loaded_at_ = 0;
                step = 3;
            } else if (sel >= 0 && sel != next_.program && !program_screen_ready() && sel_waits_ >= 15) {
                // a selection screen that never finished (the OS still looking for a program the ROMs do not
                // hold: 113 without BROM2): digits typed there are lost. CXL leaves it
                sel_waits_ = 0;
                plan(KCxl);
                settle_ = ms(400);
                step = 4;
            } else if ((sel >= 0 || sel == -2) && !program_screen_ready() && sel_waits_ < 15) {
                // the selection screen not drawn yet (its soft-key line not up): give the OS up to 1.5 s before
                // typing, then type anyway (a number half typed, line 2 blank, takes three digits whole)
                sel_waits_++;
                verify_pending_ = true;
                verify_at_ = t_ + uint64_t(ms(100));
                return;
            } else if ((sel >= 0 || sel == -2) && typed_) {
                // a number typed on this screen already (for a target since replaced: the host's presets stepped
                // through faster than they load): the OS takes three digits and then no more until ENT or CXL, so
                // digits typed now are lost. CXL leaves the screen; PROGRAM then opens a fresh one
                typed_ = false;
                plan(KCxl);
                settle_ = ms(400);
                step = 4;
            } else if (sel >= 0 || sel == -2) {
                sel_waits_ = 0;
                typed_ = true;
                const std::string d = std::to_string(next_.program);
                for (char c : d) plan(digit_key(c - '0'));
                settle_ = ms(600);
                step = 2;
            } else if (last_step_ == 1 && t_ - program_at_ < uint64_t(ms(1200))) {
                // PROGRAM pressed and its screen not up yet: the OS is slow with some programs running (211 CANYON:
                // over 330 ms). A second PROGRAM would go on past the selection screen, and the digits then go astray
                verify_pending_ = true;
                verify_at_ = t_ + uint64_t(ms(100));
                return;
            } else {
                typed_ = false;
                plan(KProgram);
                settle_ = ms(300);
                program_at_ = t_;
                step = 1;
            }
        } else {
            plan(KBypass);
            settle_ = ms(150);
            step = 2;
        }
        if (step == last_step_) {
            if (++tries_ >= kMaxTries) {
                // the same step three times and nothing changed: get out of whatever screen this is (CXL, as the
                // user would) and start over, twice; then give up, leaving the screen too, so a failed load
                // never holds up the next one
                act_n_ = act_at_ = 0;
                plan(KCxl);
                plan(KCxl);
                settle_ = ms(400);
                last_step_ = -1;
                tries_ = 0;
                sel_waits_ = 0;
                if (++escapes_ > 2) finish(true);
                return;
            }
        } else {
            last_step_ = step;
            tries_ = 0;
        }
    }
    // The program selection screen: line 1 "Selected Program : [nnn] NAME". Returns nnn, -2 when the brackets hold
    // something else (a number being typed with blanks), -1 when this is not that screen.
    int selected_program() const {
        static const char kSel[] = "Selected Program";
        const uint8_t* d = b_->lcd_ddram();
        if (std::memcmp(d, kSel, sizeof kSel - 1) != 0) return -1;
        int at = -1;
        for (int i = 16; i < 36; i++)
            if (d[i] == '[') { at = i + 1; break; }
        if (at < 0) return -2;
        int n = 0, digits = 0;
        for (int i = at; i < 40 && d[i] != ']'; i++) {
            if (d[i] >= '0' && d[i] <= '9') n = n * 10 + (d[i] - '0'), digits++;
            else if (d[i] != ' ') return -2;
        }
        return digits ? n : -2;
    }
    // ... with its soft-key line drawn: the OS has found the program's name
    bool program_screen_ready() const { return b_->lcd_ddram()[0x40] == '('; }
    // The program screen is back after a load: line 1 starts with the program's number (the OS shows
    // "Loading Program ..." until the PELs are running).
    bool load_done() const {
        const uint8_t* d = b_->lcd_ddram();
        return d[0] >= '1' && d[0] <= '9' && d[3] == ' ';
    }
    // The OS's "Loading Program ..." (ENT on the program screen, $AFE1), up while it loads
    bool loading_screen() const { return std::memcmp(b_->lcd_ddram(), "Loading Program", 15) == 0; }
    void plan(int key) {
        if (act_n_ < int(acts_.size())) acts_[size_t(act_n_++)] = {key, kHold * slow_, kGap * slow_, 0, watching_};
    }

    // ---- the driver: parameter edits ----
    bool edit_pending() const {
        for (int k = 0; k < kEditSlots; k++)
            if (ed_.edit[k].menu >= 0 && ed_.edit[k].serial != ed_done_[k]) return true;
        return false;
    }
    static int soft_key(int k) {
        static const int s[4] = {KSoft1, KSoft2, KSoft3, KSoft4};
        return s[std::clamp(k, 0, 3)];
    }
    // line 2's soft-key labels (the 8 characters inside each 10-character cell), trimmed
    void labels(char out[4][9]) const {
        const uint8_t* d = b_->lcd_ddram() + 0x40;
        for (int k = 0; k < 4; k++) {
            int n = 0;
            for (int i = 1; i <= 8; i++) out[k][n++] = char(d[10 * k + i] >= 0x20 && d[10 * k + i] < 0x7F ? d[10 * k + i] : '?');
            while (n > 0 && out[k][n - 1] == ' ') n--;
            out[k][n] = 0;
            int a = 0;
            while (out[k][a] == ' ') a++;
            if (a) std::memmove(out[k], out[k] + a, size_t(n - a + 1));
        }
    }
    // The menu page line 2 shows: the page whose labels match (same_key; three of four will do: a key that
    // flips its own label, MULTI-SHIFT's coarse/fine), the menu the driver was last in first. false: none.
    bool locate(const char lab[4][9], int* menu, int* page) const {
        int best = -1, best_n = 2;
        // the soft functions' page only while they are shown, and none of the others then (651's first page, drawn
        // over them, keeps their labels)
        const bool functions = ed_.function_menu >= 0 && peek16(0x603C) == ed_.function_hook;
        for (int p = 0; p < ed_.pages && p < kNavPages; p++) {
            if (ed_.function_menu >= 0 && (ed_.page_menu[p] == ed_.function_menu) != functions) continue;
            int n = 0;
            for (int k = 0; k < 4; k++) n += same_key(lab[k], ed_.label[p][k]);
            if (n > best_n || (n == best_n && best >= 0 && n >= 3 && ed_.page_menu[p] == ed_menu_ && ed_.page_menu[best] != ed_menu_)) best = p, best_n = n;
        }
        if (best < 0) return false;
        *menu = ed_.page_menu[best], *page = ed_.page_index[best];
        return true;
    }
    // a soft key's label as it was walked: the same, or a setting's name before its '=' ("ldir=rev" for
    // "ldir=fwd": the label shows the value)
    static bool same_key(const char* a, const char* b) {
        if (std::strcmp(a, b) == 0) return true;
        const char* ea = std::strchr(a, '=');
        const char* eb = std::strchr(b, '=');
        return ea && eb && ea - a == eb - b && std::strncmp(a, b, size_t(ea - a)) == 0;
    }
    uint16_t peek16(uint16_t a) const { return uint16_t(b_->read(a) << 8 | b_->read(uint16_t(a + 1))); }
    void edit_done(int k, bool gave_up) {
        ed_done_[k] = ed_.edit[k].serial;
        if (gave_up) ed_gave_up_++;
        ed_cur_ = -1;
    }
    // After a run of edits: back up to the top of the menus, as a user leaves a submenu (PATCH FACTORY's
    // patching pages keep the output 15 dB down while they are up)
    void go_home() {
        watching_ = false;
        if (ed_home_ <= 0) return;
        ed_home_--;
        char lab[4][9];
        labels(lab);
        int menu = -1, page = -1;
        if (!locate(lab, &menu, &page) || menu <= 0 || menu == ed_.function_menu || program_of_id(running_id()) != ed_.program) {
            ed_home_ = 0;
            return;
        }
        act_n_ = act_at_ = 0;
        want_program_ = -1;
        settle_ = ms(150);
        for (int q = 0; q < 4; q++)
            if (std::strcmp(lab[q], "return") == 0) {
                plan(soft_key(q));
                ed_menu_ = ed_.parent[menu];
                return;
            }
        plan(KParameter);
    }
    void drive_edit() {
        watching_ = false;
        int k = -1;
        for (int i = 0; i < kEditSlots && k < 0; i++)
            if (ed_.edit[i].menu >= 0 && ed_.edit[i].serial != ed_done_[i]) k = i;
        if (k < 0) {
            go_home();
            return;
        }
        ed_home_ = 12;
        const Edit& e = ed_.edit[k];
        if (program_of_id(running_id()) != ed_.program) {   // another program runs: not for it
            for (int i = 0; i < kEditSlots; i++) ed_done_[i] = ed_.edit[i].serial;
            return;
        }
        if (e.menu >= ed_.menus || e.menu >= kNavMenus) {   // past what the navigation table holds: cannot be reached
            edit_done(k, true);
            return;
        }
        if (k != ed_cur_) ed_cur_ = k, ed_steps_ = 0, ed_typed_ = 0;
        if (++ed_steps_ > kEditSteps) {
            edit_done(k, true);
            return;
        }
        act_n_ = act_at_ = 0;
        want_program_ = -1;
        settle_ = ms(150);
        char lab[4][9];
        labels(lab);
        int menu = -1, page = -1;
        if (!locate(lab, &menu, &page)) {   // another screen (PROGRAM, FUNCTION, LEVELS): PARAMETER goes back
            if (e.menu == ed_.function_menu && ed_unknown_ % 3 != 2) {
                ed_unknown_++;
                plan(KFunction);
                return;
            }
            plan(ed_unknown_++ % 3 == 2 ? KCxl : KParameter);
            return;
        }
        ed_unknown_ = 0;
        ed_menu_ = menu;
        if (e.menu == ed_.function_menu && menu != e.menu) {   // the soft functions: FUNCTION
            plan(KFunction);
            return;
        }
        if (menu == e.menu && page == e.page) {
            if (e.toggle) {
                if (std::strcmp(lab[e.key], e.label) == 0) edit_done(k, false);
                else plan(soft_key(e.key));
                return;
            }
            const bool selected = b_->lcd_ddram()[0x40 + 10 * e.key] < 0x10 && peek16(0x6070) == e.routine[0] &&
                                  peek16(0x6072) == e.routine[1];
            if (!selected) {
                plan(soft_key(e.key));
                return;
            }
            if (int16_t(peek16(0x6074)) == e.value) {
                edit_done(k, false);
                return;
            }
            if (++ed_typed_ > 2) {   // typed twice and not taken: the unit refuses it (ULTRA-TAP: "OOPS, no delay left")
                edit_done(k, true);
                return;
            }
            // the keypad: '-', the digits with the point where the OS's $6099 decimals put it, ENT
            const int v = std::abs(int(e.value)), dec = std::clamp(int(e.decimals), 0, 4);
            std::string d = std::to_string(v);
            if (dec > 0) {
                while (int(d.size()) <= dec) d = "0" + d;
                d.insert(d.size() - size_t(dec), ".");
            }
            if (e.value < 0) plan(KMinus);
            for (char c : d) plan(c == '.' ? KDot : digit_key(c - '0'));
            plan(KEnt);
            settle_ = ms(200);
            return;
        }
        if (menu == e.menu) {   // its menu, another page
            plan(KParameter);
            return;
        }
        int c = e.menu;   // the submenu of this one on the way down to it
        while (c > 0 && ed_.parent[c] != menu) c = ed_.parent[c];
        if (c > 0 && ed_.parent[c] == menu) {
            if (page == ed_.parent_page[c]) {
                plan(soft_key(ed_.parent_key[c]));
                ed_menu_ = c;   // where it goes: two submenus may have a page alike (DENSE ROOM's delays, allpass)
            } else {
                plan(KParameter);
            }
            return;
        }
        // not on the way: up, by "return" where the page has it, else on through the pages (a submenu with no
        // "return" runs on into its parent's)
        for (int q = 0; q < 4; q++)
            if (std::strcmp(lab[q], "return") == 0) {
                plan(soft_key(q));
                ed_menu_ = ed_.parent[menu];
                return;
            }
        plan(KParameter);
    }

    void finish(bool gave_up, bool offer = true) {
        have_next_ = false;
        done_serial_ = next_.serial;
        gave_up_last_ = gave_up;
        snapshot_battery();
        if (offer) offer_state();
    }
    void offer_state() {
        const int p = program_of_id(running_id());
        const int by = bypassed() ? 1 : 0;
        if (p != adopt_program_ || by != adopt_bypass_) {
            adopt_program_ = p;
            adopt_bypass_ = by;
            adopt_serial_++;
        }
    }
    void snapshot_battery() { bat_.write_bytes(b_->nvram()); }

    void publish() {
        Snapshot& p = scratch_;
        const H3000Board& b = *b_;
        p.valid = true;
        const uint8_t* d = b.lcd_ddram();
        std::memcpy(p.lcd, d, 40);
        std::memcpy(p.lcd + 40, d + 0x40, 40);
        const uint8_t* cg = b.lcd_cgram();
        for (int g = 0; g < 8; g++)
            for (int r = 0; r < 8; r++) p.cgram[g][r] = cg[g * 8 + r];
        for (int i = 0; i < 20; i++) {
            const float d = b.bar_duty(i / 10, i % 10);
            p.bars[i] = d <= 0.0f ? 0 : uint8_t(96.0f + 159.0f * std::min(1.0f, 2.0f * d));
        }
        p.program = program_of_id(running_id());
        p.bypassed = bypassed();
        p.busy = have_next_ || drv_active() || verify_pending_ || edit_pending() || ed_home_ > 0;
        p.loading = p.busy && !drv_active() && (b_->load_call_busy() || (direct_ == 1 && verify_pending_));
        p.edits_gave_up = ed_gave_up_;
        p.edits_taken = edits_taken_;
        p.driver_key = holding_;
        p.done_serial = done_serial_;
        p.gave_up = gave_up_last_;
        p.adopt_program = adopt_program_;
        p.adopt_bypass = adopt_bypass_;
        p.adopt_serial = adopt_serial_;
        p.midi_dropped = midiq_.dropped() + b.midi_dropped;
        p.midi_overruns = b.midi_overruns;
        p.bus_conflicts = b.dsp.bus_conflicts;
        p.bad_ops = b.cpu.bad_ops;
        pub_.write(p);
    }

    std::unique_ptr<H3000Board> b_;
    kit::RateBridge bridge_;
    int host_rate_ = 44100;
    kit::MidiQueue midiq_;
    kit::Mailbox<Target> mailbox_;
    kit::PanelKeyQueue<64> keyq_;
    uint64_t t_ = 0;

    // knob
    int knob_dir_ = 1, knob_left_ = 0, knob_pos_ = 0;
    uint64_t touched_at_ = 0;   // the last key or knob step, or MIDI byte (HostImage::touched_at)
    uint32_t loads_ = 0;        // HostImage::loads
    bool was_loading_ = false;  // loading_screen() at the last image
    uint64_t direct_seen_ = 0;  // H3000Board::direct_loads at the last image
    uint64_t knob_next_ = 0;

    // driver (the unit's thread)
    std::array<Act, 16> acts_{};
    int act_n_ = 0, act_at_ = 0, holding_ = -1;
    uint64_t act_until_ = 0, verify_at_ = 0;
    int settle_ = 0, want_program_ = -1;
    uint64_t loaded_at_ = 0;
    Target next_;
    bool have_next_ = false, verify_pending_ = false, gave_up_last_ = false;
    int direct_ = 0, cxl_tries_ = 0;   // this target's load without the keys: 0 not tried, 1 asked for, 2 did not land (typed)
    static constexpr int kDirectMs = 3000;
    uint32_t done_serial_ = 0;
    int tries_ = 0, last_step_ = -1, sel_waits_ = 0, escapes_ = 0;
    uint64_t target_at_ = 0;   // when the target came
    uint64_t pressed_at_ = 0, pressed_lcd_ = 0;   // the key held now: when, and the screen then
    bool watching_ = false;   // plan() is planning program-load keys (Act::watch)
    static constexpr int kMaxHoldMs = 400;     // a key the screen does not answer is let go after this
    int slow_ = 1;             // key hold and gap multiplier for this target (keys lost: 2, 4, 8)
    bool typed_ = false;       // digits typed on the selection screen now up (PROGRAM opened it after the last CXL)
    uint8_t slow_for_[800] = {};   // the multiplier a running program needed before (0: none)
    uint32_t edits_taken_ = 0;
    uint64_t program_at_ = 0;   // when PROGRAM was last pressed
    int adopt_program_ = -2, adopt_bypass_ = -2;
    uint32_t adopt_serial_ = 0;

    // edits (the unit's thread)
    kit::Mailbox<Edits> edits_mb_;
    Edits ed_;
    uint32_t ed_done_[kEditSlots] = {};
    int ed_cur_ = -1, ed_steps_ = 0, ed_typed_ = 0, ed_unknown_ = 0, ed_menu_ = -1, ed_home_ = 0;
    uint32_t ed_gave_up_ = 0;

    // the host side's copies
    HostImage im_;
    kit::Seqlock<HostImage> img_, load_img_;
    int load_prog_ = -1;
    uint64_t load_seen_ = 0;
    uint32_t load_serial_ = 0, img_serial_ = 0;

    Snapshot scratch_;
    kit::Seqlock<Snapshot> pub_;
    kit::SeqlockBytes<kBattery> bat_;
};

}  // namespace h3000
