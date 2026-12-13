// tc2290::Unit: the TC 2290 (firmware 28.12, "30.11 / 30.12") one 128 kHz sample at a time: the
// MC6803 and its bus (schematic sheets 1-3 and the display board), the 1 Mbit delay memory and its
// page registers, the VCO, the converter (converter.hpp, from TC's specs) and the analog routing
// (sheets 5 and 6). No threads: engine.hpp runs it.
//
// Bus (sheet 1-3; core/SOURCE.md has the whole map and how each part was found):
//   $0040-43   page registers (HCT670s): write page word at $40, read page word at $42
//   $0140/41   MC6850 ACIA (MIDI; no MIDI modelled: idle)
//   $0180-83   MC6821 PIA. A: PA0-2 DMUX0-2, PA3 DISPLAY OFF, PA4 NEXTADR, PA5-7 comparators.
//              B: the byte bus to the DAC-08, the display and the latches.
//              CA2 strobes the latch DMUX0/1 picks: 1 = 4511 digits, 2 = 40174 (FBKINV, EXT EFF),
//              3 = 374 (PSDIR, PSDLY, INMUTE, DLYINV, LF1/0, HF1/0). CB2 low = the S&H channel
//              DMUX0-2 picks follows the DAC.
//   $4000-5FFF HM6264 (battery backed), $8000-FFFF the EPROM. Nothing else decodes: a read there
//              returns the address low byte left on the multiplexed bus (the firmware relies on it).
//   ports      P10-15 key rows, P16/17 memory input select (P17 = 1: record), P20 LEARN key.
//   NMI        every 512 bit clocks (one page) from the address counter.
// Bit clock: 1.024 MHz x (X1 + (PITCH - 170) / 32) / 170, from the firmware's own arithmetic (its
// 0.1 ms delay steps trim X1 by 34 (T - 5Q) / Q codes for Q pages; its servo splits a correction
// 32 : 1 between X1 and PITCH). The VCO is a frequency-locked loop (sheet 3: IC64-B integrates the X1,
// PITCH and servo currents and steers the 74LS628), so the law is linear; its floor is the 628's own
// range: with C309 1 nF and RNG grounded the nominal clock sits at the datasheet's FC = 5 V point
// (20 MHz at 50 pF) and FC = 1 V gives an eighth of it (TI SDLS186 fig. 1), so 128 kHz.
#pragma once
#include "../../ensoniq/cpu6303/hd6303.hpp"
#include "converter.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tc2290 {

constexpr int kRate = 128000;               // the render rate: the nominal bit clock / 8
constexpr double kBitNominal = 1024000.0;   // bit clock at X1 = PITCH = $AA
constexpr double kBitFloor = kBitNominal / 8;   // the 74LS628 at FC = 1 V
constexpr double kEClock = 2000000.0;       // X101 8 MHz / 4
constexpr int kPageBits = 512, kPages = 2048;   // the standard 1 Mbit ("1 sec") memory
constexpr int kRomSize = 0x8000, kRamSize = 0x2000;

// CV channels (4051 S&H, DMUX0-2)
enum Cv { CvX0, CvX1, CvPan, CvFbk, CvDir, CvPitch, CvDly1, CvDly2 };
// 374 latch bits
enum : uint8_t { L374_HF0 = 0x01, L374_HF1 = 0x02, L374_LF0 = 0x04, L374_LF1 = 0x08, L374_DLYINV = 0x10,
                 L374_INMUTE = 0x20, L374_PSDLY = 0x40, L374_PSDIR = 0x80 };
constexpr uint8_t L174_FBKINV = 0x20;

struct Bus {
    std::array<uint8_t, kRomSize> rom{};
    std::array<uint8_t, kRamSize> sram{};
    // PIA
    uint8_t ora = 0, ddra = 0, cra = 0, orb = 0, ddrb = 0, crb = 0;
    bool ca2 = true, cb2 = true;
    // latches
    uint8_t l4511 = 0xFF, l174 = 0, l374 = 0;
    uint8_t cv[8] = {};
    uint8_t page[4] = {};
    // display: per scan phase, the 4511 byte and the LED column byte (1 = lit)
    uint8_t disp_bcd[8] = {}, disp_led[8] = {};
    uint8_t disp_phase = 0xFF;
    // inputs
    uint8_t keys[6] = {};                  // bit c of row r: key rc held (active low on the wires)
    uint8_t ana[4] = {0xF8, 0x80, 0, 0};   // 4052 X: SWPEDAL (none pressed above $E5), GAINPOT, PPHENV, INPENV
    uint8_t apedal = 0, pa5_ref = 0x80;
    bool learn_key = false;                // K42 / the remote LEARN switch, held
    uint8_t port1_out = 0x80;              // P16/17 as driven

    uint8_t pb() const { return uint8_t(orb & ddrb) | uint8_t(~ddrb); }
    uint8_t pa_out() const { return uint8_t(ora & ddra); }
    // IC19, the address counter, runs only while PA4 (nNEXTADR) is driven low (RA301-D pulls it up)
    bool counting() const { return (ddra & 0x10) && !(ora & 0x10); }
    uint8_t pa_in() const {
        const uint8_t dac = pb();
        uint8_t v = 0;
        if ((pa_out() & 0x08) && ana[pa_out() & 3] > dac) v |= 0x80;   // the 4052 is on while DISPLAY OFF
        if (apedal > dac) v |= 0x40;
        if (pa5_ref > dac) v |= 0x20;
        return v;
    }

    uint8_t read(uint16_t a) {
        if (a >= 0x8000) return rom[a - 0x8000];
        if (a >= 0x4000 && a < 0x6000) return sram[a - 0x4000];
        uint8_t v = uint8_t(a & 0xFF);
        if (a >= 0x0180 && a < 0x0184) {
            switch (a & 3) {
            case 0: v = (cra & 4) ? uint8_t((ora & ddra) | (pa_in() & ~ddra)) : ddra; break;
            case 1: v = cra; break;
            case 2: v = (crb & 4) ? pb() : ddrb; break;
            default: v = crb; break;
            }
        } else if (a == 0x0140) {
            v = 0x02;   // ACIA: transmit register empty, nothing received
        } else if (a == 0x0141) {
            v = 0;
        }
        return v;
    }
    void strobe_ca2() {
        const uint8_t v = pb();
        switch (pa_out() & 3) {
        case 1: l4511 = v; break;
        case 2: l174 = v & 0x3F; break;
        case 3: l374 = v; break;
        default: break;
        }
    }
    void sh_track() {
        if (!cb2) cv[pa_out() & 7] = pb();
    }
    void update_display() {
        const uint8_t pa = pa_out();
        const uint8_t ph = (pa & 0x08) ? 0xFF : uint8_t(pa & 7);
        if (ph != disp_phase && ph != 0xFF) {
            disp_bcd[ph] = l4511;
            disp_led[ph] = uint8_t(~pb());
        }
        disp_phase = ph;
    }
    void write(uint16_t a, uint8_t v) {
        if (a >= 0x4000 && a < 0x6000) {
            sram[a - 0x4000] = v;
            return;
        }
        if (a >= 0x0040 && a < 0x0044) {
            page[a & 3] = v;
            return;
        }
        if (a >= 0x0180 && a < 0x0184) {
            switch (a & 3) {
            case 0:
                if (cra & 4) ora = v;
                else ddra = v;
                update_display();
                sh_track();
                break;
            case 1: {
                cra = uint8_t((cra & 0xC0) | (v & 0x3F));
                const bool lvl = (cra & 0x30) == 0x30 ? (cra & 0x08) != 0 : true;
                if (lvl && !ca2) strobe_ca2();
                ca2 = lvl;
                break;
            }
            case 2:
                if (crb & 4) {
                    orb = v;
                    // write strobe with CB1 restore; CB1 is the stretched strobe itself (sheet 3), so the
                    // 4051 samples once, 2-6 us after this write, and CB2 is high again
                    if ((crb & 0x38) == 0x20) {
                        cb2 = false;
                        sh_track();
                        cb2 = true;
                    }
                    else if ((crb & 0x38) == 0x28) {
                        cb2 = false;
                        sh_track();
                        cb2 = true;
                    }
                } else {
                    ddrb = v;
                }
                sh_track();
                break;
            default:
                crb = uint8_t((crb & 0xC0) | (v & 0x3F));
                if ((crb & 0x30) == 0x30) cb2 = (crb & 0x08) != 0;
                else if ((crb & 0x20) == 0) cb2 = true;
                sh_track();
                break;
            }
        }
    }
    uint8_t port_in(int p) {
        if (p == 1) {
            const uint8_t cols = uint8_t(~pb());
            uint8_t rows = 0;
            for (int r = 0; r < 6; r++)
                if (keys[r] & cols) rows |= uint8_t(1 << r);
            return rows;   // the firmware's scan reads a held key's row as 1
        }
        if (p == 2) return uint8_t(0xFE | (learn_key ? 0 : 1));
        return 0xFF;
    }
    void port_out(int p, uint8_t d, uint8_t ddr) {
        if (p == 1) port1_out = uint8_t((d & ddr) | (~ddr & 0xC0));
    }
    void sci_tx(uint8_t) {}
    bool irq1() { return false; }
};

// The CD4511's digits: 0-9 (its 6 without the top bar, its 9 without the bottom one); above 9 dark.
inline uint8_t seg4511(int v) {
    static const uint8_t f[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7C, 0x07, 0x7F, 0x67};
    return v >= 0 && v < 10 ? f[v] : 0;
}

class Unit {
public:
    Bus bus;
    hd6303::Cpu<Bus> cpu{bus, hd6303::Variant::MC6801};

    Unit() {
        mem_.assign(size_t(kPages) * kPageBits / 64, 0);
        AdmParams p;
        enc_.setup(p);
        dec_.setup(p);
        chebyshev4(4.0 * kRate, 22650.0, 0.5, recon_);
        mute_.set_tau(kRate, 0.0726);   // C622 22n x R642 3M3: the input FET's gate
        for (auto& s : vca_) s.set_tau(kRate, 0.0021);   // 1K21 || 105 R || 5K36 into 22 uF
        x1_rc_.set_tau(kRate, 143.5e3 * 22e-9);            // R317 || R333 into C312
        x1_loop_.set_tau(kRate, 287e3 * 4.7e-9);           // the loop: R333 into the integrator's C306 (assumed)
        set_filters(0);
    }

    bool load(const uint8_t* rom, size_t n) {
        if (n != kRomSize) return false;
        std::memcpy(bus.rom.data(), rom, kRomSize);
        return true;
    }
    // Power-up: the CPU from its reset vector; the analog side at rest. SRAM is kept (battery).
    void power() {
        cpu.reset();
        ecredit_ = 0;
        bitpos_ = 0;
        wpage_ = rpage_ = 0;
        enc_.y = enc_.v = dec_.y = dec_.v = 0;
        enc_.hist = dec_.hist = 0;
        for (auto& q : recon_) q.reset();
        fb_ = 0;
        xin_prev_ = 0;
        std::fill(mem_.begin(), mem_.end(), 0);
        x1_rc_.y = x1_loop_.y = 170;
    }

    // the INPUT GAIN control as a gain before everything (its law: 20 dB range, owner's manual 5.1)
    double input_gain = 1.0;
    // envelope detectors -> DAC codes the firmware reads (PPHENV, INPENV): code per unit of peak. The
    // PPM's thresholds ($FBCB: $0D $29 $5A $80 $B5 on the complemented reading) are -20 / -10 / -3 / 0 /
    // +3 dB about $80, so the detector is linear; at 180 the red +3 lights only past the converter's full scale (assumed:
    // no level for the bar is in the manual). INPENV is assumed to have the same gain.
    double env_scale = 180.0;

    // One sample at kRate: `in` (1.0 = the converter's full scale), out to l / r. false: the CPU stopped.
    bool step(double in, double& l, double& r) {
        // the CPU, ~15.6 E cycles per sample
        ecredit_ += kEClock / kRate;
        if (nmi_due_) {
            cpu.nmi();
            nmi_due_ = false;
        }
        while (ecredit_ > 0) ecredit_ -= cpu.step();
        if (cpu.stopped) return false;

        const uint8_t* cv = bus.cv;
        const uint8_t l374 = bus.l374;
        if (l374 != last374_ || bus.l174 != last174_) {
            set_filters(l374);
            last374_ = l374;
            last174_ = bus.l174;
        }
        // VCAs: dbx 2150A at 0.50 dB per DIR / DLY code, 0.2255 per FBK / PAN code (SOURCE.md)
        const double g_dir = vca_[0].lp(std::pow(10.0, 0.025 * (47.0 - cv[CvDir])));
        const double g_dly = vca_[1].lp(std::pow(10.0, 0.025 * (47.0 - cv[CvDly1])));
        const double g_fbk = vca_[2].lp(std::pow(10.0, (0.2255 * (24.0 - cv[CvFbk]) + kLoopDb) / 20.0));
        const double pan = vca_[3].lp(pan_position(cv[CvPan]));
        const double mute = mute_.lp((l374 & L374_INMUTE) ? 0.0 : 1.0);
        // the bit clock
        const double ctl = x1_loop_.lp(x1_rc_.lp(double(cv[CvX1])) + (double(cv[CvPitch]) - 170.0) / 32.0);
        const double fclk = std::max(kBitFloor, kBitNominal * ctl / 170.0);

        // input stage and envelope detectors
        const double x = in * input_gain;
        const double ax = std::fabs(x);
        inpenv_ = ax > inpenv_ ? inpenv_ + (ax - inpenv_) * kEnvAttack : inpenv_ * kInpRelease;
        pphenv_ = ax > pphenv_ ? pphenv_ + (ax - pphenv_) * kEnvAttack : pphenv_ * kPphRelease;
        // the detectors' voltages fall as the level rises: the firmware complements both readings
        // before use (COMB at $BE01 for INPENV, at $FBCD for PPHENV)
        bus.ana[3] = uint8_t(255.0 - std::min(255.0, inpenv_ * env_scale));
        bus.ana[2] = uint8_t(255.0 - std::min(255.0, pphenv_ * env_scale));

        // the converter's input: the delay route through the mute FET, plus the feedback (IC79-D);
        // the stages before it clip at their rails (assumed +6 dB over the converter's full scale)
        double sum = x * mute + fb_;
        sum = soft_clip(sum, kRail);
        // bits for the next 1/128 kHz, on a 512 kHz grid for the reconstruction filter
        const bool record = (bus.port1_out & 0x80) != 0;
        const double nb = fclk / (4.0 * kRate);
        double yd = dec_.y;
        for (int sub = 0; sub < 4; sub++) {
            const double xs = xin_prev_ + (sum - xin_prev_) * double(sub + 1) * 0.25;
            bitacc_ += nb;
            double ysum = 0;
            int ny = 0;
            while (bitacc_ >= 1.0) {
                bitacc_ -= 1.0;
                const int b = enc_.encode(xs);
                const uint32_t ra = rpage_ * kPageBits + bitpos_, wa = wpage_ * kPageBits + bitpos_;
                if (record) {
                    if (b) mem_[wa >> 6] |= uint64_t(1) << (wa & 63);
                    else mem_[wa >> 6] &= ~(uint64_t(1) << (wa & 63));
                }
                // the board writes the nibble (RWSEL = 0) before it reads (RWSEL = 1) at the same nibble
                // address: with the read page = the write page (0 ms) it reads back what it just wrote
                const int rb = int((mem_[ra >> 6] >> (ra & 63)) & 1);
                ysum += dec_.bit(rb);
                ny++;
                // held clear: no page end, no NMI; the counter's nibble 0 is bit 256 of a page, so the
                // first NMI (FAST6, its bit 7) comes 256 bits after PA4 falls
                if (!bus.counting()) bitpos_ = kPageBits / 2;
                else if (++bitpos_ == kPageBits) {
                    bitpos_ = 0;
                    // the page words the firmware wrote since the last NMI take effect at the page's end
                    wpage_ = uint32_t((bus.page[0] << 8 | bus.page[1]) & (kPages - 1));
                    rpage_ = uint32_t((bus.page[2] << 8 | bus.page[3]) & (kPages - 1));
                    nmi_due_ = true;
                }
            }
            yd = ny ? ysum / ny : dec_.y;
            yd = recon_[1].run(recon_[0].run(yd));
        }
        xin_prev_ = sum;
        const double da = yd * kConverterGain;   // DAOUT

        // feedback: invert (FBKINV), low cut (C609 into the switched shunt), high cut (R626 / R627 into C610), VCA
        double f = (bus.l174 & L174_FBKINV) ? -da : da;
        f = locut_.hp(f);
        if (hicut_on_) f = hicut_.lp(f);
        fb_ = f * g_fbk;

        // outputs: DLYINV set = the DA output as it is; the pan VCA (linear, complementary outputs)
        const double dly = ((l374 & L374_DLYINV) ? da : -da) * g_dly;
        const double dir = x * g_dir;
        double ol = 0, orr = 0;
        // not panned: both sides, phase reversed between them (owner's manual 5.5, case 4: "equal
        // strength, but phase reversed to both LEFT and RIGHT"); which side is inverted is not legible
        // on the sheet 5 scan, so the right one is
        if (l374 & L374_PSDLY) ol += dly, orr -= dly;
        else ol += dly * pan, orr += dly * (1.0 - pan);      // delay: 0 = right, 99 = left
        if (l374 & L374_PSDIR) ol += dir, orr += dir;
        else ol += dir * (1.0 - pan), orr += dir * pan;      // direct: 0 = left, 99 = right
        l = ol;
        r = orr;
        return true;
    }

    // the display as the scan last drew it: digit k (0-11) as 7 segments, LED code (phase*10+bit)
    uint8_t digit_segments(int k) const {
        // the front panel drawing's dNK: nibble N of phase K; panel order DELAY d10-13, PRESET d14-15,
        // FEEDBACK d00-01, OUTPUT d02-03, MODULATION d04-05
        static const int nib[12] = {1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0};
        static const int ph[12] = {0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5};
        const int v = nib[k] ? bus.disp_bcd[ph[k]] >> 4 : bus.disp_bcd[ph[k]] & 15;
        return seg4511(v);
    }
    bool led(int code) const { return (bus.disp_led[code / 10] >> (code % 10)) & 1; }
    uint32_t delay_pages() const { return (wpage_ - rpage_) & (kPages - 1); }
    double bit_clock() const { return std::max(kBitFloor, kBitNominal * x1_loop_.y / 170.0); }

    static constexpr double kRail = 2.0;
    static constexpr double kConverterGain = 0.7079458;   // -3.0 dB: with the filter's -0.5 dB, the -3.5 dB the firmware makes up
    static constexpr double kLoopDb = 3.8;                // FBK $18 (99 %): loop gain +0.3 dB (owner's manual 5.2)

private:
    static double soft_clip(double x, double rail) {
        const double a = std::fabs(x);
        if (a < 0.7 * rail) return x;
        const double k = 0.3 * rail;
        const double y = 0.7 * rail + k * std::tanh((a - 0.7 * rail) / k);
        return x < 0 ? -y : y;
    }
    // the firmware's PAN codes for positions 0, 5, 10, 20 ... 90, 95, 99 (driven and read back); the
    // code is taken back to a position and the panner is linear in it (SOURCE.md)
    static double pan_position(int code) {
        static const int c[13] = {0, 10, 21, 38, 54, 68, 81, 95, 110, 129, 160, 187, 255};
        static const int p[13] = {0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95, 99};
        for (int i = 1; i < 13; i++)
            if (code <= c[i]) return (p[i - 1] + double(p[i] - p[i - 1]) * (code - c[i - 1]) / (c[i] - c[i - 1])) / 99.0;
        return 1.0;
    }
    void set_filters(uint8_t l374) {
        // LF: R625 100K always, R623 33K with LF0, R624 15K with LF1, into C609 47n
        double g = 1.0 / 100e3;
        if (l374 & L374_LF0) g += 1.0 / 33e3;
        if (l374 & L374_LF1) g += 1.0 / 15e3;
        locut_.set_tau(kRate, 47e-9 / g);
        // HF: R626 5K6 in with HF0, R627 10K in with HF1, into C610 3n3; none = no filter
        const double r = ((l374 & L374_HF0) ? 5.6e3 : 0.0) + ((l374 & L374_HF1) ? 10e3 : 0.0);
        hicut_on_ = r > 0;
        if (hicut_on_) hicut_.set_tau(kRate, r * 3.3e-9);
    }

    static constexpr double kEnvAttack = 0.2;
    // releases: INPENV C618 0.22 uF into R653 22K (4.8 ms), PPHENV C616 2.2 uF into R656 33K (73 ms)
    static constexpr double kInpRelease = 0.998387;   // exp(-1 / (128 kHz x 4.84 ms))
    static constexpr double kPphRelease = 0.999892;   // exp(-1 / (128 kHz x 72.6 ms))

    std::vector<uint64_t> mem_;
    Adm enc_, dec_;
    Biquad recon_[2];
    OnePole mute_, vca_[4], x1_rc_, x1_loop_, locut_, hicut_;
    bool hicut_on_ = false;
    double ecredit_ = 0, bitacc_ = 0, fb_ = 0, xin_prev_ = 0;
    double inpenv_ = 0, pphenv_ = 0;
    uint32_t bitpos_ = 0, wpage_ = 0, rpage_ = 0;
    bool nmi_due_ = false;
    uint8_t last374_ = 0xFF, last174_ = 0xFF;
};

}  // namespace tc2290
