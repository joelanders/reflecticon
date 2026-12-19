// MC6809 (68A09) instruction-level interpreter for the H3000 host ("brain", U50).
// CONTRACT written first so the board model can be built in parallel; the implementation
// (cpu6809.cpp) must keep this interface. Write it from Motorola documentation, not from MAME.
#pragma once
#include <cstdint>

struct M6809Bus
{
    virtual ~M6809Bus() = default;
    virtual uint8_t read(uint16_t addr) = 0;
    virtual void write(uint16_t addr, uint8_t data) = 0;
};

class M6809
{
public:
    explicit M6809(M6809Bus *bus) : m_bus(bus) {}

    // RESET: fetch PC from FFFE/FFFF, set I and F, clear DP, arm NMI only after the first load of S.
    void reset();
    // Execute one instruction (or take a pending interrupt). Returns E cycles used.
    int step();

    // Interrupt inputs. IRQ and FIRQ are level-sensitive (true = asserted, i.e. pin low);
    // NMI is edge-triggered: call nmi_edge() once per falling edge.
    void set_irq(bool asserted) { m_irq = asserted; }
    void set_firq(bool asserted) { m_firq = asserted; }
    void nmi_edge() { m_nmi_pending = true; }

    // Registers (public for the harness and tests).
    uint8_t a = 0, b = 0, dp = 0, cc = 0x50;
    uint16_t x = 0, y = 0, u = 0, s = 0, pc = 0;
    uint64_t cycles = 0;
    uint64_t bad_ops = 0;
    uint16_t last_bad_op_pc = 0;

    // CC bits
    enum { CC_C = 0x01, CC_V = 0x02, CC_Z = 0x04, CC_N = 0x08, CC_I = 0x10, CC_H = 0x20, CC_F = 0x40, CC_E = 0x80 };

    // Debug helpers (added with cpu6809.cpp; not needed by the board model).
    uint16_t d() const { return uint16_t((a << 8) | b); }
    void set_d(uint16_t v) { a = uint8_t(v >> 8); b = uint8_t(v); }
    bool waiting() const { return m_cwai || m_sync; }   // inside CWAI or SYNC
    bool nmi_armed() const { return m_nmi_armed; }

private:
    M6809Bus *m_bus;
    bool m_irq = false, m_firq = false, m_nmi_pending = false, m_nmi_armed = false;
    bool m_cwai = false, m_sync = false;
    int m_extra = 0;                 // extra cycles added by indexed addressing / pushes

    uint8_t rd8(uint16_t ad) { return m_bus->read(ad); }
    void wr8(uint16_t ad, uint8_t v) { m_bus->write(ad, v); }
    uint16_t rd16(uint16_t ad) { return uint16_t((rd8(ad) << 8) | rd8(uint16_t(ad + 1))); }
    void wr16(uint16_t ad, uint16_t v) { wr8(ad, uint8_t(v >> 8)); wr8(uint16_t(ad + 1), uint8_t(v)); }
    uint8_t fetch8() { return rd8(pc++); }
    uint16_t fetch16() { uint16_t v = rd16(pc); pc += 2; return v; }

    uint16_t &idx_reg(int sel);
    uint16_t ea_indexed();
    uint16_t ea_direct() { return uint16_t((dp << 8) | fetch8()); }
    uint16_t ea_mem(int mode);       // mode 1 = direct, 2 = indexed, 3 = extended
    void push8(uint16_t &sp, uint8_t v) { wr8(--sp, v); }
    void push16(uint16_t &sp, uint16_t v) { wr8(--sp, uint8_t(v)); wr8(--sp, uint8_t(v >> 8)); }
    uint8_t pull8(uint16_t &sp) { return rd8(sp++); }
    uint16_t pull16(uint16_t &sp) { uint16_t h = rd8(sp++); return uint16_t((h << 8) | rd8(sp++)); }
    int push_regs(bool use_s, uint8_t mask);
    int pull_regs(bool use_s, uint8_t mask);
    void push_entire();              // E already set by the caller
    uint16_t tfr_get(int code) const;
    void tfr_set(int code, uint16_t v);
    void bad(uint16_t at) { ++bad_ops; last_bad_op_pc = at; }

    void nz8(uint8_t r) { cc = uint8_t((cc & ~(CC_N | CC_Z)) | (r & 0x80 ? CC_N : 0) | (r ? 0 : CC_Z)); }
    void nz16(uint16_t r) { cc = uint8_t((cc & ~(CC_N | CC_Z)) | (r & 0x8000 ? CC_N : 0) | (r ? 0 : CC_Z)); }
    uint8_t add8(uint8_t x, uint8_t y, int carry);
    uint8_t sub8(uint8_t x, uint8_t y, int borrow);
    uint16_t add16(uint16_t x, uint16_t y);
    uint16_t sub16(uint16_t x, uint16_t y);
    uint8_t rmw(int fn, uint8_t v);  // fn = low nibble of the 0x/4x/5x/6x/7x opcodes
    bool cond(int c) const;          // branch condition, c = low nibble of 2x
    int exec(uint8_t op, int page, uint16_t op_pc);
};
