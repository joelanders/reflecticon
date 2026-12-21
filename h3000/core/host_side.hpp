// h3000::HostSide: a second 68A09 with its own copy of the host's RAM, running the unit's own OS code
// synchronously, away from the audio. JUCE-free.
//
// The running unit (board.hpp) answers a key in its main loop, between samples. To learn what its
// menus hold, or to print a setting the way its display does, the machine needs the OS's answers at
// once and without touching the unit the user hears. HostSide holds a copy of the host side's state
// (the 8 KB SRAM U54, the 8 KB battery RAM U55, the page latch, the LCD's DDRAM) over the same ROMs,
// and calls OS routines on it: the key dispatcher $9040 with a key's code (what the main loop calls
// after its scan, panel-keys note), a parameter's display routine, and so on. Nothing here runs the
// PELs: brain-port and brain-address writes go nowhere, a read of the status port says the PELs have
// taken the last word ($8053 bits 6 and 0 set, nothing pending), and no interrupt is raised. A routine
// that never returns is stopped after a step budget.
//
// Memory map as board.cpp (host-memory-map note): 0000-3FFF the page window ($8052), 6000-7FFF SRAM,
// 8000-83FF I/O, 8400-FFFF the OS ROM's fixed half.
#pragma once
#include "board.hpp"
#include "cpu6809.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <string>

namespace h3000 {

// A copy of the running unit's host side (what HostSide needs), taken on the thread that runs it and
// published for the control thread (Engine::image()).
struct HostImage {
    uint32_t serial = 0;   // 0: none yet
    int program = -1;      // the running program's number
    bool quiet = false;    // taken with nothing being typed, no panel key for a while and no load on its way
    uint64_t at = 0;       // when, in the unit's samples (kRate)
    uint64_t touched_at = 0;   // the last key or knob step (the panel's or the driver's) or MIDI byte before it, likewise
    uint32_t loads = 0;        // moves with every load the OS makes, the running program reloaded included
    std::array<uint8_t, 0x2000> sram{}, nvram{};
    std::array<uint8_t, 0x80> ddram{};
    std::array<uint8_t, 0x40> cgram{};
    uint8_t page = 0;

    void take(H3000Board& b) {
        for (int i = 0; i < 0x2000; i++) sram[size_t(i)] = b.read(uint16_t(0x6000 + i));
        std::memcpy(nvram.data(), b.nvram(), nvram.size());
        std::memcpy(ddram.data(), b.lcd_ddram(), ddram.size());
        std::memcpy(cgram.data(), b.lcd_cgram(), cgram.size());
        page = b.page;
    }
};

class HostSide final : public M6809Bus {
public:
    // The OS's key codes (dispatch $9040): soft keys 1-4, PARAMETER, ... (panel-keys note, "Key map").
    enum Code { CSoft1 = 1, CSoft2 = 2, CSoft3 = 3, CSoft4 = 4, CParameter = 5, CFunction = 6, CProgram = 7, CLevels = 8, CCxl = 0x0D };

    HostSide() : cpu_(this) {}
    HostSide(const HostSide&) = delete;
    HostSide& operator=(const HostSide&) = delete;

    void set_roms(const uint8_t* os, size_t os_len, const uint8_t* const effect[3], const size_t effect_len[3]) {
        os_ = os, os_len_ = os_len;
        for (int i = 0; i < 3; i++) effect_[i] = effect[i], effect_len_[i] = effect_len[i];
    }

    // The host side's state, copied from the running unit (only from the thread that runs it).
    void load(H3000Board& b) {
        for (int i = 0; i < 0x2000; i++) sram_[size_t(i)] = b.read(uint16_t(0x6000 + i));
        std::memcpy(nvram_.data(), b.nvram(), nvram_.size());
        std::memcpy(ddram_.data(), b.lcd_ddram(), ddram_.size());
        std::memcpy(cgram_.data(), b.lcd_cgram(), cgram_.size());
        page_ = b.page;
    }
    void load(const HostImage& im) {
        sram_ = im.sram, nvram_ = im.nvram, ddram_ = im.ddram, cgram_ = im.cgram;
        page_ = im.page;
    }
    // ... or from a saved copy (State), for going back after a call
    struct State {
        std::array<uint8_t, 0x2000> sram{}, nvram{};
        std::array<uint8_t, 0x80> ddram{};
        uint8_t page = 0;
    };
    void save(State& s) const { s.sram = sram_, s.nvram = nvram_, s.ddram = ddram_, s.page = page_; }
    void restore(const State& s) { sram_ = s.sram, nvram_ = s.nvram, ddram_ = s.ddram, page_ = s.page; }

    // Calls `addr` with D = d (and X = x) on a stack of its own; false if it did not return within `budget`
    // instructions. Interrupts stay off.
    bool call(uint16_t addr, uint16_t d = 0, uint16_t x = 0, long budget = 400000) {
        cpu_.set_irq(false);
        cpu_.set_firq(false);
        cpu_.cc = 0x50;
        cpu_.dp = 0;
        cpu_.set_d(d);
        cpu_.x = x;
        cpu_.u = 0x6570;   // the OS's U stack (reset $8420)
        cpu_.s = 0x6500;   // and its S (reset $841C): the NMI's check wants S's high byte at $64
        push16(kReturn);
        cpu_.pc = addr;
        for (long n = 0; n < budget; n++) {
            if (cpu_.pc == kReturn) return true;
            cpu_.step();
            if (cpu_.bad_ops) return false;
        }
        return false;
    }
    // A key as the main loop hands it over: its code, then "nothing pressed" (the dispatcher ignores a code
    // that repeats the last one, $60FD).
    bool key(int code) { return call(0x9040, uint16_t(code)) && call(0x9040, 0); }

    uint8_t peek(uint16_t a) { return read(a); }
    uint16_t peek16(uint16_t a) { return uint16_t(read(a) << 8 | read(uint16_t(a + 1))); }
    void poke(uint16_t a, uint8_t v) { write(a, v); }
    void poke16(uint16_t a, uint16_t v) { write(a, uint8_t(v >> 8)), write(uint16_t(a + 1), uint8_t(v)); }
    const uint8_t* ddram() const { return ddram_.data(); }
    const uint8_t* cgram() const { return cgram_.data(); }   // the user glyphs, as the unit last loaded them
    const uint8_t* nvram() const { return nvram_.data(); }
    uint8_t* nvram_mut() { return nvram_.data(); }
    void clear_line(int line) { std::memset(ddram_.data() + 0x40 * line, ' ', 40); }
    uint8_t page() const { return page_; }
    void set_page(uint8_t p) { page_ = p; }

    // M6809Bus
    uint8_t read(uint16_t a) override {
        if (a < 0x4000) return window_read(a);
        if (a < 0x6000) return 0xFF;
        if (a < 0x8000) return sram_[a & 0x1FFF];
        if (a < 0x8400) return io_read(a);
        return os_ && os_len_ >= 0x8000 ? os_[a & 0x7FFF] : 0xFF;
    }
    void write(uint16_t a, uint8_t d) override {
        if (a < 0x4000) {
            if ((page_ & 0xE0) == 0xA0 && !(a & 0x2000)) nvram_[a & 0x1FFF] = d;
            else if ((page_ & 0xE0) == 0xC0 && (a & 0x2000)) sram_[a & 0x1FFF] = d;
            return;
        }
        if (a >= 0x6000 && a < 0x8000) {
            sram_[a & 0x1FFF] = d;
            return;
        }
        if (a >= 0x8000 && a < 0x8400) io_write(a, d);
    }

private:
    static constexpr uint16_t kReturn = 0x4000;   // unmapped (4000-5FFF): a return there ends call()

    void push16(uint16_t v) {
        write(--cpu_.s, uint8_t(v));
        write(--cpu_.s, uint8_t(v >> 8));
    }
    uint8_t window_read(uint16_t a) const {
        if (!(page_ & 0x80)) {
            if (page_ & 0x40) return 0xFF;
            const int chip = (page_ >> 4) & 3;
            if (chip > 2 || !effect_[chip] || !effect_len_[chip]) return 0xFF;
            return effect_[chip][((size_t(page_ & 0x0F) << 14) | a) % effect_len_[chip]];
        }
        switch (page_ >> 5) {
        case 5: return (a & 0x2000) ? 0xFF : nvram_[a & 0x1FFF];
        case 6: return (a & 0x2000) ? sram_[a & 0x1FFF] : 0xFF;
        case 7: return os_ ? os_[((size_t(page_ & 3) << 14) | a) % os_len_] : 0xFF;
        default: return 0xFF;
        }
    }
    uint8_t io_read(uint16_t a) {
        if ((a & 0x0300) == 0x0300) return (a & 1) ? 0 : 0x02;   // ACIA: nothing received, transmitter empty
        switch ((a >> 5) & 7) {
        case 2:
            if ((a & 0x18) != 0x10) return 0xFF;
            if ((a & 7) == 3) return 0x41;   // status: the PELs have read the brain address and data, nothing pending
            if ((a & 7) == 6) return 0xFF;   // switches: no key, knob at rest
            return 0;
        case 3:
            if (!(a & 2)) return lcd_addr_ & 0x7F;   // LCD status: never busy
            if (!(a & 1)) return ddram_[lcd_addr_ & 0x7F];
            return ddram_[lcd_addr_++ & 0x7F];
        default: return 0;
        }
    }
    void io_write(uint16_t a, uint8_t d) {
        if ((a & 0x0300) == 0x0300) return;
        if (((a >> 5) & 7) == 2 && (a & 0x18) == 0x10 && (a & 7) == 2) {
            page_ = d;
            return;
        }
        if (((a >> 5) & 7) != 3 || !(a & 1)) return;   // the LCD acts on the odd byte (board.cpp)
        if (a & 2) {
            if (!lcd_cg_) ddram_[lcd_addr_ & 0x7F] = d, lcd_addr_ = uint8_t((lcd_addr_ + 1) & 0x7F);
            return;
        }
        if (d & 0x80) lcd_addr_ = d & 0x7F, lcd_cg_ = false;
        else if (d & 0x40) lcd_cg_ = true;
        else if (d == 0x01) std::memset(ddram_.data(), ' ', ddram_.size()), lcd_addr_ = 0, lcd_cg_ = false;
        else if ((d & 0xFE) == 0x02) lcd_addr_ = 0, lcd_cg_ = false;
    }

    M6809 cpu_;
    const uint8_t* os_ = nullptr;
    size_t os_len_ = 0;
    const uint8_t* effect_[3] = {};
    size_t effect_len_[3] = {};
    std::array<uint8_t, 0x2000> sram_{}, nvram_{};
    std::array<uint8_t, 0x80> ddram_{};
    std::array<uint8_t, 0x40> cgram_{};
    uint8_t page_ = 0, lcd_addr_ = 0;
    bool lcd_cg_ = false;
};

}  // namespace h3000
