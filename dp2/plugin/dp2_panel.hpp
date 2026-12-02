// The DP/2 front panel for the kit's hardware mode (kit::PanelLayout). 19" 1U, millimetres.
//
// Drawn by function, not from a photograph (none was to hand): the display, the two digits and each key
// are there, but the positions are schematic and each key's legend says what the unit's own OS does
// with it, found by pressing every key code in the emulator and reading the display (private project,
// round 3-5). No maker's name or logo is drawn.
//
// The panel's own controller is not emulated (its ROM is not dumped): the OS talks to it over a serial
// link whose commands are decoded (core/panel.h), so the display, digits and LEDs are what the OS
// writes, and a key here is the byte the panel would send.
//
// Ids:
//   keys     the panel's raw key codes: 1 CONFIG, 3 B, 4 A, 5 SYSTEM/MIDI, 6 NEXT, 9 EDIT, 10 WRITE,
//            11 right, 12 left, 13 SELECT; the data knob as two keys, 20 one detent down, 21 one up.
//            Codes 2, 7, 14 and 15 are not identified and not drawn (7 and 15 go to preset 0).
//   LEDs     the OS's LED numbers 0-31: 16-23 the left digit, 24-31 the right (as digits here),
//            7 unit A, 6 unit B, 3 configuration, 15 A bypassed, 14 B bypassed; 2, 10, 11 not identified
//   digits   0 left, 1 right: the number of the preset or configuration shown
//   alpha    the 2 x 16 LCD, line 1 then line 2
#pragma once
#include "../../shared/core/panel.hpp"
#include <string>

namespace dp2plug {

enum Dp2Key {
    KeyConfig = 1, KeyB = 3, KeyA = 4, KeySystem = 5, KeyNext = 6, KeyEdit = 9, KeyWrite = 10, KeyRight = 11,
    KeyLeft = 12, KeySelect = 13, KeyKnobDown = 20, KeyKnobUp = 21
};
constexpr int kLeds = 32, kDigits = 2, kLcd = 32;
enum Dp2Led { LedConfig = 3, LedUnitB = 6, LedUnitA = 7, LedBypassB = 14, LedBypassA = 15 };

inline kit::PanelLayout dp2_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.face = 0xff1a1b1d;
    L.ink = 0xffdcdcd4;
    L.leds = kLeds;
    L.digits = kDigits;
    L.alpha = kLcd;
    L.notes = "Drawn by function, not from a photograph: positions are schematic, and each key is named by what the "
              "unit's OS does with it. The panel's own controller is not emulated; the display, digits and LEDs are "
              "what the OS sends it. Key codes 2, 7, 14 and 15 are not drawn (not identified).";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.0f, int just = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto hole = [&](float cx, float cy) {
        E e;
        e.kind = E::Hole, e.x = cx - 4.5f, e.y = cy - 3.2f, e.w = 9.0f, e.h = 6.4f, e.style = 0;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t colour = 0xffff3020) {
        E e;
        e.kind = E::Led, e.x = cx - 0.9f, e.y = cy - 0.9f, e.w = 1.8f, e.h = 1.8f, e.id = id, e.colour = colour;
        add(e);
    };
    auto key = [&](float x, float y, int id, const char* legend, const char* hotkey, float w = 11.0f) {
        E e;
        e.kind = E::Key, e.x = x, e.y = y, e.w = w, e.h = 8.0f, e.id = id, e.text = legend, e.size = 1.9f;
        e.style = E::DarkSquare, e.hotkey = hotkey;
        add(e);
    };

    hole(5.7f, 9.0f), hole(5.7f, 35.4f), hole(477.3f, 9.0f), hole(477.3f, 35.4f);
    text(24.0f, 20.0f, "DP/2", 4.2f, E::Left);
    text(24.0f, 26.0f, "PARALLEL EFFECTS PROCESSOR", 1.7f, E::Left);

    // the two digits: the preset or configuration number
    {
        E w;
        w.kind = E::Window, w.x = 96.0f, w.y = 11.0f, w.w = 21.0f, w.h = 17.0f;
        add(w);
        for (int d = 0; d < kDigits; d++) {
            E g;
            g.kind = E::Digit, g.x = 98.5f + 8.5f * float(d), g.y = 13.0f, g.w = 7.5f, g.h = 13.0f, g.id = d;
            add(g);
        }
        text(106.5f, 33.0f, "PRESET", 1.7f);
    }
    // the LCD, two lines of 16
    {
        E w;
        w.kind = E::Window, w.x = 128.0f, w.y = 10.0f, w.w = 104.0f, w.h = 19.0f, w.colour = 0xff3a4a20;
        add(w);
        for (int line = 0; line < 2; line++) {
            E a;
            a.kind = E::Alpha, a.x = 132.0f, a.y = 12.0f + 8.0f * float(line), a.w = 96.0f, a.h = 6.0f;
            a.id = 16 * line, a.count = 16;
            add(a);
        }
    }
    // units and configuration
    text(256.0f, 9.0f, "UNIT", 1.7f);
    key(244.0f, 13.0f, KeyA, "A", "a");
    key(257.0f, 13.0f, KeyB, "B", "b");
    led(249.5f, 25.0f, LedUnitA), led(262.5f, 25.0f, LedUnitB);
    text(256.0f, 30.0f, "BYPASS", 1.5f);
    led(249.5f, 33.5f, LedBypassA, 0xffffb020), led(262.5f, 33.5f, LedBypassB, 0xffffb020);
    key(276.0f, 13.0f, KeyConfig, "CONFIG", "c", 13.0f);
    led(282.5f, 25.0f, LedConfig);
    // pages
    key(296.0f, 13.0f, KeyEdit, "EDIT", "e");
    key(309.0f, 13.0f, KeySystem, "SYS/MIDI", "m", 13.0f);
    key(324.0f, 13.0f, KeyWrite, "WRITE", "w");
    // moving about
    key(345.0f, 13.0f, KeyLeft, "<", "[");
    key(358.0f, 13.0f, KeyRight, ">", "]");
    key(371.0f, 13.0f, KeyNext, "NEXT", "UP");
    key(384.0f, 13.0f, KeySelect, "SELECT", "\r", 13.0f);
    // the data knob, one detent per press
    text(425.0f, 9.0f, "DATA", 1.7f);
    key(406.0f, 13.0f, KeyKnobDown, "-", "-", 18.0f);
    key(426.0f, 13.0f, KeyKnobUp, "+", "=", 18.0f);
    return L;
}

}  // namespace dp2plug
