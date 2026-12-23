// The H910's front panel on a 19" 2U face, measured off a straight photograph of a unit (s/n 11016) with its
// face rectified to millimetres, checked against the photograph on page 2 of the technical manual (the
// owner's section) and the unit's other photographs; good to about half a millimetre for the print, a
// millimetre or so for the knobs and keys, which stand off the face. The knobs, black fluted knobs on the
// unit, are drawn as the kit's silver knob at their size. No maker's name or logo is drawn (the photograph's
// right-hand legend is left off).
//
// Every control is the unit's own: the INPUT LEVEL, FEEDBACK, MANUAL and ANTI-FEEDBACK knobs bound to
// host parameters; the LINE, DELAY ONLY, ADD'L DELAY and PITCH CONTROL SELECT push buttons as keys
// whose pressed-in state the machine reports (PanelState::locked); the LIMIT, DELAY ONLY, PITCH CONTROL
// and POWER LEDs; the three-digit PITCH RATIO readout behind its maroon window. The IN LED beside LINE
// (the schematic's T20-LED1, switched by the LINE button) is drawn but not driven. OUTPUT 2 (option 04, a
// second output) is not modelled, so its place carries the blank plate the manual says units without it have.
#pragma once
#include "../../shared/core/panel.hpp"
#include <string>
#include <vector>

namespace h910plug {

// Panel key ids (Machine::panel_key).
enum Key {
    KeyLine = 1,
    KeyDelayOnly = 2,
    KeyAddl1 = 3,      // .. + 3: ADD'L DELAY 7.5, 15, 30, 60
    KeyControl1 = 7,   // .. + 3: PITCH CONTROL SELECT MAN, A-F, KYBD, CV
};
// PanelState::leds
enum Led { LedLimit, LedDelayOnly, LedPitch, LedPower, NumLeds };

inline kit::PanelLayout h910_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f, L.height = 88.9f;
    L.face = 0xff141416, L.ink = 0xffe6e6e0;
    L.legend_face = kit::Extended, L.legend_weight = 700;   // the unit's wide, letter-spaced extended capitals
    L.leds = NumLeds, L.digits = 3;
    // the LEDs red; the digits crimson, as they read through the maroon filter; the caps cream (the photo's)
    const uint32_t red = 0xffe8402c, crimson = 0xffd0123c, cream = 0xffe4d298, black = 0xff141414;
    // a printed legend: centre x, cap middle y, cap height, extra letter spacing (em). The renderers add the
    // spacing after the last letter too, so the legend is moved right by half of it to centre its letters on
    // x (0.686: Archivo Expanded's cap height per em)
    auto text = [&](float x, float y, const char* t, float size, float tracking = 0) {
        E e;
        e.kind = E::Text, e.x = x + 0.5f * tracking * size / 0.686f, e.y = y, e.text = t, e.size = size, e.tracking = tracking;
        L.elements.push_back(e);
    };
    auto n = [](float v) { return std::to_string(v); };
    // a printed box: a line rectangle (outer edges x, y, w, h), its line 0.6 mm
    auto box = [&](float x, float y, float w, float h) {
        const float t = 0.6f;
        std::string d = "M" + n(x) + " " + n(y) + " H" + n(x + w) + " V" + n(y + h) + " H" + n(x) + " Z ";
        d += "M" + n(x + t) + " " + n(y + t) + " V" + n(y + h - t) + " H" + n(x + w - t) + " V" + n(y + t) + " Z";
        E e;
        e.kind = E::Path, e.text = d, e.x = x, e.y = y, e.w = w, e.h = h;
        L.elements.push_back(e);
    };
    // a printed rectangle (a bracket's stroke), x0..x1 by y0..y1
    auto bar = [&](float x0, float y0, float x1, float y1) {
        E e;
        e.kind = E::Path, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
        e.text = "M" + n(x0) + " " + n(y0) + " H" + n(x1) + " V" + n(y1) + " H" + n(x0) + " Z";
        L.elements.push_back(e);
    };
    // the push buttons: plain cream caps, all one size (POWER's too), placed where they leave the face (the
    // photograph, from above and a little left of the middle, shows their tops and sides too)
    auto key = [&](int id, float cx, float cy = 71.3f, float w = 14.9f, float h = 8.6f) {
        E e;
        e.kind = E::Key, e.id = id, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = E::ColourSquare, e.colour = cream;
        L.elements.push_back(e);
    };
    // 5 mm LEDs; id -1: not driven
    auto led = [&](int id, float cx, float cy, float d = 5.0f) {
        E e;
        e.kind = E::Led, e.id = id, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.colour = red, e.style = E::LedRound;
        L.elements.push_back(e);
    };
    auto pot = [&](const char* param, float cx, float cy = 41.0f, float d = 24.5f) {
        E e;
        e.kind = E::Pot, e.param = param, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.style = E::Dial300;
        L.elements.push_back(e);
    };
    // a black Phillips pan-head screw
    auto screw = [&](float cx, float cy, float d) {
        E e;
        e.kind = E::Hole, e.style = 2, e.colour = black, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d;
        L.elements.push_back(e);
    };

    // rack ears: slots
    for (float x : {10.0f, 473.0f})
        for (float y : {7.0f, 81.9f}) {
            E e;
            e.kind = E::Hole, e.style = 0, e.x = x - 4.5f, e.y = y - 2.6f, e.w = 9.0f, e.h = 5.2f;
            L.elements.push_back(e);
        }
    // the face's four screws, by MODEL, left of LINE, upper right and right of POWER
    for (float x : {27.0f, 455.0f})
        for (float y : {18.0f, 69.6f}) screw(x, y, 7.4f);

    text(32.4f, 36.0f, "MODEL", 3.9f, 0.3f);
    text(32.8f, 43.5f, "H 910", 3.0f, 0.35f);

    // INPUT LEVEL (with the LIMIT LED), FEEDBACK
    box(63.6f, 14.7f, 52.5f, 44.5f);
    text(91.0f, 20.4f, "INPUT LEVEL", 3.0f, 0.19f);
    led(LedLimit, 71.0f, 24.6f);
    const char* const limit[5] = {"L", "I", "M", "I", "T"};
    for (int k = 0; k < 5; k++) text(70.9f, 34.5f + 3.45f * float(k), limit[k], 2.2f);
    pot("inputLevel", 89.9f);
    text(106.6f, 54.5f, "MAX", 2.2f, 0.39f);
    box(133.9f, 14.9f, 52.5f, 44.4f);
    text(161.25f, 20.5f, "FEEDBACK", 3.0f, 0.21f);
    pot("feedback", 160.1f);
    text(177.0f, 54.5f, "MAX", 2.2f, 0.36f);

    // the PITCH RATIO readout: one maroon window, PITCH RATIO printed on its glass, held by two
    // black Phillips screws beside the digits
    {
        E w;
        w.kind = E::Window, w.x = 191.2f, w.y = 12.2f, w.w = 75.0f, w.h = 44.4f, w.colour = 0xff250b12, w.style = E::WindowGlassPrint;
        L.elements.push_back(w);
        // on the unit PITCH RATIO is under the digits (y 52.1) and the product name above them; with the name left
        // off it is moved up, level with the headings beside the window
        text(229.6f, 20.5f, "PITCH RATIO", 3.1f, 0.175f);
        for (int i = 0; i < 3; i++) {
            E d;
            d.kind = E::Digit, d.id = i, d.x = 212.8f + 11.35f * float(i), d.y = 31.4f, d.w = 6.4f, d.h = 8.1f, d.size = 2.2f, d.colour = crimson;
            L.elements.push_back(d);
        }
        screw(197.0f, 37.7f, 5.8f);
        screw(260.4f, 37.7f, 5.8f);
    }

    // MANUAL, ANTI-FEEDBACK
    box(269.7f, 14.7f, 62.3f, 45.2f);
    text(300.7f, 20.6f, "MANUAL", 3.0f, 0.3f);
    pot("manual", 300.7f);
    text(300.7f, 27.5f, "1", 2.2f);
    text(285.6f, 54.5f, ".5", 2.2f);
    text(315.35f, 54.5f, "2", 2.2f);
    box(349.5f, 14.5f, 64.6f, 45.9f);
    text(381.25f, 20.3f, "ANTI-FEEDBACK", 3.0f, 0.23f);
    pot("antiFeedback", 381.75f);
    text(404.55f, 54.8f, "MAX", 2.2f, 0.45f);

    // the lower row: LINE and its IN LED, DELAY ONLY and its LED, ADD'L DELAY
    text(44.8f, 64.7f, "LINE", 2.2f, 0.25f);
    key(KeyLine, 45.2f);
    led(-1, 60.3f, 71.2f);   // IN: the LINE button lights it on the unit; not driven here
    text(60.6f, 82.9f, "IN", 2.2f, 0.3f);
    led(LedDelayOnly, 82.0f, 71.0f);
    key(KeyDelayOnly, 98.3f);
    text(95.55f, 85.9f, "DELAY ONLY", 2.2f, 0.26f);
    const float ax[4] = {123.6f, 138.6f, 153.6f, 168.6f}, bx[4] = {122.45f, 138.65f, 152.8f, 168.2f};
    const char* const below[4] = {"7.5", "15", "30", "60"};
    for (int k = 0; k < 4; k++) {
        key(KeyAddl1 + k, ax[k]);
        text(bx[k], 85.9f, below[k], 2.2f, 0.4f);
    }
    text(130.2f, 64.7f, "ADD'LDELAY", 2.2f, 0.17f);   // printed so on the unit, without a word space
    text(153.4f, 64.7f, "30", 2.2f, 0.4f);   // the pitch-change legends: the two right-hand buttons, 30 ms each
    text(168.6f, 64.7f, "30", 2.2f, 0.4f);

    // OUTPUT 2 (option 04) not fitted: the blank plate, over the group's place
    {
        E p;
        p.kind = E::Frame, p.style = 1, p.colour = 0xff202124, p.size = 0.6f, p.x = 194.85f, p.y = 62.75f, p.w = 62.5f, p.h = 24.5f;
        L.elements.push_back(p);
    }

    // PITCH CONTROL SELECT, its LED, and the EXT bracket under KYBD and CV
    led(LedPitch, 292.8f, 71.2f);
    const float cx[4] = {308.4f, 323.6f, 338.85f, 354.1f}, tx[4] = {307.25f, 323.1f, 339.25f, 354.3f};
    const char* const ctl[4] = {"MAN", "A-F", "KYBD", "CV"};
    for (int k = 0; k < 4; k++) {
        key(KeyControl1 + k, cx[k]);
        text(tx[k], 64.7f, ctl[k], 2.2f, 0.34f);
    }
    text(331.35f, 86.0f, "PITCH CONTROL SELECT", 2.2f, 0.27f);
    text(371.4f, 73.8f, "EXT", 2.2f, 0.31f);
    bar(338.3f, 81.05f, 372.0f, 81.65f);   // the bracket: its line, the ticks under KYBD and CV, the riser to EXT
    bar(338.3f, 79.8f, 338.9f, 81.65f);
    bar(354.0f, 80.2f, 354.6f, 81.65f);
    bar(371.4f, 76.5f, 372.0f, 81.65f);

    // POWER, drawn only (the plugin is on): its cap and its LED lit
    text(437.6f, 65.0f, "POWER", 2.2f, 0.35f);
    key(-1, 437.9f);
    led(LedPower, 423.6f, 71.4f);
    text(421.65f, 83.7f, "ON", 2.2f, 0.3f);

    L.notes = "Measured off photographs of a unit. POWER is drawn only, and the IN LED by LINE is not driven. "
              "OUTPUT 2 (option 04, a second output) is not modelled: its place has the blank plate of units without it.";
    return L;
}

}  // namespace h910plug
