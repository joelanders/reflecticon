// MC6809 (68A09) instruction-level interpreter for the H3000 host CPU.
//
// Written for this project (2026-12-17) from Motorola's published documentation: the MC6809
// datasheet (instruction/addressing-mode cycle tables, indexed postbyte table, interrupt
// stacking diagrams) and the "MC6809-MC6809E 8-Bit Microprocessor Programming Manual"
// (M6809PM/AD, 1981: per-instruction condition-code rules, TFR/EXG register codes, CWAI/SYNC,
// DAA). Worked from those well-known published tables; no copy is kept in docs/. It is NOT derived
// from MAME's m6809 core or any other emulator.
//
// Behaviour that Motorola leaves undefined, and the choice made here (see also UNCERTAIN below):
//   * H after SUB/SBC/CMP/NEG/ASL/ASR: left unchanged. V after DAA: cleared.
//   * TFR/EXG between an 8-bit and a 16-bit register (manual: "undefined"): 16 -> 8 takes the low
//     byte, 8 -> 16 gives $FF in the high byte. Register codes 6, 7, C-F read as $FFFF, writes ignored.
//   * Undocumented page-0 opcodes: the widely reported aliases (x1 = x0 NEG, x5 = x4 LSR,
//     xB = xA DEC, 4E/5E = CLR) execute as that instruction; all other holes are 2-cycle no-ops
//     that consume no operand. Every one bumps bad_ops. A 0x10/0x11 prefix in front of an opcode
//     that has no page-2/3 meaning is counted as bad and the page-0 opcode is executed (+1 cycle).
//   * Undocumented indexed postbytes (modes 7, A, E, non-indirect 8F/9F style $xF, and [,R+] /
//     [,-R]): counted in bad_ops; the address used is ,R (with the indirection if the bit is set).
//   * After CWAI, the interrupt that ends the wait costs 7 cycles here (vector fetch only; the
//     stacking was already charged to CWAI). While waiting in CWAI or SYNC, step() returns 1.
#include "cpu6809.h"

namespace {

// Base E-cycle counts for page-0 opcodes (datasheet tables). Indexed extras, push/pull bytes,
// taken long branches and RTI's E=1 case are added at run time.
const uint8_t kCyc[256] = {
    // 0     1   2   3   4   5   6   7   8   9   A   B   C   D   E   F
    6,  6,  2,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  3,  6,   // 0x  direct RMW
    0,  0,  2,  4,  2,  2,  5,  9,  2,  2,  3,  2,  3,  2,  8,  6,   // 1x
    3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,   // 2x  short branches
    4,  4,  4,  4,  5,  5,  5,  5,  2,  5,  3,  6, 20, 11,  2, 19,   // 3x
    2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,   // 4x  A
    2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,   // 5x  B
    6,  6,  2,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  3,  6,   // 6x  indexed RMW
    7,  7,  2,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  4,  7,   // 7x  extended RMW
    2,  2,  2,  4,  2,  2,  2,  2,  2,  2,  2,  2,  4,  7,  3,  2,   // 8x  imm A
    4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  6,  7,  5,  5,   // 9x  direct A
    4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  6,  7,  5,  5,   // Ax  indexed A
    5,  5,  5,  7,  5,  5,  5,  5,  5,  5,  5,  5,  7,  8,  6,  6,   // Bx  extended A
    2,  2,  2,  4,  2,  2,  2,  2,  2,  2,  2,  2,  3,  2,  3,  2,   // Cx  imm B
    4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,   // Dx  direct B
    4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,   // Ex  indexed B
    5,  5,  5,  7,  5,  5,  5,  5,  5,  5,  5,  5,  6,  6,  6,  6,   // Fx  extended B
};

// Undocumented page-0 opcodes. 0 = documented; 1 = 2-cycle no-op; anything else = alias target + 2.
int illegal_kind(uint8_t op)
{
    switch (op)
    {
    case 0x01: case 0x41: case 0x51: case 0x61: case 0x71: return 2 + (op & 0xF0);          // NEG
    case 0x05: case 0x45: case 0x55: case 0x65: case 0x75: return 2 + ((op & 0xF0) | 0x04); // LSR
    case 0x0B: case 0x4B: case 0x5B: case 0x6B: case 0x7B: return 2 + ((op & 0xF0) | 0x0A); // DEC
    case 0x4E: case 0x5E: return 2 + ((op & 0xF0) | 0x0F);                                  // CLR
    case 0x02: case 0x14: case 0x15: case 0x18: case 0x1B: case 0x38: case 0x3E:
    case 0x42: case 0x52: case 0x62: case 0x72: case 0x87: case 0x8F: case 0xC7: case 0xCD: case 0xCF:
        return 1;
    default:
        return 0;
    }
}

bool valid_page1(uint8_t op)
{
    if (op >= 0x21 && op <= 0x2F) return true;
    switch (op)
    {
    case 0x3F: case 0x83: case 0x8C: case 0x8E: case 0x93: case 0x9C: case 0x9E: case 0x9F:
    case 0xA3: case 0xAC: case 0xAE: case 0xAF: case 0xB3: case 0xBC: case 0xBE: case 0xBF:
    case 0xCE: case 0xDE: case 0xDF: case 0xEE: case 0xEF: case 0xFE: case 0xFF:
        return true;
    default:
        return false;
    }
}

bool valid_page2(uint8_t op)
{
    switch (op)
    {
    case 0x3F: case 0x83: case 0x8C: case 0x93: case 0x9C: case 0xA3: case 0xAC: case 0xB3: case 0xBC:
        return true;
    default:
        return false;
    }
}

} // namespace

void M6809::reset()
{
    cc |= CC_I | CC_F;
    dp = 0;
    m_nmi_armed = false;
    m_nmi_pending = false;
    m_cwai = m_sync = false;
    pc = rd16(0xFFFE);
}

// ---------------------------------------------------------------- ALU helpers

uint8_t M6809::add8(uint8_t x, uint8_t y, int carry)
{
    unsigned r = unsigned(x) + y + carry;
    uint8_t f = cc & ~(CC_H | CC_N | CC_Z | CC_V | CC_C);
    if ((x ^ y ^ r) & 0x10) f |= CC_H;
    if (r & 0x80) f |= CC_N;
    if (!(r & 0xFF)) f |= CC_Z;
    if ((x ^ r) & (y ^ r) & 0x80) f |= CC_V;
    if (r & 0x100) f |= CC_C;
    cc = f;
    return uint8_t(r);
}

uint8_t M6809::sub8(uint8_t x, uint8_t y, int borrow)
{
    unsigned r = unsigned(x) - y - borrow;
    uint8_t f = cc & ~(CC_N | CC_Z | CC_V | CC_C);
    if (r & 0x80) f |= CC_N;
    if (!(r & 0xFF)) f |= CC_Z;
    if ((x ^ y) & (x ^ r) & 0x80) f |= CC_V;
    if (r & 0x100) f |= CC_C;
    cc = f;
    return uint8_t(r);
}

uint16_t M6809::add16(uint16_t x, uint16_t y)
{
    uint32_t r = uint32_t(x) + y;
    uint8_t f = cc & ~(CC_N | CC_Z | CC_V | CC_C);
    if (r & 0x8000) f |= CC_N;
    if (!(r & 0xFFFF)) f |= CC_Z;
    if ((x ^ r) & (y ^ r) & 0x8000) f |= CC_V;
    if (r & 0x10000) f |= CC_C;
    cc = f;
    return uint16_t(r);
}

uint16_t M6809::sub16(uint16_t x, uint16_t y)
{
    uint32_t r = uint32_t(x) - y;
    uint8_t f = cc & ~(CC_N | CC_Z | CC_V | CC_C);
    if (r & 0x8000) f |= CC_N;
    if (!(r & 0xFFFF)) f |= CC_Z;
    if ((x ^ y) & (x ^ r) & 0x8000) f |= CC_V;
    if (r & 0x10000) f |= CC_C;
    cc = f;
    return uint16_t(r);
}

// Single-operand group (low nibble of 0x/4x/5x/6x/7x).
uint8_t M6809::rmw(int fn, uint8_t v)
{
    uint8_t r = v;
    switch (fn)
    {
    case 0x0: // NEG: V if $80, C if operand non-zero (i.e. a borrow from 0 - v). H undefined.
        r = uint8_t(0 - v);
        nz8(r);
        cc = uint8_t((cc & ~(CC_V | CC_C)) | (v == 0x80 ? CC_V : 0) | (v ? CC_C : 0));
        break;
    case 0x3: // COM: V=0, C=1
        r = uint8_t(~v);
        nz8(r);
        cc = uint8_t((cc & ~CC_V) | CC_C);
        break;
    case 0x4: // LSR: N=0, C=b0, V unaffected
        r = uint8_t(v >> 1);
        nz8(r);
        cc = uint8_t((cc & ~CC_C) | (v & 1));
        break;
    case 0x6: // ROR: C into b7, b0 into C, V unaffected
        r = uint8_t((v >> 1) | ((cc & CC_C) << 7));
        nz8(r);
        cc = uint8_t((cc & ~CC_C) | (v & 1));
        break;
    case 0x7: // ASR: b7 kept, b0 into C, V unaffected, H undefined
        r = uint8_t((v >> 1) | (v & 0x80));
        nz8(r);
        cc = uint8_t((cc & ~CC_C) | (v & 1));
        break;
    case 0x8: // ASL/LSL: C=b7, V=b7^b6, H undefined
        r = uint8_t(v << 1);
        nz8(r);
        cc = uint8_t((cc & ~(CC_V | CC_C)) | (((v ^ (v << 1)) & 0x80) ? CC_V : 0) | (v >> 7));
        break;
    case 0x9: // ROL: C into b0, C=b7, V=b7^b6
        r = uint8_t((v << 1) | (cc & CC_C));
        nz8(r);
        cc = uint8_t((cc & ~(CC_V | CC_C)) | (((v ^ (v << 1)) & 0x80) ? CC_V : 0) | (v >> 7));
        break;
    case 0xA: // DEC: V if $80, C unaffected
        r = uint8_t(v - 1);
        nz8(r);
        cc = uint8_t((cc & ~CC_V) | (v == 0x80 ? CC_V : 0));
        break;
    case 0xC: // INC: V if $7F, C unaffected
        r = uint8_t(v + 1);
        nz8(r);
        cc = uint8_t((cc & ~CC_V) | (v == 0x7F ? CC_V : 0));
        break;
    case 0xD: // TST: V=0, C unaffected
        nz8(v);
        cc &= ~CC_V;
        break;
    case 0xF: // CLR
        r = 0;
        cc = uint8_t((cc & ~(CC_N | CC_V | CC_C)) | CC_Z);
        break;
    default:
        break;
    }
    return r;
}

bool M6809::cond(int c) const
{
    const bool C = cc & CC_C, V = cc & CC_V, Z = cc & CC_Z, N = cc & CC_N;
    switch (c)
    {
    case 0x0: return true;          // BRA
    case 0x1: return false;         // BRN
    case 0x2: return !(C || Z);     // BHI
    case 0x3: return C || Z;        // BLS
    case 0x4: return !C;            // BCC/BHS
    case 0x5: return C;             // BCS/BLO
    case 0x6: return !Z;            // BNE
    case 0x7: return Z;             // BEQ
    case 0x8: return !V;            // BVC
    case 0x9: return V;             // BVS
    case 0xA: return !N;            // BPL
    case 0xB: return N;             // BMI
    case 0xC: return N == V;        // BGE
    case 0xD: return N != V;        // BLT
    case 0xE: return !Z && N == V;  // BGT
    default:  return Z || N != V;   // BLE
    }
}

// ---------------------------------------------------------------- addressing

uint16_t &M6809::idx_reg(int sel)
{
    switch (sel & 3)
    {
    case 0: return x;
    case 1: return y;
    case 2: return u;
    default: return s;
    }
}

// Indexed postbyte (datasheet "Indexed Addressing Mode" table). Adds the "~" extra cycles
// (non-indirect column; indirect adds 3 more) to m_extra.
uint16_t M6809::ea_indexed()
{
    const uint16_t at = uint16_t(pc - 1);
    const uint8_t pb = fetch8();
    uint16_t &r = idx_reg(pb >> 5);
    if (!(pb & 0x80))
    {   // 5-bit signed offset, never indirect
        int off = pb & 0x1F;
        if (off & 0x10) off -= 0x20;
        m_extra += 1;
        return uint16_t(r + off);
    }
    const bool ind = pb & 0x10;
    uint16_t ea;
    switch (pb & 0x0F)
    {
    case 0x0: ea = r; r += 1; m_extra += 2; if (ind) bad(at); break;  // ,R+   ([,R+] illegal)
    case 0x1: ea = r; r += 2; m_extra += 3; break;                    // ,R++
    case 0x2: r -= 1; ea = r; m_extra += 2; if (ind) bad(at); break;  // ,-R   ([,-R] illegal)
    case 0x3: r -= 2; ea = r; m_extra += 3; break;                    // ,--R
    case 0x4: ea = r; break;                                          // ,R
    case 0x5: ea = uint16_t(r + int8_t(b)); m_extra += 1; break;      // B,R
    case 0x6: ea = uint16_t(r + int8_t(a)); m_extra += 1; break;      // A,R
    case 0x8: ea = uint16_t(r + int8_t(fetch8())); m_extra += 1; break;   // n8,R
    case 0x9: ea = uint16_t(r + fetch16()); m_extra += 4; break;          // n16,R
    case 0xB: ea = uint16_t(r + d()); m_extra += 4; break;                // D,R
    case 0xC: { int8_t o = int8_t(fetch8()); ea = uint16_t(pc + o); m_extra += 1; break; }   // n8,PCR
    case 0xD: { uint16_t o = fetch16(); ea = uint16_t(pc + o); m_extra += 5; break; }        // n16,PCR
    case 0xF:                                                           // [n16] (indirect only)
        ea = fetch16();
        m_extra += 2;
        if (!ind) bad(at);
        break;
    default: // 7, A, E: undefined
        bad(at);
        ea = r;
        break;
    }
    if (ind)
    {
        ea = rd16(ea);
        m_extra += 3;
    }
    return ea;
}

uint16_t M6809::ea_mem(int mode)
{
    switch (mode)
    {
    case 1: return ea_direct();
    case 2: return ea_indexed();
    default: return fetch16();
    }
}

// ---------------------------------------------------------------- stack

int M6809::push_regs(bool use_s, uint8_t mask)
{
    uint16_t &sp = use_s ? s : u;
    const uint16_t other = use_s ? u : s;
    int n = 0;
    if (mask & 0x80) { push16(sp, pc); n += 2; }
    if (mask & 0x40) { push16(sp, other); n += 2; }
    if (mask & 0x20) { push16(sp, y); n += 2; }
    if (mask & 0x10) { push16(sp, x); n += 2; }
    if (mask & 0x08) { push8(sp, dp); n += 1; }
    if (mask & 0x04) { push8(sp, b); n += 1; }
    if (mask & 0x02) { push8(sp, a); n += 1; }
    if (mask & 0x01) { push8(sp, cc); n += 1; }
    return n;
}

int M6809::pull_regs(bool use_s, uint8_t mask)
{
    uint16_t &sp = use_s ? s : u;
    uint16_t &other = use_s ? u : s;
    int n = 0;
    if (mask & 0x01) { cc = pull8(sp); n += 1; }
    if (mask & 0x02) { a = pull8(sp); n += 1; }
    if (mask & 0x04) { b = pull8(sp); n += 1; }
    if (mask & 0x08) { dp = pull8(sp); n += 1; }
    if (mask & 0x10) { x = pull16(sp); n += 2; }
    if (mask & 0x20) { y = pull16(sp); n += 2; }
    if (mask & 0x40) { other = pull16(sp); n += 2; if (!use_s) m_nmi_armed = true; }
    if (mask & 0x80) { pc = pull16(sp); n += 2; }
    return n;
}

void M6809::push_entire() { push_regs(true, 0xFF); }

// TFR/EXG register codes: 0 D, 1 X, 2 Y, 3 U, 4 S, 5 PC, 8 A, 9 B, A CC, B DP.
uint16_t M6809::tfr_get(int code) const
{
    switch (code)
    {
    case 0x0: return uint16_t((a << 8) | b);
    case 0x1: return x;
    case 0x2: return y;
    case 0x3: return u;
    case 0x4: return s;
    case 0x5: return pc;
    case 0x8: return uint16_t(0xFF00 | a);
    case 0x9: return uint16_t(0xFF00 | b);
    case 0xA: return uint16_t(0xFF00 | cc);
    case 0xB: return uint16_t(0xFF00 | dp);
    default:  return 0xFFFF;
    }
}

void M6809::tfr_set(int code, uint16_t v)
{
    switch (code)
    {
    case 0x0: set_d(v); break;
    case 0x1: x = v; break;
    case 0x2: y = v; break;
    case 0x3: u = v; break;
    case 0x4: s = v; m_nmi_armed = true; break;
    case 0x5: pc = v; break;
    case 0x8: a = uint8_t(v); break;
    case 0x9: b = uint8_t(v); break;
    case 0xA: cc = uint8_t(v); break;
    case 0xB: dp = uint8_t(v); break;
    default: break;
    }
}

// ---------------------------------------------------------------- step / interrupts

int M6809::step()
{
    if (m_nmi_pending && !m_nmi_armed) m_nmi_pending = false;   // NMI ignored until S loaded

    if (m_sync)
    {   // SYNC ends on any interrupt input, masked or not; a masked one just resumes.
        if (m_nmi_pending || m_firq || m_irq) m_sync = false;
        else { cycles += 1; return 1; }
    }

    int c = 0;
    if (m_nmi_pending)
    {
        m_nmi_pending = false;
        if (m_cwai) { m_cwai = false; c = 7; }
        else { cc |= CC_E; push_entire(); c = 19; }
        cc |= CC_I | CC_F;
        pc = rd16(0xFFFC);
    }
    else if (m_firq && !(cc & CC_F))
    {
        if (m_cwai) { m_cwai = false; c = 7; }   // CWAI stacked everything with E=1
        else
        {
            cc &= ~CC_E;
            push16(s, pc);
            push8(s, cc);
            c = 10;
        }
        cc |= CC_I | CC_F;
        pc = rd16(0xFFF6);
    }
    else if (m_irq && !(cc & CC_I))
    {
        if (m_cwai) { m_cwai = false; c = 7; }
        else { cc |= CC_E; push_entire(); c = 19; }
        cc |= CC_I;
        pc = rd16(0xFFF8);
    }
    if (c) { cycles += c; return c; }
    if (m_cwai) { cycles += 1; return 1; }

    const uint16_t op_pc = pc;
    uint8_t op = fetch8();
    int page = 0;
    int prefix_cycles = 0;
    while (op == 0x10 || op == 0x11)
    {
        if (page) { bad(op_pc); prefix_cycles += 1; }   // repeated prefix
        page = (op == 0x10) ? 1 : 2;
        op = fetch8();
    }
    if (page && !(page == 1 ? valid_page1(op) : valid_page2(op)))
    {   // prefix with no meaning: run the page-0 opcode
        bad(op_pc);
        page = 0;
        prefix_cycles += 1;
    }
    c = exec(op, page, op_pc) + prefix_cycles;
    cycles += uint64_t(c);
    return c;
}

int M6809::exec(uint8_t op, int page, uint16_t op_pc)
{
    if (page == 0)
    {
        const int k = illegal_kind(op);
        if (k)
        {
            bad(op_pc);
            if (k == 1) return 2;
            op = uint8_t(k - 2);
        }
    }

    m_extra = 0;
    int cyc = kCyc[op] + (page ? 1 : 0);
    const int hi = op >> 4, lo = op & 0x0F;

    switch (hi)
    {
    case 0x0: case 0x6: case 0x7:
    {   // memory single-operand group, and JMP
        const uint16_t ea = hi == 0x0 ? ea_direct() : hi == 0x6 ? ea_indexed() : fetch16();
        if (lo == 0xE) { pc = ea; break; }
        const uint8_t v = rd8(ea);
        const uint8_t r = rmw(lo, v);
        if (lo != 0xD) wr8(ea, r);
        break;
    }
    case 0x4: a = rmw(lo, a); break;
    case 0x5: b = rmw(lo, b); break;

    case 0x1:
        switch (lo)
        {
        case 0x2: break;                                  // NOP
        case 0x3: m_sync = true; break;                   // SYNC
        case 0x6: { uint16_t o = fetch16(); pc = uint16_t(pc + o); break; }                  // LBRA
        case 0x7: { uint16_t o = fetch16(); push16(s, pc); pc = uint16_t(pc + o); break; }   // LBSR
        case 0x9:
        {   // DAA
            const uint8_t lsn = a & 0x0F, msn = a >> 4;
            uint8_t cf = 0;
            if ((cc & CC_H) || lsn > 9) cf |= 0x06;
            if ((cc & CC_C) || msn > 9 || (msn > 8 && lsn > 9)) cf |= 0x60;
            a = uint8_t(a + cf);
            nz8(a);
            cc &= ~CC_V;
            if (cf & 0x60) cc |= CC_C;
            break;
        }
        case 0xA: cc |= fetch8(); break;                  // ORCC
        case 0xC: cc &= fetch8(); break;                  // ANDCC
        case 0xD:                                         // SEX (V unaffected per the programming manual)
            a = (b & 0x80) ? 0xFF : 0x00;
            nz16(d());
            break;
        case 0xE:
        {   // EXG
            const uint8_t pb = fetch8();
            const uint16_t v1 = tfr_get(pb >> 4), v2 = tfr_get(pb & 0x0F);
            tfr_set(pb >> 4, v2);
            tfr_set(pb & 0x0F, v1);
            break;
        }
        case 0xF:
        {   // TFR
            const uint8_t pb = fetch8();
            tfr_set(pb & 0x0F, tfr_get(pb >> 4));
            break;
        }
        default: break;
        }
        break;

    case 0x2:
        if (page)
        {   // LBcc (page 1)
            const uint16_t o = fetch16();
            cyc = 5;
            if (cond(lo)) { pc = uint16_t(pc + o); cyc += 1; }
        }
        else
        {
            const int8_t o = int8_t(fetch8());
            if (cond(lo)) pc = uint16_t(pc + o);
        }
        break;

    case 0x3:
        switch (lo)
        {
        case 0x0: x = ea_indexed(); cc = uint8_t((cc & ~CC_Z) | (x ? 0 : CC_Z)); break;   // LEAX
        case 0x1: y = ea_indexed(); cc = uint8_t((cc & ~CC_Z) | (y ? 0 : CC_Z)); break;   // LEAY
        case 0x2: s = ea_indexed(); m_nmi_armed = true; break;                             // LEAS
        case 0x3: u = ea_indexed(); break;                                                 // LEAU
        case 0x4: cyc += push_regs(true, fetch8()); break;    // PSHS
        case 0x5: cyc += pull_regs(true, fetch8()); break;    // PULS
        case 0x6: cyc += push_regs(false, fetch8()); break;   // PSHU
        case 0x7: cyc += pull_regs(false, fetch8()); break;   // PULU
        case 0x9: pc = pull16(s); break;                      // RTS
        case 0xA: x = uint16_t(x + b); break;                 // ABX
        case 0xB:                                             // RTI
            cc = pull8(s);
            if (cc & CC_E) { pull_regs(true, 0xFE); cyc = 15; }
            else pc = pull16(s);
            break;
        case 0xC:                                             // CWAI
            cc &= fetch8();
            cc |= CC_E;
            push_entire();
            m_cwai = true;
            break;
        case 0xD:
        {   // MUL
            const uint16_t r = uint16_t(a * b);
            set_d(r);
            cc = uint8_t((cc & ~(CC_Z | CC_C)) | (r ? 0 : CC_Z) | ((r & 0x80) ? CC_C : 0));
            break;
        }
        case 0xF:
        {   // SWI / SWI2 / SWI3
            cc |= CC_E;
            push_entire();
            if (page == 0) { cc |= CC_I | CC_F; pc = rd16(0xFFFA); }
            else if (page == 1) pc = rd16(0xFFF4);
            else pc = rd16(0xFFF2);
            break;
        }
        default: break;
        }
        break;

    default:
    {   // 0x8-0xF: two-operand group
        const bool isB = hi >= 0xC;
        const int mode = hi & 3;  // 0 imm, 1 direct, 2 indexed, 3 extended
        uint8_t &acc = isB ? b : a;
        switch (lo)
        {
        case 0x3: case 0xC:
        {   // 16-bit reads: SUBD/ADDD/CMPD/CMPU, CMPX/CMPY/CMPS/LDD
            const uint16_t v = mode == 0 ? fetch16() : rd16(ea_mem(mode));
            if (lo == 0x3)
            {
                if (isB) set_d(add16(d(), v));
                else if (page == 0) set_d(sub16(d(), v));
                else if (page == 1) sub16(d(), v);
                else sub16(u, v);
            }
            else
            {
                if (isB) { set_d(v); nz16(v); cc &= ~CC_V; }
                else sub16(page == 0 ? x : page == 1 ? y : s, v);
            }
            break;
        }
        case 0xD:
            if (!isB)
            {   // BSR / JSR
                if (mode == 0)
                {
                    const int8_t o = int8_t(fetch8());
                    push16(s, pc);
                    pc = uint16_t(pc + o);
                }
                else
                {
                    const uint16_t ea = ea_mem(mode);
                    push16(s, pc);
                    pc = ea;
                }
            }
            else
            {   // STD
                const uint16_t ea = ea_mem(mode);
                wr16(ea, d());
                nz16(d());
                cc &= ~CC_V;
            }
            break;
        case 0xE:
        {   // LDX/LDY (A side), LDU/LDS (B side)
            const uint16_t v = mode == 0 ? fetch16() : rd16(ea_mem(mode));
            if (!isB) { if (page) y = v; else x = v; }
            else if (page) { s = v; m_nmi_armed = true; }
            else u = v;
            nz16(v);
            cc &= ~CC_V;
            break;
        }
        case 0xF:
        {   // STX/STY, STU/STS
            const uint16_t ea = ea_mem(mode);
            const uint16_t v = !isB ? (page ? y : x) : (page ? s : u);
            wr16(ea, v);
            nz16(v);
            cc &= ~CC_V;
            break;
        }
        case 0x7:
        {   // STA/STB
            const uint16_t ea = ea_mem(mode);
            wr8(ea, acc);
            nz8(acc);
            cc &= ~CC_V;
            break;
        }
        default:
        {
            const uint8_t v = mode == 0 ? fetch8() : rd8(ea_mem(mode));
            switch (lo)
            {
            case 0x0: acc = sub8(acc, v, 0); break;                       // SUB
            case 0x1: sub8(acc, v, 0); break;                             // CMP
            case 0x2: acc = sub8(acc, v, cc & CC_C); break;               // SBC
            case 0x4: acc &= v; nz8(acc); cc &= ~CC_V; break;             // AND
            case 0x5: nz8(uint8_t(acc & v)); cc &= ~CC_V; break;          // BIT
            case 0x6: acc = v; nz8(acc); cc &= ~CC_V; break;              // LD
            case 0x8: acc ^= v; nz8(acc); cc &= ~CC_V; break;             // EOR
            case 0x9: acc = add8(acc, v, cc & CC_C); break;               // ADC
            case 0xA: acc |= v; nz8(acc); cc &= ~CC_V; break;             // OR
            case 0xB: acc = add8(acc, v, 0); break;                       // ADD
            default: break;
            }
            break;
        }
        }
        break;
    }
    }
    return cyc + m_extra;
}
