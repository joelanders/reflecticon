// The H910's front panel, from the photograph on page 2 of the technical manual (the owner's section),
// laid out on a 19" 2U face. Positions are measured off that small photograph (about 3.5 px/mm), good
// to a millimetre or two; the knobs, black on the black face in the photograph, are drawn as the kit's
// silver knob. No maker's name or logo is drawn (the photograph's right-hand legend is left off).
//
// Every control is the unit's own: the INPUT LEVEL, FEEDBACK, MANUAL and ANTI-FEEDBACK knobs bound to
// host parameters; the LINE, DELAY ONLY, ADD'L DELAY and PITCH CONTROL SELECT push buttons as keys
// whose pressed-in state the machine reports (PanelState::locked); the LIMIT, DELAY ONLY, PITCH CONTROL
// and POWER LEDs; the three-digit PITCH RATIO readout. OUTPUT B (option 04, a second output) is not
// modelled, so its place carries the blank plate the manual says units without it have.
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
    L.legend_face = kit::Extended, L.legend_weight = 700;   // the photograph's wide sans capitals
    L.leds = NumLeds, L.digits = 3;
    const uint32_t red = 0xffe8402c;
    auto text = [&](float x, float y, const char* t, float size, int style = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = t, e.size = size, e.style = style;
        L.elements.push_back(e);
    };
    // a printed box: a thin line rectangle with slightly rounded corners
    auto box = [&](float x, float y, float w, float h) {
        auto n = [](float v) { return std::to_string(v); };
        const float t = 0.45f;
        std::string d = "M" + n(x) + " " + n(y) + " H" + n(x + w) + " V" + n(y + h) + " H" + n(x) + " Z ";
        d += "M" + n(x + t) + " " + n(y + t) + " V" + n(y + h - t) + " H" + n(x + w - t) + " V" + n(y + t) + " Z";
        E e;
        e.kind = E::Path, e.text = d, e.x = x, e.y = y, e.w = w, e.h = h;
        L.elements.push_back(e);
    };
    auto key = [&](int id, float cx, float cy, float w = 14.6f, float h = 8.6f) {
        E e;
        e.kind = E::Key, e.id = id, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = E::LightSquare;
        L.elements.push_back(e);
    };
    auto led = [&](int id, float cx, float cy, float d = 3.4f) {
        E e;
        e.kind = E::Led, e.id = id, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.colour = red, e.style = E::LedRound;
        L.elements.push_back(e);
    };
    auto pot = [&](const char* param, float cx, float cy, float d = 17.0f) {
        E e;
        e.kind = E::Pot, e.param = param, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.style = E::Dial300;
        L.elements.push_back(e);
    };

    // rack ears: slots
    for (float x : {10.0f, 473.0f})
        for (float y : {7.0f, 81.9f}) {
            E e;
            e.kind = E::Hole, e.style = 0, e.x = x - 4.5f, e.y = y - 2.6f, e.w = 9.0f, e.h = 5.2f;
            L.elements.push_back(e);
        }

    text(34.0f, 28.7f, "MODEL", 2.4f);
    text(34.0f, 37.6f, "H 910", 2.1f);

    // INPUT LEVEL (with the LIMIT LED), FEEDBACK
    box(65.0f, 6.8f, 48.7f, 47.1f);
    text(89.35f, 11.8f, "INPUT LEVEL", 2.3f);
    const char* const limit[5] = {"L", "I", "M", "I", "T"};
    for (int k = 0; k < 5; k++) text(70.2f, 17.5f + 3.6f * float(k), limit[k], 1.9f);
    led(LedLimit, 70.2f, 37.6f);
    pot("inputLevel", 89.6f, 32.0f);
    text(106.5f, 49.6f, "MAX", 1.8f);
    box(132.0f, 6.8f, 49.0f, 47.1f);
    text(156.5f, 11.8f, "FEEDBACK", 2.3f);
    pot("feedback", 156.5f, 32.0f);
    text(175.0f, 49.6f, "MAX", 1.8f);

    // HARMONIZER, the PITCH RATIO readout
    text(221.5f, 10.6f, "HARMONIZER", 2.9f);
    {
        E w;
        w.kind = E::Window, w.x = 206.5f, w.y = 27.8f, w.w = 30.0f, w.h = 16.0f;
        L.elements.push_back(w);
        for (int i = 0; i < 3; i++) {
            E d;
            d.kind = E::Digit, d.id = i, d.x = 210.5f + 7.6f * float(i), d.y = 30.6f, d.w = 7.0f, d.h = 10.4f, d.size = 1.3f, d.colour = red;
            L.elements.push_back(d);
        }
    }
    text(221.5f, 51.2f, "PITCH RATIO", 2.0f);

    // MANUAL, ANTI-FEEDBACK
    box(266.2f, 9.5f, 60.9f, 46.1f);
    text(296.65f, 14.8f, "MANUAL", 2.3f);
    pot("manual", 296.8f, 33.6f);
    text(296.8f, 21.4f, "1", 1.8f);
    text(283.0f, 51.2f, ".5", 1.8f);
    text(310.8f, 51.2f, "2", 1.8f);
    box(344.8f, 9.8f, 62.9f, 47.0f);
    text(376.25f, 15.7f, "ANTI-FEEDBACK", 2.3f);
    pot("antiFeedback", 376.3f, 34.6f);
    text(394.5f, 52.4f, "MAX", 1.8f);

    // the lower row: LINE, DELAY ONLY, ADD'L DELAY
    text(45.5f, 58.6f, "LINE", 1.9f);
    key(KeyLine, 45.5f, 67.4f, 13.5f, 8.2f);
    text(45.5f, 75.4f, "IN", 1.7f);
    led(LedDelayOnly, 62.3f, 67.6f);
    key(KeyDelayOnly, 97.4f, 68.6f, 13.5f, 8.2f);
    text(92.0f, 76.6f, "DELAY ONLY", 1.8f);
    const float ax[4] = {122.1f, 136.7f, 151.3f, 165.9f};
    const char* const below[4] = {"7.5", "15", "30", "60"};
    for (int k = 0; k < 4; k++) {
        key(KeyAddl1 + k, ax[k], 69.6f);
        text(ax[k], 77.6f, below[k], 1.8f);
    }
    text(130.0f, 59.6f, "ADD'L DELAY", 1.8f);
    text(ax[2], 59.6f, "30", 1.8f);   // the pitch-change legends: the two right-hand buttons, 30 ms each
    text(ax[3], 59.6f, "30", 1.8f);

    // OUTPUT B (option 04) not fitted: the blank plate
    {
        E p;
        p.kind = E::Frame, p.style = 1, p.colour = 0xff202124, p.size = 0.6f, p.x = 190.5f, p.y = 57.0f, p.w = 62.5f, p.h = 24.5f;
        L.elements.push_back(p);
    }

    // PITCH CONTROL SELECT
    led(LedPitch, 287.0f, 71.2f);
    const float cx[4] = {303.5f, 318.1f, 332.7f, 347.3f};
    const char* const ctl[4] = {"MAN", "A-F", "KYBD", "CV"};
    for (int k = 0; k < 4; k++) {
        key(KeyControl1 + k, cx[k], 71.6f);
        text(cx[k], 63.0f, ctl[k], 1.8f);
    }
    text(325.4f, 79.6f, "PITCH CONTROL SELECT", 1.8f);

    // POWER, drawn only (the plugin is on): the button pressed in and its LED lit
    text(432.4f, 63.9f, "POWER", 1.9f);
    {
        E p;
        p.kind = E::Frame, p.style = 1, p.colour = 0xffd9d8d0, p.size = 0.6f, p.x = 432.4f - 6.0f, p.y = 73.1f - 3.6f, p.w = 12.0f, p.h = 7.2f;
        L.elements.push_back(p);
    }
    led(LedPower, 416.4f, 71.8f);
    text(416.4f, 79.6f, "ON", 1.7f);

    L.notes = "From the photograph in the technical manual; positions approximate. POWER is drawn only. OUTPUT B "
              "(option 04, a second output) is not modelled: its place has the blank plate of units without it.";
    return L;
}

}  // namespace h910plug
