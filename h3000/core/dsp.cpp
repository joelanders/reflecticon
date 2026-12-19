// H3000 signal processor: three PELs (TMS32010), global bus, mailboxes, status/flags, bulk memory,
// frequency synthesizers, converter interface and the brain interface.
// Sources: service manual (docs/H3000-Service-Manual-synthxl.pdf) prose pp. 3-8 (architecture),
// 25-27 (converters, clocks), 36-42 (global control, bulk memory, frequency synths, brain interface);
// schematic dwg 132072 rev M: sheet 2 (PDF p.48, clocks), 6-8 (PEL1-3), 9 (global control), 10 (brain
// interface, PDF p.56), 11 (bulk memory, p.57), 12 (frequency synthesizers, p.58), 13 (converter
// interface, p.59). Notes: notes/2026-12-17-2330-*.md.
//
// Time base. One PEL cycle = 4 CLK2 = 8 CLK1 (CLK1 = 36.6912 MHz); one sample = 104 PEL cycles =
// 832 CLK1. Global PEL cycle c belongs to sample c/104 at position k = c%104. k = 0 is the CLK1S
// falling edge, which is where U103 puts BRAIN TIME (the host bus slot) and the REFRESH SELECT window
// straddles (k = 102,103,0,1; PAL note).
//
// Every modelling guess is tagged [GUESS] with the sheet/page it relates to.
#include "dsp.hpp"
#include "../../shared/chips/tms32010/tms32010.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

constexpr int CYC = 104;              // PEL cycles per sample (manual p.4)
constexpr int HALF = 52;              // CLK1S half period in PEL cycles (2 x 13 x 16 CLK2 / 4 / 2)
constexpr uint64_t CLK1_PER_CYC = 8;  // CLK1 -> CLK2 (/2) -> TMS32010 CLKIN/4 = CLK4
constexpr uint64_t CLK1_PER_SAMPLE = CYC * CLK1_PER_CYC; // 832: 36.6912 MHz / 832 = 44100 Hz

// [GUESS sheet 2 / U103] The host slot is the PEL cycle in which BRAIN TIME is high: the first
// four CLK2 (phase 0-3) after the CLK1S high->low edge, i.e. one PEL cycle at k = 0.
constexpr int HOST_K = 0;
// Sheet 13: U193/U194 (HC123, R151/R153 10k, C151/C153 100 pF, drawn ".5us") stretch the selected
// output-rate clock before it latches the DAC and sets U192. [GUESS sheet 13] both happen at the end
// of the 0.5 us pulse: 0.5 us = 18 CLK1.
constexpr uint64_t ONESHOT_CLK1 = 18;
// [GUESS PAL note, REFRESH SELECT] low for 16 CLK2 across the CLK1S 1->0 edge = 4 PEL cycles.
inline bool refresh_k(int k) { return k >= CYC - 2 || k < 2; }

// [GUESS TMS32010 data sheet timing, not checked] IN/OUT drive the global bus in the second of
// their two cycles; BIOZ samples BIO in its second cycle. Only the relative timing between PELs is
// certain (all PELs use the same rule).
#ifndef H3000_IO_OFFSET
#define H3000_IO_OFFSET 1
#endif
#ifndef H3000_BIO_OFFSET
#define H3000_BIO_OFFSET 1
#endif
// Gate-level check (hdl/, note 2026-12-17-2359-gate-level-timing): IN's DEN cycle = fetch + 1 (IO_OFFSET 1, high
// confidence); GD15 latches 1 when the DEN cycle is even (ODD_EVEN_PHASE 1, high); RS seen at k=53, address 0
// fetched k=54 = CLK1S rise + 2 (RESET_OFFSET 2, medium: RS lands inside the setup window); BIO_OFFSET is internal
// to the TMS32010, and with the two above the firmware's "sum is odd" rule leaves 1 (low-medium).
#ifndef H3000_DRAM_LATE_WRITE
#define H3000_DRAM_LATE_WRITE 0
#endif
#ifndef H3000_RESET_OFFSET
#define H3000_RESET_OFFSET 2
#endif
constexpr int IO_OFFSET = H3000_IO_OFFSET;
constexpr int BIO_OFFSET = H3000_BIO_OFFSET;

// [GUESS sheet 10, U81 pin 6 "odd/even status" = CLK5* from the memory sheet] CLK5 = CLK2/8 toggles
// every PEL cycle, so status bit 15 alternates per PEL cycle.
// Which parity reads 1 is fixed by the firmware, not the drawing (2026-12-18). Every PEL syncs with
// "BIOZ wait-low; BIOZ spin-while-low" (a 2-cycle spin, so it leaves on either of two cycles), then
// "IN STATUS; ZALH; BGEZ +1; NOP" to fold both exits onto one phase (PEL1 04 at 0x823/0x855, PEL3 00 at
// 0x8D3/0x906/0x9E4). PEL3 re-syncs mid-program, and its first IN STATUS comes BEFORE the fold, so it
// can land on either cycle; the folded phase of PEL1 must keep both free. Sweeping BIO_OFFSET 0-2,
// IO_OFFSET 0-1, RESET_OFFSET 0-2 and this parity under program 100 (DIATONIC SHIFT, PEL3 = 00+03):
// 0 conflicts exactly when BIO_OFFSET + IO_OFFSET + ODD_EVEN_PHASE is odd, 37-38 per 4 s otherwise
// (PEL1 ADC read vs PEL3 STATUS read at k=4). test_dsp passes either way. So with the 1/1 offsets
// below, bit 15 reads 1 on even global cycles.
#ifndef H3000_ODD_EVEN_PHASE
#define H3000_ODD_EVEN_PHASE 1
#endif

enum Dev : int { DEV_NONE = -1, DEV_R0 = 0, DEV_W0 = 8, DEV_HOST = 16 }; // read port n = n, write port n = 8+n

} // namespace

// ------------------------------------------------------------------------------------------------
struct DspCore;

struct Pel final : Tms32010Bus
{
    DspCore *d = nullptr;
    int idx = 0;                       // 0..2 = PEL1..3
    Tms32010 cpu{this};
    uint16_t ram[2048] = {};           // 2 x 2018 at PA11 = 1 (0x800-0xFFF)
    uint16_t prom[32] = {};            // S288 pair at PA11 = 0, mirrored through 0x000-0x7FF (from set_boot_proms)
    bool loader_model = true;          // no PROM words given: DspCore::loader_step stands in for them
    bool prom_words = false;           // set_boot_proms gave the words (TBLR below 0x800 reads them)
    static constexpr uint16_t kNoPromWord = 0xFFFF;  // TBLR below 0x800 without the words; see loader_step
    uint64_t t = 0;                    // global PEL cycle at which the next instruction starts
    bool held = true;                  // RS low
    int trace_pc = -1;
    std::vector<uint64_t> trace;

    uint16_t prog_read(uint16_t a) override
    {
        if (a & 0x800) return ram[a & 0x7FF];
        if (cpu.pc & 0x800) low_reads++;    // TBLR (a fetch from the loader has pc below 0x800)
        return prom_words ? prom[a & 31] : kNoPromWord;
    }
    uint64_t low_reads = 0;            // TBLR reads below 0x800 (the PROMs as data), counted
    void prog_write(uint16_t a, uint16_t v) override { if (a & 0x800) ram[a & 0x7FF] = v; } // PROM: no effect
    uint16_t port_in(int pa) override;
    void port_out(int pa, uint16_t v) override;
    int bio_pin() override;
};

struct Synth
{
    // Sheet 12: 3 x F163 up-counters clocked by CLK1, loaded with the divide number on the CLK1 edge
    // after all three RCOs are high (U175 NAND -> LD), so the period is 4096 - N CLK1.
    // [GUESS sheet 12] the period is exactly 4096 - N (no extra CLK1 for the U176 output flop).
    uint32_t n = 0;          // divide register U162/U163 (U170/U171)
    uint64_t next_edge = 4096;
    uint32_t period() const { return 4096u - n; }
};

struct DspCore
{
    DspSection *self = nullptr;
    Pel pel[3];

    // global bus devices
    uint16_t mbox[3] = {0, 0, 0};
    uint16_t delay_mem[65536] = {};
    uint16_t delay_addr = 0;                // LS163 counters U140-U143
    // Sheet 11: the DRAM runs one RAS/CAS cycle every two PEL cycles (U103/U104). "Y" = the PEL cycle
    // in which status bit 15 reads 1; a DRAM cycle spans Y and the X cycle after it.
    uint64_t dram_next_y = H3000_ODD_EVEN_PHASE ? 0 : 1;
    uint16_t dram_a = 0;      // address taken at RAS/CAS for the cycle in progress
    uint16_t dram_val = 0;    // word U156/U157 latch at the end (RAS rise) of the cycle in progress
    uint16_t dram_out = 0;    // U156/U157 contents from the cycle before
    bool dram_early = false;  // U204 set during an X cycle: the next DRAM cycle is a write from its start
    uint16_t dram_wdata = 0;  // input registers U154/U155
    static bool is_y(uint64_t c) { return ((c & 1) ^ H3000_ODD_EVEN_PHASE) != 0; }
    void dram_start_upto(uint64_t c)
    {
        while (dram_next_y <= c) {
            dram_out = dram_val;
            dram_a = delay_addr;
            if (dram_early) { delay_mem[dram_a] = dram_wdata; dram_val = dram_wdata; dram_early = false; }
            else dram_val = delay_mem[dram_a];
            dram_next_y += 2;
        }
    }
    uint16_t delay_page = 0;
    uint16_t dac_hold[2] = {0, 0};          // U184/U185 (L), U188/U189 (R)
    bool fsyn_stat[2] = {false, false};     // U192 latches (L, R)
    Synth syn[2];                           // 0 = left (U162..U166), 1 = right (U170..U174)
    uint16_t fsyn_latch = 0;                // U160/U161: GD12 select + GD11..0 number, shared by both synths
    bool fsyn_latch_taken = true;           // the selected synth has copied the latch since the last write
    uint8_t flags = 0;                      // U83 LS259 Q0..Q7 (no clear: CLR tied high)
    bool firq = false;                      // U216 latch
    bool fasthand_q = false;                // U223 Q
    int16_t adc_prev[2] = {0, 0}, adc_cur[2] = {0, 0};

    // brain interface
    uint8_t md = 0;                         // U72
    uint16_t brain_addr = 0;                // U75/U76
    uint16_t brain_data = 0;                // U77/U78
    bool address_stat = true, data_stat = true; // U211 latches; [GUESS] power up as "read"
    uint16_t read_latch = 0;                // U70/U71
    bool host_pending = false;              // U213: access waiting for the host slot
    bool host_is_write = false;
    int host_port = 0;
    uint16_t host_wdata = 0;
    bool reset_line_low = true;             // U62 Q2 PEL RESET (low = hold); reset clears U62
    bool reset_to_pels = true;              // U220 (pins 8-13) output, true = RS asserted
    bool bioz_enable = false;               // U62 Q3
    bool bioz_latched = false, bioz_latched_prev = false; // U221 (pins 1-6), clocked by CLK1S rising
    uint64_t bioz_latch_cycle = 0;
    int freq_a = 0, freq_b = 0;

    // time
    uint64_t sample_start = 0;              // global cycle of k = 0 of the current run_sample
    uint64_t next_host_slot = HOST_K;
    uint64_t next_clk1s_rise = HALF;
    uint64_t fsyn_time = 0;                 // CLK1 time up to which output clocks are processed
    uint64_t next_in_clk[2] = {CLK1_PER_SAMPLE / 2, 0}; // input-rate clocks for U195 I0 (L, R)

    // bus bookkeeping for the conflict check
    uint64_t bus_cycle = ~0ull;
    int bus_dev = DEV_NONE;
    bool bus_write = false;
    uint16_t bus_value = 0;
    int bus_pel = -1;
    int delay_writes_this_sample = 0;
    DspSection::Stats st;

    DspCore()
    {
        for (int i = 0; i < 3; i++) {
            pel[i].d = this;
            pel[i].idx = i;
        }
    }

    // ---- the PEL boot loader, as behaviour ------------------------------------------------------
    // Below 0x800 each PEL fetches from its pair of S288 PROMs (U1n3/U1n4, mirrored every 32 words).
    // The PROM words are not part of this source. What the loader does is modelled here instead, one
    // step per instruction it executes, with the cycle counts and port accesses at the same times, so
    // the bus, the brain latches and the PEL program RAM see what the real loader would do:
    //   after RS:  B to the loader; put n (PEL n = 1..3) and 0x0F in data words 0 and 2;
    //   loop:      read the brain address (port 5). If its top nibble (the BP3..0 page bits) is n,
    //              read the brain data (port 6) and table-write it to program address bits 11-0;
    //              otherwise read port 6 once and drop the word;
    //   then:      wait while BIO is low (BIOZ ENABLE held by the host), and go to 0x800.
    // The host gives each word a fresh RS pulse, so every word starts the loader again from 0.
    // set_boot_proms() replaces the model with the real dumps (Pel::loader_model = false).
    static int loader_step(Pel &p)
    {
        Tms32010 &c = p.cpu;
        const uint16_t pc = c.pc;
        auto d = [&](int a) -> uint16_t & { return c.ram[(c.dp << 7) | a]; };
        auto next = [&](int words) { c.pc = uint16_t((pc + words) & 0xFFF); };
        int cyc = 1;
        switch (pc & 31) {
        case 0x00: c.pc = 0x004; cyc = 2; break;                         // to the loader
        case 0x02: c.pc = 0x802; cyc = 2; break;                         // interrupt vector -> RAM
        case 0x04: c.acc = uint32_t(p.idx + 1); next(1); break;          // n
        case 0x05: d(0) = uint16_t(c.acc); next(1); break;
        case 0x06: c.acc = 0x0F; next(1); break;
        case 0x07: d(2) = uint16_t(c.acc); next(1); break;
        case 0x08: c.acc = uint32_t(int32_t(int16_t(d(2))) * 4096); next(1); break; // page mask
        case 0x09: d(1) = p.port_in(5); next(1); cyc = 2; break;          // brain address
        case 0x0A: c.acc = c.acc & d(1); next(1); break;
        case 0x0B: c.acc = uint32_t(int32_t(c.acc) - int32_t(int16_t(d(0))) * 4096); next(1); break;
        case 0x0C: c.pc = c.acc == 0 ? 0x011 : uint16_t((pc + 2) & 0xFFF); cyc = 2; break; // ours?
        case 0x0E: d(2) = p.port_in(6); next(1); cyc = 2; break;          // not ours: drop the data
        case 0x0F: c.pc = 0x014; cyc = 2; break;
        case 0x11: c.acc = d(1); next(1); break;
        case 0x12: d(2) = p.port_in(6); next(1); cyc = 2; break;          // brain data
        case 0x13: p.prog_write(uint16_t(c.acc & 0xFFF), d(2)); next(1); cyc = 3; break;
        case 0x14: c.pc = p.bio_pin() == 0 ? 0x014 : 0x016; cyc = 2; break; // wait for release
        case 0x16: c.pc = 0x800; cyc = 2; break;
        default: next(1); break;                                         // unused words
        }
        c.cycles += uint64_t(cyc);
        if (c.intm) c.intm_cycles += uint64_t(cyc);
        return cyc;
    }

    // ---- time helpers --------------------------------------------------------------------------
    static int kpos(uint64_t c) { return int(c % CYC); }
    static bool clk1s_at(uint64_t c) { return kpos(c) >= HALF; } // high in the second half

    bool bioz_latched_at(uint64_t c) const { return c >= bioz_latch_cycle ? bioz_latched : bioz_latched_prev; }

    // Sheet 10: U207 (LS32) ORs CLK1S with the U221-latched BIOZ ENABLE; U221 (pins 8-13) re-clocks it
    // on CLK4; SAMPLE CLOCK goes to every PEL's BIO.
    // [GUESS sheet 10] BIO is the /Q output (pin 8): with the Q output, BIOZ ENABLE = 1 would hold BIO
    // high, and the boot PROM's "BIOZ 0x014" spin (branch while BIO low) would fall through to B 0x800
    // straight away. With /Q: BIOZ ENABLE = 1 -> BIO low -> the loader spins; released -> BIO = /CLK1S.
    int bio_at(uint64_t c) const
    {
        if (c == 0) return 0;
        bool orv = clk1s_at(c - 1) || bioz_latched_at(c - 1); // one CLK4 of U221 delay
        return orv ? 0 : 1;
    }

    // ---- bus bookkeeping -----------------------------------------------------------------------
    // Returns true if this read can reuse the value another PEL read in the same cycle, or if this write
    // repeats the same word to the same device another PEL wrote in the same cycle (wvalue).
    int log_samples = 0;
    bool bus_access(uint64_t c, int dev, bool write, int who, uint16_t *shared_value, uint16_t wvalue = 0)
    {
        int k = kpos(c);
        if (log_samples > 0)
            std::fprintf(stderr, "bus s=%llu k=%3d %s %s%d pc=%03X\n", (unsigned long long)(c / CYC), k,
                         who < 0 ? "host" : who == 0 ? "PEL1" : who == 1 ? "PEL2" : "PEL3", write ? "OUT" : "IN ", dev & 7,
                         who < 0 ? 0 : unsigned(pel[who].cpu.pc));
        if (who >= 0 && k == HOST_K)
            st.host_slot_pel_accesses++;
        if (who >= 0 && refresh_k(k) && (dev == DEV_R0 + 4 || dev == DEV_W0 + 4))
            st.refresh_delay_accesses++;
        if (c == bus_cycle && bus_dev != DEV_NONE) {
            if (!write && !bus_write && dev == bus_dev) {
                st.shared_reads++;
                if (shared_value) *shared_value = bus_value;
                return true;
            }
            // Two PELs writing the same word to the same port in the same cycle: both buffers drive the
            // same levels, so the bus sees one ordinary write. Program 112 STUTTER does this on purpose:
            // PEL1 and PEL2 run the same delay-memory clear (OUT PA7 / OUT PA4, 64K words) in lockstep
            // after a load, which used to count 131072 conflicts.
            if (write && bus_write && dev == bus_dev && wvalue == bus_value) {
                st.shared_writes++;
                return true;
            }
            self->bus_conflicts++;
            if (self->bus_conflicts <= 20 && self->log_conflicts)
                std::fprintf(stderr, "dsp: bus conflict at sample %llu k=%d: %s%d (pel %d) vs %s%d (pel %d)\n",
                             (unsigned long long)(c / CYC), k,
                             bus_write ? "W" : "R", bus_dev & 7, bus_pel + 1,
                             write ? "W" : "R", dev & 7, who + 1);
            return false;
        }
        bus_cycle = c;
        bus_dev = dev;
        bus_write = write;
        bus_pel = who;
        return false;
    }

    // ---- frequency synthesizers / converter interface -------------------------------------------
    // Sheet 13 U195 (LS153): select inputs from FREQ SELECT A/B (U62 Q4/Q5).
    // Pin 14 (drawn S1 but the LS153's A/S0 input) gets FREQ SELECT B, pin 2 gets A, so sel = B + 2A
    // (TI pinout; confirmed in note 2026-12-18-0039). Prose p.26: I0 = input rate (non-pitch programs),
    // I1 = both DACs on RIGHT CLOCK, I2 = right on RIGHT CLOCK / left on LEFT CLOCK, I3 = external clock
    // J11 ("OPTIONAL EXTERNAL CLOCK", sheet 13). I3 is not implemented: no DAC clocks while sel = 3. The
    // OS sets the select only through $9AC3 (vector $FC58, B&3 -> A,B); every caller in ROM1-5 loads
    // B = 0, 1 or 2 (ROM2: 5x0, 1x1, 5x2; ROM3: 3x0; ROM5: 1x2; ROM1 $A341: 0), never 3.
    int mux_sel() const { return (freq_b ? 1 : 0) | (freq_a ? 2 : 0); }

    // DAC word coding. Sheet 13: U204 (LS00, one input at +5 V) inverts GD15 into bit 15 of both DAC
    // latches (U189 R, U185 L); bits 14..0 pass straight. That turns the PELs' two's complement into
    // offset binary. The PCM53 takes COMPLEMENTARY offset binary (Burr-Brown data sheet Table I, p. 6-166:
    // 0000 = +FS, 7FFF = 0, FFFF = -FS), so the DAC's analog output is -(word) - 1/2 LSB. The emulator
    // keeps the PEL word (two's complement) in DacEvent; the sign belongs to the analog chain (board.*
    // kFbSign, output polarity), which is not dsp.cpp's.
    void dac_clock(int side, uint64_t t1)
    {
        // Sheet 13: the output-rate edge (via the U193/U194 one-shots) latches the holding register
        // into the DAC latch and sets the U192 FSYN STAT latch.
        // t1 already includes the U193/U194 one-shot delay (ONESHOT_CLK1).
        std::vector<DspSection::DacEvent> &v = side ? self->right_out : self->left_out;
        v.push_back(DspSection::DacEvent{t1, int16_t(dac_hold[side])});
        fsyn_stat[side] = true;
        st.dac_clocks[side]++;
    }

    void synth_edge(int s, uint64_t t1)
    {
        // RIGHT CLOCK (s=1) / LEFT CLOCK (s=0) through U195
        int sel = mux_sel();
        if (s == 1 && (sel == 1 || sel == 2)) dac_clock(1, t1 + ONESHOT_CLK1);
        if (s == 1 && sel == 1) dac_clock(0, t1 + ONESHOT_CLK1);
        if (s == 0 && sel == 2) dac_clock(0, t1 + ONESHOT_CLK1);
        // Reload. Sheet 12 UPDATE CIRCUITRY (per synth): START COUNT sets the U167 SR latch, U168 (LS74,
        // CK = ALT STROBE) re-times it, and the U169 OR gates pass the pulse only while the shared select
        // bit (U160 pin 5; through the U222 inverter for the right synth) picks this synth. The pulse
        // clocks the divide register U162/U163 (U170/U171) from the ONE shared number latch U160/U161
        // and clears U167. There is no "new value" flag: the selected synth copies the latch after every
        // one of its own reloads, the other synth keeps what it last copied. The counters have already
        // loaded the old N at START COUNT, so the copy governs the period after the next one.
        // A second WRITE FSYN before the first synth's next reload therefore loses the first update.
        // [GUESS sheet 12] the copy lands 1-2 ALT STROBE periods (< 0.5 us) after the reload; modelled
        // as at the reload instant.
        Synth &y = syn[s];
        y.next_edge = t1 + y.period();
        if (((fsyn_latch >> 12) & 1) == unsigned(s)) {
            y.n = fsyn_latch & 0xFFF;
            fsyn_latch_taken = true;
        }
    }

    void fsyn_advance(uint64_t t1)
    {
        for (;;) {
            // candidates: left synth, right synth, input-rate clocks (U195 I0)
            uint64_t best = ~0ull;
            int which = -1;
            for (int s = 0; s < 2; s++)
                if (syn[s].next_edge < best) { best = syn[s].next_edge; which = s; }
            for (int s = 0; s < 2; s++)
                if (next_in_clk[s] < best) { best = next_in_clk[s]; which = 2 + s; }
            if (best + ONESHOT_CLK1 > t1)
                break;
            if (which < 2)
                synth_edge(which, best);
            else {
                int side = which - 2;
                // Input-rate DAC clocks (U195 I0 = U218 "LEFT/RIGHT OFFSET LATCH", from CC = U201):
                // right at k=0, left at k=52. Sheet 13: "This compensates for non-simultaneous input
                // sampling": the ADC holds L at k~53 and R half a sample later (see READ ADC), so the
                // outputs keep the same half-sample skew. [GUESS sheet 13] which CC edge feeds which
                // latch (U218 gate inputs not traced pin by pin); a constant skew either way.
                if (mux_sel() == 0)
                    dac_clock(side, best + ONESHOT_CLK1);
                next_in_clk[side] += CLK1_PER_SAMPLE;
            }
        }
        if (t1 > fsyn_time) fsyn_time = t1;
    }

    // ---- devices --------------------------------------------------------------------------------
    uint16_t status_word(uint64_t c)
    {
        fsyn_advance(c * CLK1_PER_CYC);
        // Sheet 10 U81/U82 (LS244, pin pairs 2-18 4-16 6-14 8-12 11-9 13-7 15-5 17-3):
        //  U82: U83 Q0->GD10 Q1->GD0 Q2->GD9 Q3->GD8 Q4->GD13 Q5->GD11 Q6->GD14 Q7->GD12
        //  U81: CLK5*->GD15, FASTHAND->GD4, DATA STAT->GD7, ADDRESS STAT->GD6, LEFT FSYN->GD3,
        //       RIGHT FSYN->GD2, GD1 = an input whose source I could not trace (also U80 bit 4),
        //       GD5 = U81 pin 8, nothing drawn.
        // [GUESS sheet 10] GD7 = DATA STAT and GD6 = ADDRESS STAT read from the wire crossings; the
        // same nets feed U80 bits 0 and 6, which the OS tests as ($8053 & $41) == $41.
        // [GUESS sheet 10] GD5 reads 0.
        // GD1 (and U80 bit 4 on the host side) = the U216 PEL FIRQ latch. Sheet 10: U81 pin 13 -> 7 = GD1, same
        // net to U80 pin 2 -> 18 (BD4) and to U216 pin 11 (1 while FIRQ pending); traced in note
        // 2026-12-17-2359-gate-level-timing. First found from firmware (tools/p100, note 2026-12-17-2343-program100-check): PEL3 library 0x8CD
        // raises FIRQ (OUT 0xC000) then takes brain parameters while STATUS bit 1 is set, and the 6809's
        // FIRQ handler writes all 13 parameters before acking via $8055. With GD1 = 0 most writes timed out
        // and program 100 showed "pitch: ???" with wrong intervals; with GD1 = FIRQ, 440 Hz reads "A4".
        auto q = [&](int b) { return uint16_t((flags >> b) & 1); };
        uint16_t w = 0;
        uint16_t odd = uint16_t((c & 1) ^ H3000_ODD_EVEN_PHASE);
        w |= odd << 15;
        w |= q(6) << 14;
        w |= q(4) << 13;
        w |= q(7) << 12;
        w |= q(5) << 11;
        w |= q(0) << 10;
        w |= q(2) << 9;
        w |= q(3) << 8;
        w |= uint16_t(data_stat) << 7;
        w |= uint16_t(address_stat) << 6;
        w |= uint16_t(fasthand_q) << 4;
        w |= uint16_t(fsyn_stat[0]) << 3;
        w |= uint16_t(fsyn_stat[1]) << 2;
        w |= uint16_t(firq) << 1;
        w |= q(1);
        return w;
    }

    uint16_t global_read(uint64_t c, int port, int who)
    {
        switch (port) {
        case 0: return status_word(c);
        case 1: case 2: case 3: return mbox[port - 1];
        case 4: {
            // Sheet 11 / prose p.6: the address counters (LS163 U140-U143, count up) step after each
            // read, so consecutive reads return consecutive words.
            // [GUESS sheet 11] the data is the word at the counter's current address (the DRAM runs a
            // cycle every two PEL cycles and U156/U157 latch it on RAS; IN PA4 is never closer than 2
            // cycles to the preceding OUT PA7 in the programs read).
            dram_start_upto(c);
            uint16_t v = is_y(c) ? dram_out : dram_val;
            delay_addr++;
            st.delay_reads++;
            return v;
        }
        case 5:
            if (who >= 0) address_stat = true; // U211 latch set by READ BRAIN ADDRESS
            return brain_addr;
        case 6:
            if (who >= 0) data_stat = true;
            return brain_data;
        case 7: {
            // READ ADC: first half of the sample (k 0-51) = RIGHT, second half (k 52-103) = LEFT (prose p.6),
            // now derived from the drawings and the CX20018 data sheet (note 2026-12-18-0116-dsp-open-items):
            //  - Sheet 14: L CH -> U6/U7 -> CX20018 U15 channel 1 (VH1/VL1/CIN1/IOUT1/SH1); R CH -> U13/U14
            //    -> channel 2. Sheet 13: CC = U201 Q (LS74, D = CLK1S, CK = CLK5): CLK1S re-timed, high
            //    for k ~53..104+1.
            //  - Sony data book 1987 pp.42-44: CC high holds and converts ch1, CC low ch2; at each CC edge
            //    the chip starts shifting out "the last converted data" (16 bit serial, MSB first, 2's
            //    complement) on BCLK.
            //  - Sheet 13: BCLK = CLK5 AND CLK10 (U203/U202): 16 pulses in the last 32 PEL cycles of each
            //    half (U101 counts 8-15); U180/U181 shift; U182/U183 (HC374) latch on /CLK10 rising = the
            //    start of the next half and drive the bus on READ ADC.
            //  So L is held at k~53 of sample s-1, shifted in the first half of s and readable all through
            //  the second half of s; R is held at k~1 of s, shifted in its second half, readable in the
            //  first half of s+1. R is sampled half a sample after L; the frame given to run_sample(s) is
            //  L in the second half of s and R in the first half of s+1 (the same instants up to a
            //  constant offset). DUAL SHIFT PEL1 reads L at k~99 and R at k~4 of the next sample, inside
            //  both latched windows. Converter polarity (Sony's reference front end inverts) is not modelled.
            uint64_t s = c / CYC;
            uint64_t cur = sample_start / CYC;
            if (kpos(c) >= HALF)
                return uint16_t(s >= cur ? adc_cur[0] : adc_prev[0]); // s > cur: next frame not known yet
            return uint16_t(s >= cur + 1 ? adc_cur[1] : adc_prev[1]);
        }
        }
        return 0xFFFF;
    }

    void set_flag(int bit, int v)
    {
        uint8_t old = flags;
        flags = uint8_t((flags & ~(1u << bit)) | (unsigned(v & 1) << bit));
        if (bit == 7 && (old & 0x80) && !(flags & 0x80)) {
            // Sheet 10: U83 Q7 -> U220 (pins 1-6, CLK4) -> INTERRUPT: ALL PELS (Q, pin 5).
            // TI TMS32010 UG 2.10: INT is latched on a negative-going edge (a low level is also sensed),
            // so writing Q7 = 0 flags an interrupt in all three PELs (vector 002 in the boot PROM = B 0x802).
            // The one-CLK4 delay and the level sensing are not modelled. Moot for the firmware: no PEL
            // record in ROM2-5 contains EINT, and nothing writes WRITE FLAGS bit 7 (sweep).
            for (auto &p : pel) p.cpu.int_edge();
        }
    }

    void global_write(uint64_t c, int port, uint16_t v)
    {
        switch (port) {
        case 0: {
            // Sheet 9 U93 on GD15..13 (manual p.36-37, pel-programs note).
            switch (v >> 13) {
            case 0: delay_page = v; break;
            // WRITE DELAY PAGE (U93 Y0): sheet 9 sends it only to the expansion connector J14 pin 2
            // ("WRITE DELAY PAGE HERE"), with RAS*/CAS*, READ/WRITE DELAY HERE and SMALL ENABLE. Sheet 11 has
            // no page input; SMALL ENABLE (R168 pull-up) lets an expansion board switch the on-board DRAM off.
            // So on a base unit the page goes nowhere. No PEL code in ROM2-5 writes it; the OS writes $1000
            // at boot and at every program load (339 program numbers tried, 138 loaded; note 2026-12-18-0116-dsp-open-items).
            case 1: {                                       // WRITE FSYN
                // Sheet 12: U160 (LS374) latches GD12 (pin 4 -> Q pin 5 "selection of which synth to
                // update") with GD0..5; U161 (LS174) latches GD6..11; both clocked by WRITE FSYN. One
                // latch for both synths (see synth_edge). GD12 = 0 is the left synth: U160 pin 5 goes
                // straight to the left gate U169 pin 9 and through U222 to the right gate (traced,
                // note 2026-12-18-0039). The OS writes $2xxx (L) and $3xxx (R).
                fsyn_advance(c * CLK1_PER_CYC);
                if (!fsyn_latch_taken) st.fsyn_lost++;
                fsyn_latch = uint16_t(v & 0x1FFF);
                fsyn_latch_taken = false;
                break;
            }
            case 4: set_flag((v >> 10) & 7, v & 1); break;  // WRITE FLAGS: U83 bit GD12..10 <- GD0
            case 5: fasthand_q = true; break;               // RESET FASTHAND: presets U223 (PR)
            case 6: firq = true; break;                     // PEL FIRQ: sets the U216 latch
            default: st.ext_unknown++; break;
            // Y2, Y3, Y7: sheet 9 U93 (74F138, E1* = WRITE STROBE, A2..A0 = GD15..13) pins 13, 12, 7 are
            // drawn unconnected, so these writes do nothing. Never written by the firmware (sweep).
            }
            break;
        }
        case 1: case 2: case 3: mbox[port - 1] = v; break;
        case 4:
            // Sheet 11 WRITE HANDLING: U154/U155 take the word, U204/U206 schedule a DRAM write cycle
            // at the counter's address. [GUESS sheet 11 / prose p.6] writes do not step the counter
            // (the prose says "each time a read is completed").
            // The write lands in a DRAM cycle, not at once (gate-level, hdl/tb_dram.v, note
            // 2026-12-18-0129-gate-level-dram): U204 holds it until the ALT STROBE just before the
            // next RAS fall in a Y cycle, then U206 makes that whole cycle an early write at the
            // counter's address of the moment. Written in X (c) it is the cycle at c+1; written in Y
            // it is the cycle at c+2, so in the OUT PA7 @X, OUT PA4 @Y, IN PA4 @X+2 triple the IN reads
            // the old word at a and steps the counter first: the new word lands at a+1.
            // H3000_DRAM_LATE_WRITE=1 restores the earlier behavioural rule (Y write = late write at a).
            dram_start_upto(c);
            if (H3000_DRAM_LATE_WRITE && is_y(c)) delay_mem[dram_a] = v;
            else { dram_early = true; dram_wdata = v; }
            st.delay_writes++;
            delay_writes_this_sample++;
            break;
        case 5: case 6: {
            // Sheet 13: WRITE LEFT DAC (OUT 5) / WRITE RIGHT DAC (OUT 6) clock the first latch pair.
            // [GUESS sheet 13] the write also clears that side's FSYN STAT (U192), which is how the
            // PEL code uses the bit: poll, and output a word once per request.
            int side = port - 5;
            fsyn_advance(c * CLK1_PER_CYC);
            dac_hold[side] = v;
            fsyn_stat[side] = false;
            st.dac_writes[side]++;
            break;
        }
        case 7: dram_start_upto(c); delay_addr = v; break; // WRITE DELAY ADDRESS: parallel load of U140-U143
        }
    }

    // ---- fixed events ----------------------------------------------------------------------------
    uint64_t next_fixed_event() const { return next_host_slot < next_clk1s_rise ? next_host_slot : next_clk1s_rise; }

    void do_host_slot(uint64_t c)
    {
        if (host_pending) {
            uint16_t shared = 0;
            bus_access(c, host_is_write ? DEV_W0 + host_port : DEV_R0 + host_port, host_is_write, -1, &shared);
            if (host_is_write) {
                bus_value = host_wdata;
                global_write(c, host_port, host_wdata);
                st.host_writes++;
            } else {
                read_latch = global_read(c, host_port, -1);
                st.host_reads++;
            }
            host_pending = false;
        }
    }

    void do_clk1s_rise(uint64_t c)
    {
        // Sheet 10: U221 (pins 1-6) latches BIOZ ENABLE and U220 (pins 8-13) latches PEL RESET on the
        // CLK1S rising edge. U220's CLR is tied to PEL RESET too, so reset asserts at once (see
        // set_pel_reset) and only the release waits for CLK1S. [GUESS sheet 10] the CLR connection is
        // read from the drawing; it also explains why the OS's ~13 us reset pulses work.
        bioz_latched_prev = bioz_latched;
        bioz_latched = bioz_enable;
        bioz_latch_cycle = c;
        if (reset_to_pels && !reset_line_low) {
            reset_to_pels = false;
            for (auto &p : pel) {
                p.cpu.reset();
                p.held = false;
                p.t = c + H3000_RESET_OFFSET; // [GUESS sheet 10] first instruction one CLK4 after the edge
            }
        }
    }

    void process_events_upto(uint64_t c)
    {
        for (;;) {
            uint64_t e = next_fixed_event();
            if (e > c) break;
            if (e == next_host_slot) {
                do_host_slot(e);
                next_host_slot += CYC;
            } else {
                do_clk1s_rise(e);
                next_clk1s_rise += CYC;
            }
        }
    }

    void run(uint64_t end)
    {
        for (;;) {
            Pel *p = nullptr;
            for (auto &q : pel)
                if (!q.held && q.t < end && (!p || q.t < p->t)) p = &q;
            uint64_t e = next_fixed_event();
            if (!p) {
                if (e < end) { process_events_upto(e); continue; }
                break;
            }
            if (e <= p->t) { process_events_upto(p->t); continue; }
            if (p->trace_pc >= 0 && p->cpu.pc == p->trace_pc)
                p->trace.push_back(p->t);
            int cyc = (p->loader_model && !(p->cpu.pc & 0x800)) ? loader_step(*p) : p->cpu.step();
            p->t += uint64_t(cyc);
        }
        fsyn_advance(end * CLK1_PER_CYC);
    }
};

struct DspSection::Impl : DspCore {};

// ---- Pel bus callbacks ---------------------------------------------------------------------------
uint16_t Pel::port_in(int pa)
{
    uint64_t c = t + IO_OFFSET;
    uint16_t shared = 0;
    if (d->bus_access(c, DEV_R0 + pa, false, idx, &shared))
        return shared; // same device, same cycle: one bus read, no second side effect
    uint16_t v = d->global_read(c, pa, idx);
    d->bus_value = v;
    return v;
}

void Pel::port_out(int pa, uint16_t v)
{
    uint64_t c = t + IO_OFFSET;
    if (d->bus_access(c, DEV_W0 + pa, true, idx, nullptr, v))
        return; // same word, same device, same cycle as another PEL: one bus write
    d->bus_value = v;
    d->global_write(c, pa, v);
}

int Pel::bio_pin() { return d->bio_at(t + BIO_OFFSET); }

// ---- DspSection ----------------------------------------------------------------------------------
DspSection::DspSection() : m(new Impl)
{
    m->self = this;
    left_out.reserve(64);    // a few DAC clocks per sample at most: never grows on the audio thread
    right_out.reserve(64);
}
DspSection::~DspSection() { delete m; }

void DspSection::brain_port_write(uint16_t cpu_addr, uint8_t data)
{
    // Sheet 10: U72 (MD) latches the byte whenever BA0 is low; the BA0 = 1 byte goes to U74 with MD
    // to U73, and U213 marks an access pending for the next BRAIN TIME slot. U79 latches BA3..1 as
    // GA2..0 and R/W as GR/W.
    if (!(cpu_addr & 1)) {
        m->md = data;
        return;
    }
    m->host_port = (cpu_addr >> 1) & 7;
    m->host_is_write = true;
    m->host_wdata = uint16_t((m->md << 8) | data);
    m->host_pending = true;
}

uint8_t DspSection::brain_port_read(uint16_t cpu_addr)
{
    // [GUESS sheet 10] a read of either byte schedules the global read; the brain data bus is not
    // driven by the port itself, so the CPU sees whatever floats (0xFF here).
    m->host_port = (cpu_addr >> 1) & 7;
    m->host_is_write = false;
    m->host_pending = true;
    return 0xFF;
}

uint8_t DspSection::read_pel_high() { return uint8_t(m->read_latch >> 8); }
uint8_t DspSection::read_pel_low() { return uint8_t(m->read_latch); }

uint8_t DspSection::read_status_quick()
{
    // Sheet 10 U80 (READ STAT QUICK onto BD): BD7 = U83 Q0 (also the IRQ line via U69), BD6 = ADDRESS
    // STAT, BD5 = access pending (U213; [GUESS] from the OS's polling of bit 5), BD4 = the untraced
    // net that also reaches status GD1 (reads 0), BD3 = FASTHAND, BD2/BD1 = no source drawn (0),
    // BD0 = DATA STAT.
    uint8_t b = 0;
    if (m->flags & 1) b |= 0x80;
    if (m->address_stat) b |= 0x40;
    if (m->host_pending) b |= 0x20;
    if (m->fasthand_q) b |= 0x08;
    if (m->firq) b |= 0x10;              // U216 PEL FIRQ (see status_word: GD1), inferred from firmware
    if (m->data_stat) b |= 0x01;
    return b;
}

void DspSection::reset_pel_firq() { m->firq = false; }

void DspSection::brain_addr_write(uint8_t page, uint16_t cpu_addr, uint8_t data)
{
    // Prose p.41 / sheet 10: the first BRAIN STROBE (BA0 = 0 byte) clocks {BP3..0, BA12..1} into
    // U75/U76 and the byte into U72; the second (BA0 = 1) clocks MD:byte into U77/U78. Each latch
    // load clears its U211 "PEL has read it" latch. These latches are written directly by the 6809,
    // not in the host bus slot.
    if (!(cpu_addr & 1)) {
        m->brain_addr = uint16_t(((page & 0x0F) << 12) | ((cpu_addr >> 1) & 0x0FFF));
        m->md = data;
        m->address_stat = false;
    } else {
        m->brain_data = uint16_t((m->md << 8) | data);
        m->data_stat = false;
    }
}

void DspSection::set_pel_reset(bool held)
{
    m->reset_line_low = held;
    if (held && !m->reset_to_pels) {
        // U220 CLR = PEL RESET: asserted at once (see do_clk1s_rise).
        m->reset_to_pels = true;
        for (auto &p : m->pel) {
            p.held = true;
            p.cpu.reset();
        }
    }
}

void DspSection::set_bioz_enable(bool wait) { m->bioz_enable = wait; }

void DspSection::set_freq_select(int a, int b)
{
    m->fsyn_advance(m->sample_start * CLK1_PER_CYC);
    m->freq_a = a & 1;
    m->freq_b = b & 1;
}

bool DspSection::firq_asserted() const { return m->firq; }
bool DspSection::fasthand() const { return m->fasthand_q; }
bool DspSection::irq_asserted() const { return (m->flags & 1) != 0; }
void DspSection::fasthand_write(uint16_t cpu_addr) { m->fasthand_q = (cpu_addr & 1) != 0; }

void DspSection::run_sample(const int16_t in[2])
{
    Impl &d = *m;
    d.adc_prev[0] = d.adc_cur[0];
    d.adc_prev[1] = d.adc_cur[1];
    d.adc_cur[0] = in[0];
    d.adc_cur[1] = in[1];
    d.sample_start = sample_count * CYC;
    d.delay_writes_this_sample = 0;
    // PELs held in reset keep pace with time
    for (auto &p : d.pel)
        if (p.held) p.t = d.sample_start + CYC;
    d.run(d.sample_start + CYC);
    if (d.log_samples > 0) d.log_samples--;
    int w = d.delay_writes_this_sample;
    d.st.samples_with_delay_writes[w > 3 ? 3 : w]++;
    sample_count++;
}

void DspSection::debug_load_pel(int pel, const std::vector<uint16_t> &words, uint16_t load_addr)
{
    Pel &p = m->pel[(pel - 1) % 3];
    for (size_t i = 0; i < words.size(); i++) {
        uint16_t a = uint16_t((load_addr + i) & 0xFFF);
        if (a & 0x800) p.ram[a & 0x7FF] = words[i];
    }
}

void DspSection::debug_write_pel_data(int pel, uint8_t addr, uint16_t value) { m->pel[(pel - 1) % 3].cpu.ram[addr] = value; }
uint16_t DspSection::debug_read_pel_data(int pel, uint8_t addr) const { return m->pel[(pel - 1) % 3].cpu.ram[addr]; }
uint16_t DspSection::debug_delay_word(uint16_t addr) const { return m->delay_mem[addr]; }
uint16_t DspSection::debug_boot_prom_word(int pel, int addr) const { return m->pel[(pel - 1) % 3].prom[addr & 31]; }
uint64_t DspSection::debug_prom_data_reads(int pel) const { return m->pel[(pel - 1) % 3].low_reads; }
void DspSection::debug_use_loader_model(bool on) { for (auto &p : m->pel) p.loader_model = on; }
uint16_t DspSection::debug_read_pel_prog(int pel, uint16_t addr) const { return m->pel[(pel - 1) % 3].prog_read(addr); }

void DspSection::debug_log_bus(int samples) { m->log_samples = samples; }

void DspSection::debug_trace_pc(int pel, uint16_t pc)
{
    Pel &p = m->pel[(pel - 1) % 3];
    p.trace_pc = pc;
    p.trace.clear();
}

const std::vector<uint64_t> &DspSection::debug_pc_times(int pel) const { return m->pel[(pel - 1) % 3].trace; }

DspSection::Stats DspSection::stats() const
{
    Stats s = m->st;
    for (int i = 0; i < 3; i++) {
        s.bad_ops[i] = m->pel[i].cpu.bad_ops;
        s.bad_ram[i] = m->pel[i].cpu.bad_ram;
    }
    return s;
}

bool DspSection::load_boot_proms(const char *dir)
{
    uint8_t a[3][32], b[3][32];
    for (int n = 1; n <= 3; n++) {
        std::string fa = std::string(dir) + "/PROMSL" + char('0' + n) + "A.U1" + char('0' + n) + "3";
        std::string fb = std::string(dir) + "/PROMSL" + char('0' + n) + "B.U1" + char('0' + n) + "4";
        FILE *f = std::fopen(fa.c_str(), "rb");
        if (!f) return false;
        size_t ra = std::fread(a[n - 1], 1, 32, f);
        std::fclose(f);
        f = std::fopen(fb.c_str(), "rb");
        if (!f) return false;
        size_t rb = std::fread(b[n - 1], 1, 32, f);
        std::fclose(f);
        if (ra != 32 || rb != 32) return false;
    }
    set_boot_proms(a, b);
    return true;
}

void DspSection::set_boot_proms(const uint8_t a[3][32], const uint8_t b[3][32])
{
    // tools/bootprom.py: S288 A0..A4 <- PA2, PA1, PA3, PA0, PA4; U1x4 ("B") O1..O8 -> PD6, PD14, PD2,
    // PD15, PD3, PD7, PD4, PD5; U1x3 ("A") O1..O8 -> PD11, PD12, PD0, PD9, PD13, PD10, PD1, PD8.
    static const int ADDR[5] = {2, 1, 3, 0, 4};
    static const int DB[8] = {6, 14, 2, 15, 3, 7, 4, 5};
    static const int DA[8] = {11, 12, 0, 9, 13, 10, 1, 8};
    for (int n = 0; n < 3; n++)
        for (int pa = 0; pa < 32; pa++) {
            int ra2 = 0;
            for (int i = 0; i < 5; i++) ra2 |= ((pa >> ADDR[i]) & 1) << i;
            uint16_t w = 0;
            for (int i = 0; i < 8; i++) w |= uint16_t(((a[n][ra2] >> i) & 1) << DA[i]);
            for (int i = 0; i < 8; i++) w |= uint16_t(((b[n][ra2] >> i) & 1) << DB[i]);
            m->pel[n].prom[pa] = w;
            m->pel[n].loader_model = false;
            m->pel[n].prom_words = true;
        }
}
