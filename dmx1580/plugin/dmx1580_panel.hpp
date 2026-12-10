// The DMX 15-80S front panel for the kit's hardware mode (kit::PanelLayout), measured from
// straight-on reference photos (the DMX project's photos/15-80s, local reference only: nothing of
// them is shipped; this is a vector drawing at their positions). 19" 2U, millimetres.
//
// The kit's core is the stereo machine, so this is the 15-80S panel. Its analog controls are the
// plugin's parameters (input A/B, regen A/B = F/B gain, output, VCO speed/depth, the sep/mix,
// norm/lock in, in phase/out and xtal/vco switches). The F/B filter pots of the drawn mono 15-80
// are not on this panel: easy mode only.
//
// Ids:
//   keys     dmx::Machine key codes: 0-9; A B C = 0xA-0xC; # = 0xD; the key printed D = 0xE (store);
//            * = 0xF (the point); nudge UP = 0x10, DOWN = 0x11
//   LEDs     see DmxLed below
//   digits   0-3 left to right
#pragma once
#include "../../shared/core/panel.hpp"

namespace dmx1580plug {

enum DmxLed {
    LedA, LedB, LedC,      // under the display: the channel (a/b) and pitch entry (c), from E6 PC6-4
    LedRate,               // the VCO section's rate LED (once per cycle)
    LedXtal, LedVco,       // beside the display: follow the XTAL/VCO switch
    LedStereo,             // between in sep./out sep.: lit with both switches at sep. (as the DMX plugin)
    LedA6, LedA12, LedA18, // ch.a h/room: 6, 12 (amber, threshold assumed) and 18 dB below clipping
    LedB6, LedB12, LedB18,
    LedPower,
    NumDmxLeds
};

inline kit::PanelLayout dmx1580_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff151515;
    L.ink = 0xffd6d6cf;
    L.legend_weight = 600, L.legend_tracking = 0.04f;   // the AMS lettering, as the RMX16's
    L.leds = NumDmxLeds;
    L.digits = 4;
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.6f, int just = E::Centre) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto frame = [&](float x0, float y0, float x1, float y1) {
        E e;
        e.kind = E::Frame;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
        add(e);
    };
    // every lamp on the panel is a 5 mm LED: lenses 4.9-5.1 mm across in the photos (the red ones read larger, glowing)
    auto led = [&](float cx, float cy, int id, uint32_t col, int style = E::LedRound, float d = 4.9f) {
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.id = id, e.colour = col, e.style = style;
        add(e);
    };
    auto key = [&](float cx, float cy, float w, float h, int id, const char* legend, int style, const char* hot = "") {
        E e;
        e.kind = E::Key;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.text = legend, e.style = style, e.hotkey = hot;
        add(e);
    };
    // the AMS knob (PotSkirted), as on the RMX16: a turned skirt 19.1 mm across, numerals 2.8 mm high close round it.
    // Centres are the printed numeral rings' (the caps lean in a photo's perspective; the print does not)
    auto pot = [&](float cx, float cy, const char* param, float d = 19.0f) {
        E e;
        e.kind = E::Pot;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.param = param, e.text = "0123456789", e.size = 2.8f;
        e.style = E::DialTop | E::PotSkirted;
        add(e);
    };
    // style 0: the parameter is on with the lever down
    auto sw = [&](float cx, float cy, const char* param, int style = 0) {
        E e;
        e.kind = E::Switch;
        e.x = cx - 3.0f, e.y = cy - 5.5f, e.w = 6.0f, e.h = 11.0f, e.param = param, e.style = style;
        add(e);
    };
    auto hole = [&](float cx, float cy, int style) {
        E e;
        e.kind = E::Hole;
        float w = style == 0 ? 10.0f : 4.4f, h = style == 0 ? 6.4f : 4.4f;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    const uint32_t red = 0xffff3020, amber = 0xffffa020, green = 0xff30d040;

    // The AMS grid, shared with the RMX16 panel (the same chassis and keypad; both units' retrogear photos
    // agree to 0.4 mm, measured with the rack slots as the ruler: their centres at the EIA 6.35 / 82.55 mm):
    // the sections from x 33.1 to 449.5 and y 2.9 to 75.4, the model strip 78.0-86.3, the keypad section
    // 357.8-426.8 and power 429.4-449.5. The rest of this panel was measured 1.3 mm high and is moved down.
    hole(9.5f, 6.35f, 0), hole(473.5f, 6.35f, 0), hole(9.5f, 82.55f, 0), hole(473.5f, 82.55f, 0);
    hole(25.5f, 9.2f, 1), hole(457.5f, 9.2f, 1), hole(25.5f, 79.7f, 1), hole(457.5f, 79.7f, 1);

    // the maker's plate: left empty (no maker's name or logo is drawn)
    frame(33.1f, 2.9f, 109.2f, 37.7f);

    // stereo: in sep./mix, out sep./mix, output
    frame(33.1f, 40.6f, 109.2f, 75.4f);
    text(54.0f, 43.9f, "stereo");
    led(53.7f, 49.7f, LedStereo, green);
    text(44.3f, 47.9f, "in");
    text(44.3f, 51.2f, "sep.");
    sw(43.6f, 59.7f, "monoIn");
    text(43.6f, 69.3f, "mix");
    text(63.6f, 47.9f, "out");
    text(63.6f, 51.2f, "sep.");
    sw(61.6f, 59.7f, "mixOut");
    text(62.6f, 69.3f, "mix");
    text(91.4f, 43.9f, "output");
    pot(92.0f, 60.6f, "out");

    // ch.a / ch.b: input, h/room LEDs, regen
    frame(111.7f, 2.9f, 188.0f, 75.4f);
    text(115.0f, 6.2f, "ch.a", 2.6f, E::Left);
    text(115.0f, 42.7f, "ch.b", 2.6f, E::Left);
    // the knobs on two rows with the vco pair: ring centres at y 17.8 and 60.6 (retrogear-2943, re-measured 2026-12-10)
    pot(130.1f, 17.8f, "inA");
    pot(170.8f, 17.8f, "fbGainA");
    pot(130.1f, 60.6f, "inB");
    pot(170.8f, 60.6f, "fbGainB");
    // the h/room columns, lens and lettering centres re-measured 2026-12-10 (the ch.b column was drawn 0.7-1.4 mm high)
    text(151.0f, 6.3f, "6dB", 2.7f);
    led(150.7f, 11.5f, LedA6, red);
    led(150.7f, 17.6f, LedA12, amber);
    led(150.7f, 24.1f, LedA18, green);
    text(151.0f, 29.6f, "18dB", 2.7f);
    text(151.0f, 48.6f, "6dB", 2.7f);
    led(150.7f, 54.35f, LedB6, red);
    led(150.7f, 60.65f, LedB12, amber);
    led(150.7f, 67.0f, LedB18, green);
    text(151.0f, 72.3f, "18dB", 2.7f);
    text(126.0f, 38.6f, "input");
    text(138.5f, 38.6f, "\xe2\x80\x94\xe2\x80\x94");
    text(152.0f, 38.6f, "h/room");
    text(162.6f, 38.6f, "\xe2\x80\x94\xe2\x80\x94");
    text(173.0f, 38.6f, "regen");
    text(184.3f, 38.6f, "\xe2\x80\x94\xe2\x80\x94");

    // vco speed / depth
    frame(190.5f, 2.9f, 226.8f, 75.4f);
    pot(209.2f, 17.8f, "vcoSpeed");
    text(209.0f, 33.9f, "speed");
    text(196.4f, 38.6f, "vco");
    led(220.5f, 38.1f, LedRate, amber);
    text(209.0f, 43.5f, "depth");
    pot(209.2f, 60.6f, "vcoDepth");

    // norm/lock in, chan. a in phase/out
    frame(228.9f, 2.9f, 256.6f, 75.4f);
    text(243.0f, 8.9f, "norm");
    sw(243.0f, 18.3f, "lockin");
    text(243.0f, 26.3f, "lock in");
    text(243.0f, 46.5f, "chan. a");
    text(243.0f, 51.2f, "in phase");
    sw(243.0f, 59.7f, "phaseA");
    text(243.0f, 68.9f, "out");

    // display
    frame(259.4f, 2.9f, 354.9f, 44.4f);
    text(266.0f, 6.9f, "xtal");
    led(266.0f, 13.15f, LedXtal, red);
    led(266.0f, 20.2f, -1, 0xffd8c060, E::LedClear);   // a third LED here, never seen lit: its lens is clear (grey) in the photos
    led(266.0f, 27.95f, LedVco, green);
    text(266.0f, 32.9f, "vco");
    text(306.6f, 5.9f, "delay \xc2\xb7 milliseconds", 2.2f);
    {
        E w;
        w.kind = E::Window;
        w.x = 272.4f, w.y = 8.7f, w.w = 69.3f, w.h = 24.6f;
        add(w);
    }
    const float dx[4] = {277.0f, 293.8f, 310.6f, 327.4f};
    for (int i = 0; i < 4; i++) {
        E d;
        d.kind = E::Digit;
        d.x = dx[i], d.y = 11.3f, d.w = 11.6f, d.h = 19.0f, d.id = i, d.colour = 0xffff2a1a;
        d.size = 2.25f;   // bold: ~13 % of the height (dim segments in the unlit photo; no lit photo)
        add(d);
    }
    text(349.6f, 6.9f, "\xe2\x88\xa7", 2.45f);   // the ^ / v arrows: their LEDs are not lit by this firmware
    led(349.6f, 13.1f, -1, red);
    led(349.6f, 20.2f, -1, 0xffd8c060, E::LedClear);
    led(349.6f, 27.5f, -1, green);
    text(349.6f, 33.9f, "\xe2\x88\xa8", 2.45f);
    led(282.9f, 37.6f, LedA, amber);
    led(307.5f, 37.6f, LedB, green);
    led(332.5f, 37.6f, LedC, red);
    text(282.9f, 41.9f, "a");
    text(307.5f, 41.9f, "b");
    text(332.5f, 41.9f, "c");

    // xtal/vco, nudge
    frame(259.4f, 47.3f, 354.9f, 75.4f);
    text(268.8f, 50.3f, "xtal");
    sw(268.4f, 59.7f, "vco");
    text(268.8f, 68.7f, "vco");
    // the nudge keys are tall keyboard keycaps 18.4 mm square, light grey (white in the soundgas photos), tapered,
    // dished (retrogear-2943 on a mm grid, 2026-12-10)
    key(294.6f, 60.7f, 18.4f, 18.4f, 0x11, "", E::KeyboardCap, "DOWN");
    text(294.6f, 71.9f, "down");
    // between the nudge keys a grey ring 5.8 mm across round a dark centre, as the never-lit LEDs beside the display
    // look: drawn as one (what it is is not identified)
    led(313.1f, 60.2f, -1, 0xff303030, E::LedClear, 5.0f);
    text(313.3f, 65.7f, "nudge");
    key(333.1f, 60.7f, 18.4f, 18.4f, 0x10, "", E::KeyboardCap, "UP");
    text(333.1f, 71.9f, "up");

    // keypad
    frame(357.8f, 2.9f, 426.8f, 75.4f);
    {
        E b;
        b.kind = E::Frame;
        b.style = 3;
        b.colour = 0xff1b1b1b;   // the keypad's moulding: a black block standing proud of the panel, round corners
        b.size = 3.0f;
        b.x = 362.6f, b.y = 5.9f, b.w = 61.0f, b.h = 67.2f;
        add(b);
    }
    // the AMS keypad (the RMX16's part, at the same place on both panels): a 12.8 mm pitch both ways, 8.5 x 6.6 mm caps,
    // their legends 3 mm high (the photos)
    const float kx[4] = {374.1f, 386.9f, 399.7f, 412.5f}, ky[4] = {19.9f, 32.7f, 45.5f, 58.3f};
    const char* legend[4][4] = {{"1", "2", "3", "A"}, {"4", "5", "6", "B"}, {"7", "8", "9", "C"}, {"*", "0", "#", "D"}};
    const int code[4][4] = {{1, 2, 3, 0xA}, {4, 5, 6, 0xB}, {7, 8, 9, 0xC}, {0xF, 0, 0xD, 0xE}};
    const char* hot[4][4] = {{"1", "2", "3", "a"}, {"4", "5", "6", "b"}, {"7", "8", "9", "c"}, {"*.", "0", "#\r", "d"}};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            key(kx[c], ky[r], 8.5f, 6.6f, code[r][c], legend[r][c], E::KeypadCream, hot[r][c]);
            L.elements.back().size = 3.0f;
        }

    // power, reset (drawn; not emulated: the core has no cold restart while streaming)
    frame(429.4f, 2.9f, 449.5f, 44.4f);
    text(439.3f, 8.9f, "on");
    sw(439.3f, 17.7f, "", 1);
    text(439.3f, 26.3f, "off");
    led(439.45f, 34.0f, LedPower, red);
    text(439.0f, 39.1f, "power");
    frame(429.4f, 47.3f, 449.5f, 75.4f);
    sw(439.3f, 60.1f, "", 1);
    text(439.0f, 69.1f, "reset");

    frame(33.1f, 78.0f, 449.5f, 86.3f);
    text(241.5f, 82.15f, "model dmx15-80S: computer controlled stereo digital delay", 2.9f);   // the maker's name and town left off

    L.notes = "Keys go straight to the firmware's keypad scan (shift-click latches a key down; computer keys: "
              "digits, . or * for *, Return or # for #, a b c d, arrows nudge). Knobs and switches are the "
              "plugin's parameters. Not driven: the ^/v LEDs (never lit by this firmware), the LED between the "
              "nudge keys, power and reset. The h/room amber threshold (12 dB) is assumed.";
    return L;
}

}  // namespace dmx1580plug
