// dp2::Engine: the whole DP/2 (core/dp2.hpp: the HD6303 running the unit's own OS, the two ES5510s it
// loads, the front-panel link, MIDI, the battery RAM) as a streaming effect at the host's rate.
// JUCE-free, so tests drive it the way the plugin does.
//
// As on the RMX16, the machine runs whole on the audio thread: the OS keeps writing the ESPs while it
// runs (a program load halts a unit, loads it and ramps its mix back in; edits change coefficients),
// so there is no "compute the program, then play it" split. Settings go in the way a player's do, and
// come back from the OS's own RAM and display:
//
//   control thread   set_target() posts the wanted settings: the program (2U preset 0-99), and per
//                    unit A and B the bypass and the parameters the host has set (each 0..1 across
//                    its range).
//   audio thread     process() runs the machine. Between jobs its driver compares the newest target
//                    with what the OS holds and does one job at a time, in this order:
//                    - a program: a MIDI program change on channel 1 (after a cold start the OS loads
//                      2U preset 0-99 from a program change on channels 1-3, RAM $5B2B-$5B37). A load
//                      is over when the ESPs' HALT bits have been set and released and the OS has
//                      written no ESP for 300 ms (1.5 s after the release at most); with no load after
//                      4 s the driver gives that target up;
//                    - a bypass mode: the configuration's "(b)ypass (k)ill" page, set with the SysEx
//                      parameter change below on the configuration (unit 2; entry 4 for A, 5 for B,
//                      value 0 b or 1 k). It is bit 6 of the unit's first byte; a program load leaves
//                      it alone (it belongs to the configuration). The OS then shows the configuration's
//                      edit page with the configuration selected, so SELECT and the unit selected
//                      before take the panel back [M: private project round 7];
//                    - a bypass: the unit's key, as on the panel. Pressing the selected unit's key
//                      toggles its bypass and pressing the other unit's selects it; the state is bit 7
//                      of the unit's first byte ($51C6 A, $5204 B) [M: private project round 6]. A
//                      bypassed unit passes its input dry in mode b, nothing in mode k (its LED
//                      blinks) [M: private project round 7];
//                    - a parameter: the OS's own SysEx parameter change, F0 0F 40 02 <$5B34> 01 and
//                      19 data bytes as nibble pairs, high first (command 1, unit, entry, value high,
//                      value low), which the parser at $B804 takes when $5B33 is not 0, checking the
//                      value by the entry's type (code bank $17, $2A54) [V: private project round 6].
//                      One at a time: a message that arrives while the last is still being handled is
//                      refused ("Receive Error 03"). The OS shows the entry's edit page, then takes
//                      the value 100-200 ms later; the page is read back once the value is in RAM;
//                    - after each load: the edit pages, stepped with EDIT and the cursor keys, so each
//                      parameter's text is the display's own ("Decay=0.64 sec"); SELECT then leaves
//                      them. Stepping marks nothing as edited (a SysEx change does: the digits show
//                      "--"). A page is read once the OS has sent the panel everything (its queue
//                      count, $A9, at 0) and the link has been quiet for 12 ms.
//   either           panel(): the LCD, LEDs, the units' parameters and the driver's state, published by
//                    the audio side through a seqlock (the audio side never waits).
//
// The units' parameters come from the OS's own tables, read at run time: each unit's algorithm, entry
// list and count (unit bytes $06, $09-$0A, $0B), each entry's record in the OS EPROM (flags, type,
// range, offset in the value block) and the value block the unit points at (bytes $20-$21; an edit
// moves it to an edit buffer). Entry 0 is the algorithm, 1 and 2 Mix and Volume, then the algorithm's
// own. Every list with more than a few entries ends in the same eight: two modulators' source,
// destination and range, from MIDI controllers, the pedal or CV, none of which the plugin has. The
// slots stop before those: 23 at most (algorithms 4, 46 and 59).
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead, so a session's
// settings, and the readouts, are in place before its first block.
//
// Hardware mode: panel_key() queues a raw key (1-15) or a data-knob detent for the thread running the
// machine. A key stops the driver at once: it forgets its target and waits until the keys have been
// quiet for kQuiet and a new target arrives, so it never sets anything over the player. Once the keys
// are quiet, what the OS holds is published as an adopt (adopt_serial counts them): $5B20 is the
// number on the unit's two digits and $5B25 says which list it is in (1 = the 2U presets, which the
// Program parameter selects; 2 = the configurations) [M: private project round 5], with the units'
// parameters and bypass. Pages the panel changed are read again once the keys have been quiet for 3 s
// and the preset screen is back.
//
// The battery RAM (32 KB: user presets, configurations, MIDI settings, the last selection and its
// edits) is copied out every half second for the session (battery()), and boot() can restore it.
//
// The front panel's INPUT and OUTPUT pots are plain gains around the converters (set_levels()).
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

// Parameter slots per unit: list entries 1-23 (see above).
constexpr int kSlots = 23;

struct Target {
    int program = 2;                 // 2U preset 0-99
    int8_t bypass[2] = {-1, -1};     // per unit: 1 bypassed, 0 not, -1 leave it
    int8_t kill[2] = {-1, -1};       // per unit, what bypassing does: 1 kill (silence), 0 bypass (dry), -1 leave it
    uint8_t set[2][kSlots] = {};     // 1: the OS is to hold value[][]
    float value[2][kSlots] = {};     // 0..1 across the entry's range
    uint32_t adopt = 0;              // counts the host's program changes: offer each one's values once loaded
};

// One parameter slot of a unit, as the OS has it.
struct Slot {
    int32_t raw = 0, lo = 0, hi = 0;   // the value and its range, as the SysEx parameter change takes them
    int32_t page_raw = 0;              // the value when the page was read
    uint8_t ok = 0;                    // 1: an entry of the loaded algorithm; 2: and the OS takes values for it
    uint8_t pos = 0, of = 0;           // its place on its edit page and the entries on the page
    uint8_t zero = 0;                  // 1: the page is the algorithm entry's (entry 0, first on the page)
    uint8_t meter = 0;                 // 1: a meter the OS draws live (GainChange, type $49): no value to set or keep
    uint8_t fresh = 0;                 // 1: page[] shows the value the OS holds
    char page[33] = {};                // the LCD while it was the current entry ("" = not read)
};
struct UnitShown {
    int alg = -1;
    int used = 0;                      // slots with an entry
    bool bypass = false;
    bool kill = false;                 // bypassing silences the unit (k) instead of passing it dry (b)
    bool edited = false;               // changed since its program was loaded (the digits show "--")
    Slot slot[kSlots];
};

// What the machine's thread publishes (trivially copyable: it goes through a seqlock).
struct Shown {
    bool valid = false, stopped = false, gave_up = false, panel_list = false;
    bool busy = false;                 // the driver has work left
    bool loading = false, reading = false, setting = false;
    bool sysex_off = false;            // the OS takes no SysEx ($5B33 = 0, a MIDI setting on its SYS pages)
    bool read_failed = false;          // the edit pages did not answer as expected
    char lcd[32] = {};
    uint32_t led_on = 0, led_blink = 0;
    int number = -1, list = 0;         // $5B20, $5B25
    int loaded = -1;                   // the program the OS holds as far as the driver knows; -1 = not known
    char name[17] = {};                // its name, from the LCD (the preset screen's first line)
    int failed = -1;                   // the program the driver gave up on
    int refused = -1;                  // unit * 100 + slot of the last value the OS did not take, or -1
    UnitShown unit[2];
    // the last adopt: what the OS holds after the panel was used, or once the host's program is loaded
    bool adopt_panel = false;          // from the panel (program, parameters, bypass), else the host's load (parameters)
    int adopt_program = -1;            // the program set on the panel, or -1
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
        booting_ = true;
        const long most = long(20 * kFs), least = long(2 * kFs);
        for (long i = 0; i < most && !m_->cpu.stopped; i++) {
            step(0, 0);
            if (i > least && (i & 1023) == 0 && m_->latch0600 == 0 && m_->frames - last_write_ > kSettle) break;
        }
        booting_ = false;
        // a saved session's battery RAM brings its program back, with its edits
        if (m_->peek(0x5B25) == 1 && m_->peek(0x5B20) <= 99) loaded_ = m_->peek(0x5B20);
        panel_list_ = m_->peek(0x5B25) != 1;
        pages_number_ = m_->peek(0x5B20), pages_list_ = m_->peek(0x5B25);
        take_name();
        read_units();
        survey_due_ = true;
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

    // The 100 programs' names as the OS would load them now: 0-49 from the battery RAM (the 2U preset
    // table at $69F6 with RAM page 0 selected), 50-99 from the code EPROM (bank $18 from $29F6), $57
    // bytes a record with the 16-character name after its first byte [M: private project round 6, by
    // marking each copy and loading the program]. Control thread.
    std::vector<std::string> program_names() const {
        const std::string bat = battery();
        std::vector<std::string> out;
        for (int n = 0; n < 100; n++) {
            const uint8_t* r = n < 50 ? reinterpret_cast<const uint8_t*>(bat.data()) + 0x2000 + 0x09F6 + 0x57 * n
                                      : m_->u27.data() + 0x18 * 0x2000 + 0x09F6 + 0x57 * (n - 50);
            std::string s;
            for (int i = 1; i <= 16; i++) s += r[i] >= 0x20 && r[i] < 0x7F ? char(r[i]) : '?';
            while (!s.empty() && s.back() == ' ') s.pop_back();
            out.push_back(s);
        }
        return out;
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
    // The INPUT and OUTPUT pots: linear gains before the input converter and after the output one.
    void set_levels(float in, float out) {
        gain_in_.store(in, std::memory_order_relaxed);
        gain_out_.store(out, std::memory_order_relaxed);
    }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped)
    // until it is idle, at most `max_seconds` of machine time.
    void run_until_idle(double max_seconds = 30.0) {
        if (!m_) return;
        take_target();
        const long n = long(max_seconds * kFs);
        for (long i = 0; i < n; i++) {
            step(0, 0);
            if (m_->cpu.stopped || (m_->frames % kTick == 0 && idle())) break;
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
        const float gi = gain_in_.load(std::memory_order_relaxed), go = gain_out_.load(std::memory_order_relaxed);
        const float* ins[2] = {in[0], in[1] ? in[1] : in[0]};
        bridge_.process(ins, out_l, out_r, n, [this, gi, go](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                const float s[2] = {x[0][i] * gi, x[1][i] * gi};
                int16_t c[2], o[2] = {0, 0};
                if (analog_) analog_->adc(s, c);
                else c[0] = ensoniq::adc_plain(s[0]), c[1] = ensoniq::adc_plain(s[1]);
                step(c[0], c[1], &o[0], &o[1]);
                if (analog_) {
                    float y[2];
                    analog_->dac(o, y);
                    l[i] = y[0] * go, r[i] = y[1] * go;
                } else {
                    l[i] = ensoniq::dac_plain(o[0]) * go, r[i] = ensoniq::dac_plain(o[1]) * go;
                }
            }
        });
        publish();
    }

private:
    enum class Job { None, Load, Edit, Mode, Bypass, Survey };
    static constexpr uint64_t kTick = 64;                   // driver and panel-key polling, in frames (1.8 ms)
    static constexpr uint64_t kSettle = frames_ms(300);     // no ESP writes for this long: a load is over
    static constexpr uint64_t kMaxRamp = frames_ms(1500);   // or this long after the HALT release
    static constexpr uint64_t kGiveUp = frames_ms(4000);    // no load this long after the program change
    static constexpr uint64_t kHold = frames_ms(50);        // a panel key's least hold
    static constexpr uint64_t kQuiet = frames_ms(800);      // keys quiet this long: adopt, and the driver may run
    static constexpr uint64_t kReread = frames_ms(3000);    // and this long: pages the panel changed are read again
    static constexpr uint64_t kKnobPulse = frames_ms(5);
    static constexpr uint64_t kBatteryEvery = frames_ms(500);
    static constexpr uint64_t kReadEvery = frames_ms(50);   // the units' RAM, between jobs
    static constexpr uint64_t kStepMin = frames_ms(25);     // a driver key or message: the least wait before reading
    static constexpr uint64_t kLinkQuiet = frames_ms(12);   // the panel link quiet this long: the page is drawn
    static constexpr uint64_t kNoAnswer = frames_ms(250);   // a key the OS sends the panel nothing for: drawn anyway
    static constexpr uint64_t kStepMax = frames_ms(800);    // a key the OS answers nothing to
    static constexpr uint64_t kEditMax = frames_ms(1500);   // a SysEx change the OS answers nothing to
    static constexpr double kKeyDown = 20.0;                // a driver key's hold, ms
    // raw panel keys the driver presses [M: private project rounds 5-6]
    static constexpr int kKeyConfig = 1, kKeyB = 3, kKeyA = 4, kKeyEdit = 9, kKeyRight = 11, kKeyLeft = 12, kKeySelect = 13;
    // OS RAM the driver reads [M: private project round 6]
    static constexpr uint16_t kUnitBase[2] = {0x51C6, 0x5204};
    static constexpr int kConfigUnit = 2;   // the SysEx parameter change's unit number for the configuration
    static constexpr uint16_t kSelected = 0x5D76, kEditMode = 0x5F43, kEntry = 0x00BE, kTxCount = 0x00A9;
    static constexpr uint16_t kSysexBusy = 0x00C1, kSysexOn = 0x5B33, kSysexId = 0x5B34;

    // One frame of the machine, and the driver between frames (whichever thread owns it).
    void step(int16_t in_l, int16_t in_r, int16_t* out_l = nullptr, int16_t* out_r = nullptr) {
        int16_t l = 0, r = 0;
        if (!m_->cpu.stopped) m_->frame(in_l, in_r, l, r);
        if (out_l) *out_l = l, *out_r = r;
        if (m_->frames % kTick == 0) tick();
    }
    void take_target() {
        if (mailbox_.take(next_)) have_next_ = true;
    }

    // ---- reading the OS ----
    uint8_t rom(uint32_t a) const { return a >= 0x8000 && a <= 0xFFFF ? m_->u28[a - 0x8000] : 0; }
    uint16_t rom16(uint32_t a) const { return uint16_t(rom(a) << 8 | rom(a + 1)); }
    uint16_t peek16(uint32_t a) const { return uint16_t(m_->peek(uint16_t(a)) << 8 | m_->peek(uint16_t(a + 1))); }
    bool halted() const { return (m_->latch0600 & 0x30) != 0; }
    bool edit_mode() const { return m_->peek(kEditMode) == 1; }
    int selected() const { return m_->peek(kSelected); }   // 0 unit A, 1 unit B, 2 the configuration
    bool bypassed(int u) const { return (m_->peek(kUnitBase[u]) & 0x80) != 0; }
    bool killing(int u) const { return (m_->peek(kUnitBase[u]) & 0x40) != 0; }
    bool sysex_off() const { return m_->peek(kSysexOn) == 0; }

    // The values a SysEx parameter change takes for an entry, by its record's type byte: the checks
    // in code bank $17 at $2A54, one per type, against the value's low byte for 8-bit types (signed
    // for 1 and 3) and against both bytes for 6 and $12. Types 5, 9, B, C, those with bit 6 set and
    // those from $16 up are refused whatever the value [V]. False: the OS takes no value for it.
    bool range_of(uint16_t rec, int32_t& lo, int32_t& hi, bool& wide, bool& sign) const {
        const uint8_t t = rom(rec + 1u);
        lo = hi = 0, wide = sign = false;
        if ((t & 0x40) || t >= 0x16) return false;
        switch (t) {
            case 0x00: case 0x02: case 0x07: case 0x0A: case 0x0E: case 0x10: case 0x13: case 0x14:
                hi = rom(rec + 3u);
                break;
            case 0x01: case 0x03:
                lo = int8_t(rom(rec + 2u)), hi = int8_t(rom(rec + 3u)), sign = true;
                break;
            case 0x04: case 0x11: case 0x15:
                hi = rom(rom16(rec + 2u) + 3u);
                break;
            case 0x06:
                hi = rom16(rec + 2u), wide = true;
                break;
            case 0x12: {
                const uint16_t p = rom16(rec + 2u);
                lo = rom16(p + 1u), hi = rom16(p + 3u), wide = true;
                break;
            }
            case 0x08: hi = 1; break;
            case 0x0D: hi = 0x8D; break;
            case 0x0F: hi = 0xCB; break;
            default: return false;
        }
        return hi > lo;
    }

    // Both units' algorithm, entries and values, from the OS's RAM and its EPROM records.
    void read_units() {
        for (int u = 0; u < 2; u++) {
            UnitShown& U = units_[u];
            const uint16_t base = kUnitBase[u];
            const int alg = m_->peek(uint16_t(base + 0x06));
            const uint16_t list = peek16(base + 0x09u), block = peek16(base + 0x20u);
            const int count = list >= 0x8000 ? m_->peek(uint16_t(base + 0x0B)) : 0;
            if (alg != U.alg) {   // another algorithm: none of its pages is read
                for (auto& s : U.slot) s.page[0] = 0, s.fresh = 0;
                survey_due_ = true;
            }
            U.alg = alg;
            U.bypass = bypassed(u);
            U.kill = killing(u);
            U.edited = (m_->peek(base) & 0x04) != 0;
            auto entry = [&](int e) { return rom16(list + 2u * unsigned(e)); };
            // the eight modulator entries a longer list ends with (types 11 14 2 2 11 14 2 2)
            int used = count;
            static const uint8_t kMod[8] = {0x11, 0x14, 0x02, 0x02, 0x11, 0x14, 0x02, 0x02};
            if (count >= 9) {
                bool mod = true;
                for (int k = 0; k < 8; k++) mod = mod && rom(entry(count - 7 + k) + 1u) == kMod[k];
                if (mod) used = count - 8;
            }
            U.used = std::clamp(used, 0, kSlots);
            for (int s = 0; s < kSlots; s++) {
                Slot& S = U.slot[s];
                if (s >= U.used) {
                    S = Slot{};
                    continue;
                }
                const int e = s + 1;
                const uint16_t rec = entry(e);
                bool wide, sign;
                S.ok = range_of(rec, S.lo, S.hi, wide, sign) ? 2 : 1;
                // GainChange's record (type $49) holds no offset in the value block: its page draws the
                // gain change live (dB, and a bar on the second line), so it has no value here
                S.meter = rom(rec + 1u) == 0x49;
                const uint32_t at = uint32_t(block) + rom16(rec + 4u);
                S.raw = S.meter ? 0 : wide ? int32_t(peek16(at)) : sign ? int32_t(int8_t(m_->peek(uint16_t(at)))) : int32_t(m_->peek(uint16_t(at)));
                // its edit page: an entry whose record flags have bit 6 shares the page of the one before
                int a = e, b = e;
                while (a > 0 && (rom(entry(a)) & 0x40)) a--;
                while (b < count && (rom(entry(b + 1)) & 0x40)) b++;
                S.pos = uint8_t(e - a), S.of = uint8_t(b - a + 1), S.zero = a == 0;
                if (S.fresh && S.raw != S.page_raw) S.fresh = 0, survey_due_ = true;   // changed since it was read
            }
        }
    }
    // The LCD shows unit u's entry e: its page, for every slot on that page.
    void capture(int u, int e) {
        UnitShown& U = units_[u];
        if (e < 1 || e > U.used) return;
        const Slot& S = U.slot[e - 1];
        const int first = e - S.pos, last = first + S.of - 1;
        for (int k = std::max(first, 1); k <= std::min(last, U.used); k++) {
            Slot& K = U.slot[k - 1];
            std::memcpy(K.page, m_->panel.lcd, 32);
            K.page[32] = 0;
            K.page_raw = K.raw;
            K.fresh = 1;
        }
    }
    bool unread(int u, int e) const { return !units_[u].slot[e - 1].fresh; }
    bool any_unread(int u, int* lo = nullptr, int* hi = nullptr) const {
        int a = 0, b = 0;
        for (int e = 1; e <= units_[u].used; e++)
            if (unread(u, e)) {
                if (!a) a = e;
                b = e;
            }
        if (lo) *lo = a;
        if (hi) *hi = b;
        return a != 0;
    }

    // ---- the driver ----
    int want_raw(int u, int s) const {
        const Slot& S = units_[u].slot[s];
        const double v = std::clamp(double(next_.value[u][s]), 0.0, 1.0);
        return S.lo + int(std::lround(v * double(S.hi - S.lo)));
    }
    bool need_load() const { return have_next_ && next_.program != loaded_ && next_.program != failed_; }
    bool need_offer() const { return have_next_ && next_.adopt != offered_for_ && next_.program == loaded_; }
    int need_bypass() const {   // the unit whose bypass is to change, or -1
        if (!have_next_ || next_.program != loaded_) return -1;
        for (int u = 0; u < 2; u++)
            if (next_.bypass[u] >= 0 && bypassed(u) != (next_.bypass[u] > 0) && bypass_refused_[u] != next_.bypass[u]) return u;
        return -1;
    }
    int need_mode() const {   // the unit whose bypass mode is to change, or -1
        if (!have_next_ || next_.program != loaded_ || sysex_off()) return -1;
        for (int u = 0; u < 2; u++)
            if (next_.kill[u] >= 0 && killing(u) != (next_.kill[u] > 0) && mode_refused_[u] != next_.kill[u]) return u;
        return -1;
    }
    int need_edit() const {   // unit * 100 + slot of a value to set, or -1
        if (!have_next_ || next_.program != loaded_ || sysex_off()) return -1;
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < units_[u].used; s++) {
                if (!next_.set[u][s] || units_[u].slot[s].ok < 2) continue;
                const int w = want_raw(u, s);
                if (w != units_[u].slot[s].raw && !(refused_ == u * 100 + s && refused_value_ == w)) return u * 100 + s;
            }
        return -1;
    }
    bool may_read(uint64_t now) const {
        if (!survey_due_ || survey_failed_ || halted()) return false;
        if (!any_unread(0) && !any_unread(1)) return false;
        if (after_panel_) return !keyq_.any_held() && now - keyq_.last_at() >= kReread && preset_screen();
        return preset_screen() || edit_mode();
    }
    bool idle() const {
        if (job_ != Job::None) return false;
        return !need_load() && !need_offer() && need_mode() < 0 && need_bypass() < 0 && need_edit() < 0 && !may_read(m_->frames);
    }

    void tick() {
        const uint64_t now = m_->frames;
        if (knob_off_ && now >= knob_off_) m_->p2_pins = 0xFF, knob_off_ = 0;
        if (m_->panel.bytes_in != link_bytes_) link_bytes_ = m_->panel.bytes_in, link_at_ = now;
        if (now - bat_at_ >= kBatteryEvery) snapshot_battery();
        if (booting_) return;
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
        if (keyed) {   // the player has the panel: forget the target, set nothing over them
            keys_used_ = after_panel_ = true;
            have_next_ = false;
            job_ = Job::None;
            loaded_ = failed_ = -1;
        }
        const bool quiet = !keyq_.any_held() && now - keyq_.last_at() >= kQuiet;
        if (keys_used_ && quiet && !halted() && now - last_write_ >= kSettle) adopt_panel();
        if (quiet || keyq_.events() == 0) drive(now);
        if (job_ == Job::None && now - read_at_ >= kReadEvery) read_units(), read_at_ = now;
    }

    void drive(uint64_t now) {
        switch (job_) {
        case Job::None:
            pick(now);
            break;
        case Job::Load:
            if (!released_) {
                if (halt_seen_ && !halted()) {
                    released_ = true;
                    released_at_ = now;
                } else if (now - sent_at_ >= kGiveUp) {
                    // a program change for the program already loaded may load nothing: done if the OS shows it
                    if (m_->peek(0x5B25) == 1 && m_->peek(0x5B20) == loading_) finish_load();
                    else job_ = Job::None, failed_ = loading_, loaded_ = -1;
                }
            } else if (halted()) {
                released_ = false;   // a second load (a 2U pair loads its units in turn)
            } else if (now - last_write_ >= kSettle || now - released_at_ >= kMaxRamp) {
                finish_load();
            }
            break;
        case Job::Edit: {
            // the OS draws the entry's page with the old value first, then sets the new one (100-200 ms
            // later) and draws that: done once the value is in RAM and the page drawn after it
            const int u = edit_ / 100, s = edit_ % 100;
            read_units();
            if (!edit_seen_ && units_[u].slot[s].raw == edit_value_) edit_seen_ = now;
            const bool shown = edit_seen_ && now - edit_seen_ >= kStepMin && m_->peek(kSysexBusy) == 0 && selected() == u &&
                               edit_mode() && m_->peek(kEntry) == s + 1 && page_drawn(now);
            if (shown) {
                capture(u, s + 1);
                job_ = Job::None;
            } else if (now - step_at_ >= kEditMax) {
                refused_ = edit_, refused_value_ = edit_value_;
                job_ = Job::None;
            }
            break;
        }
        case Job::Mode: {
            // the OS draws the configuration's page, then sets the bit and draws it again; then the
            // driver takes the panel back to where it was: SELECT, and the unit (or configuration)
            // selected before
            const int u = mode_unit_;
            if (!mode_seen_) {
                if (killing(u) == mode_value_) mode_seen_ = now;
                else if (now - step_at_ >= kEditMax) mode_refused_[u] = mode_value_ ? 1 : 0, job_ = Job::None;
                break;
            }
            if (now - mode_seen_ < kStepMin || m_->peek(kSysexBusy) != 0 || !page_drawn(now)) {
                if (now - step_at_ >= kEditMax + kStepMax) job_ = Job::None;
                break;
            }
            units_[u].kill = killing(u);
            if (++mode_presses_ > 4) job_ = Job::None;
            else if (edit_mode()) press(kKeySelect, now);
            else if (selected() != mode_before_) press(mode_before_ == 2 ? kKeyConfig : mode_before_ ? kKeyB : kKeyA, now);
            else job_ = Job::None;
            break;
        }
        case Job::Bypass: {
            if (!page_drawn(now)) {
                if (now - step_at_ >= kStepMax) bypass_refused_[bypass_unit_] = next_.bypass[bypass_unit_], job_ = Job::None;
                break;
            }
            const int u = bypass_unit_;
            if (!have_next_ || next_.bypass[u] < 0 || bypassed(u) == (next_.bypass[u] > 0)) {
                units_[u].bypass = bypassed(u);
                job_ = Job::None;
            } else if (++bypass_presses_ > 4) {
                bypass_refused_[u] = next_.bypass[u];
                job_ = Job::None;
            } else if (edit_mode()) {
                press(kKeySelect, now);   // out of the edit pages first, where the unit keys switch the page
            } else {
                press(u ? kKeyB : kKeyA, now);   // selects the unit, or toggles its bypass once selected
            }
            break;
        }
        case Job::Survey:
            if (!page_drawn(now)) {
                if (now - step_at_ >= kStepMax) survey_failed_ = true, job_ = Job::None;
            } else if (need_load() || need_edit() >= 0 || need_mode() >= 0 || need_bypass() >= 0) {
                job_ = Job::None;   // newer work first: the reading starts again after it
            } else {
                survey_step(now);
            }
            break;
        }
    }

    // A driver key: down now, up kKeyDown later.
    void press(int code, uint64_t now) {
        m_->key(uint8_t(code), true);
        m_->key(uint8_t(code), false, kKeyDown);
        step_at_ = now;
        awaiting_ = true;
    }
    // The OS has drawn what the last key or message asked for: the keys are delivered, it has sent the
    // panel something since (a busy OS, ramping a unit's mix, can take longer than kStepMin to take a
    // key: without this a second key would go before the first was handled), its panel queue is empty
    // and the link has been quiet for kLinkQuiet.
    bool page_drawn(uint64_t now) const {
        if (now - step_at_ < kStepMin || !m_->keys.empty() || !m_->cpu.sci_rxq.empty() || m_->peek(kTxCount) != 0 ||
            now - link_at_ < kLinkQuiet)
            return false;
        return !awaiting_ || link_at_ > step_at_ || now - step_at_ >= kNoAnswer;
    }

    void pick(uint64_t now) {
        if (need_load()) {
            loading_ = next_.program;
            const uint8_t msg[2] = {0xC0, uint8_t(std::clamp(loading_, 0, 99))};
            m_->midi_in(msg, 2);
            halt_seen_ = released_ = false;
            sent_at_ = now;
            job_ = Job::Load;
            return;
        }
        if (need_offer()) {   // the host's program was loaded already: offer its values now
            offer(false);
            return;
        }
        if (const int u = need_mode(); u >= 0) {   // before the bypass: a unit bypassed at once goes the new way
            mode_unit_ = u;
            mode_value_ = next_.kill[u] > 0;
            mode_seen_ = 0;
            mode_presses_ = 0;
            mode_before_ = std::clamp(selected(), 0, 2);
            send_parameter(kConfigUnit, 4 + u, mode_value_ ? 1 : 0);
            step_at_ = now;
            awaiting_ = true;
            job_ = Job::Mode;
            return;
        }
        if (const int u = need_bypass(); u >= 0) {
            bypass_unit_ = u;
            bypass_presses_ = 0;
            job_ = Job::Bypass;
            step_at_ = now - kStepMin;   // nothing pressed yet: the job's first step decides
            awaiting_ = false;
            return;
        }
        if (const int e = need_edit(); e >= 0) {
            const int u = e / 100, s = e % 100;
            edit_ = e;
            edit_value_ = want_raw(u, s);
            send_parameter(u, s + 1, edit_value_);
            step_at_ = now;
            awaiting_ = true;
            edit_seen_ = 0;
            job_ = Job::Edit;
            return;
        }
        if (may_read(now)) {
            survey_steps_ = 0;
            if (!edit_mode()) unit_before_ = selected();
            job_ = Job::Survey;
            survey_step(now);
        }
    }

    // The OS's SysEx parameter change: command 1, unit, entry, value (16 bits, high byte first) in a
    // 19-byte data block sent as nibble pairs.
    void send_parameter(int u, int entry, int value) {
        const uint8_t data[19] = {1, uint8_t(u), uint8_t(entry), uint8_t((value >> 8) & 0xFF), uint8_t(value & 0xFF)};
        uint8_t msg[6 + 38 + 1] = {0xF0, 0x0F, 0x40, 0x02, uint8_t(m_->peek(kSysexId) & 0x7F), 0x01};
        for (int i = 0; i < 19; i++) msg[6 + 2 * i] = uint8_t(data[i] >> 4), msg[7 + 2 * i] = uint8_t(data[i] & 0x0F);
        msg[44] = 0xF7;
        m_->midi_in(msg, int(sizeof msg));
    }

    // One step of reading the edit pages, once the last key's page is drawn: read the page shown, then
    // the next key. Unit A's entries, then B's, then SELECT back to the preset screen and the unit
    // selected before.
    void survey_step(uint64_t now) {
        if (++survey_steps_ > 4 * kSlots + 16) {   // the OS is not where the driver thinks
            survey_failed_ = true;
            job_ = Job::None;
            return;
        }
        int u = 0;
        while (u < 2 && !any_unread(u)) u++;
        const int sel = selected();
        if (u == 2) {   // all read: leave the edit pages, and select the unit (or configuration) selected before
            if (edit_mode()) press(kKeySelect, now);
            else if (sel != unit_before_) press(unit_before_ == 2 ? kKeyConfig : unit_before_ ? kKeyB : kKeyA, now);
            else survey_due_ = after_panel_ = false, job_ = Job::None;
            return;
        }
        // the other unit's key selects it (from the configuration too), or in the edit pages moves them
        // to it; the selected unit's key would toggle its bypass, so it is never pressed here
        if (sel != u) return press(u ? kKeyB : kKeyA, now);
        if (!edit_mode()) return press(kKeyEdit, now);
        const int e = m_->peek(kEntry);
        if (e >= 1 && e <= units_[u].used && unread(u, e)) capture(u, e);
        int lo, hi;
        if (!any_unread(u, &lo, &hi)) return survey_step(now);
        const bool right = e < lo ? true : e > hi ? false : (e - lo) > (hi - e);
        press(right ? kKeyRight : kKeyLeft, now);
    }

    void finish_load() {
        loaded_ = loading_;
        failed_ = refused_ = -1;
        bypass_refused_[0] = bypass_refused_[1] = mode_refused_[0] = mode_refused_[1] = -1;
        job_ = Job::None;
        panel_list_ = false;
        pages_number_ = loaded_, pages_list_ = 1;
        take_name();
        for (auto& U : units_) U.alg = -1;   // a new program: every page is read again
        read_units();
        survey_failed_ = after_panel_ = false;
        if (need_offer()) offer(false);
    }
    // Offer what the OS holds to the host: after the panel was used (the program when the panel left a
    // 2U preset, the parameters, the bypass), or once the host's own program is loaded (the parameters).
    void offer(bool from_panel) {
        if (!from_panel) offered_for_ = next_.adopt;
        adopt_panel_ = from_panel;
        adopt_program_ = from_panel && !panel_list_ ? loaded_ : -1;
        adopt_serial_++;
    }

    // The preset screen: the name on line 1, "A:<effect> <routing> B:<effect>" on line 2. With the
    // configuration selected the same screen shows the configuration's name.
    bool preset_screen() const {
        const char* l = m_->panel.lcd;
        return l[16] == 'A' && l[17] == ':' && l[24] == 'B' && l[25] == ':';
    }
    void take_name() {
        if (!preset_screen() || selected() == 2) return;
        int n = 16;
        while (n > 0 && m_->panel.lcd[n - 1] == ' ') n--;
        std::memcpy(name_, m_->panel.lcd, size_t(n));
        name_[n] = 0;
    }
    void adopt_panel() {
        keys_used_ = false;
        const int number = m_->peek(0x5B20), list = m_->peek(0x5B25);
        panel_list_ = list != 1;
        take_name();   // a configuration's too: the Program parameter is then not what the unit holds
        if (list == 1 && number <= 99) loaded_ = number;
        if (number != pages_number_ || list != pages_list_) {   // another program: none of its pages is read
            for (auto& U : units_) U.alg = -1;
            pages_number_ = number, pages_list_ = list;
        }
        survey_failed_ = false;
        read_units();
        if (edit_mode() && selected() < 2) capture(selected(), m_->peek(kEntry));
        offer(true);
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
        Shown& p = shown_;
        p.valid = true;
        p.stopped = m_->cpu.stopped;
        p.busy = !idle();
        p.loading = job_ == Job::Load || need_load();
        p.setting = !p.loading && (job_ == Job::Edit || job_ == Job::Mode || job_ == Job::Bypass || need_edit() >= 0 ||
                                   need_mode() >= 0 || need_bypass() >= 0);
        p.reading = !p.loading && !p.setting && (job_ == Job::Survey || may_read(m_->frames));
        p.sysex_off = sysex_off();
        p.read_failed = survey_failed_;
        p.gave_up = failed_ >= 0;
        p.failed = failed_;
        p.refused = refused_;
        p.panel_list = panel_list_;
        std::memcpy(p.lcd, m_->panel.lcd, 32);
        p.led_on = m_->panel.led_on;
        p.led_blink = m_->panel.led_blink;
        p.number = m_->peek(0x5B20);
        p.list = m_->peek(0x5B25);
        p.loaded = loaded_;
        std::memcpy(p.name, name_, sizeof name_);
        std::memcpy(p.unit, units_, sizeof units_);
        p.adopt_panel = adopt_panel_;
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
    std::atomic<float> gain_in_{1.0f}, gain_out_{1.0f};
    // the machine's thread
    Job job_ = Job::None;
    Target next_;
    bool booting_ = false, have_next_ = false, halt_seen_ = false, released_ = false, keys_used_ = false;
    bool panel_list_ = false, survey_due_ = false, survey_failed_ = false, after_panel_ = false;
    int loaded_ = -1, failed_ = -1, loading_ = -1;
    int edit_ = -1, edit_value_ = 0, refused_ = -1, refused_value_ = 0;
    int bypass_unit_ = 0, bypass_presses_ = 0, bypass_refused_[2] = {-1, -1};
    int mode_unit_ = 0, mode_presses_ = 0, mode_before_ = 0, mode_refused_[2] = {-1, -1};
    bool mode_value_ = false, awaiting_ = false;
    int survey_steps_ = 0, unit_before_ = 0;
    int pages_number_ = -1, pages_list_ = -1;   // the program ($5B20, $5B25) the pages were read for
    bool adopt_panel_ = false;
    int adopt_program_ = -1;
    uint32_t adopt_serial_ = 0, offered_for_ = 0;
    uint64_t last_write_ = 0, sent_at_ = 0, released_at_ = 0, knob_off_ = 0, bat_at_ = 0, step_at_ = 0;
    uint64_t link_bytes_ = 0, link_at_ = 0, read_at_ = 0, edit_seen_ = 0, mode_seen_ = 0;
    char name_[17] = {};
    UnitShown units_[2];
    Shown shown_;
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
