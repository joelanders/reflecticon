// H3000 host board model. See board.hpp. Modelling guesses are marked [GUESS].
#include "board.hpp"
#include "lcd_a00.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

static std::vector<uint8_t> slurp(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

H3000Board::H3000Board()
{
    std::memset(m_lcd.ddram, ' ', sizeof m_lcd.ddram);
    m_nvram.fill(0xFF); // [GUESS] blank NVRAM reads as erased; all-zero NVRAM sends the record compaction into a 64K copy
    init_meter();
}

bool H3000Board::load_os(const std::string &path)
{
    m_os = slurp(path);
    return m_os.size() == 0x10000;
}

bool H3000Board::load_effect(int chip, const std::string &path)
{
    m_effect.at(chip) = slurp(path);
    return !m_effect[chip].empty();
}

void H3000Board::load_nvram(const std::string &path)
{
    auto v = slurp(path);
    if (v.size() == m_nvram.size()) std::memcpy(m_nvram.data(), v.data(), v.size());
}

bool H3000Board::set_os(const uint8_t *p, size_t n)
{
    m_os.assign(p, p + n);
    return n == 0x10000;
}

bool H3000Board::set_effect(int chip, const uint8_t *p, size_t n)
{
    m_effect.at(size_t(chip)).assign(p, p + n);
    return n > 0;
}

void H3000Board::set_nvram(const uint8_t *p, size_t n)
{
    if (n == m_nvram.size()) std::memcpy(m_nvram.data(), p, n);
}

void H3000Board::save_nvram(const std::string &path) const
{
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char *>(m_nvram.data()), m_nvram.size());
}

void H3000Board::power_on()
{
    page = 0;
    bits = 0;              // LS259 cleared by RESET (sheet 4): PEL reset held, NMI reset low
    m_nmi_ff = false;
    m_e_debt = 0;
    for (int q = 0; q < 8; q++) set_bit_latch(q, false);
    make_analog();   // here, not on the first sample (the plugin runs samples on the audio thread)
    m_call_prog = -1;
    m_call_state = false;
    cpu.reset();
}

// request_load: into the stub at the top of the main loop, out of it at its end
void H3000Board::call_step()
{
    if (!m_call_state) {
        if (cpu.pc != kMainLoop) return;
        const uint16_t n = uint16_t(m_call_prog);
        const uint8_t stub[] = {
            0x8D, 0x03,               // 4000 BSR  $4005
            0x20, 0xFE,               // 4002 BRA  *         (kStubDone: the board takes over here)
            0x12,                     // 4004 NOP
            0x34, 0x36,               // 4005 PSHS A,B,X,Y   as $A3E4
            0xC6, 0xA0,               // 4007 LDB  #$A0      the battery RAM's page
            0xBD, 0xFA, 0x7C,         // 4009 JSR  $FA7C     (leaves the old page on the stack for $FA96)
            0xCC, uint8_t(n >> 8), uint8_t(n),   // 400C LDD #n
            0x7E, 0xA4, 0x34,         // 400F JMP  $A434     ... PULS A,B,X,Y; RTS to $4002
        };
        static_assert(sizeof stub <= sizeof m_stub);
        std::memcpy(m_stub, stub, sizeof stub);
        m_call_regs = {cpu.a, cpu.b, cpu.dp, cpu.cc, cpu.x, cpu.y, cpu.u, cpu.s};
        m_call_state = true;
        m_call_at = m_samples;
        m_call_prog = -1;
        cpu.pc = kStub;
        return;
    }
    if (cpu.pc != kStubDone) return;
    cpu.a = m_call_regs.a, cpu.b = m_call_regs.b, cpu.dp = m_call_regs.dp, cpu.cc = m_call_regs.cc;
    cpu.x = m_call_regs.x, cpu.y = m_call_regs.y, cpu.u = m_call_regs.u, cpu.s = m_call_regs.s;
    cpu.pc = kMainLoop;
    m_call_state = false;
    direct_loads++;
}

// ---------------------------------------------------------------- memory map (U56 PAL)
uint8_t H3000Board::read(uint16_t a)
{
    if (a < 0x4000) return window_read(a);
    if (a < 0x6000) {
        if (m_call_state && a - kStub < sizeof m_stub) return m_stub[a - kStub];   // request_load's stub
        unmapped_reads++;
        return 0xFF;   // PAL selects U54 but CS2 = BA13 (sheet 3)
    }
    if (a < 0x8000) return m_sram[a & 0x1FFF];
    if (a < 0x8400) return io_read(a);
    return m_os[a & 0x7FFF];                             // U52: A15 = 0, A14 = BA14 outside the window
}

void H3000Board::write(uint16_t a, uint8_t d)
{
    if (a < 0x4000) { window_write(a, d); return; }
    if (a < 0x6000) { unmapped_writes++; return; }
    if (a < 0x8000) { m_sram[a & 0x1FFF] = d; return; }
    if (a < 0x8400) { io_write(a, d); return; }
    rom_writes++;
}

// Window 0000-3FFF. BP7..5 pick the device (PAL U56); BP3..0 drive ROM A14-A17 via U52.
uint8_t H3000Board::window_read(uint16_t a)
{
    const int sel = page >> 5;
    if (!(page & 0x80)) {
        if (page & 0x40) { unmapped_reads++; return 0xFF; }  // J15 expansion, not fitted
        const auto &rom = m_effect[(page >> 4) & 3];
        size_t off = (size_t(page & 0x0F) << 14) | a;
        if (rom.empty()) return 0xFF;
        return rom[off % rom.size()];                        // smaller parts ignore the top page bits
    }
    switch (sel) {
    case 4: unmapped_reads++; return 0xFF;                   // brain-address latch is write-only
    case 5: return (a & 0x2000) ? 0xFF : m_nvram[a & 0x1FFF]; // [GUESS] NVRAM CS2/jumpers: 0000-1FFF only
    case 6: return (a & 0x2000) ? m_sram[a & 0x1FFF] : 0xFF; // U54 CS2 = BA13
    default: return m_os[((size_t(page & 3) << 14) | a) & 0xFFFF];
    }
}

void H3000Board::window_write(uint16_t a, uint8_t d)
{
    if (!(page & 0x80)) { rom_writes++; return; }
    switch (page >> 5) {
    case 4: dsp.brain_addr_write(page, a, d); return;
    case 5: if (!(a & 0x2000)) m_nvram[a & 0x1FFF] = d; return;
    case 6: if (a & 0x2000) m_sram[a & 0x1FFF] = d; return;
    default: rom_writes++; return;
    }
}

// ---------------------------------------------------------------- I/O (U60/U61/U62/U66)
uint8_t H3000Board::io_read(uint16_t a)
{
    if ((a & 0x0300) == 0x0300) {                 // ACIA: CS0 = BA9, CS1 = BA8
        if (!(a & 1)) {                           // status: RDRF b0, TDRE b1 (always empty), OVRN b5, IRQ b7
            if (m_acia_ovrn) m_acia_ovrn_seen = true;
            return uint8_t((m_acia_rdrf ? 0x01 : 0) | 0x02 | (m_acia_ovrn ? 0x20 : 0) | (acia_irq() ? 0x80 : 0));
        }
        m_acia_rdrf = false;                      // data read clears RDRF, and OVRN if status was read first
        if (m_acia_ovrn_seen) { m_acia_ovrn = false; m_acia_ovrn_seen = false; }
        return m_acia_rdr;
    }
    if (a & 0x0200) { unmapped_reads++; return 0xFF; } // U60 E1* = BA9
    switch ((a >> 5) & 7) {                       // U60 select = BA7..5
    case 0: return dsp.brain_port_read(a);
    case 2:
        if (!(a & 0x10)) break;                   // U61 E3 = BA4, E1* = BA3
        if (a & 0x08) break;
        switch (a & 7) {
        case 0: return dsp.read_pel_high();
        case 1: return dsp.read_pel_low();
        case 3: return dsp.read_status_quick();
        case 6: {                                 // switch read (front panel U5); idle = all high
            uint8_t v = uint8_t(0x3F | (m_knob << 6)); // knob bits 7:6 do not depend on the row drive
            for (int r = 0; r < 8; r++)
                if (m_key_row & (1 << r)) v &= uint8_t(~m_keys[r]);
            return v;
        }
        default: break;
        }
        break;
    case 3:                                       // LCD: BA1 = RS, the odd byte carries the status
        // U215 clocks U63 on display accesses too (sheet 4): RS = U63 Q(BA1), R/W = U63 Q(R/W).
        m_fader_addr = a & 0x1F; m_fader_rw = true; fader_update();
        if (a & 2) {
            if (!(a & 1)) return m_lcd.cg ? m_lcd.cgram[m_lcd.addr & 0x3F] : m_lcd.ddram[m_lcd.addr & 0x7F];
            return m_lcd.read_data();             // [GUESS] as for writes, only the odd byte moves the address
        }
        return m_lcd.read_status();
    default: break;
    }
    unmapped_reads++;
    return 0xFF;
}

void H3000Board::io_write(uint16_t a, uint8_t d)
{
    if ((a & 0x0300) == 0x0300) {                 // ACIA
        if (a & 1) { if (midi_out_count < kMidiOut) midi_out[midi_out_count] = d; midi_out_count++; return; } // transmit (TDRE always empty)
        m_acia_cr = d;
        if ((d & 3) == 3) { m_acia_rdrf = m_acia_ovrn = m_acia_ovrn_seen = false; } // master reset
        return;
    }
    if (a & 0x0200) { unmapped_writes++; return; }
    switch ((a >> 5) & 7) {
    case 0: dsp.brain_port_write(a, d); return;
    case 1:                                       // fader bus: U63 <- BA4..0, R/W; U64 <- BD (sheet 4)
        m_fader_addr = a & 0x1F; m_fader_rw = false; m_fader_data = d;
        fader_update();
        return;
    case 2:
        if (!(a & 0x10) || (a & 0x08)) break;
        switch (a & 7) {
        case 2: page = d; return;
        case 4: return;                           // LCD contrast
        case 5: dsp.reset_pel_firq(); return;
        case 7: m_key_row = d; return;
        default: break;
        }
        break;
    case 3:
        // The OS writes each LCD byte twice (STD with A = B to the even then the odd address);
        // [GUESS] U223 turns the pair into one E pulse, so act on the odd byte only.
        m_fader_addr = a & 0x1F; m_fader_rw = false; fader_update(); // U63 is clocked, U64 is not
        if (!(a & 1)) return;
        if (a & 2) m_lcd.data(d); else m_lcd.command(d);
        return;
    case 4: dsp.fasthand_write(a); return;        // FASTHAND clock (unused by 2.16)
    case 5: set_bit_latch(a & 7, d & 1); return;
    case 7: return;                               // expansion I/O (Timesqueeze), not fitted
    default: break;
    }
    unmapped_writes++;
}

void H3000Board::set_bit_latch(int q, bool v)
{
    bits = uint8_t((bits & ~(1 << q)) | (v << q));
    switch (q) {
    case 2: dsp.set_pel_reset(!v); break;          // 0 = held in reset (note's inferred polarity)
    case 3: dsp.set_bioz_enable(v); break;
    case 4: case 5: dsp.set_freq_select((bits >> 4) & 1, (bits >> 5) & 1); break;
    case 6: fader_update(); break;                 // FADER STROBE ADDRESS HOLD -> U65 G3
    case 7: if (!v) m_nmi_ff = false; break;       // NMI RESET low clears U213
    default: break;
    }
}

// ---------------------------------------------------------------- scheduler
void H3000Board::run_sample(const int16_t in[2])
{
    // CLK1KS = U144 Q5 = CLK1S / 64 (sheet 11): 689 Hz. U213 sets on its rising edge; NMI = Q*.
    if ((m_samples & 63) == 32 && !m_nmi_ff && (bits & 0x80)) {
        m_nmi_ff = true;
        cpu.nmi_edge();
    }
    cpu.set_firq(dsp.firq_asserted());
    // MIDI IN: one byte completes every 320 us (14.112 samples).
    while (m_midi_qlen && m_midi_next <= double(m_samples)) {
        if ((m_acia_cr & 3) != 3) {
            if (m_acia_rdrf) { m_acia_ovrn = true; midi_overruns++; }
            else { m_acia_rdr = m_midi_q[m_midi_qhead]; m_acia_rdrf = true; }
        }
        m_midi_qhead = (m_midi_qhead + 1) % kMidiQueue;
        m_midi_qlen--;
        m_midi_next += 44100.0 * 320e-6;
    }
    cpu.set_irq(dsp.irq_asserted() || acia_irq()); // U83 Q0 via U69, wire-ORed with the ACIA's open-drain IRQ [GUESS]
    int budget = 26 - m_e_debt;
    while (budget > 0) {
        budget -= cpu.step();
        if (m_call_prog >= 0 || m_call_state) call_step();
        if (!pc_watch.empty()) { auto it = pc_watch.find(cpu.pc); if (it != pc_watch.end()) { if (it->second++ < 200 && trace_pc) fprintf(stderr, "t=%.3f pc=%04X A=%02X B=%02X X=%04X Y=%04X U=%04X S=%04X page=%02X\n", m_samples / 44100.0, cpu.pc, cpu.a, cpu.b, cpu.x, cpu.y, cpu.u, cpu.s, page); } }
    }
    m_e_debt = -budget;
    if (model_analog_in || model_analog_out) {
        // ADC = input level (+ Murata AA of the pre-emphasis with model_analog_out) + feedback (model_analog_in)
        const AnalogGains g = analog_gains();
        int16_t adc[2];
        analog_step_in(in, g, adc);
        dsp.run_sample(adc);
        if (model_analog_out) analog_step_out(in, g);
    } else {
        dsp.run_sample(in);
    }
    meter_step(in, analog_gains());
    if (!dsp.left_out.empty()) dac_hold[0] = dsp.left_out.back().value;
    if (!dsp.right_out.empty()) dac_hold[1] = dsp.right_out.back().value;
    m_samples++;
}

// ---------------------------------------------------------------- fader bus / MDACs (sheets 4, 14, 15)
// U65 74C138: G3 = $80A6 strobe, G2* = U63 Q(BA3), G1* = U63 Q(R/W); C/B/A = BA2..0.
// Y2 L LVL IN (U3), Y3 R OUT LVL (U41 AD7528), Y4 R LVL IN (U10), Y5 L FB (U31), Y6 L OUT LVL (U32 AD7528),
// Y7 R FB (U39); Y0/Y1 not connected ($8020 is the OS's parking address). BA4 = L/R OUT SELECT = 7528 DACA/DACB*.
// The MDACs' CS* and WR* are tied together, so the selected one is transparent while the strobe is high.
void H3000Board::fader_update()
{
    if (!(bits & 0x40) || (m_fader_addr & 0x08) || m_fader_rw) return;
    const int sel = m_fader_addr & 7;
    const int ab = (sel == MDAC_L_OUT || sel == MDAC_R_OUT) ? (m_fader_addr >> 4) & 1 : 0;
    if (mdac[sel][ab] != m_fader_data && trace_mdac)
        fprintf(stderr, "t=%.4f MDAC Y%d%s <- %02X  (pc=%04X)\n", m_samples / 44100.0, sel,
                ab ? "B" : (sel == 3 || sel == 6 ? "A" : ""), m_fader_data, cpu.pc);
    mdac[sel][ab] = m_fader_data;
}

H3000Board::AnalogGains H3000Board::analog_gains() const
{
    AnalogGains g;
    g.in[0] = mdac[MDAC_L_IN][0] / 256.f;
    g.in[1] = mdac[MDAC_R_IN][0] / 256.f;
    g.fb[0] = mdac[MDAC_L_FB][0] / 256.f;
    g.fb[1] = mdac[MDAC_R_FB][0] / 256.f;
    // Sheet 15: U32 VRA = LEFT MIX IN, VRB = processed; U41 is wired the other way (VRB = RIGHT MIX IN).
    g.dry[0] = mdac[MDAC_L_OUT][0] / 256.f;
    g.wet[0] = mdac[MDAC_L_OUT][1] / 256.f;
    g.dry[1] = mdac[MDAC_R_OUT][1] / 256.f;
    g.wet[1] = mdac[MDAC_R_OUT][0] / 256.f;
    g.processed = bits & 0x02;   // $80A1 relay drive: Q20 energises K1; de-energised (power off) = bypass
    return g;
}

void H3000Board::analog_mix(const int16_t in[2], const int16_t dac[2], float out[2]) const
{
    const AnalogGains g = analog_gains();
    for (int c = 0; c < 2; c++) {
        if (!g.processed) { out[c] = in[c]; continue; }   // K1 routes the XLR input straight to the output
        // Dry = U4B "MIX OUT", taken after the input MDAC and before the feedback summer U6A (sheet 14).
        out[c] = kOutGain * (kDryScale * in[c] * g.in[c] * g.dry[c] + dac[c] * g.wet[c]);
    }
}

void H3000Board::press(int row, int col, bool down)
{
    if (down) m_keys.at(row) |= uint8_t(1 << col);
    else m_keys.at(row) &= uint8_t(~(1 << col));
}

std::string H3000Board::lcd_text() const
{
    std::string s;
    for (int i = 0; i < 40; i++) s += char(m_lcd.ddram[i] >= 32 && m_lcd.ddram[i] < 127 ? m_lcd.ddram[i] : '?');
    s += '\n';
    for (int i = 0; i < 40; i++) s += char(m_lcd.ddram[0x40 + i] >= 32 && m_lcd.ddram[0x40 + i] < 127 ? m_lcd.ddram[0x40 + i] : '?');
    return s;
}

// HD44780 instruction set (only what a 40x2 text display needs, plus CGRAM).
void H3000Board::Lcd::command(uint8_t c)
{
    if (c & 0x80) { addr = c & 0x7F; cg = false; return; }  // set DDRAM address
    if (c & 0x40) { addr = c & 0x3F; cg = true; return; }   // set CGRAM address
    if (c & 0x20) return;                                    // function set
    if (c & 0x10) return;                                    // cursor/display shift
    if (c & 0x08) { display = c & 4; return; }               // display on/off
    if (c & 0x04) { inc = c & 2; return; }                   // entry mode
    if (c & 0x02) { addr = 0; cg = false; return; }          // return home
    if (c & 0x01) { std::memset(ddram, ' ', sizeof ddram); addr = 0; cg = false; inc = true; }
}

void H3000Board::Lcd::data(uint8_t d)
{
    if (cg) {
        if (trace) fprintf(stderr, "CGRAM[%02X] <- %02X\n", addr & 0x3F, d);
        cgram[addr & 0x3F] = d & 0x1F;
        addr = uint8_t((addr + (inc ? 1 : -1)) & 0x3F);
        return;
    }
    ddram[addr & 0x7F] = d;
    addr = uint8_t((addr + (inc ? 1 : -1)) & 0x7F);
}

uint8_t H3000Board::Lcd::read_data()
{
    uint8_t v;
    if (cg) { v = cgram[addr & 0x3F]; addr = uint8_t((addr + (inc ? 1 : -1)) & 0x3F); }
    else { v = ddram[addr & 0x7F]; addr = uint8_t((addr + (inc ? 1 : -1)) & 0x7F); }
    return v;
}

// ---------------------------------------------------------------- LCD text as UTF-8
// Custom glyphs (codes 0-7, aliased at 8-15) are named by the CGRAM slot the 2.16 OS loads each into; the other
// slots fall back to a block-element guess from how many pixels are lit.
static std::string utf8(uint32_t cp)
{
    std::string s;
    if (cp < 0x80) s += char(cp);
    else if (cp < 0x800) { s += char(0xC0 | (cp >> 6)); s += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { s += char(0xE0 | (cp >> 12)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
    else {
        s += char(0xF0 | (cp >> 18)); s += char(0x80 | ((cp >> 12) & 0x3F));
        s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F));
    }
    return s;
}

static uint32_t glyph_codepoint(int slot, const uint8_t *g)
{
    int lit = 0;
    for (int r = 0; r < 8; r++) for (int b = 0; b < 5; b++) lit += (g[r] >> b) & 1;
    if (lit == 0) return ' ';
    // The 2.16 OS loads five glyphs at boot, into CGRAM 0-4 (LCD codes 08-0C; see the levels-and-lcd note):
    // what each is for, by slot.
    switch (slot) {
    case 0: return 0x2768;   // selected soft key "(" -> MEDIUM LEFT PARENTHESIS ORNAMENT
    case 1: return 0x2769;   // selected soft key ")" -> MEDIUM RIGHT PARENTHESIS ORNAMENT
    case 2: return 0x258C;   // left three columns    -> LEFT HALF BLOCK
    case 3: return 0x2590;   // right three columns   -> RIGHT HALF BLOCK
    case 4: return 0x1FBC5;  // a stick figure        -> STICK FIGURE (legacy computing)
    }
    return lit > 30 ? 0x2588 : lit > 15 ? 0x2593 : 0x2591;  // full / dark / light shade
}

std::string H3000Board::lcd_char_utf8(uint8_t c, const uint8_t *cgram)
{
    if (c < 16) return utf8(glyph_codepoint(c & 7, &cgram[(c & 7) * 8]));
    return h3000::a00_utf8(c);
}

std::string H3000Board::lcd_text_utf8() const
{
    std::string s;
    for (int line = 0; line < 2; line++) {
        if (line) s += '\n';
        for (int i = 0; i < 40; i++) s += lcd_char_utf8(m_lcd.ddram[line * 0x40 + i], m_lcd.cgram);
    }
    return s;
}

// ================================================================ analog signal path (sheets 14, 15)
// Component values and derivations: notes/2026-12-18-0112-analog-path.md. Every stage is normalised to
// |H(0)| = 1 with its sign dropped: absolute levels stay with the MDAC codes, kDryScale and the int16 words,
// and polarity is handled once (kFbSign; the output is non-inverting, p.42).
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kFs = 44100.0;
constexpr int kOver = 4;                     // DAC side runs at 4 x 44.1 kHz
constexpr double kClk1PerSample = 832.0;     // 36.6912 MHz / 44.1 kHz (dsp.cpp)

// Analog section (B2 s^2 + B1 s + B0) / (A2 s^2 + A1 s + A0) -> digital, bilinear with the frequency
// axis matched at fp (Hz). For first-order sections pass B2 = A2 = 0.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    static Biquad bilinear(double B2, double B1, double B0, double A2, double A1, double A0, double fp, double fs)
    {
        const double w = 2 * kPi * fp, K = w / std::tan(w / (2 * fs));
        const double K2 = K * K;
        const double a0 = A2 * K2 + A1 * K + A0;
        Biquad q;
        q.b0 = (B2 * K2 + B1 * K + B0) / a0;
        q.b1 = (2 * B0 - 2 * B2 * K2) / a0;
        q.b2 = (B2 * K2 - B1 * K + B0) / a0;
        q.a1 = (2 * A0 - 2 * A2 * K2) / a0;
        q.a2 = (A2 * K2 - A1 * K + A0) / a0;
        return q;
    }
    double tick(double x)                    // transposed direct form II
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

struct Chain {
    std::vector<Biquad> s;
    double tick(double x) { for (auto &q : s) x = q.tick(x); return x; }
    void add(const Chain &c) { s.insert(s.end(), c.s.begin(), c.s.end()); }
};

// First-order shelf (1 + s/wz) / (1 + s/wp). Pole by impulse invariance, numerator set so |H| matches the
// analog response at DC and at Nyquist (Vicanek's matched first-order method): within ~0.2 dB of the analog
// curve to 20 kHz at 44.1 kHz, where a bilinear transform would bend the shelf by up to 2.6 dB.
Chain shelf(double fz, double fp, double fs)
{
    const double wz = 2 * kPi * fz, wp = 2 * kPi * fp, wn = kPi * fs;
    const double hn = (wp / wz) * std::sqrt((wn * wn + wz * wz) / (wn * wn + wp * wp));
    const double p = std::exp(-wp / fs);
    Biquad q;
    q.a1 = -p;
    q.b0 = ((1 - p) + hn * (1 + p)) / 2;
    q.b1 = ((1 - p) - hn * (1 + p)) / 2;
    Chain c; c.s.push_back(q); return c;
}

Chain lowpass1(double fc, double fs) { Chain c; c.s.push_back(Biquad::bilinear(0, 0, 1, 0, 1 / (2 * kPi * fc), 1, fc, fs)); return c; }
Chain highpass1(double fc, double fs) { Chain c; c.s.push_back(Biquad::bilinear(0, 1 / (2 * kPi * fc), 0, 0, 1 / (2 * kPi * fc), 1, fc, fs)); return c; }

// n-th order Butterworth low-pass, cutoff fc pre-warped.
Chain butterworth(int n, double fc, double fs)
{
    Chain c;
    const double w = 2 * kPi * fc;
    for (int k = 0; k < n / 2; k++) {
        const double zeta = std::sin((2 * k + 1) * kPi / (2 * n));
        c.s.push_back(Biquad::bilinear(0, 0, w * w, 1, 2 * zeta * w, w * w, fc, fs));
    }
    if (n & 1) c.s.push_back(Biquad::bilinear(0, 0, w, 0, 1, w, fc, fs));
    return c;
}

// ---- stages from the component values
// Pre-emphasis U4A (sheet 14): Rin = R14 15K || (R15 4.75K + C12 3.3nF), Rf = R16 12K (|| C13 100 pF, pole at
// 133 kHz, left out: -0.1 dB at 20 kHz). DC gain -0.8, HF shelf +12.4 dB: zero 1/(2pi C12 (R14+R15)) = 2442 Hz,
// pole 1/(2pi C12 R15) = 10153 Hz.
Chain pre_emphasis(double fs)
{
    const double C12 = 3.3e-9, R14 = 15e3, R15 = 4.75e3;
    return shelf(1 / (2 * kPi * C12 * (R14 + R15)), 1 / (2 * kPi * C12 * R15), fs);
}
// De-emphasis (sheet 15): R101 10K series, shunt R102 1.58K + C113 10 nF, loaded by R108 11K into U33B's
// virtual ground. Thevenin R = R101 || R108. Pole 1/(2pi C113 (R102 + R101||R108)) = 2334 Hz, zero
// 1/(2pi C113 R102) = 10073 Hz, HF shelf -12.7 dB. (C115 33 pF || R107 30K: pole at 161 kHz, left out.)
Chain de_emphasis(double fs)
{
    const double R101 = 10e3, R102 = 1.58e3, R108 = 11e3, C113 = 10e-9;
    const double Rth = R101 * R108 / (R101 + R108);
    return shelf(1 / (2 * kPi * C113 * R102), 1 / (2 * kPi * C113 * (R102 + Rth)), fs);
}
// [GUESS] Murata 9th-order LPFs (U5 unmarked, U28 "AFL811WF"): no datasheet found. Modelled as a 9th-order
// Butterworth with -3 dB at 20 kHz (CD-era anti-alias parts pass 20 kHz; real unit flat to 16 kHz).
constexpr double kMurataFc = 20000.0;
// sin(x)/x corrector U29A (sheet 15): non-inverting, R97 4.3K to ground, feedback R96 13.7K in parallel with a
// bridged T (C105 1 nF out->m, C104 1 nF m->in-, R98 2.2K m->ground). Node analysis with Y = sC:
//   H = [Y^2 + Y(2(G96+G97) + G98) + (G96+G97) G98] / [Y^2 + 2 G96 Y + G96 G98]
// DC gain 1 + R96/R97 = 4.19 (normalised out), 1 at HF; the denominator resonates at 29 kHz (zeta 0.40),
// giving the "gentle boost". Drawn values used; the "theoretical" note says C104 = C105 = 1200 pF, R98 = 1.5K.
Chain sinx_corrector(double fs)
{
    const double C = 1e-9, G96 = 1 / 13.7e3, G97 = 1 / 4.3e3, G98 = 1 / 2.2e3;
    const double B2 = C * C, B1 = C * (2 * (G96 + G97) + G98), B0 = (G96 + G97) * G98;
    const double A2 = C * C, A1 = C * 2 * G96, A0 = G96 * G98;
    const double f0 = std::sqrt(A0 / A2) / (2 * kPi);
    Chain c; c.s.push_back(Biquad::bilinear(B2 / B0 * A0, B1 / B0 * A0, A0, A2, A1, A0, f0, fs)); return c;
}
// Deglitcher U26A/U27B (sheet 15): R90 2.2K in, R91 2.2K feedback to the switch node, C96 1200 pF integrator.
// While tracking: -1 with a pole at 1/(2pi R91 C96) = 60.3 kHz.
constexpr double kDeglitchFc = 1 / (2 * kPi * 2.2e3 * 1.2e-9);
// Coupling C102 10 uF into R95 10K (sheet 15): high-pass at 1.59 Hz. The dry path is DC-coupled from U4A to U32.
constexpr double kC102Fc = 1 / (2 * kPi * 10e-6 * 10e3);

// Band-limited zero-order hold: steps at arbitrary times rendered with an integrated Kaiser-windowed sinc
// (cut-off 21 kHz, half-width kHalf fine samples), so each DAC keeps its own rate and sinc roll-off.
constexpr int kHalf = H3000Board::kOutLatency * kOver; // fine samples each side
constexpr int kRes = 64;                     // table points per fine sample
struct BlepTable {
    std::vector<double> b;                   // b[i] = integral of the kernel up to x = i/kRes - kHalf
    BlepTable()
    {
        const int n = 2 * kHalf * kRes + 1;
        const double fc = 21000.0 / (kFs * kOver), beta = 8.0;
        auto bessel_i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 40; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; };
        std::vector<double> h(n);
        for (int i = 0; i < n; i++) {
            const double x = double(i) / kRes - kHalf, r = x / kHalf;
            const double sinc = x == 0 ? 2 * fc : std::sin(2 * kPi * fc * x) / (kPi * x);
            h[i] = sinc * bessel_i0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / bessel_i0(beta);
        }
        b.assign(n, 0);
        for (int i = 1; i < n; i++) b[i] = b[i - 1] + 0.5 * (h[i] + h[i - 1]);
        const double tot = b[n - 1];
        for (auto &v : b) v /= tot;
    }
    double at(double x) const                // x in fine samples, relative to the step
    {
        if (x <= -kHalf) return 0;
        if (x >= kHalf) return 1;
        const double p = (x + kHalf) * kRes;
        const int i = int(p);
        const double f = p - i;
        return b[i] + f * (b[i + 1] - b[i]);
    }
};
const BlepTable &blep() { static const BlepTable t; return t; }

struct Staircase {
    struct Step { double t; double d; };     // t in fine samples
    std::vector<Step> steps = std::vector<Step>(256);   // capacity kept: erase/push never reallocate below it
    double settled = 0, last = 0;
    Staircase() { steps.clear(); }
    void push(double t, double v) { if (v != last) { steps.push_back({t, v - last}); last = v; } }
    double render(double m)
    {
        size_t drop = 0;
        while (drop < steps.size() && steps[drop].t <= m - kHalf) settled += steps[drop++].d;
        if (drop) steps.erase(steps.begin(), steps.begin() + long(drop));
        double y = settled;
        const BlepTable &tb = blep();
        for (const auto &s : steps) y += s.d * tb.at(m - s.t);
        return y;
    }
};

} // namespace

struct H3000Board::AnalogState {
    Chain pre[2], aa[2], dac[2], de[2];
    Staircase stair[2];
    struct Delayed { float dry_mix[2], wet_gain[2], raw[2]; bool processed; };
    std::vector<Delayed> ring = std::vector<Delayed>(kOutLatency + 1, Delayed{{0, 0}, {0, 0}, {0, 0}, false});
    size_t pos = 0;
    double pre_out[2] = {0, 0};
    AnalogState()
    {
        blep();   // build the shared table now, not on the audio thread
        const double fo = kFs * kOver;
        for (int c = 0; c < 2; c++) {
            pre[c] = pre_emphasis(kFs);
            aa[c] = butterworth(9, kMurataFc, kFs);
            dac[c] = lowpass1(kDeglitchFc, fo);
            dac[c].add(butterworth(9, kMurataFc, fo));
            dac[c].add(highpass1(kC102Fc, fo));
            dac[c].add(sinx_corrector(fo));
            de[c] = de_emphasis(kFs);
        }
    }
};

H3000Board::~H3000Board() { delete m_an; }
void H3000Board::make_analog() { if (!m_an) m_an = new AnalogState; }

// ADC side: U4A pre-emphasis, Murata U5, then the U6A summer adds the feedback MDAC's share of the
// processed reference. Feedback uses the last DAC word (grid-held, unfiltered): the reconstruction filters are
// flat within ~1 dB to 16 kHz and the step renderer's look-ahead would add kOutLatency to the loop.
void H3000Board::analog_step_in(const int16_t in[2], const AnalogGains &g, int16_t adc[2])
{
    for (int c = 0; c < 2; c++) {
        const double p = m_an->pre[c].tick(in[c] * g.in[c]);
        m_an->pre_out[c] = p;
        // Without model_analog_out (no de-emphasis on the output) the ADC side stays the plain level model.
        const double x = model_analog_out ? m_an->aa[c].tick(p) : in[c] * g.in[c];
        double v = model_analog_in ? x + kFbSign * kFbScale * g.fb[c] * dac_hold[c] : in[c];
        v = v > 32767. ? 32767. : v < -32768. ? -32768. : v;
        adc[c] = int16_t(std::lrint(v));
    }
}

// DAC side for the sample period just run: render the step signal at 4 x 44.1 kHz up to kOutLatency samples
// ago, filter, decimate, mix with the matching delayed dry sample, de-emphasise.
void H3000Board::analog_step_out(const int16_t in[2], const AnalogGains &g)
{
    AnalogState &a = *m_an;
    const auto *ev = &dsp.left_out;
    for (int c = 0; c < 2; c++, ev = &dsp.right_out)
        for (const auto &e : *ev) a.stair[c].push(double(e.t_clk1) * kOver / kClk1PerSample, e.value);
    // this period's inputs go into the delay line; the oldest entry lines up with the wet sample rendered now
    AnalogState::Delayed &d = a.ring[a.pos];
    for (int c = 0; c < 2; c++) {
        d.dry_mix[c] = float(kDryScale * a.pre_out[c] * g.dry[c]);
        d.wet_gain[c] = g.wet[c];
        d.raw[c] = in[c];
    }
    d.processed = g.processed;
    a.pos = (a.pos + 1) % a.ring.size();
    const AnalogState::Delayed &old = a.ring[a.pos];
    // fine time of the end of period n - kOutLatency, n = m_samples (the period just run)
    const double m_end = double(m_samples + 1 - kOutLatency) * kOver;
    for (int c = 0; c < 2; c++) {
        double w = 0;
        for (int k = kOver - 1; k >= 0; k--) w = a.dac[c].tick(a.stair[c].render(m_end - k));
        const double sum = a.de[c].tick(old.dry_mix[c] + old.wet_gain[c] * w);
        analog_out[c] = float(old.processed ? kOutGain * sum : old.raw[c]);
    }
}

void H3000Board::midi_in(const uint8_t *bytes, size_t n)
{
    if (m_midi_qlen == 0 || m_midi_next < double(m_samples)) m_midi_next = std::max(m_midi_next, double(m_samples) + 44100.0 * 320e-6);
    for (size_t i = 0; i < n; i++) {
        if (m_midi_qlen == kMidiQueue) { midi_dropped += n - i; break; }
        m_midi_q[(m_midi_qhead + m_midi_qlen++) % kMidiQueue] = bytes[i];
    }
}

// ================================================================ input level bargraphs (sheets 4, 5, 14)
// Signal: U2B (input MDAC U3/U10 output, in phase with XLR+) -> U4A pre-emphasis (inverting, DC -0.8,
// +12.4 dB shelf) -> U4B x7.8 "L MIX OUT (ALSO VU)" -> J12 pin 1 (R: U11B -> pin 2) -> front panel J1 pin 1/2
// -> U6/U7 LM3915 SIG (pin 5). Front panel: RLO (pin 4) = 0 V, RHI (pin 6) = REFOUT (pin 7), R11 1K
// REFOUT-REFADJ, R12 1.5K REFADJ-ground, MODE (pin 9) = +5 V = bar mode. Q1 (pin 1) drives the LED nearest
// array pin 10/11 (bottom), Q10 (pin 10) the one at array pin 1/20 (top). R18/C12 (R19/C13) "OPTIONAL" are a
// shunt load on a driven op-amp output (no series element), so they cannot filter; no rectifier anywhere.
// The LM3915 compares the instantaneous voltage, so an AC signal lights the bar on its (here negative-input)
// half-cycles up to the peak: the "peak detected" display of the service manual p. 24.
// Units: p = pre(in * g_in) in int16 units, |H(0)| = 1, so converter full scale at LF = 32768 (as the ADC side
// of the analog model). The polarity inversion of U4A is kept here: the meter sees -p.
void H3000Board::init_meter()
{
    const Chain c = pre_emphasis(kFs);
    m_vu_b0 = c.s[0].b0; m_vu_b1 = c.s[0].b1; m_vu_a1 = c.s[0].a1;
    for (int k = 0; k < 10; k++) m_bar_thr[k] = 32768.0 * std::pow(10.0, (kBarTopDb - 3.0 * (9 - k)) / 20.0);
}

void H3000Board::meter_step(const int16_t in[2], const AnalogGains &g)
{
    uint32_t now = 0;
    for (int c = 0; c < 2; c++) {
        const double x = in[c] * g.in[c];
        const double y = m_vu_b0 * x + m_vu_z[c];   // first-order section: z1 = b1 x - a1 y
        m_vu_z[c] = m_vu_b1 * x - m_vu_a1 * y;
        const double v = -y;                        // U4A inverts, U4B does not
        for (int k = 0; k < 10; k++) {
            if (v < m_bar_thr[k]) break;            // bar mode: LED k lit iff SIG > its threshold
            now |= 1u << (c * 10 + k);
            m_bar_on[c * 10 + k]++;
        }
    }
    m_bar_now = now;
    if (++m_bar_n == kBarWindow) {
        uint32_t lit = 0;
        for (int i = 0; i < 20; i++) { m_bar_duty[i] = m_bar_on[i]; if (m_bar_on[i]) lit |= 1u << i; m_bar_on[i] = 0; }
        m_bar_last = lit;
        m_bar_n = 0;
    }
}
