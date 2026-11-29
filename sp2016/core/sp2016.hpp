// SP2016 emulator core: a C++ port of tools/sim9.py (the DSP datapath) and tools/bcvm2.py (the
// control bytecode that turns knob settings into microcode words). See emu/README.md.
//
// Usage:
//   sp::Machine m;
//   m.load_rom(bytes);            // the program ROM image (4 KB 2732 dump)
//   m.select(program_index);      // an entry of sp::programs()
//   m.set_knob(k, value);         // re-runs that program's handlers, keeps the reverb tail
//   m.process(inL, inR, outL, outR, n);   // at the machine rate, sp::FS
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sp {

constexpr double FS = 39051.0;          // fitted unit clock (nominal 1 / 25.6 us = 39062.5)
constexpr int32_t ONE = 1 << 22;        // 1.0 on the bus

using Word = std::array<uint8_t, 6>;

struct Knob {
    const char* name;
    int param;          // bytecode parameter index
    int param2;         // a second parameter set to the same value (-1 = none), e.g. RMX channel 2
    int lo, hi, def;
    const char* unit;   // display hint: "ms@39051" means samples shown as ms, "" = raw step
};

enum class Kind { Segments, Generic, RMX, MultiTap };

struct ProgramDef {
    const char* name;
    const char* rom;                    // file name in firmware/oldgearguy
    int prog;                           // program index in that ROM
    Kind kind;
    std::vector<std::pair<int, int>> segs;      // handler byte ranges [start, stop) (Kind::Segments)
    std::vector<std::pair<int, int>> params;    // base parameter set (index, value)
    std::vector<int> addr_up;           // address stores moved one row down (the open "one row low" rule)
    std::vector<Knob> knobs;
    bool mono_in;                       // feed (L+R)/2 to ADC 1 only
    bool rings;                         // two 64K rings (stereo modes that run flag op 21)
    std::vector<int> no_strobe;
    const char* status;                 // how well it matches the IR pack
};

const std::vector<ProgramDef>& programs();

// One loaded, laid-out microcode program (what sim9.layout + run's setup compute).
struct Layout {
    int n = 0;
    std::vector<uint8_t> op, ra, rb, u, x;
    std::vector<int32_t> k;
    struct Src { uint8_t kind = 0, sel = 0; uint32_t addr = 0; };   // kind: 0 none, 1 adc, 2 dram, 3 sram
    std::vector<Src> src;
    std::vector<std::vector<std::pair<uint32_t, uint8_t>>> dw;     // per source row: DRAM writes (addr, ring)
    std::vector<std::vector<uint32_t>> sw;                          // per source row: SRAM writes
    std::vector<uint8_t> xr;                                        // row multiplied by the XPROD latch
};

Layout layout(const std::vector<Word>& words, const std::vector<Word>& rom, bool rings,
              const std::vector<int>& no_strobe);

// The ROM: chunk chain, program <-> microcode pairing (bcvm2.pairing).
struct Rom {
    std::vector<uint8_t> d;
    struct Chunk { int off; std::vector<uint8_t> body; };
    std::vector<Chunk> progs, ucodes;
    std::vector<int> pair;              // program index -> microcode index
    bool parse(const std::vector<uint8_t>& bytes);
    std::vector<Word> words(int ucode) const;
};

// Run-time microcode words for a program at the given knob values.
// Returns false and sets err on failure. Handler errors inside a segment are swallowed, as
// tools/prog9.py does (several handlers end by reading a parameter the host never set).
bool program_words(const Rom& rom, const ProgramDef& def, const std::vector<int>& knobs,
                   std::vector<Word>& W, std::vector<Word>& R, std::string& err);

// A program at given knob settings, ready to run. Building one allocates (it runs the ROM's
// handlers and lays the words out), so a plug-in builds it off the audio thread and hands it over.
struct Setup {
    int program = -1;
    std::vector<int> knobs;
    std::vector<Word> W, R;
    Layout L;
};

// The program's default knob values, clamped values, and the built setup. Returns false and sets err on failure.
std::vector<int> default_knobs(int program);
bool build(const Rom& rom, int program, const std::vector<int>& knobs, Setup& out, std::string& err);

constexpr int MAX_ROWS = 1024;          // longest microcode program the state is sized for

class Machine {
public:
    Machine();
    // Convenience (allocates): the machine keeps its own setup.
    bool load_rom(const std::vector<uint8_t>& bytes);   // for the selected program's ROM
    bool select(int program);           // resets the state; returns false if the ROM is wrong
    bool set_knob(int k, int value);    // keeps the delay memory (the tail rings on)
    int knob(int k) const { return cur_->knobs[k]; }
    // Real-time safe: run `s` from the next sample on (nullptr = silence). `s` stays the caller's and
    // must outlive its use. reset = clear the state too (a program change).
    void use(const Setup* s, bool reset);
    void clear();                       // silence the delay memory and registers (no allocation)
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    const std::string& error() const { return err_; }
    const std::vector<Word>& words() const { return cur_->W; }
    int program() const { return cur_->program; }

private:
    Rom rom_;
    Setup own_;
    const Setup* cur_ = &own_;
    std::string err_;
    // state
    int32_t reg_[16] = {};
    std::vector<int32_t> X_, XV_;
    std::vector<int32_t> dram_[2], sram_;
    uint32_t ptr_ = 0;
};

}  // namespace sp
