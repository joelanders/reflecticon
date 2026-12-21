// H3000 host board ("brain" side): 68A09 memory map, page window, I/O decode, LCD, front panel,
// MIDI ACIA stub, NVRAM, 689 Hz NMI timekeeper, and the per-sample scheduler that interleaves the
// 6809 with the DSP section. Sources: notes/2026-12-17-2330-host-memory-map.md and
// notes/2026-12-17-2330-pal-equations.md (U56 equations), schematic sheets 3, 4, 5, 11.
#pragma once
#include "cpu6809.h"
#include "dsp.hpp"
#include <array>
#include <map>
#include <cstdint>
#include <string>
#include <vector>

class H3000Board : public M6809Bus
{
public:
    H3000Board();
    ~H3000Board();
    H3000Board(const H3000Board &) = delete;
    H3000Board &operator=(const H3000Board &) = delete;

    // ROM images. os = 64K U53 image. Effect sockets 0..3 are the U254 chip selects BP5:4 = 0..3.
    bool load_os(const std::string &path);
    bool load_effect(int chip, const std::string &path);
    void load_nvram(const std::string &path);   // optional; missing file = blank NVRAM
    void save_nvram(const std::string &path) const;
    // The same from memory (the plugin reads the user's files itself). NVRAM: 8 KB, U55.
    bool set_os(const uint8_t *p, size_t n);
    bool set_effect(int chip, const uint8_t *p, size_t n);
    static constexpr size_t kNvramSize = 0x2000;
    void set_nvram(const uint8_t *p, size_t n);
    const uint8_t *nvram() const { return m_nvram.data(); }
    // The PEL boot PROMs: power_on() leaves the model of the loader (dsp.cpp loader_step) unless
    // these are loaded after it (dsp.load_boot_proms / dsp.set_boot_proms).

    void power_on();
    // Run one 44.1 kHz input sample period: 26 E cycles of 6809 (416 CLK2 / 16), then the DSP period.
    void run_sample(const int16_t in[2]);

    // Front panel. Keys are (row, column) in the $8057/$8056 matrix; press() holds a key down.
    void press(int row, int col, bool down);
    // Soft-knob quadrature on $8056 bits 7:6 (bit1 of state = bit7, bit0 = bit6; 1 = high), read by the NMI
    // routine $94CF. Independent of the $8057 key row; keypad presses on columns 6/7 still pull the bits low.
    void set_knob(int state) { m_knob = uint8_t(state & 3); }

    // MIDI (U? 68A50 ACIA at $8300/$8301; OS init $96A8: control $15 = 8N1 /16, $95 = same + receive IRQ).
    // midi_in() queues bytes on the MIDI IN line; they arrive one per 320 us (31250 baud, 10 bits) from the
    // time of the call, set RDRF (or OVRN if the OS hasn't read the last one) and raise IRQ when RIE is on.
    // Bytes the OS transmits ($8301 writes) are appended to midi_out.
    // Never allocates: bytes past kMidiQueue still on the wire are dropped (counted in midi_dropped).
    void midi_in(const uint8_t *bytes, size_t n);
    void trace_cgram(bool on) { m_lcd.trace = on; }
    static constexpr size_t kMidiQueue = 4096, kMidiOut = 4096;
    uint8_t midi_out[kMidiOut] = {};   // the first kMidiOut bytes the OS sent (midi_out_count counts all)
    size_t midi_out_count = 0;
    uint64_t midi_overruns = 0, midi_dropped = 0;
    std::string lcd_text() const;               // two 40-char lines joined by '\n' (ASCII; custom glyphs = '?')
    std::string lcd_text_utf8() const;          // same, with CGRAM glyphs and the A00 ROM upper half as Unicode
    // One LCD character as UTF-8, as lcd_text_utf8() spells it: a user glyph (0-15) by its rows in `cgram` (64 bytes).
    static std::string lcd_char_utf8(uint8_t c, const uint8_t *cgram);
    const uint8_t *lcd_cgram() const { return m_lcd.cgram; }
    const uint8_t *lcd_ddram() const { return m_lcd.ddram; }

    // ---- input level bargraphs (sheet 5 U6/U7 LM3915 + U10/U11 10-LED arrays; sheet 14 U4B/U11B;
    // sheet 4 J12 pins 1/2). Purely analog: the OS has no LED port. Each LM3915 (bar mode, MODE pin 9 = +5 V,
    // RLO = 0 V, RHI = REFOUT) compares the instantaneous "MIX OUT (ALSO VU)" voltage = U4B x7.8 of the
    // pre-emphasised input after the input MDAC with ten thresholds 3 dB apart. See
    // the research note 2026-12-19 bargraphs-and-glyphs. Bits 0-9 = left LED1 (bottom, U6 pin 1) .. LED10 (top,
    // U6 pin 10), bits 10-19 = right (U7). The meter runs every sample, with or without the analog model.
    uint32_t bar_leds_now() const { return m_bar_now; }   // what the comparators show this sample
    // What the eye sees: segments lit at least once in the last complete window of kBarWindow samples
    // (23.2 ms, one panel frame). bar_duty() = fraction of that window a segment was lit (LED brightness).
    uint32_t bar_leds() const { return m_bar_last; }
    float bar_duty(int ch, int seg) const { return m_bar_duty[ch * 10 + seg] / float(kBarWindow); }
    static constexpr int kBarWindow = 1024;
    // LM3915 top threshold in dB re converter full scale for the same (pre-emphasised) signal.
    // RHI = REFOUT = VREF (1 + R12/R11) + IADJ R12 = 1.28 (1 + 1.5K/1K) + 75 uA x 1.5K = 3.31 V (typ.).
    // [GUESS] U4B = 9 Vp-p (4.5 V peak) at converter full scale (the level budget in the analog-path note;
    // the p. 24 text puts 9 Vp-p at U4A, which would rail U4B and pin the meter 20 dB below clip).
    static constexpr float kBarTopDb = -2.67f;   // 20 log10(3.31 / 4.5); LED k (1..10) at kBarTopDb - 3 (10 - k)   // 0x80 bytes: line 1 at 0x00, line 2 at 0x40 // 64 bytes: glyph n = rows [8n..8n+7], bits 4..0

    // ---- analog section (sheets 4, 14, 15). See notes/2026-12-17-2343-levels-and-lcd.md.
    // Fader bus: a write to $8020-$803F clocks BA4..0 + R/W into U63 (74C174) and BD into U64 (74C374).
    // While the $80A6 strobe (U62 Q6 -> U65 G3) is high, U65 (74C138, C/B/A = BA2..0, G2* = BA3,
    // G1* = R/W) pulls one MDAC's CS*/WR* low and that MDAC follows U64 (AD7524/AD7528 are transparent).
    enum MdacSel { MDAC_L_IN = 2, MDAC_R_OUT = 3, MDAC_R_IN = 4, MDAC_L_FB = 5, MDAC_L_OUT = 6, MDAC_R_FB = 7 };
    uint8_t mdac[8][2] = {};     // raw codes [U65 Y output][AD7528 DAC A/B = BA4]; single AD7524s use [n][0]
    struct AnalogGains {
        float in[2];             // input MDAC U3/U10: 0..255/256
        float fb[2];             // feedback MDAC U31/U39 code/256 (before kFbScale/kFbSign)
        float dry[2];            // AD7528 DAC on the "MIX IN" reference (U32 A, U41 B)
        float wet[2];            // AD7528 DAC on the processed reference (U32 B, U41 A)
        bool processed;          // bypass relay K1 energised ($80A1 = 1)
    };
    AnalogGains analog_gains() const;
    // Feedback scale, sheet 14: feedback enters U6A through R66 150K against R17 10K for the filtered input.
    // Was 1/15 (assumed the processed reference sits at the U5 output level). 2026-12-18 (analog-path note): the processed reference VRB equals the dry reference VRA for the
    // same signal (real unit: dry = wet within ~1 dB), and VRA = U4B x7.8 of the U4A output, while the
    // input reaches U6A after the Murata U5 (gain L5). So feedback/input at U6A = (7.8/L5)*(10K/150K)
    // = 0.52/L5. L5 = 0.5 (6 dB, a doubly terminated LC ladder's loss): the service manual's alignment test
    // (below, kOutGain) with the output module's loss the level budget gives (L28 about 0.23, analog-path note)
    // leaves L5 about 0.5; the budget allows 0.52..2.3 for the ratio.
    // Sign: U31+U29C invert; the processed path is non-inverting overall (p.42 text), so
    // kFbSign = -(polarity of U5). [GUESS] U5 non-inverting (LC ladder + buffer) -> -1.
    static constexpr float kMurataInLoss = 0.5f;
    static constexpr float kFbScale = 7.8f / 15.0f / kMurataInLoss, kFbSign = -1.0f;
    // The gain from the converters' level to the output XLRs. The service manual's alignment (p. 16 of the
    // synthxl scan): 102 DUAL SHIFT at 0 cents and 0 ms, all levels 0 dB, a +4 dBm sine in, "the H3000 should
    // have an output of approximately +20 dBm". So the unit gains 16 dB at 0 dB levels and is unity at the -8 dB
    // the OS's reset sets. The int16 units keep converter full scale at the input level's 0 dB = the plugin's
    // +-1.0 (+4 dBm at 0 dB levels sits 1 dB under it, the manual's THD condition), so the processed output
    // (dry and wet, after the mix MDAC) carries the 16 dB; the bypass relay's path stays unity. Was 0 dB, with
    // the masters turned to 0 dB at boot to make up for it (until 2026-12-21).
    static constexpr float kOutGain = 6.3096f;   // +16 dB
    // [GUESS] the dry ("mix") reference and the processed reference are at the same level for the same
    // full-scale signal (p. 24/42 text: 9 Vp-p both sides). U4B R80/R10 on sheet 14 would say x7.8; not used.
    static constexpr float kDryScale = 1.0f;
    // Output of the two AD7528 summers (U29B / U38C) after the bypass relay, in int16 full-scale units.
    // in = the raw converter input (as passed to run_sample), dac = the DAC word now on the output.
    void analog_mix(const int16_t in[2], const int16_t dac[2], float out[2]) const;
    // When true, run_sample() feeds the ADC with in*input MDAC + feedback MDAC * last DAC word (clipped),
    // instead of the raw input. Off by default so existing runs are unchanged.
    bool model_analog_in = false;
    int16_t dac_hold[2] = {0, 0}; // last DAC word per channel, updated at the end of run_sample()

    // ---- analog signal path beyond the MDACs (notes/2026-12-18-0112-analog-path.md) -------------
    // With model_analog_out = true, run_sample() also renders the analog output into analog_out[]:
    //   dry:  in*g_in -> pre-emphasis (U4A) -> [x kDryScale, U4B] -> dry MDAC  --+
    //   wet:  DAC events at their own times -> band-limited ZOH (PCM53) -> deglitch S/H pole (U26/U27B)
    //         -> Murata 9th-order LPF (U28) -> C102 high-pass -> sin(x)/x (U29A) -> wet MDAC --+
    //   sum (U29B) -> de-emphasis (R101/R102/C113) -> out; K1 bypass = raw input.
    // The DAC side runs at 4 x 44.1 kHz. analog_out is delayed by kOutLatency samples (the step
    // reconstruction looks ahead), and the dry path is delayed to match.
    // With model_analog_in = true as well, the ADC word = Murata AA (U5) of the pre-emphasised input + feedback.
    bool model_analog_out = false;
    float analog_out[2] = {0, 0};          // in int16 full-scale units, valid after run_sample()
    static constexpr int kOutLatency = 32; // samples (0.73 ms)

    // ---- a program load through the OS's own code, without the keys (not hardware: the emulator's) ----
    // request_load(n): at the top of the OS's main loop ($856B) the 6809 is sent to a stub the board maps at
    // $4000 (unmapped on the unit) only while it runs. The stub does what the MIDI program-change handler
    // does from the same loop ($A3E4: PSHS A,B,X,Y; the battery RAM's page through $FA7C) and joins it at
    // $A434 with the program number in D: the OS looks the program up ($88BB; a program the ROMs lack is
    // left alone), sets it up ($B069, $9E88) and loads it ($A262) as for a program change or a boot. Back
    // at the stub's end the registers the main loop had are put back and it goes on from $856B.
    // cancel_load() drops a request not started yet; a call that has started runs to its end. A call not back
    // in kCallLimit no longer counts as busy (none has been seen: a watchdog, so nothing waits on it for good).
    void request_load(int program) { m_call_prog = program; }
    void cancel_load() { m_call_prog = -1; }
    bool load_call_running() const { return m_call_state && m_samples - m_call_at < kCallLimit; }
    bool load_call_busy() const { return m_call_prog >= 0 || load_call_running(); }
    uint64_t direct_loads = 0;   // calls back at the stub's end

    M6809 cpu{this};
    DspSection dsp;

    // M6809Bus
    uint8_t read(uint16_t addr) override;
    void write(uint16_t addr, uint8_t data) override;

    // statistics / debug
    uint64_t unmapped_reads = 0, unmapped_writes = 0, rom_writes = 0;
    uint8_t page = 0;            // U51 brain page latch ($8052)
    uint8_t bits = 0;            // U62 LS259 bit latches ($80A0-$80A7)
    std::map<uint16_t, uint64_t> pc_watch; // debug: count arrivals at these PCs (empty = off)
    bool trace_pc = false, trace_mdac = false; // debug prints (stderr); the front end sets them from H3K_* variables

private:
    std::vector<uint8_t> m_os;
    // the load call (request_load)
    static constexpr uint16_t kMainLoop = 0x856B, kStub = 0x4000, kStubDone = 0x4002;
    static constexpr uint64_t kCallLimit = 10 * 44100;   // samples
    int m_call_prog = -1;
    bool m_call_state = false;
    uint64_t m_call_at = 0;   // m_samples when the call started
    uint8_t m_stub[24] = {};
    struct { uint8_t a, b, dp, cc; uint16_t x, y, u, s; } m_call_regs{};
    void call_step();
    std::array<std::vector<uint8_t>, 4> m_effect;
    std::array<uint8_t, 0x2000> m_sram{};   // U54
    std::array<uint8_t, 0x2000> m_nvram{};  // U55
    int m_e_debt = 0;            // E cycles the 6809 ran past the end of the last sample
    uint64_t m_samples = 0;
    // 6850 ACIA state
    uint8_t m_acia_cr = 0x03;               // control register (power-up: treat as master reset)
    uint8_t m_acia_rdr = 0;
    bool m_acia_rdrf = false, m_acia_ovrn = false, m_acia_ovrn_seen = false;
    uint8_t m_midi_q[kMidiQueue] = {};      // bytes still on the wire (ring)
    size_t m_midi_qhead = 0, m_midi_qlen = 0;
    double m_midi_next = 0;                 // sample time at which the next queued byte completes
    bool acia_irq() const { return (m_acia_cr & 0x80) && (m_acia_rdrf || m_acia_ovrn); }
    bool m_nmi_ff = false;       // U213: set by CLK1KS rising edge, cleared by NMI RESET low
    uint8_t m_key_row = 0;       // $8057
    std::array<uint8_t, 8> m_keys{}; // pressed columns per row bit
    uint8_t m_knob = 3;          // quadrature state, 11 at rest
    uint8_t m_fader_addr = 0;    // U63: BA4..0
    bool m_fader_rw = true;      // U63: latched R/W (G1* of U65)
    uint8_t m_fader_data = 0;    // U64
    void fader_update();
    struct AnalogState;                         // filters and delay lines (board.cpp)
    AnalogState *m_an = nullptr;
    void make_analog();                         // builds m_an (board.cpp, where AnalogState is complete)
    void analog_step_in(const int16_t in[2], const AnalogGains &g, int16_t adc[2]);
    void analog_step_out(const int16_t in[2], const AnalogGains &g);

    // LCD (HD44780-compatible 40x2 controller)
    struct Lcd {
        uint8_t ddram[0x80];
        uint8_t cgram[0x40] = {};
        uint8_t addr = 0;
        bool cg = false;         // last address set was CGRAM: data goes there
        bool inc = true, display = true;
        bool trace = false;      // print CGRAM writes (debug)
        void command(uint8_t c);
        void data(uint8_t d);
        uint8_t read_data();
        uint8_t read_status() const { return addr & 0x7F; } // busy = 0
    } m_lcd;

    uint8_t window_read(uint16_t a);
    void window_write(uint16_t a, uint8_t d);
    uint8_t io_read(uint16_t a);
    void io_write(uint16_t a, uint8_t d);
    void set_bit_latch(int q, bool v);

    // input level bargraphs (see bar_leds)
    void init_meter();
    void meter_step(const int16_t in[2], const AnalogGains &g);
    double m_vu_b0 = 1, m_vu_b1 = 0, m_vu_a1 = 0;   // U4A pre-emphasis shelf, |H(0)| = 1 (set in the constructor)
    double m_vu_z[2] = {0, 0};
    double m_bar_thr[10] = {};                       // LED1..10 thresholds in int16 units
    uint32_t m_bar_now = 0, m_bar_last = 0;
    uint16_t m_bar_on[20] = {}, m_bar_duty[20] = {};
    int m_bar_n = 0;
};
