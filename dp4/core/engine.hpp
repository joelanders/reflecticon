// dp4::Engine: the whole DP/4 (core/dp4.h: the 6803 running the unit's own OS, the four ES5510s it
// loads, the gate array's routing, the front-panel link, MIDI, the battery RAM) as a streaming effect
// at the host's rate. JUCE-free, so tests drive it the way the plugin does.
//
// The machine runs whole on the audio thread, as the DP/2's does (dp2/core/engine.hpp): settings go in
// the way a MIDI controller sends them and come back from the firmware's own display.
//
//   control thread   set_target() posts the wanted configuration (0-51) and, per unit, a preset
//                    (0-99) or none (the configuration's own).
//   audio thread     process() runs the machine. Between loads its driver compares the newest target
//                    with what the OS last loaded and sends what differs as MIDI program changes on the
//                    channels the OS listens to after a cold start: the configuration on channel 5,
//                    unit A-D's preset on channels 1-4. A configuration goes first (it reloads every
//                    unit), then the presets of the units it takes them on: one 4U preset on A, 2U
//                    presets on A and C, 1U presets on each unit (the configuration's arrangement,
//                    $4979 [M]); going back to a configuration's own preset reloads the configuration.
//                    A load is over once the HALT bits it set are all released and the OS has written
//                    nothing to the ESPs for 0.3 s (its mix ramp done), or 1.5 s after the release; with
//                    no HALT 2.5 s after a program change the OS has ignored it, and the driver says so
//                    and goes on.
//   either           panel(): the LCD, LEDs and driver state, published through a seqlock.
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead.
//
// Inputs and outputs: the DP/4 has four of each, the kit a stereo pair. The host's pair feeds inputs
// 1/2 and, unless set otherwise, inputs 3/4 too (so a configuration with separate sources hears it on
// both); the host hears outputs 1/2, outputs 3/4, or the two pairs at half level each. In 4U
// configurations outputs 1/2 carry both DAC pairs and outputs 3/4 are muted (dp4.h four_u_mixed), so
// the mix choice hears outputs 1/2 at full level there.
//
// Hardware mode: panel_key() queues a raw key (0-15) or a data-knob detent. A key stops the driver: it
// forgets its target and waits for the keys to be quiet and a new target to arrive. Once quiet, if the
// OS loaded something since the keys: a new configuration ($51FF [M]: the one loaded, which a preset
// load or the cursor in the configuration list leave alone; $520B holds it too) is published as adopt,
// its units on their own presets; the same configuration means a unit's preset changed on the panel,
// and each unit is then marked as set on the panel (preset -2) until the host sends a target, which
// the driver loads over it.
//
// The battery RAM (32 KB) is copied out every half second for the session (battery()).
#pragma once
#include "dp4.h"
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

namespace dp4 {

// fs = 9.216 MHz / 258 = 1,536,000 / 43 Hz, as a ratio for the kit's rate bridge
constexpr long kRateNum = 1536000, kRateDen = 43;
constexpr double kFs = double(kRateNum) / double(kRateDen);
constexpr uint64_t frames_ms(double t) { return uint64_t(t * kFs / 1000.0); }

struct Target {
    int config = 14;
    int preset[4] = {-1, -1, -1, -1};   // -1 = the configuration's own
    bool operator==(const Target& o) const {
        return config == o.config && std::equal(preset, preset + 4, o.preset);
    }
    bool operator!=(const Target& o) const { return !(*this == o); }
};

enum class Outs { Out12 = 0, Out34 = 1, Mix = 2 };

struct Shown {
    bool valid = false, stopped = false, busy = false;
    char lcd[32] = {};
    uint32_t led_on = 0, led_blink = 0;
    int number = -1;                    // the number on the digits ($49A5): the configuration, or the preset last loaded
    int config = -1;                    // the configuration loaded, as far as the driver knows (-1 not yet)
    int units = 0;                      // bit u: unit u takes presets in this configuration
    int preset[4] = {-2, -2, -2, -2};   // per unit: -1 the configuration's own, -2 not known (set on the panel)
    char name[17] = {};                 // the configuration's name, from the LCD after its load
    char unit_name[4][17] = {};         // each unit's preset name, from the LCD after its load
    int ignored = -1;                   // the last program change the OS did not act on: channel (0-4) * 128 + program
    int adopt_config = -1;
    uint32_t adopt_serial = 0;
};

class Engine {
public:
    static constexpr int kBattery = 0x8000;
    static constexpr int kKnobDown = 20, kKnobUp = 21;

    // ---- control thread ----
    // os: the OS EPROM (32 KB); data: the data/microcode EPROM (128 KB); battery: a saved image or "".
    // Allocates. Runs the OS's power-up here, to the end of the programs it loads at boot.
    bool boot(const std::vector<uint8_t>& os, const std::vector<uint8_t>& data, const std::string& battery) {
        if (os.size() != 0x8000 || data.size() != 0x20000) return false;
        m_ = std::make_unique<Machine>(os, data);
        m_->set_realtime(true);   // nothing grows on the run path
        m_->power_on(0x00);
        if (battery.size() == size_t(kBattery)) m_->load_ram(reinterpret_cast<const uint8_t*>(battery.data()), battery.size());
        // logo, the battery RAM's check (a cold init when it fails), the configuration it loads
        const uint64_t most = uint64_t(25 * kFs);
        bool seen = false;
        uint64_t released = 0;
        while (m_->samples() < most && !m_->cpu_stopped()) {
            m_->run4(kTick, nullptr, nullptr);
            if (halted()) seen = true, released = 0;
            else if (seen && !released) released = m_->samples();
            if (released && settled(released)) break;
        }
        state_ = State::Idle;
        snapshot_battery();
        publish();
        return !m_->cpu_stopped();
    }

    std::string battery() const {
        std::string out(size_t(kBattery), '\0');
        for (;;) {
            uint32_t s0 = bseq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(&out[0], bat_, size_t(kBattery));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (bseq_.load(std::memory_order_relaxed) == s0) return out;
        }
    }

    // A panel key: raw codes 0-15 as the panel sends them, or kKnobDown / kKnobUp for one detent of the
    // data knob. From one control thread at a time.
    void panel_key(int id, bool down) { keyq_.push(id, down); }
    void prepare(int host_rate, int max_block) {
        // the bridge band-limits at the narrower Nyquist (it stands in for the input's M1 module too)
        bridge_.setup(host_rate, max_block, kRateNum, kRateDen, 0.0, 2);
        bridge_rate_ = host_rate;
        if (analog_) analog_->reset(kFs, 4, 4);
    }
    long latency() const {
        return bridge_.latency() + (analog_ ? std::lround(analog_->latency() * bridge_rate_ / kFs) : 0);
    }
    void set_target(const Target& t) { mailbox_.post(t); }
    void set_io(bool in34, Outs outs) {
        in34_.store(in34, std::memory_order_relaxed);
        outs_.store(int(outs), std::memory_order_relaxed);
    }
    // The analog stages (ensoniq/analog.hpp, dp4/core/analog_stage.hpp); null = the converters alone.
    // Control thread, before prepare().
    void set_analog(ensoniq::AnalogStage* a) { analog_ = a; }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped)
    // until it is idle, at most `max_seconds` of machine time.
    void run_until_idle(double max_seconds = 20.0) {
        if (!m_) return;
        take_target();
        const long n = long(max_seconds * kFs);
        for (long i = 0; i < n; i++) {
            step(nullptr, nullptr);
            if (m_->cpu_stopped() || idle()) break;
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
        take_target();
        const bool in34 = in34_.load(std::memory_order_relaxed);
        const Outs outs = Outs(outs_.load(std::memory_order_relaxed));
        const float* ins[2] = {in[0], in[1] ? in[1] : in[0]};
        bridge_.process(ins, out_l, out_r, n, [&](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                const float s[4] = {x[0][i], x[1][i], in34 ? x[0][i] : 0.0f, in34 ? x[1][i] : 0.0f};
                int16_t c[4], o[4] = {0, 0, 0, 0};
                float y[4];
                if (analog_) analog_->adc(s, c);
                else for (int k = 0; k < 4; k++) c[k] = ensoniq::adc_plain(s[k]);
                step(c, o);
                if (analog_) analog_->dac(o, y);
                else for (int k = 0; k < 4; k++) y[k] = ensoniq::dac_plain(o[k]);
                if (outs == Outs::Out12 || (outs == Outs::Mix && m_->four_u_mixed())) l[i] = y[0], r[i] = y[1];
                else if (outs == Outs::Out34) l[i] = y[2], r[i] = y[3];
                else l[i] = 0.5f * (y[0] + y[2]), r[i] = 0.5f * (y[1] + y[3]);
            }
        });
        publish();
    }

private:
    enum class State { Idle, Sent, Released };
    static constexpr uint64_t kTick = 64;                  // driver and panel-key polling, in frames (1.8 ms)
    static constexpr uint64_t kSettle = frames_ms(300);    // no ESP writes this long after the HALT release: loaded
    static constexpr uint64_t kMaxRamp = frames_ms(1500);  // or this long after it
    static constexpr uint64_t kGiveUp = frames_ms(2500);   // no HALT this long after a program change: ignored
    static constexpr uint64_t kHold = frames_ms(50);       // a panel key's least hold
    static constexpr uint64_t kQuiet = frames_ms(800);     // keys quiet this long: adopt, and the driver may go on
    static constexpr uint64_t kBatteryEvery = frames_ms(500);
    static constexpr uint16_t kNumberAddr = 0x49A5;        // the number the digits show [M]
    static constexpr uint16_t kConfigAddr = 0x51FF;        // the configuration loaded [M]
    static constexpr uint16_t kArrangeAddr = 0x4979;       // the configuration's unit arrangement [M]

    void take_target() {
        if (mailbox_.take(next_)) have_next_ = true, ignored_ = -1;
    }

    // One frame of the machine, and the driver between frames (whichever thread owns it).
    void step(const int16_t* in4, int16_t* out4) {
        if (!m_->cpu_stopped()) m_->run4(1, in4, out4);
        if (m_->samples() % kTick == 0) tick();
    }
    bool halted() const { return (m_->latch() & 0xF0) != 0; }
    bool settled(uint64_t released_at) const {
        const uint64_t now = m_->samples();
        return now - std::max(released_at, m_->last_transfer_sample) >= kSettle || now - released_at >= kMaxRamp;
    }

    // The units that take a preset of their own, from the arrangement ($920F [M]): 0 and 5 one 4U
    // preset on A; 1 and 4 2U presets on A and C; 2 1U on A and B and 2U on C; 3 1U on each unit.
    static int units_of(int arrangement) {
        switch (arrangement) {
        case 0: case 5: return 0x1;
        case 1: case 4: return 0x5;
        case 2: return 0x7;
        case 3: return 0xF;
        default: return 0;
        }
    }

    // The next program change the target needs, or false when the OS holds it all.
    bool next_step(uint8_t* status, uint8_t* program) const {
        if (loaded_config_ != next_.config) {
            *status = 0xC4, *program = uint8_t(next_.config);
            return true;
        }
        for (int u = 0; u < 4; u++) {
            if (!(units_ >> u & 1) || next_.preset[u] == loaded_preset_[u]) continue;
            if (next_.preset[u] < 0) *status = 0xC4, *program = uint8_t(next_.config);   // back to its own
            else *status = uint8_t(0xC0 | u), *program = uint8_t(next_.preset[u]);
            return true;
        }
        return false;
    }
    bool idle() const {
        if (state_ != State::Idle) return false;
        uint8_t s, p;
        return !have_next_ || !next_step(&s, &p);
    }

    void tick() {
        const uint64_t now = m_->samples();
        const bool keyed = keyq_.poll(now, kHold, [this](int id, bool down) {
            if (id == kKnobDown || id == kKnobUp) {
                if (down) m_->knob(id == kKnobUp ? 1 : -1);
            } else if (id >= 0 && id <= 15) {
                m_->key(id, down);
            }
        });
        if (keyed) {   // the panel has the machine: forget the target until the host sends another
            keys_used_ = true;
            loaded_since_keys_ = false;
            have_next_ = false;
            state_ = State::Idle;
        }
        if (keys_used_ && halted()) loaded_since_keys_ = true;
        const bool quiet = !keyq_.any_held() && now - keyq_.last_at() >= kQuiet;
        if (keys_used_ && quiet && !halted()) adopt_panel();
        switch (state_) {
        case State::Idle: {
            uint8_t s, p;
            if (have_next_ && (quiet || keyq_.events() == 0) && next_step(&s, &p)) {
                const uint8_t msg[2] = {s, p};
                m_->midi_in(msg, 2);
                step_status_ = s, step_program_ = p;
                sent_at_ = now;
                state_ = State::Sent;
            }
            break;
        }
        case State::Sent:
            if (halted()) state_ = State::Released, released_at_ = 0;
            else if (now - sent_at_ >= kGiveUp) {   // the OS did not act on it: take the step as done
                ignored_ = (step_status_ & 0x0F) * 128 + step_program_;
                finish(false);
            }
            break;
        case State::Released:
            if (halted()) released_at_ = 0;   // a further unit loading
            else if (!released_at_) released_at_ = now;
            else if (settled(released_at_)) finish(true);
            break;
        }
        if (now - bat_at_ >= kBatteryEvery) snapshot_battery();
    }

    void finish(bool loaded) {
        state_ = State::Idle;
        if (step_status_ == 0xC4) {
            loaded_config_ = step_program_;
            for (int u = 0; u < 4; u++) loaded_preset_[u] = -1, unit_name_[u][0] = 0;
            units_ = units_of(m_->peek(kArrangeAddr));
            take_line(name_);
        } else {
            const int u = step_status_ & 0x0F;
            loaded_preset_[u] = step_program_;
            if (loaded) take_line(unit_name_[u]);
            else unit_name_[u][0] = 0;
        }
    }
    void take_line(char* to) const {
        int n = 16;
        while (n > 0 && m_->panel().lcd[n - 1] == ' ') n--;
        std::memcpy(to, m_->panel().lcd, size_t(n));
        to[n] = 0;
    }
    void adopt_panel() {
        keys_used_ = false;
        if (!loaded_since_keys_) return;   // the keys moved about without loading anything
        const int cfg = m_->peek(kConfigAddr);
        if (cfg > 51) return;
        if (cfg == loaded_config_) {   // a preset from the panel: not known which
            for (int u = 0; u < 4; u++)
                if (units_ >> u & 1) loaded_preset_[u] = -2, unit_name_[u][0] = 0;
            return;
        }
        loaded_config_ = cfg;
        for (int u = 0; u < 4; u++) loaded_preset_[u] = -1, unit_name_[u][0] = 0;
        units_ = units_of(m_->peek(kArrangeAddr));
        take_line(name_);
        adopt_config_ = cfg;
        adopt_serial_++;
    }

    void snapshot_battery() {
        bat_at_ = m_->samples();
        uint32_t s = bseq_.load(std::memory_order_relaxed);
        bseq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (uint32_t i = 0; i < uint32_t(kBattery); i++) bat_[i] = m_->ram_at(i);
        bseq_.store(s + 2, std::memory_order_release);
    }

    void publish() {
        Shown p;
        p.valid = true;
        p.stopped = m_->cpu_stopped();
        p.busy = !idle();
        std::memcpy(p.lcd, m_->panel().lcd, 32);
        p.led_on = m_->panel().led_on;
        p.led_blink = m_->panel().led_blink;
        p.number = m_->ram_at(kNumberAddr - 0x4000);
        p.config = loaded_config_;
        p.units = units_;
        std::copy(loaded_preset_, loaded_preset_ + 4, p.preset);
        std::memcpy(p.name, name_, sizeof name_);
        std::memcpy(p.unit_name, unit_name_, sizeof unit_name_);
        p.ignored = ignored_;
        p.adopt_config = adopt_config_;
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
    State state_ = State::Idle;
    Target next_;
    bool have_next_ = false, keys_used_ = false, loaded_since_keys_ = false;
    int loaded_config_ = -1, loaded_preset_[4] = {-2, -2, -2, -2}, units_ = 0;
    uint8_t step_status_ = 0, step_program_ = 0;
    int ignored_ = -1, adopt_config_ = -1;
    uint32_t adopt_serial_ = 0;
    uint64_t sent_at_ = 0, released_at_ = 0, bat_at_ = 0;
    char name_[17] = {};
    char unit_name_[4][17] = {};
    kit::Mailbox<Target> mailbox_;
    kit::PanelKeyQueue<64> keyq_;
    kit::RateBridgeT<32> bridge_;
    std::atomic<bool> in34_{true};
    std::atomic<int> outs_{int(Outs::Mix)};
    uint8_t bat_[kBattery] = {};
    std::atomic<uint32_t> bseq_{0};
    std::atomic<uint32_t> seq_{0};
    Shown pub_;
};

}  // namespace dp4
