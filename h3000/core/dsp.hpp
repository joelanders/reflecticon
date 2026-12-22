// H3000 signal processor: the three PELs (TMS32010), global bus, mailboxes, status/flags,
// bulk (delay) memory, converter interface, frequency synthesizers and the brain interface
// (service manual schematic sheets 6-13 and 2's PEL timing).
// CONTRACT written first so the host board (board.cpp) can be built in parallel; dsp.cpp must
// keep this interface. Host-side calls are at the level of the 6809 bus decode described in
// notes/2026-12-17-2330-host-memory-map.md; add methods if needed but don't change these.
#pragma once
#include <cstdint>
#include <vector>

class DspSection
{
public:
    DspSection();
    ~DspSection();

    // ---- host (brain) side -------------------------------------------------------------
    // Brain port, CPU $8000-$801F (16-bit, two byte cycles; port = BA3..1 = GA2..0).
    // The 6809 writes the high byte first (latched in U72 "MD"), then the low byte; the
    // low-byte write commits the 16-bit word to the global bus in the next host slot.
    void brain_port_write(uint16_t cpu_addr, uint8_t data);
    // A read of $8000+2*port schedules a global-bus read into U70/U71 in the next host slot;
    // the OS then polls status bit 5 (busy) and reads $8050/$8051.
    uint8_t brain_port_read(uint16_t cpu_addr);
    uint8_t read_pel_high();   // $8050
    uint8_t read_pel_low();    // $8051
    uint8_t read_status_quick(); // $8053 (U80)
    void reset_pel_firq();     // $8055 access

    // Window page $80|n: a byte write at CPU 0000-3FFF loads the brain-address latch
    // U75/U76 = {page bits 3..0, BA12..1} and the data latch U77/U78 (high byte via U72).
    void brain_addr_write(uint8_t page, uint16_t cpu_addr, uint8_t data);

    // U62 bit latches driven by the host.
    void set_pel_reset(bool held);       // $80A2 (true = PELs held in reset)
    void set_bioz_enable(bool wait);     // $80A3 (true = PELs wait at BIO)
    void set_freq_select(int a, int b);  // $80A4/$80A5

    bool firq_asserted() const;          // PEL FIRQ latch -> 6809 FIRQ
    bool fasthand() const;

    // ---- audio / time --------------------------------------------------------------------
    // Advance one input sample period (416 CLK2 = 104 PEL cycles). in[0]=L, in[1]=R as
    // 16-bit two's complement ADC words. The board runs the 6809 for ~26 E cycles between
    // calls; host accesses made since the last call are applied in this period's host slot.
    void run_sample(const int16_t in[2]);

    // DAC words produced since the last call, each with its time stamp in CLK1 periods
    // (36.6912 MHz) since construction, so the caller can resample the variable-rate outputs.
    struct DacEvent { uint64_t t_clk1; int16_t value; };
    std::vector<DacEvent> left_out, right_out;

    // Debug / tests: direct code load bypassing the host (pel = 1..3, words at 0x800+).
    void debug_load_pel(int pel, const std::vector<uint16_t> &words, uint16_t load_addr = 0x800);
    void debug_write_pel_data(int pel, uint8_t addr, uint16_t value);
    uint64_t bus_conflicts = 0;
    bool log_conflicts = true;    // print the first 20 conflicts on stderr (the plugin turns it off)
    // The PEL boot PROMs from memory: a[n] = PROMSL<n+1>A (U1n3), b[n] = PROMSL<n+1>B (U1n4), 32 bytes each.
    void set_boot_proms(const uint8_t a[3][32], const uint8_t b[3][32]);   // two PELs driving different devices in one bus cycle
    uint64_t sample_count = 0;

    // ---- additions (dsp.cpp agent, 2026-12-17); existing signatures above unchanged ----------
    // FASTHAND host write, CPU $8080-$809F: clocks BA0 into U223 (sheet 10). Not wired by board.cpp yet.
    void fasthand_write(uint16_t cpu_addr);
    // U83 Q0 -> U69 7406 -> 6809 IRQ (sheet 10); same bit as read_status_quick() bit 7.
    bool irq_asserted() const;
    // Run the PELs' boot code from the real S288 dumps instead of the built-in model of the loader
    // (dir holds PROMSL{1,2,3}{A,B}.U1x3/U1x4, wiring as tools/bootprom.py). Returns false if a file
    // is missing; the model stays in place then.
    bool load_boot_proms(const char *dir);
    uint16_t debug_boot_prom_word(int pel, int addr) const;   // 0 unless set_boot_proms gave the words
    uint16_t debug_read_pel_prog(int pel, uint16_t addr) const;
    void debug_use_loader_model(bool on);
    uint64_t debug_prom_data_reads(int pel) const;   // TBLR below 0x800, counted   // after set_boot_proms: execute the model, keep the words for TBLR
    // Record the global PEL-cycle time every time PEL `pel` is about to execute `pc` (one pc per PEL).
    void debug_trace_pc(int pel, uint16_t pc);
    const std::vector<uint64_t> &debug_pc_times(int pel) const;
    uint16_t debug_read_pel_data(int pel, uint8_t addr) const;
    void debug_log_bus(int samples);   // print every global-bus access (stderr) for the next n samples
    uint16_t debug_delay_word(uint16_t addr) const;
    struct Stats {
        uint64_t delay_writes = 0, delay_reads = 0;
        uint64_t dac_writes[2] = {0, 0};       // OUT 5 / OUT 6 (L, R)
        uint64_t dac_clocks[2] = {0, 0};       // output-rate edges that latched a DAC (L, R)
        uint64_t samples_with_delay_writes[4] = {0, 0, 0, 0}; // histogram: 0, 1, 2, >=3 writes in a sample
        uint64_t host_slot_pel_accesses = 0;   // PEL bus access in the host slot cycle (whether or not the host used it)
        uint64_t refresh_delay_accesses = 0;   // PEL delay access during the 4 refresh cycles
        uint64_t shared_reads = 0;             // same-device reads by two PELs in one cycle (allowed)
        uint64_t shared_writes = 0;            // same word to the same device by two PELs in one cycle (allowed)
        uint64_t ext_unknown = 0;              // OUT 0 with U93 Y2/Y3/Y7 (no function drawn)
        uint64_t host_writes = 0, host_reads = 0;
        uint64_t fsyn_lost = 0;                // WRITE FSYN that overwrote the shared U160/U161 latch before
                                               // the selected synth had copied the previous number (sheet 12)
        uint64_t bad_ops[3] = {0, 0, 0}, bad_ram[3] = {0, 0, 0};
    };
    Stats stats() const;

private:
    struct Impl;
    Impl *m;
};
