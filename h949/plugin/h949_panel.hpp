// The H949's front panel (HP941), drawn from the photograph on the owner's manual's cover (service manual
// PDF p53) and laid out in millimetres on a 19" 2U face. No maker's name or logo is drawn. Every control is the unit's own: knobs bound to
// host parameters, the push buttons as keys whose locked-in state the machine reports (PanelState::locked),
// the PITCH RATIO display, the INPUT LEVEL LEDs, the function LEDs and the CONTROL MODE LEDs.
#pragma once
#include "../../shared/core/panel.hpp"
#include <cstdio>
#include <string>
#include <utility>

namespace h949plug {

// Panel key ids (Machine::panel_key).
enum Key {
    KeyFunctionSelect = 1,
    KeyFunction1 = 2,   // .. KeyFunction1 + 3: the four function switches
    KeyAlgorithm = 6,
    KeyControl1 = 7,    // .. + 2: MANUAL, KEYBOARD, CV+MAN
    KeyRepeat = 10,
    KeyLine = 11,
    KeyDelayOnly1 = 20,   // .. + 5: DELAY ONLY OUTPUT 6.25 .. 200
    KeyMain1 = 30,        // .. + 5: MAIN OUTPUT 6.25 .. 200
};
// PanelState::leds
enum Led {
    LedLimit, LedNormal3, LedNormal2, LedNormal1, LedPresent,   // INPUT LEVEL, top to bottom
    LedFnRed1 = 5,     // .. + 3: a function switch's lower (red) function is on
    LedFnGreen1 = 9,   // .. + 3: its upper (green) function is on
    LedControl1 = 13,  // .. + 2: CONTROL MODE
    NumLeds = 16
};

inline kit::PanelLayout h949_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f, L.height = 88.9f;
    L.face = 0xff121212, L.ink = 0xffdcdcd4;
    L.leds = NumLeds, L.digits = 4;
    const uint32_t red = 0xffe8402c, green = 0xff3fbf4a, yellow = 0xffe8c43a;
    auto text = [&](float x, float y, const char* t, float size = 1.6f, int style = E::Centre, uint32_t colour = 0) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = t, e.size = size, e.style = style, e.colour = colour;
        L.elements.push_back(e);
    };
    auto frame = [&](float x, float y, float w, float h, const char* caption) {
        E e;
        e.kind = E::Frame, e.x = x, e.y = y, e.w = w, e.h = h, e.text = caption, e.size = 1.8f;
        L.elements.push_back(e);
    };
    auto key = [&](int id, float cx, float cy, float w = 10.4f, float h = 8.4f) {
        E e;
        e.kind = E::Key, e.id = id, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = E::LightSquare;
        L.elements.push_back(e);
    };
    auto led = [&](int id, float cx, float cy, uint32_t colour, float d = 2.6f) {
        E e;
        e.kind = E::Led, e.id = id, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.colour = colour;
        L.elements.push_back(e);
    };
    auto pot = [&](const char* param, float cx, float cy, const char* ends, float d = 11.0f) {
        E e;
        e.kind = E::Pot, e.param = param, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.text = ends, e.size = 1.5f,
        e.style = E::Dial300, e.colour = 0xff1c1c1c;
        L.elements.push_back(e);
    };
    // a printed bracket under a row of buttons: the line, its two ends turned up, the caption in a gap
    auto bracket = [&](float x0, float x1, float y, const char* caption, float tw) {
        const float m = (x0 + x1) / 2, t = 0.3f;
        auto bar = [&](float x, float yy, float w, float h) {
            E e;
            e.kind = E::Path, e.x = x, e.y = yy, e.w = w, e.h = h;
            char b[160];
            std::snprintf(b, sizeof b, "M %.2f %.2f h %.2f v %.2f h %.2f Z", x, yy, w, h, -w);
            e.text = b;
            L.elements.push_back(e);
        };
        bar(x0, y - 1.6f, t, 1.6f + t);
        bar(x1 - t, y - 1.6f, t, 1.6f + t);
        bar(x0, y, m - tw / 2 - x0, t);
        bar(m + tw / 2, y, x1 - m - tw / 2, t);
        text(m, y + t / 2, caption, 1.5f);
    };
    // rack ears
    for (auto [x, y] : {std::pair<float, float>{6.6f, 5.8f}, {6.6f, 83.1f}, {476.4f, 5.8f}, {476.4f, 83.1f}}) {
        E e;
        e.kind = E::Hole, e.x = x - 5.0f, e.y = y - 1.9f, e.w = 10.0f, e.h = 3.8f, e.style = 0;
        L.elements.push_back(e);
    }
    // The maker's name before HARMONIZER is left off, as on every kit panel; HARMONIZER stays where the
    // unit prints it (centred at 261.3 mm, measured off the drawing with the name).
    text(261.3f, 7.3f, "H   A   R   M   O   N   I   Z   E   R", 2.4f);
    text(414.0f, 8.3f, "MODEL H949", 1.8f);

    // INPUT LEVEL: the five LEDs, the knob, REPEAT
    frame(37.2f, 11.2f, 76.8f, 44.8f, "INPUT LEVEL");
    const float ly[5] = {23.0f, 29.6f, 36.3f, 42.9f, 49.3f};
    led(LedLimit, 61.7f, ly[0], red);
    led(LedNormal3, 61.7f, ly[1], green);
    led(LedNormal2, 61.7f, ly[2], green);
    led(LedNormal1, 61.7f, ly[3], green);
    led(LedPresent, 61.7f, ly[4], yellow);
    text(58.0f, ly[0], "LIMIT", 1.4f, E::Right);
    text(58.0f, ly[2], "NORMAL", 1.4f, E::Right);
    text(58.0f, ly[4], "PRESENT", 1.4f, E::Right);
    pot("inputLevel", 85.8f, 35.8f, "0|10", 12.0f);
    key(KeyRepeat, 104.7f, 24.4f, 9.6f, 7.6f);
    text(104.7f, 31.4f, "REPEAT", 1.4f);

    // FEEDBACK: LEVEL MAIN / DLY ONLY, EQ LOW / HIGH
    frame(120.7f, 11.2f, 115.1f, 45.4f, "FEEDBACK");
    text(152.6f, 21.8f, "LEVEL", 1.6f);
    text(204.0f, 21.8f, "EQ", 1.6f);
    const float fx[4] = {139.0f, 166.0f, 192.1f, 217.9f};
    const char* const fl[4] = {"MAIN", "DLY ONLY", "LOW", "HIGH"};
    const char* const fp[4] = {"fbMain", "fbDelayOnly", "eqLow", "eqHigh"};
    for (int k = 0; k < 4; k++) {
        text(fx[k], 29.0f, fl[k], 1.5f);
        pot(fp[k], fx[k], 41.6f, k < 2 ? "OFF|MAX" : "CUT|BOOST");
    }

    // PITCH RATIO display, MANUAL, CONTROL MODE
    frame(243.0f, 11.6f, 200.4f, 45.6f, "");
    text(298.1f, 17.8f, "PITCH RATIO", 1.8f);
    {
        E w;
        w.kind = E::Window, w.x = 271.7f, w.y = 26.0f, w.w = 54.7f, w.h = 20.0f;
        L.elements.push_back(w);
        for (int i = 0; i < 4; i++) {
            E d;
            d.kind = E::Digit, d.id = i, d.x = 277.6f + 10.9f * float(i), d.y = 29.3f, d.w = 9.4f, d.h = 13.4f, d.colour = red;
            L.elements.push_back(d);
        }
    }
    text(364.1f, 18.0f, "MANUAL", 1.8f);
    pot("manual", 365.1f, 34.6f, "", 12.0f);
    text(417.9f, 18.4f, "CONTROL MODE", 1.8f);
    const char* const cm[3] = {"MANUAL", "KEYBOARD", "CV+MAN"};
    for (int k = 0; k < 3; k++) {
        const float y = 27.6f + 10.05f * float(k);
        key(KeyControl1 + k, 398.1f, y, 9.6f, 7.6f);
        led(LedControl1 + k, 413.4f, y, red);
        text(417.4f, y, cm[k], 1.4f, E::Left);
    }

    // the lower row
    const float by = 72.9f, above = 66.4f, below = 80.0f;
    key(KeyLine, 41.1f, by);
    text(41.1f, above, "LINE", 1.5f);
    text(41.1f, below, "IN/OUT", 1.3f);
    const float dx[6] = {91.1f, 106.2f, 121.7f, 137.2f, 152.4f, 167.7f};
    const float mx[6] = {314.7f, 329.8f, 344.9f, 360.3f, 375.4f, 390.2f};
    const char* const ms[6] = {"6.25", "12.5", "25", "50", "100", "200"};
    for (int k = 0; k < 6; k++) {
        key(KeyDelayOnly1 + k, dx[k], by);
        text(dx[k], above, ms[k], 1.5f);
        key(KeyMain1 + k, mx[k], by);
        text(mx[k], above, ms[k], 1.5f);
    }
    bracket(86.0f, 172.8f, 85.6f, "DELAY ONLY OUTPUT (MSEC)", 42.0f);
    bracket(309.5f, 350.0f, 79.6f, "DELAY MODE ONLY", 22.0f);
    bracket(309.5f, 395.3f, 85.6f, "MAIN OUTPUT (MSEC)", 32.0f);
    key(KeyFunctionSelect, 196.2f, by);
    text(196.2f, below, "FUNCTION", 1.3f);
    text(196.2f, below + 2.3f, "SELECT", 1.3f);
    // the four function switches: upper (green) labels act with FUNCTION SELECT out, lower (red) with it in;
    // each has one red / green LED, drawn here as a red and a green one side by side
    const float fnx[4] = {218.9f, 233.9f, 249.0f, 264.1f};
    const char* const up[4] = {"DELAY", "RANDOM", "FLANGE", "REVERSE"};
    const char* const lo[4] = {"NORM", "EXTEND", "\xc2\xb5PC \xe2\x99\xaf", "\xc2\xb5PC \xe2\x99\xad"};
    for (int k = 0; k < 4; k++) {
        key(KeyFunction1 + k, fnx[k], by);
        led(LedFnRed1 + k, fnx[k] - 1.5f, 60.2f, red, 2.2f);
        led(LedFnGreen1 + k, fnx[k] + 1.5f, 60.2f, green, 2.2f);
        text(fnx[k], above - 0.2f, up[k], 1.3f, E::Centre, green);
        text(fnx[k], below, lo[k], 1.3f, E::Centre, red);
    }
    key(KeyAlgorithm, 286.8f, by);
    text(286.8f, above, "1 / 2", 1.5f);
    text(286.8f, below, "ALGORITHM", 1.3f);
    text(286.8f, below + 2.3f, "SELECT", 1.3f);
    // POWER (not emulated: the plugin is on)
    text(437.7f, 66.3f, "POWER", 1.5f);
    text(431.0f, 73.4f, "OFF", 1.3f, E::Right);
    text(444.4f, 73.4f, "ON", 1.3f, E::Left);
    {
        E e;
        e.kind = E::Hole, e.style = 1, e.x = 434.7f, e.y = 70.4f, e.w = 6.0f, e.h = 6.0f;
        L.elements.push_back(e);
    }
    L.notes = "Drawn from the photograph in the owner's manual. Each function switch's red / green LED is drawn as "
              "a red and a green one; POWER is not emulated. The three green NORMAL LEDs' levels are not printed "
              "(-18, -12, -6 dB below clipping assumed).";
    return L;
}

}  // namespace h949plug
