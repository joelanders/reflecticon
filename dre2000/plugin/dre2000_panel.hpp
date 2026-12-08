// The DRE-2000's remote controller as the kit's hardware panel (kit::PanelLayout). The mainframe
// has no controls; the remote is the unit's front panel. Drawn at the positions of straight-on
// reference photos of a remote (local reference only: nothing of them is shipped, this is a vector
// drawing). Millimetres; the proportions are the photos', the overall size (170 x 245) assumed.
//
// The panel is the firmware's own. A key sends the byte the remote sends for it into the Z80's
// serial port, and the firmware does the rest (Engine::press). The displays and LEDs are the bytes
// the firmware last sent the remote for each of its addresses (Firmware::remote). The key bytes,
// the addresses and their bits were found by driving the v.02 firmware with every byte and reading
// its key dispatch at 019A (CONFIRMED for what each byte does; which byte the remote's ENTER key
// sends is not known, below):
//   01-0F   BUZZER ON/OFF (all toggle 380E)        10-13 / 14-17  LOW CUT 30-200 Hz / HIGH CUT 2.5k-13k
//   20-23   RT LOW FREQ RANGE x0.5-x2.0            24-27          RT HIGH FREQ RANGE x0.25-x1.0
//   30      REVERB TIME                            31-35          E.RFL / SUB REV levels, E.RFL / PRE DLY / SUB REV delays
//                                                                 (K1, K2, T1, T2 in the echo and delay programs)
//   36      WRITE                                  37-3F          READ (each commits a typed value first)
//   40-47   the program keys                       50-59, 5A      the digits, the point
//   70, 71  UP, DOWN                               72-FF          ignored by the firmware
// v.02 has no byte that only ends a typed entry: the next function key, UP or DOWN, WRITE or READ
// does. ENTER sends 3F here (HYPOTHESIS), which commits as READ does and leaves READ armed.
//
// Remote addresses (segment bits a..g = 0..6, point 7): 03 the green key LEDs (K1, K2, T1, T2),
// 04 the blue ones (REVERB TIME, E.RFL and SUB REV levels, E.RFL / PRE DLY / SUB REV delays),
// 05 RT LOW (bits 0-3) and RT HIGH (4-7), 06 LOW CUT (0-3) and HIGH CUT (4-7), 07 the programs,
// 08-09 REVERB TIME, 0A LEVEL (bit 7 lights the leading "0.", as the photo of a lit remote at the
// power-up values shows: 3.0 / 0.5 / 45), 0B-0D DELAY TIME.
#pragma once
#include "../../shared/core/panel.hpp"
#include "../core/dre2000.hpp"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace dre2000plug {

enum DreLed {
    LedLowCut = 0,     // 4: LOW CUT FREQ 30, 50, 100, 200 Hz
    LedHighCut = 4,    // 4: HIGH CUT FREQ 2.5k, 5k, 10k, 13 kHz
    LedRtLow = 8,      // 4: RT LOW FREQ RANGE
    LedRtHigh = 12,    // 4: RT HIGH FREQ RANGE
    LedBlue = 16,      // 6: REVERB TIME, then the blue halves of the five LEVEL / DELAY TIME keys
    LedGreen = 22,     // 4: the green halves: K1, K2, T1, T2
    LedProgram = 26,   // 8: A-D REVERB, ECHO-1, ECHO-2, DELAY-1, DELAY-2
    LedBuzzer = 34,
    NumDreLeds = 35,
};
constexpr int kGreenHalf = 0x100;   // a two-colour key's lower (green) half: its id, plus the key's byte

inline kit::PanelLayout dre2000_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 170.0f;
    L.height = 245.0f;
    L.face = 0xffc4c4c0;   // the silver case
    L.ink = 0xff2c2c2c;
    L.px_per_mm = 2.85f;
    L.leds = NumDreLeds;
    L.digits = 7;
    L.notes = "The remote, keys and displays as the firmware drives them. Not driven: the HEADROOM meter. "
              "LOW CUT / HIGH CUT light their keys only (the analog filters are not modelled); the buzzer is silent. "
              "ENTER sends the byte READ does (v.02 has no separate one).";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.0f, int just = E::Centre, uint32_t col = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.colour = col;
        add(e);
    };
    auto rect = [&](float x0, float y0, float x1, float y1, uint32_t col) {
        E e;
        e.kind = E::Path;
        char d[96];
        std::snprintf(d, sizeof d, "M%.2f %.2f H%.2f V%.2f H%.2f Z", x0, y0, x1, y1, x0);
        e.text = d;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.colour = col;
        add(e);
    };
    auto frame = [&](float x, float y, float w, float h, const char* caption) {
        E e;
        e.kind = E::Frame;
        e.x = x, e.y = y, e.w = w, e.h = h, e.text = caption;
        add(e);
    };
    auto window = [&](float x, float y, float w, float h) {
        E e;
        e.kind = E::Window;
        e.x = x, e.y = y, e.w = w, e.h = h, e.colour = 0xff1c1414;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, float d = 1.6f) {
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = id;
        add(e);
    };
    auto key = [&](float x, float y, float w, float h, int id, const char* legend, int style, uint32_t col, float size = 0,
                   const char* hotkey = "") {
        E e;
        e.kind = E::Key;
        e.x = x, e.y = y, e.w = w, e.h = h, e.id = id, e.text = legend, e.style = style, e.colour = col, e.size = size;
        e.hotkey = hotkey;
        add(e);
    };
    auto digit = [&](float x, float y, int id) {
        E e;
        e.kind = E::Digit;
        e.x = x, e.y = y, e.w = 10.0f, e.h = 13.0f, e.id = id;
        add(e);
    };
    const uint32_t blue = 0xff3070d8, green = 0xff2bb14e, orange = 0xffec6a2a, grey = 0xff8c8c8a, legendLight = 0xffe4e4e0;

    // the case: logo strip, the grey key field, DIGITAL under it
    text(30.0f, 11.6f, "SONY", 4.6f, E::Left);
    text(66.0f, 11.4f, "DIGITAL REVERBERATOR", 1.7f, E::Left);
    rect(100.0f, 8.6f, 136.0f, 13.6f, 0xff3466c4);
    text(118.0f, 11.1f, "DRE 2000", 3.0f, E::Centre, 0xffe6ecff);
    rect(12.0f, 17.0f, 158.0f, 214.0f, 0xffd8d8d4);
    text(20.0f, 232.0f, "DIGITAL", 7.5f, E::Left, 0xff3a3f78);

    // HEADROOM (the remote's own meter: not driven) and BUZZER ON/OFF
    frame(18.0f, 21.0f, 63.0f, 12.0f, "HEADROOM");
    window(19.5f, 23.5f, 60.0f, 8.0f);
    const char* hr[4] = {"30", "20", "10", "0dB"};
    for (int k = 0; k < 4; k++) {
        led(26.0f + 15.0f * k, 26.0f, -1);
        text(26.0f + 15.0f * k, 30.0f, hr[k], 1.8f, E::Centre, legendLight);
    }
    text(137.5f, 31.0f, "BUZZER", 1.8f, E::Right);
    key(139.0f, 22.0f, 13.5f, 10.5f, 0x01, "ON/OFF", E::ColourSquare, 0xff6a6a68, 1.7f);
    led(142.0f, 24.5f, LedBuzzer);

    // four rows of four keys in two brackets: the cut filters, then the RT ranges
    const float x1 = 17.0f, x2 = 88.2f, kw = 15.0f, pitch = 16.6f;
    auto keyRow = [&](float y, const char* capL, const char* capR, int idL, int idR, int ledL, int ledR, const char* const* legends) {
        frame(x1, y - 3.5f, 64.8f, 14.5f, capL);
        frame(x2, y - 3.5f, 64.8f, 14.5f, capR);
        for (int k = 0; k < 8; k++) {
            const float x = (k < 4 ? x1 : x2) + pitch * float(k & 3);
            key(x, y, kw, 10.0f, (k < 4 ? idL : idR) + (k & 3), legends[k], E::DarkSquare, legendLight, 2.1f);
            led(x + 2.6f, y + 2.2f, (k < 4 ? ledL : ledR) + (k & 3));
        }
    };
    const char* cuts[8] = {"30", "50", "100", "200Hz", "2.5k", "5k", "10k", "13kHz"};
    const char* ranges[8] = {"x0.5", "x1.0", "x1.5", "x2.0", "x0.25", "x0.33", "x0.5", "x1.0"};
    keyRow(41.0f, "LOW CUT FREQ", "HIGH CUT FREQ", 0x10, 0x14, LedLowCut, LedHighCut, cuts);
    keyRow(57.5f, "RT LOW FREQ RANGE", "RT HIGH FREQ RANGE", 0x20, 0x24, LedRtLow, LedRtHigh, ranges);

    // the three displays: REVERB TIME (s), LEVEL, DELAY TIME (ms)
    frame(51.0f, 71.0f, 35.5f, 20.5f, "LEVEL");
    frame(88.2f, 71.0f, 64.8f, 20.5f, "DELAY TIME");
    window(17.0f, 74.0f, 32.0f, 16.0f);
    window(52.5f, 74.0f, 32.5f, 16.0f);
    window(89.7f, 74.0f, 62.0f, 16.0f);
    digit(19.5f, 75.0f, 0);
    digit(32.0f, 75.0f, 1);
    digit(55.5f, 75.0f, 2);
    digit(68.5f, 75.0f, 3);
    digit(99.0f, 75.0f, 4);
    digit(112.0f, 75.0f, 5);
    digit(125.0f, 75.0f, 6);
    text(47.5f, 89.4f, "SEC", 1.5f, E::Right, legendLight);
    text(150.0f, 89.4f, "m SEC", 1.5f, E::Right, legendLight);

    // the function keys: REVERB TIME, then five two-colour keys (blue for the reverbs, green for
    // the echo and delay programs; one key, one byte)
    key(17.0f, 92.5f, 32.0f, 15.5f, 0x30, "REVERB TIME", E::ColourSquare, blue, 2.4f);
    led(20.0f, 95.0f, LedBlue);
    const float fx[5] = {52.0f, 72.2f, 93.6f, 113.6f, 133.8f};
    const char* top[5] = {"E.RFL", "SUB REV", "E.RFL", "PRE DLY", "SUB REV"};
    const char* low[5] = {"K1", "K2", "T1", "T2", ""};
    for (int k = 0; k < 5; k++) {
        key(fx[k], 92.5f, 18.6f, 7.75f, 0x31 + k, top[k], E::ColourSquare, blue, 2.2f);
        led(fx[k] + 2.4f, 94.5f, LedBlue + 1 + k);
        key(fx[k], 100.25f, 18.6f, 7.75f, kGreenHalf + 0x31 + k, low[k], E::ColourSquare, green, 2.2f);
        if (k < 4) led(fx[k] + 2.4f, 102.25f, LedGreen + k);
    }

    // the programs, two columns of four
    const char* progs[8] = {"A REVERB", "B REVERB", "C REVERB", "D REVERB", "ECHO-1", "ECHO-2", "DELAY-1", "DELAY-2"};
    const float row[5] = {116.0f, 133.4f, 150.8f, 168.2f, 185.6f}, kh = 15.5f;
    for (int k = 0; k < 8; k++) {
        const float x = k < 4 ? 19.6f : 39.7f;
        key(x, row[k & 3], 18.4f, kh, 0x40 + k, progs[k], E::ColourSquare, k < 4 ? blue : green, 2.1f);
        led(x + 2.6f, row[k & 3] + 2.6f, LedProgram + k);
    }

    // WRITE / READ / UP / DOWN and the keypad
    const float cw = 18.0f, c0 = 72.2f, c1 = 93.4f, c2 = 112.4f, c3 = 132.8f;
    key(c0, row[0], cw, kh, 0x36, "WRITE", E::ColourSquare, orange, 2.4f);
    key(c0, row[1], cw, kh, 0x37, "READ", E::ColourSquare, grey, 2.4f);
    key(c0, row[3], cw, kh, 0x70, "UP", E::ColourSquare, grey, 2.4f, "UP");
    key(c0, row[4], cw, kh, 0x71, "DOWN", E::ColourSquare, grey, 2.4f, "DOWN");
    const char* pad = "789456123";
    for (int k = 0; k < 9; k++) {
        const char lab[2] = {pad[k], 0};
        const float x = k % 3 == 0 ? c1 : k % 3 == 1 ? c2 : c3;
        key(x, row[k / 3], cw, kh, 0x50 + (pad[k] - '0'), lab, E::ColourSquare, grey, 5.0f, lab);
    }
    key(c1, row[3], c3 - c1 - 1.4f, kh, 0x50, "0", E::ColourSquare, grey, 5.0f, "0");
    key(c3, row[3], cw, kh, 0x5A, ".", E::ColourSquare, grey, 5.0f, ".");
    key(c1, row[4], c3 + cw - c1, kh, 0x3F, "ENTER", E::ColourSquare, orange, 2.6f, "\\r");
    return L;
}

// What the remote shows now: the bytes the firmware last sent it. adopt/serial: the machine's offer.
inline kit::PanelState dre2000_panel_state(const dre2000::Firmware& fw, const std::vector<float>& adopt, uint32_t serial) {
    kit::PanelState p;
    p.valid = true;
    auto r = [&](int a) { return fw.remote(a); };
    const uint8_t lv = r(0x0A);
    p.digits = {r(0x08), r(0x09), uint8_t(lv & 0x80 ? 0xBF : 0x00), uint8_t(lv & 0x7F), r(0x0B), r(0x0C), r(0x0D)};
    p.leds.assign(NumDreLeds, 0);
    auto bit = [&](int a, int b) { return uint8_t((r(a) >> b & 1) ? 255 : 0); };
    for (int k = 0; k < 4; k++) {
        p.leds[size_t(LedLowCut + k)] = bit(0x06, k);
        p.leds[size_t(LedHighCut + k)] = bit(0x06, 4 + k);
        p.leds[size_t(LedRtLow + k)] = bit(0x05, k);
        p.leds[size_t(LedRtHigh + k)] = bit(0x05, 4 + k);
        p.leds[size_t(LedGreen + k)] = bit(0x03, k);
    }
    for (int k = 0; k < 6; k++) p.leds[size_t(LedBlue + k)] = bit(0x04, k);
    for (int k = 0; k < 8; k++) p.leds[size_t(LedProgram + k)] = bit(0x07, k);
    p.leds[LedBuzzer] = fw.buzzer() ? 255 : 0;
    p.adopt = adopt;
    p.adopt_serial = serial;
    return p;
}

}  // namespace dre2000plug
