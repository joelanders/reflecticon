// The DP/4 front panel for the kit's hardware mode (kit::PanelLayout). 19" 1U, millimetres.
//
// Drawn by function, not from a photograph (none was to hand): the display, the two digits and each key
// are there, but the positions are schematic and each key's legend says what the unit's own OS does
// with it, from the OS's key table and handlers and by pressing the keys in the emulator (private
// project, DP/4 rounds 3-4). No maker's name or logo is drawn.
//
// The panel's own controller is not emulated (its ROM is not dumped): the OS talks to it over the 6850
// ACIA, whose commands are decoded (core/panel.h), so the display, digits and LEDs are what the OS
// writes, and a key here is the byte the panel would send.
//
// Ids:
//   keys     the panel's raw key codes: 0 CONFIG, 1-4 units D C B A, 5 SYSTEM, 6 EDIT, 8 CANCEL,
//            10 WRITE, 11 right, 12 left, 13 SELECT; the data knob as two keys, 20 one detent down,
//            21 one up. 7 and 15 are the footswitches (jacks, not drawn); 9 and 14 are invalid codes.
//   LEDs     the OS's LED numbers 0-31: 0 CONFIG, 1-4 unit D C B A selected, 5 SYSTEM, 6 EDIT,
//            13 SELECT, 9-12 unit D C B A bypassed, 16-23 the left digit, 24-31 the right (as digits)
//   digits   0 left, 1 right: the number of the configuration or preset shown
//   alpha    the 2 x 16 LCD, line 1 then line 2
#pragma once
#include "../../shared/core/panel.hpp"
#include <string>

namespace dp4plug {

enum Dp4Key {
    KeyConfig = 0, KeyD = 1, KeyC = 2, KeyB = 3, KeyA = 4, KeySystem = 5, KeyEdit = 6, KeyCancel = 8, KeyWrite = 10,
    KeyRight = 11, KeyLeft = 12, KeySelect = 13, KeyKnobDown = 20, KeyKnobUp = 21
};
constexpr int kLeds = 32, kDigits = 2, kLcd = 32;
enum Dp4Led {
    LedConfig = 0, LedSelD = 1, LedSelC = 2, LedSelB = 3, LedSelA = 4, LedSystem = 5, LedEdit = 6, LedBypD = 9,
    LedBypC = 10, LedBypB = 11, LedBypA = 12, LedSelect = 13
};

inline kit::PanelLayout dp4_layout() {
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
              "what the OS sends it. The footswitch jacks are not drawn.";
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
    text(24.0f, 20.0f, "DP/4", 4.2f, E::Left);
    text(24.0f, 26.0f, "PARALLEL EFFECTS PROCESSOR", 1.7f, E::Left);

    // the two digits: the configuration or preset number
    {
        E w;
        w.kind = E::Window, w.x = 96.0f, w.y = 11.0f, w.w = 21.0f, w.h = 17.0f;
        add(w);
        for (int d = 0; d < kDigits; d++) {
            E g;
            g.kind = E::Digit, g.x = 98.5f + 8.5f * float(d), g.y = 13.0f, g.w = 7.5f, g.h = 13.0f, g.id = d;
            add(g);
        }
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
    // the units: select (a second press bypasses), LEDs for selected and bypassed
    text(266.0f, 9.0f, "UNIT", 1.7f);
    const struct {
        int key, sel, byp;
        const char *legend, *hotkey;
    } units[4] = {{KeyA, LedSelA, LedBypA, "A", "a"}, {KeyB, LedSelB, LedBypB, "B", "b"},
                  {KeyC, LedSelC, LedBypC, "C", "c"}, {KeyD, LedSelD, LedBypD, "D", "d"}};
    for (int u = 0; u < 4; u++) {
        const float x = 242.0f + 12.5f * float(u);
        key(x, 13.0f, units[u].key, units[u].legend, units[u].hotkey);
        led(x + 5.5f, 25.0f, units[u].sel);
        led(x + 5.5f, 33.5f, units[u].byp, 0xffffb020);
    }
    text(266.0f, 30.0f, "BYPASS", 1.5f);
    // modes
    key(296.0f, 13.0f, KeyConfig, "CONFIG", "g", 13.0f);
    led(302.5f, 25.0f, LedConfig);
    key(311.0f, 13.0f, KeySelect, "SELECT", "\r", 13.0f);
    led(317.5f, 25.0f, LedSelect);
    key(326.0f, 13.0f, KeyEdit, "EDIT", "e");
    led(331.5f, 25.0f, LedEdit);
    key(339.0f, 13.0f, KeySystem, "SYSTEM", "m", 13.0f);
    led(345.5f, 25.0f, LedSystem);
    // actions and moving about
    key(356.0f, 13.0f, KeyWrite, "WRITE", "w");
    key(369.0f, 13.0f, KeyCancel, "CANCEL", "x", 12.0f);
    key(385.0f, 13.0f, KeyLeft, "<", "[");
    key(398.0f, 13.0f, KeyRight, ">", "]");
    // the data knob, one detent per press
    text(437.0f, 9.0f, "DATA", 1.7f);
    key(418.0f, 13.0f, KeyKnobDown, "-", "-", 18.0f);
    key(438.0f, 13.0f, KeyKnobUp, "+", "=", 18.0f);
    return L;
}

}  // namespace dp4plug
