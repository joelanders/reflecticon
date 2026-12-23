// The TC 2290's front panel for the kit's hardware mode (kit::PanelLayout). Placed from two straight
// photographs of the front (a version 1 and a version 3 unit, whose printed artwork and layout are the
// same), rectified to the 482.6 mm rack face and measured there; which LED and key is which is the
// schematics' front panel drawing (p38, "860405 jpb"), where every key and LED is numbered as the
// firmware's matrix numbers them. Positions are the panel's own: a key is placed by its legend and the
// LED above it (the photos see the key tops from one side). LED colours are the owner's manual's (+3 dB
// red, 0 dB yellow, the TIME and OSC./THRESHOLD LEDs yellow, the access LEDs green) and, for the rest,
// the unlit lenses' colours in the photos. The displays are smoked red dead-front windows holding the
// digits and the legends printed on the glass beside them; the legends' LEDs behind the glass light the
// words themselves. The maker's name and logo are not drawn. 19" 2U, millimetres.
//
// Ids:
//   keys     100 + the drawing's key number (row * 10 + column of the key matrix); 142 = LEARN
//   LEDs     the drawing's LED number (phase * 10 + bit of the LED scan), 0-67
//   digits   0-5 = d00-d05 (FEEDBACK, OUTPUT, MODULATION: the low nibbles of scan phases 0-5),
//            6-11 = d10-d15 (DELAY, PRESET: the high nibbles)
//   input    the INPUT GAIN knob is the "input" parameter
#pragma once
#include "../../shared/core/panel.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace tc2290plug {

constexpr int kPanelLeds = 68;
constexpr int kPanelDigits = 12;

inline kit::PanelLayout tc2290_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff161617;
    L.ink = 0xffe2e2dc;
    L.legend_face = kit::Grotesque;   // Helvetica, regular weight, in the photos
    L.legend_weight = 400;
    L.key_lettering = kit::lettering(kit::Grotesque, 400);
    L.leds = kPanelLeds;
    L.digits = kPanelDigits;
    const uint32_t red = 0xffff2a1a, green = 0xff38e050, yellow = 0xffffc020;
    const uint32_t glass = 0xff5c5c5a;      // the window legends' print, as it shows on the unlit glass
    const uint32_t glassDim = 0xff262624;   // ERR / S.NO / S.VAL: fainter still
    const float cap = 2.15f;                // the printed legends' cap height
    const float top = 9.65f, bottom = 83.6f, split = 46.6f;   // the sections' outlines

    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    // a legend placed by the middle of its capitals (y): the kit centres a Text's line box on e.y, which puts
    // this face's capitals 0.113 of their height above it
    auto text = [&](float x, float y, const char* s, float size = 2.15f, int just = E::Centre, uint32_t col = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y + 0.113f * size, e.text = s, e.size = size, e.style = just, e.colour = col;
        add(e);
    };
    auto frame = [&](float x0, float x1, const char* caption, float y0, float y1) {
        E e;
        e.kind = E::Frame;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = caption, e.size = cap;
        add(e);
    };
    // a display window: smoked glass, near black, the red face of the display package behind it showing
    // through over the digits (x0..x1 the package)
    auto window = [&](float x0, float y0, float x1, float y1, float p0, float p1) {
        E e;
        e.kind = E::Window;
        e.style = E::WindowGlassPrint, e.colour = 0xff100707;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
        add(e);
        E p;
        p.kind = E::Frame;
        p.style = 1, p.colour = 0xff2c0b0d, p.size = 0.3f;
        p.x = p0, p.y = 24.3f, p.w = p1 - p0, p.h = 12.1f;
        add(p);
    };
    auto bar = [&](float cx, float cy, int id, uint32_t col, float w = 4.6f, float h = 2.0f) {   // the rectangular lenses
        E e;
        e.kind = E::Led;
        e.style = E::LedBar;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = col;
        add(e);
    };
    auto key = [&](float cx, float cy, int id, const char* legend = "", const char* hot = "", float size = 0) {
        const float s = 11.8f;
        E e;
        e.kind = E::Key;
        e.x = cx - s / 2, e.y = cy - s / 2, e.w = e.h = s, e.id = id, e.text = legend, e.style = E::DarkSquare,
        e.colour = 0xfff2f2ec, e.hotkey = hot, e.size = size;
        add(e);
    };
    auto digit = [&](float cx, float cy, int id) {
        E d;
        d.kind = E::Digit;
        d.w = 7.2f, d.h = 11.6f, d.x = cx - d.w / 2, d.y = cy - d.h / 2, d.id = id, d.colour = red;
        add(d);
    };
    // a decimal point the firmware drives as an LED: in its digit's own place (the digit's cell, 12 x 18,
    // puts the point at 10.9, 17 on its slant), unseen until lit
    auto point = [&](float dcx, float dcy, int id) {
        const float w = 7.2f, h = 11.6f, sx = w / 12, d = 1.7f * sx;
        const float px = dcx - w / 2 + (10.9f + 0.12f) * sx, py = dcy - h / 2 + 17.0f * h / 18;
        E e;
        e.kind = E::Led;
        e.style = E::LedHidden;
        e.x = px - d / 2, e.y = py - d / 2, e.w = e.h = d, e.id = id, e.colour = red;
        add(e);
    };
    // a legend on a window's glass, right-aligned at r (its advance width `w` at cap 2.0, from the face's
    // metrics), with the LED behind it lighting the same word
    auto legend = [&](float r, float y, const char* s, float w, int id, uint32_t print) {
        text(r - w / 2, y, s, 2.0f, E::Centre, print);
        E e;
        e.kind = E::Led;
        e.style = E::LedLegend;
        e.x = r - w, e.y = y - 1.5f, e.w = w, e.h = 3.0f, e.id = id, e.colour = red, e.text = s, e.size = 2.0f;
        add(e);
    };
    auto screw = [&](float cx, float cy) {   // the cup-head screws holding the panel, black with a hex socket
        E e;
        e.kind = E::Hole;
        e.style = 1, e.colour = 0xff141414;
        e.x = cx - 4.5f, e.y = cy - 4.5f, e.w = e.h = 9.0f;
        add(e);
    };
    auto slot = [&](float cx, float cy) {   // the rack-ear slots
        E e;
        e.kind = E::Hole;
        e.style = 0, e.size = 3.0f;
        e.x = cx - 4.6f, e.y = cy - 3.6f, e.w = 9.2f, e.h = 7.2f;
        add(e);
    };

    // printed rules as filled paths: SVG path data in panel millimetres
    auto num = [](float v) {
        char b[24];
        std::snprintf(b, sizeof b, "%.3f", double(v));
        return std::string(b);
    };
    auto path = [&](const std::string& d, float x0, float y0, float x1, float y1, uint32_t col) {
        E e;
        e.kind = E::Path;
        e.text = d, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.colour = col;
        add(e);
    };
    // the pointer lines from under the windows down to the keys' legends
    auto rule = [&](float x, float y0, float y1) {
        const float hw = 0.175f;
        path("M" + num(x - hw) + " " + num(y0) + "H" + num(x + hw) + "V" + num(y1) + "H" + num(x - hw) + "Z", x - hw, y0, x + hw, y1, 0);
    };
    // a stroke along a polyline (0.25 mm and the ink at 0.85, as the kit strokes a Frame), as one outline
    auto stroke = [&](const std::vector<std::array<float, 2>>& p, std::string& d) {
        const float t = 0.125f;
        const size_t n = p.size();
        std::vector<std::array<float, 2>> l(n), r(n);
        for (size_t i = 0; i < n; i++) {
            const auto& a = p[i > 0 ? i - 1 : i];
            const auto& b = p[i + 1 < n ? i + 1 : i];
            float tx = b[0] - a[0], ty = b[1] - a[1];
            const float len = std::sqrt(tx * tx + ty * ty);
            tx /= len, ty /= len;
            l[i] = {p[i][0] - ty * t, p[i][1] + tx * t};
            r[i] = {p[i][0] + ty * t, p[i][1] - tx * t};
        }
        d += "M" + num(l[0][0]) + " " + num(l[0][1]);
        for (size_t i = 1; i < n; i++) d += "L" + num(l[i][0]) + " " + num(l[i][1]);
        for (size_t i = n; i-- > 0;) d += "L" + num(r[i][0]) + " " + num(r[i][1]);
        d += "Z";
    };
    // the upper half of a column split in two (ASSIGN over MIDI, SPEC. over POWER): its outline with the
    // caption's gap in its top edge; its bottom corners turn in to the lower frame's top edge, which is
    // the line between the halves (with the lower caption in its gap)
    auto upperHalf = [&](float x0, float x1, const char* caption, float capWidth) {
        const float cx = (x0 + x1) / 2, gap = capWidth + 1.6f, rad = 0.8f, y0 = top, y1 = split;
        auto quad = [&](std::vector<std::array<float, 2>>& p, std::array<float, 2> a, std::array<float, 2> c, std::array<float, 2> b) {
            for (int k = 1; k <= 8; k++) {
                const float u = float(k) / 8, v = 1 - u;
                p.push_back({v * v * a[0] + 2 * v * u * c[0] + u * u * b[0], v * v * a[1] + 2 * v * u * c[1] + u * u * b[1]});
            }
        };
        std::string d;
        for (int side = -1; side <= 1; side += 2) {
            const float xe = side < 0 ? x0 : x1, in = side < 0 ? rad : -rad;
            std::vector<std::array<float, 2>> p;
            p.push_back({cx + side * gap / 2, y0});
            p.push_back({xe + in, y0});
            quad(p, {xe + in, y0}, {xe, y0}, {xe, y0 + rad});
            p.push_back({xe, y1 - rad});
            quad(p, {xe, y1 - rad}, {xe, y1}, {xe + in, y1});
            p.push_back({xe + 2.2f * in, y1});
            stroke(p, d);
        }
        path(d, x0 - 0.2f, y0 - 0.2f, x1 + 0.2f, y1 + 0.2f, 0xd9e2e2dc);
        text(cx, y0 - 0.113f * cap, caption, cap);   // as the kit sets a Frame's caption on its line
    };

    // rack-ear slots and the screws holding the panel
    slot(9.35f, 6.2f), slot(473.65f, 6.2f), slot(9.35f, 82.7f), slot(473.65f, 82.7f);
    screw(28.2f, 16.85f), screw(28.2f, 72.3f), screw(454.7f, 16.85f), screw(454.7f, 72.3f);
    // the model strip along the top (the maker's initials before 2290 left off)
    text(39.9f, 4.55f, "2290 DYNAMIC DIGITAL DELAY + EFFECTS CONTROL PROCESSOR", 4.8f, E::Left);
    L.elements.back().font = kit::lettering(kit::Grotesque, 700), L.elements.back().tracking = -0.007f;

    // INPUT: the PPM strip, DELAY ON, the INPUT GAIN knob
    frame(39.0f, 69.4f, "INPUT", top, bottom);
    {
        const int id[5] = {51, 41, 31, 21, 11};   // +3, 0, -3, -10, -20
        const uint32_t col[5] = {red, yellow, green, green, green};
        for (int i = 0; i < 5; i++) bar(45.65f, 25.6f + 4.9f * float(i), id[i], col[i], 2.6f, 4.9f);   // one strip of lenses
        text(47.7f, 25.35f, "+3", cap, E::Left);
        text(51.8f, 30.25f, "0", cap, E::Right);
        text(47.7f, 35.1f, "\xE2\x88\x92" "3", cap, E::Left);
        text(47.7f, 40.0f, "\xE2\x88\x92" "10", cap, E::Left);
        text(47.7f, 45.05f, "\xE2\x88\x92" "20", cap, E::Left);
    }
    bar(61.0f, 23.75f, 24, red);
    text(60.7f, 27.7f, "DELAY ON");
    key(60.9f, 36.5f, 101);
    text(54.45f, 50.2f, "INPUT GAIN");
    {
        E p;   // a plain black knob with a white pointer line
        p.kind = E::Pot;
        const float d = 21.0f;
        p.x = 54.4f - d / 2, p.y = 66.0f - d / 2, p.w = p.h = d, p.param = "input", p.style = E::Dial300 | E::PotWideCap;
        p.colour = 0xff1a1a1a;
        add(p);
    }

    const float upRow = 59.4f, lowRow = 72.2f, topRow = 36.5f;   // the keys' rows
    const char* up = "\xE2\x88\xA7";     // the up keys' thin chevrons: U+2227
    const char* down = "\xE2\x88\xA8";   // U+2228
    const float chev = 5.6f;

    // FEEDBACK
    frame(69.4f, 112.9f, "FEEDBACK", top, bottom);
    window(72.1f, 17.3f, 110.5f, 40.5f, 76.5f, 94.7f);
    digit(80.8f, 30.6f, 0), digit(90.4f, 30.6f, 1);
    point(80.8f, 30.6f, 5);   // d00's decimal point
    legend(106.7f, 26.5f, "LEVEL", 8.54f, 20, glass);
    legend(106.7f, 30.4f, "HIGH", 6.86f, 10, glass);
    legend(106.7f, 34.25f, "LOW", 6.25f, 0, glass);
    rule(103.85f, 42.55f, 60.25f);
    bar(78.9f, 46.85f, 3, green);
    key(78.9f, upRow, 111, up, "", chev);
    key(78.9f, lowRow, 104, down, "", chev);
    bar(91.3f, 59.35f, 1, red);
    text(91.3f, 63.3f, "INV.");
    text(103.8f, 63.3f, "SELECT");
    key(91.3f, lowRow, 154);
    key(103.8f, lowRow, 124);

    // OUTPUT VOLUMES
    frame(112.9f, 156.5f, "OUTPUT   VOLUMES", top, bottom);
    window(115.5f, 17.3f, 154.1f, 40.5f, 119.0f, 138.4f);
    digit(123.8f, 30.6f, 2), digit(133.4f, 30.6f, 3);
    legend(150.1f, 26.5f, "DELAY", 9.0f, 50, glass);
    legend(150.1f, 30.4f, "DIRECT", 10.21f, 40, glass);
    legend(150.1f, 34.25f, "PAN", 5.64f, 30, glass);
    {   // LED 34: the drawing has a tall bar beside these three, its use not documented; the firmware drives it.
        // The photos (units off) show nothing there, so it sits behind the glass, seen only when lit.
        E e;
        e.kind = E::Led, e.style = E::LedHiddenBar, e.id = 34, e.colour = red;
        e.x = 151.5f, e.y = 25.65f, e.w = 1.4f, e.h = 9.5f;
        add(e);
    }
    rule(147.6f, 42.55f, 60.25f);
    bar(122.3f, 46.85f, 13, green);
    key(122.3f, upRow, 114, up, "", chev);
    key(122.3f, lowRow, 134, down, "", chev);
    bar(135.0f, 59.4f, 52, red);
    text(135.0f, 63.3f, "INV.");
    text(147.5f, 63.3f, "SELECT");
    key(135.0f, lowRow, 144);
    key(147.5f, lowRow, 130);

    // MODULATION
    frame(156.5f, 212.2f, "MODULATION", top, bottom);
    bar(162.0f, 13.5f, 61, yellow);
    text(165.6f, 13.6f, "OSC. / THRESHOLD", cap, E::Left);
    window(159.0f, 17.3f, 209.9f, 40.5f, 163.2f, 182.4f);
    digit(167.9f, 30.6f, 4), digit(177.5f, 30.6f, 5);
    point(167.9f, 30.6f, 45);   // d04's decimal point
    legend(192.9f, 22.6f, "SINE", 6.40f, 35, glass);
    legend(192.9f, 26.5f, "RAND", 7.77f, 25, glass);
    legend(192.9f, 30.4f, "ENV", 5.64f, 15, glass);
    legend(192.9f, 34.25f, "TRIG", 6.55f, 55, glass);
    legend(205.3f, 26.5f, "DELAY", 9.0f, 27, glass);
    legend(205.3f, 30.4f, "PAN", 5.64f, 17, glass);
    legend(205.3f, 34.25f, "DYN", 5.79f, 7, glass);
    rule(190.85f, 42.55f, 56.5f);
    rule(203.5f, 42.55f, 60.25f);
    bar(165.75f, 46.85f, 53, green);
    bar(178.4f, 46.85f, 43, green);
    text(165.65f, 50.65f, "SPEED");
    text(178.3f, 50.65f, "DEPTH");
    key(165.7f, upRow, 110, up, "", chev);
    key(178.35f, upRow, 100, up, "", chev);
    key(165.7f, lowRow, 120, down, "", chev);
    key(178.35f, lowRow, 150, down, "", chev);
    text(190.9f, 59.65f, "WAVE");
    text(190.9f, 63.3f, "FORM");
    text(203.5f, 63.3f, "SELECT");
    key(190.9f, lowRow, 140);
    key(203.5f, lowRow, 135);

    // PAN: MOD., DELAY-DIRECT
    frame(212.2f, 229.8f, "PAN", top, bottom);
    bar(221.5f, 23.75f, 44, red);
    text(221.5f, 27.65f, "MOD.");
    key(221.4f, topRow, 105);
    text(221.2f, 50.75f, "DELAY");
    bar(221.4f, 54.4f, 12, red);
    bar(221.4f, 59.45f, 2, red);
    text(221.4f, 63.4f, "DIRECT");
    key(221.4f, lowRow, 145);

    // DYN: MOD., REVERSE
    frame(229.8f, 247.4f, "DYN", top, bottom);
    bar(238.9f, 23.8f, 4, red);
    text(238.9f, 27.65f, "MOD.");
    key(238.8f, topRow, 115);
    {
        E h;   // a small round hole between the keys
        h.kind = E::Hole;
        h.style = 0;
        h.x = 238.7f - 1.1f, h.y = 50.6f - 1.1f, h.w = h.h = 2.2f;
        add(h);
    }
    bar(238.9f, 59.5f, 42, red);
    text(238.75f, 63.35f, "REVERSE");
    key(238.8f, lowRow, 155);

    // DELAY
    frame(247.4f, 302.8f, "DELAY", top, bottom);
    bar(252.8f, 13.6f, 54, yellow);
    text(256.2f, 13.6f, "TIME", cap, E::Left);
    window(250.1f, 17.3f, 300.7f, 40.5f, 252.6f, 291.2f);
    digit(257.0f, 30.6f, 6), digit(266.8f, 30.6f, 7), digit(276.6f, 30.6f, 8), digit(286.4f, 30.6f, 9);
    point(266.8f, 30.6f, 14);   // the decimal points after the second and third digits
    point(276.6f, 30.6f, 23);
    legend(298.0f, 26.5f, "ERR", 5.79f, 47, glassDim);
    legend(298.0f, 30.4f, "S.NO", 6.70f, 57, glassDim);
    legend(298.0f, 34.25f, "S.VAL", 7.78f, 37, glassDim);
    bar(256.7f, 46.8f, 33, green);
    key(256.6f, upRow, 125, up, "UP", chev);
    key(256.6f, lowRow, 153, down, "DOWN", chev);
    bar(269.05f, 59.4f, 32, red);
    bar(281.6f, 59.4f, 22, red);
    text(268.95f, 63.35f, "MOD.");
    text(281.45f, 63.35f, "SAMPLE");
    text(294.0f, 63.35f, "LEARN");
    key(269.0f, lowRow, 143);
    key(281.5f, lowRow, 152);
    key(294.0f, lowRow, 142);

    // the keyboard
    frame(302.8f, 346.3f, "KEYBOARD", top, bottom);
    {
        const float kx[3] = {311.95f, 324.55f, 337.15f}, ky[4] = {24.1f, 36.85f, 49.6f, 62.35f};
        const char* kl[4][3] = {{"7", "8", "9"}, {"4", "5", "6"}, {"1", "2", "3"}, {"0", ".", "ENTER"}};
        const int kid[4][3] = {{113, 112, 117}, {103, 102, 107}, {123, 122, 127}, {133, 132, 137}};
        const char* khot[4][3] = {{"7", "8", "9"}, {"4", "5", "6"}, {"1", "2", "3"}, {"0", ".", "\r"}};
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++) key(kx[c], ky[r], kid[r][c], kl[r][c], khot[r][c]);
        L.elements.back().size = 1.95f;   // ENTER, smaller on its cap
    }

    // PRESET
    frame(346.3f, 377.2f, "PRESET", top, bottom);
    window(349.1f, 17.3f, 375.0f, 40.5f, 351.4f, 370.8f);
    digit(356.3f, 30.6f, 10), digit(365.9f, 30.6f, 11);
    bar(355.35f, 46.6f, 16, green);
    rule(355.2f, 50.0f, 60.1f);
    text(355.6f, 63.4f, "PRESET");
    text(368.35f, 63.4f, "STORE");
    key(355.5f, lowRow, 147);
    key(368.35f, lowRow, 157);

    // ASSIGN over MIDI
    upperHalf(377.2f, 408.1f, "ASSIGN", 11.14f);
    bar(386.35f, 23.6f, 46, red);
    bar(399.2f, 23.6f, 36, red);
    text(386.3f, 27.55f, "KEY A");
    text(399.15f, 27.55f, "KEY B");
    key(386.4f, topRow, 116);
    key(399.3f, topRow, 106);
    frame(377.2f, 408.1f, "MIDI", split, bottom);
    bar(386.5f, 59.35f, 62, red);
    bar(399.45f, 59.45f, 6, red);
    text(385.65f, 63.4f, "CHANNEL");
    text(400.55f, 63.45f, "ENABLE");
    key(386.4f, lowRow, 156);
    key(399.35f, lowRow, 146);

    // EXT. EFFECTS
    frame(408.1f, 426.0f, "EXT.", top, bottom);
    text(417.05f, 12.75f, "EFFECTS");
    for (int i = 0; i < 5; i++) {
        const float y = 18.6f + 5.06f * float(i);
        bar(413.15f, y, 63 + i, red);
        text(419.55f, y - 0.1f, "", cap);
        L.elements.back().text = std::string(1, char('1' + i));
    }
    bar(417.05f, 46.75f, 26, green);
    rule(417.0f, 50.1f, 60.2f);
    text(417.05f, 63.5f, "CHANGE");
    key(417.05f, lowRow, 136);

    // SPEC. over POWER (the rocker is drawn only: a black rocker in a square bezel)
    upperHalf(426.0f, 443.9f, "SPEC.", 8.85f);
    bar(434.85f, 23.7f, 56, red);
    key(434.9f, topRow, 126);
    frame(426.0f, 443.9f, "POWER", split, bottom);
    {
        E b;
        b.kind = E::Frame;
        b.style = 3, b.colour = 0xff121212, b.size = 0.8f;
        b.x = 428.1f, b.y = 58.3f, b.w = 15.3f, b.h = 19.7f;
        add(b);
        E r = b;
        r.colour = 0xff1c1c1c, r.size = 0.6f;
        r.x = 431.0f, r.y = 60.9f, r.w = 10.2f, r.h = 15.2f;
        add(r);
    }

    L.notes = "Keys go straight to the firmware's key scan, as on the unit (shift-click latches a key down for "
              "chords; computer keys: digits, . and Return for ENTER, arrows for the DELAY up/down keys). The "
              "INPUT GAIN knob is the plugin's Input. The PPM LEDs are the firmware's own, from the input "
              "detectors it reads. Not drawn: the rear panel (MIDI, the remote and external-effect jacks), which "
              "the emulation does not connect; the POWER switch is drawn only.";
    return L;
}

}  // namespace tc2290plug
