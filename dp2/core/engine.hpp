// dp2::Engine: the whole DP/2 (core/dp2.hpp: the HD6303 running the unit's own OS, the two ES5510s it
// loads, the front-panel link, MIDI, the battery RAM) as a streaming effect at the host's rate.
// JUCE-free, so tests drive it the way the plugin does.
//
// As on the RMX16, the machine runs whole on the audio thread: the OS keeps writing the ESPs while it
// runs (a program load halts a unit, loads it and ramps its mix back in; panel edits change
// coefficients), so there is no "compute the program, then play it" split. Settings go in the way a
// player's do, and come back from the firmware's own display:
//
//   control thread   set_target() posts the wanted program (2U preset 0-99).
//   audio thread     process() runs the machine. Between loads its driver compares the newest target
//                    with what the OS last loaded and, when they differ, sends a MIDI program change
//                    on channel 1: after a cold start the OS loads 2U preset 0-99 from a program change
//                    on channels 1-3 (RAM $5B2B-$5B37). A load is over when the ESPs' HALT bits have
//                    been set and released and the OS has written no ESP for 300 ms (1.5 s after the
//                    release at most); with no load after 4 s the driver gives that target up.
//   either           panel(): the LCD, LEDs and driver state, published by the audio side through a
//                    seqlock (the audio side never waits).
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead, so a session's
// program is loaded before its first block.
//
// Hardware mode: panel_key() queues a raw key (1-15) or a data-knob detent for the thread running the
// machine. A key stops the driver at once: it forgets its target and waits until the keys have been
// quiet for kQuiet and a new target arrives, so it never reloads over the player. Once the keys are
// quiet, the program the OS shows is published as adopt (adopt_serial counts changes): $5B20 is the
// number on the unit's two digits and $5B25 says which list it is in (1 = the 2U presets, which the
// Program parameter selects; 2 = the configurations) [M: measured by loading presets and stepping
// both lists, private project round 5].
//
// The battery RAM (32 KB: user presets, configurations, MIDI settings, the last selection) is copied
// out every half second for the session (battery()), and boot() can restore it.
#pragma once
#include "dp2.hpp"
#include "../../ensoniq/analog.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/panel.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace dp2 {

// fs = 73.728 MHz / 2064 = 1,536,000 / 43 Hz, as a ratio for the kit's rate bridge
constexpr long kRateNum = 1536000, kRateDen = 43;
// milliseconds of machine time in frames
constexpr uint64_t frames_ms(double t) { return uint64_t(t * kFs / 1000.0); }

struct Target {
    int program = 2;   // 2U preset 0-99
    bool operator==(const Target& o) const { return program == o.program; }
    bool operator!=(const Target& o) const { return !(*this == o); }
};

// What the machine's thread publishes (trivially copyable: it goes through a seqlock).
struct Shown {
    bool valid = false, stopped = false, busy = false, gave_up = false, panel_list = false;
    char lcd[32] = {};
    uint32_t led_on = 0, led_blink = 0;
    int number = -1, list = 0;     // $5B20, $5B25
    int loaded = -1;               // the program the OS holds as far as the driver knows; -1 = not known
    char name[17] = {};            // its name, from the LCD (the preset screen's first line)
    int failed = -1;               // the program the driver gave up on
    int adopt_program = -1;
    uint32_t adopt_serial = 0;
};

class Engine {
public:
    static constexpr int kBattery = 0x8000;

    // ---- control thread ----
    // u28: the OS EPROM (32 KB); u27: the code EPROM (256 KB). battery: a saved image (battery()) or
    // "" for a cold start. Allocates. Runs the OS's own power-up (about 9 s of machine time) here.
    bool boot(const std::vector<uint8_t>& u28, const std::vector<uint8_t>& u27, const std::string& battery) {
        m_ = std::make_unique<Machine>();
        if (!m_->load(u28, u27)) return false;
        m_->record_midi_out = false;   // nothing on the audio thread may allocate
        m_->record_unmapped = false;
        m_->on_write = [this](const Write& w) { last_write_ = w.frame; };
        m_->on_halt = [this](int, bool h) { if (h) halt_seen_ = true; };
        if (battery.size() == size_t(kBattery)) std::memcpy(m_->ram, battery.data(), size_t(kBattery));
        m_->power_on();
        // the power-up: logo, the battery RAM's signature check (a cold init copies the factory
        // presets when it fails), the boot programs; over when the mute is off and the ESPs are quiet
        const long most = long(20 * kFs), least = long(2 * kFs);
        for (long i = 0; i < most && !m_->cpu.stopped; i++) {
            step(0, 0);
            if (i > least && (i & 1023) == 0 && m_->latch0600 == 0 && m_->frames - last_write_ > kSettle) break;
        }
        state_ = State::Idle;
        snapshot_battery();
        publish();
        return !m_->cpu.stopped;
    }

    // The newest copy of the battery RAM (control thread; the copy is made by the machine's thread).
    std::string battery() const {
        std::string out(size_t(kBattery), '\0');
        for (;;) {
            uint32_t s0 = bseq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(out.data(), bat_, size_t(kBattery));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (bseq_.load(std::memory_order_relaxed) == s0) return out;
        }
    }

    // A panel key: raw codes 1-15 as the panel sends them, or kKnobDown / kKnobUp for one detent of the
    // data knob. From one control thread at a time.
    static constexpr int kKnobDown = 20, kKnobUp = 21;
    void panel_key(int id, bool down) { keyq_.push(id, down); }

    void prepare(int host_rate, int max_block) {
        // no converter filter modelled: the bridge band-limits at the narrower Nyquist
        bridge_.setup(host_rate, max_block, kRateNum, kRateDen, 0.0, 2);
        bridge_rate_ = host_rate;
        if (analog_) analog_->reset(kFs, 2, 2);
    }
    long latency() const {
        return bridge_.latency() + (analog_ ? std::lround(analog_->latency() * bridge_rate_ / kFs) : 0);
    }
    void set_target(const Target& t) { mailbox_.post(t); }
    // The analog stages (ensoniq/analog.hpp); null = the converters alone. Control thread, before prepare().
    void set_analog(ensoniq::AnalogStage* a) { analog_ = a; }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped)
    // until it is idle, at most `max_seconds` of machine time.
    void run_until_idle(double max_seconds = 8.0) {
        if (!m_) return;
        if (mailbox_.take(next_)) have_next_ = true;
        const long n = long(max_seconds * kFs);
        for (long i = 0; i < n; i++) {
            step(0, 0);
            if (m_->cpu.stopped || idle()) break;
        }
        publish();
    }

    Shown panel() const {
        Shown p;
        for (;;) {
            uint32_t s0 = seq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(&p, &pub_, sizeof p);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s0) return p;
        }
    }

    // ---- audio thread ----
    // stereo in; in and out may alias
    void process(const float* const* in, float* out_l, float* out_r, int n) {
        if (!bridge_.ready() || !m_) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        if (mailbox_.take(next_)) have_next_ = true;
        const float* ins[2] = {in[0], in[1] ? in[1] : in[0]};
        bridge_.process(ins, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                const float s[2] = {x[0][i], x[1][i]};
                int16_t c[2], o[2] = {0, 0};
                if (analog_) analog_->adc(s, c);
                else c[0] = ensoniq::adc_plain(s[0]), c[1] = ensoniq::adc_plain(s[1]);
                step(c[0], c[1], &o[0], &o[1]);
                if (analog_) {
                    float y[2];
                    analog_->dac(o, y);
                    l[i] = y[0], r[i] = y[1];
                } else {
                    l[i] = ensoniq::dac_plain(o[0]), r[i] = ensoniq::dac_plain(o[1]);
                }
            }
        });
        publish();
    }

private:
    enum class State { Idle, Sent, Released };
    static constexpr uint64_t kTick = 64;            // driver and panel-key polling, in frames (1.8 ms)
    static constexpr uint64_t kSettle = frames_ms(300);     // no ESP writes for this long: a load is over
    static constexpr uint64_t kMaxRamp = frames_ms(1500);   // or this long after the HALT release
    static constexpr uint64_t kGiveUp = frames_ms(4000);    // no load this long after the program change
    static constexpr uint64_t kHold = frames_ms(50);        // a panel key's least hold
    static constexpr uint64_t kQuiet = frames_ms(800);      // keys quiet this long: adopt, and the driver may run
    static constexpr uint64_t kKnobPulse = frames_ms(5);
    static constexpr uint64_t kBatteryEvery = frames_ms(500);

    // One frame of the machine, and the driver between frames (whichever thread owns it).
    void step(int16_t in_l, int16_t in_r, int16_t* out_l = nullptr, int16_t* out_r = nullptr) {
        int16_t l = 0, r = 0;
        if (!m_->cpu.stopped) m_->frame(in_l, in_r, l, r);
        if (out_l) *out_l = l, *out_r = r;
        if (m_->frames % kTick == 0) tick();
    }

    bool halted() const { return (m_->latch0600 & 0x30) != 0; }
    bool idle() const {
        if (state_ != State::Idle) return false;
        if (!have_next_) return true;
        if (loaded_ >= 0 && next_.program == loaded_) return true;
        return failed_ >= 0 && next_.program == failed_;
    }

    void tick() {
        const uint64_t now = m_->frames;
        if (knob_off_ && now >= knob_off_) m_->p2_pins = 0xFF, knob_off_ = 0;
        const bool keyed = keyq_.poll(now, kHold, [this, now](int id, bool down) {
            if (id == kKnobDown || id == kKnobUp) {
                if (down) {   // one detent: an edge on P20 (input capture) with the direction on P21
                    m_->p2_pins = id == kKnobUp ? 0xFF : 0xFD;
                    m_->cpu.input_capture();
                    knob_off_ = now + kKnobPulse;
                }
            } else if (id >= 1 && id <= 15) {
                m_->key(uint8_t(id), down);
            }
        });
        if (keyed) {   // the player has the panel: forget the target, reload nothing over them
            keys_used_ = true;
            have_next_ = false;
            state_ = State::Idle;
            loaded_ = -1;
            failed_ = -1;
        }
        const bool quiet = !keyq_.any_held() && now - keyq_.last_at() >= kQuiet;
        if (keys_used_ && quiet && !halted() && now - last_write_ >= kSettle) adopt_panel();
        switch (state_) {
        case State::Idle:
            if (have_next_ && !idle() && (quiet || keyq_.events() == 0)) start_load(now);
            break;
        case State::Sent:
            if (halt_seen_ && !halted()) {
                state_ = State::Released;
                released_at_ = now;
            } else if (now - sent_at_ >= kGiveUp) {
                // a program change for the program already loaded may load nothing: done if the OS shows it
                if (m_->peek(0x5B25) == 1 && m_->peek(0x5B20) == typing_.program) finish(now);
                else state_ = State::Idle, failed_ = typing_.program, loaded_ = -1;
            }
            break;
        case State::Released:
            if (halted()) state_ = State::Sent;   // a second load (a 2U pair loads its units in turn)
            else if (now - last_write_ >= kSettle || now - released_at_ >= kMaxRamp) finish(now);
            break;
        }
        if (now - bat_at_ >= kBatteryEvery) snapshot_battery();
    }

    void start_load(uint64_t now) {
        typing_ = next_;
        const uint8_t msg[2] = {0xC0, uint8_t(std::clamp(typing_.program, 0, 99))};
        m_->midi_in(msg, 2);
        halt_seen_ = false;
        sent_at_ = now;
        state_ = State::Sent;
    }
    void finish(uint64_t) {
        loaded_ = typing_.program;
        failed_ = -1;
        state_ = State::Idle;
        take_name();
    }
    // The preset screen: the name on line 1, "A:<effect> <routing> B:<effect>" on line 2.
    bool preset_screen() const {
        const char* l = m_->panel.lcd;
        return l[16] == 'A' && l[17] == ':' && l[24] == 'B' && l[25] == ':';
    }
    void take_name() {
        if (!preset_screen()) return;
        int n = 16;
        while (n > 0 && m_->panel.lcd[n - 1] == ' ') n--;
        std::memcpy(name_, m_->panel.lcd, size_t(n));
        name_[n] = 0;
    }
    void adopt_panel() {
        keys_used_ = false;
        const int number = m_->peek(0x5B20), list = m_->peek(0x5B25);
        panel_list_ = list != 1;
        if (list == 1 && number <= 99) {
            loaded_ = number;
            take_name();
            if (number != adopt_program_ || adopt_serial_ == 0) {
                adopt_program_ = number;
                adopt_serial_++;
            }
        } else {
            take_name();   // a configuration: its name, the Program parameter is not what the unit holds
        }
    }

    void snapshot_battery() {
        bat_at_ = m_->frames;
        uint32_t s = bseq_.load(std::memory_order_relaxed);
        bseq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(bat_, m_->ram, size_t(kBattery));
        bseq_.store(s + 2, std::memory_order_release);
    }

    void publish() {
        Shown p;
        p.valid = true;
        p.stopped = m_->cpu.stopped;
        p.busy = !idle();
        p.gave_up = failed_ >= 0;
        p.failed = failed_;
        p.panel_list = panel_list_;
        std::memcpy(p.lcd, m_->panel.lcd, 32);
        p.led_on = m_->panel.led_on;
        p.led_blink = m_->panel.led_blink;
        p.number = m_->peek(0x5B20);
        p.list = m_->peek(0x5B25);
        p.loaded = loaded_;
        std::memcpy(p.name, name_, sizeof name_);
        p.adopt_program = adopt_program_;
        p.adopt_serial = adopt_serial_;
        uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&pub_, &p, sizeof p);
        seq_.store(s + 2, std::memory_order_release);
    }

    std::unique_ptr<Machine> m_;
    ensoniq::AnalogStage* analog_ = nullptr;
    int bridge_rate_ = 48000;
    // the machine's thread
    State state_ = State::Idle;
    Target next_, typing_;
    bool have_next_ = false, halt_seen_ = false, keys_used_ = false, panel_list_ = false;
    int loaded_ = -1, failed_ = -1, adopt_program_ = -1;
    uint32_t adopt_serial_ = 0;
    uint64_t last_write_ = 0, sent_at_ = 0, released_at_ = 0, knob_off_ = 0, bat_at_ = 0;
    char name_[17] = {};
    // hand-offs
    kit::Mailbox<Target> mailbox_;
    kit::PanelKeyQueue<64> keyq_;
    kit::RateBridgeT<32> bridge_;
    uint8_t bat_[kBattery] = {};
    std::atomic<uint32_t> bseq_{0};
    std::atomic<uint32_t> seq_{0};
    Shown pub_;
};

}  // namespace dp2
