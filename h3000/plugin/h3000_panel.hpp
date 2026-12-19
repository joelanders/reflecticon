// The H3000's front panel for the kit's hardware mode (kit::PanelLayout). Positions are measured from the
// front-panel drawing in the owner's manual ("The Front Panel and Controls", p. 2 of the manual, page 7 of
// its scan), rendered at 150 dpi: the panel's 483 mm span 806 px there, so x = (px - 212) / 1.669 and
// y = (px - 128) / 1.744 mm (the drawing is a little taller than a 2U face; its height is scaled to 88.9).
// Colours and caps are not from photographs (none used yet): a black face, grey keys. No maker's name or
// logo is drawn. 19" 2U, millimetres.
//
// Ids:
//   keys     the key matrix as the OS scans it, 8 * row + column bit (h3000::Key in core/engine.hpp);
//            the knob is an Encoder: one detent anticlockwise = key 64, clockwise = 65 (one OS count each)
//   LEDs     0-19: the two input bargraphs, 10 segments each, bottom to top (left 0-9, right 10-19). Analog:
//            U6/U7 LM3915 in bar mode on the pre-emphasised input after the input level (service manual sheet 5,
//            sheet 14 U4B / U11B "MIX OUT (ALSO VU)"), 3 dB a segment, the top about 2.7 dB under converter
//            full scale (core/board.hpp kBarTopDb). The OS does not drive them.
//   pixels   the LCD: 40 x 2 characters of 5 x 8 dots (core/hd44780.hpp), the OS's own glyphs included
#pragma once
#include "../../shared/core/hd44780.hpp"
#include "../../shared/core/panel.hpp"
#include "../core/engine.hpp"
#include <string>

namespace h3000plug {

constexpr int kBarLeds = 10, NumLeds = 2 * kBarLeds;
// The glass in dot pitches: 40 cells of 5 x 8, a dot between cells, the lines 9 rows apart, 2 dots of margin.
constexpr kit::hd44780::Glass kLcdGlass{40, 2, 2, 2, 9, 243, 20};

inline kit::PanelLayout h3000_layout() {
    using E = kit::PanelElement;
    using h3000::Key;
    auto X = [](float px) { return (px - 212.0f) / 1.669f; };
    auto Y = [](float py) { return (py - 128.0f) / 1.744f * (88.9f / 88.9f); };
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff16171a;
    L.ink = 0xffd6d8dc;
    L.legend_face = kit::Grotesque;
    L.legend_weight = 700;
    L.leds = NumLeds;
    L.pixel_w = kLcdGlass.w;
    L.pixel_h = kLcdGlass.h;
    L.notes = "Drawn from the owner's manual's front-panel drawing (no photographs yet). The input bargraphs follow the "
              "service manual's LM3915 circuit; their colours are not from photographs. The power switch is drawn only. Colours and caps "
              "are assumed: the panel is from the line drawing alone.";
    auto add = [&](const E& e) { L.elements.push_back(e); };
    auto text = [&](float x, float y, const std::string& t, float size, int justify = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = t, e.size = size, e.style = justify;
        add(e);
    };
    auto frame = [&](float x0, float y0, float x1, float y1, const std::string& caption = "") {
        E e;
        e.kind = E::Frame, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = caption;
        add(e);
    };
    auto key = [&](float cx, float cy, float w, float h, int id, const std::string& legend, int style = E::DarkSquare,
                   const std::string& hot = "", float legend_size = 0) {
        E e;
        e.kind = E::Key, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.text = legend, e.style = style;
        e.size = legend_size;
        e.colour = 0xffd6d8dc;   // white legends on the dark caps [no photograph]
        e.hotkey = hot;
        add(e);
    };

    // rack-ear slots
    for (float sx : {X(233.0f), X(1004.0f)})
        for (float sy : {Y(139.0f), Y(266.0f)}) {
            E h;
            h.kind = E::Hole, h.x = sx - 6.5f, h.y = sy - 2.2f, h.w = 13.0f, h.h = 4.4f;
            add(h);
        }

    // input bargraphs and LEVELS (callouts 13, 9)
    frame(X(258), Y(150), X(308), Y(272));
    for (int c = 0; c < 2; c++)
        for (int k = 0; k < kBarLeds; k++) {
            E e;
            e.kind = E::Led, e.style = E::LedBar, e.id = c * kBarLeds + k;
            e.w = 6.0f, e.h = 1.7f;
            e.x = X(c ? 290.0f : 268.0f) - e.w / 2;
            e.y = Y(213.0f) - 2.75f * float(k) - e.h / 2;
            e.colour = k >= kBarLeds - 1 ? 0xffff3030 : k >= kBarLeds - 3 ? 0xffffc020 : 0xff30e050;
            add(e);
        }
    text(X(268), Y(222), "L", 2.0f);
    text(X(290), Y(222), "R", 2.0f);
    key(X(280.5f), Y(245.5f), 16.0f, 16.0f, Key::KLevels, "", E::DarkSquare, "l");
    text(X(280.5f), Y(229.5f), "LEVELS", 2.0f);

    // the display, the soft keys and PROGRAM / FUNCTION / PARAMETER (callouts 11, 12, 1-3)
    frame(X(312), Y(150), X(685), Y(272));
    text(X(620), Y(161), "MODEL H3000", 3.0f);
    {
        E w;
        w.kind = E::Window, w.x = X(330), w.y = Y(168), w.w = X(592) - X(330), w.h = Y(197) - Y(168), w.colour = 0xff2a3a10;
        add(w);
        E p;
        p.kind = E::Pixels, p.x = w.x + 2.0f, p.y = w.y + 2.0f, p.w = w.w - 4.0f, p.h = w.h - 4.0f;
        p.colour = 0xff15200a, p.style = int(0xffa8d040);   // a yellow-green backlit glass, dark dots [no photograph]
        add(p);
    }
    const float soft_x[4] = {368, 432, 498, 562};
    const int soft_id[4] = {Key::KSoft1, Key::KSoft2, Key::KSoft3, Key::KSoft4};
    for (int k = 0; k < 4; k++) key(X(soft_x[k]), Y(241), 18.0f, 18.0f, soft_id[k], "", E::DarkSquare, std::string(1, char('a' + k)));
    text(X(465), Y(263), "SOFT KEYS", 2.0f);
    const float side_y[3] = {180, 214, 248};
    const int side_id[3] = {Key::KProgram, Key::KFunction, Key::KParameter};
    const char* side_l[3] = {"PROGRAM", "FUNCTION", "PARAMETER"}, *side_h[3] = {"p", "f", "m"};
    for (int k = 0; k < 3; k++) {
        key(X(665), Y(side_y[k]), 13.5f, 7.0f, side_id[k], "", E::DarkRound, side_h[k]);
        text(X(632), Y(side_y[k]) + 0.8f, side_l[k], 2.0f, E::Right);
    }

    // the knob and the keypad (callouts 4-8)
    frame(X(697), Y(150), X(920), Y(272));
    text(X(808), Y(262), "ULTRA-HARMONIZER", 3.2f);
    {
        E k;
        k.kind = E::Encoder, k.id = Key::kKnobDown, k.style = E::EncoderDimple;
        k.x = X(742) - 22.0f, k.y = Y(205) - 22.0f, k.w = 44.0f, k.h = 44.0f;
        add(k);
    }
    const float kx[4] = {830, 856, 882, 907}, ky[4] = {176, 198, 220, 243};
    const int pad[4][4] = {{Key::KNum1, Key::KNum2, Key::KNum3, Key::KUp},
                           {Key::KNum4, Key::KNum5, Key::KNum6, Key::KDown},
                           {Key::KNum7, Key::KNum8, Key::KNum9, Key::KCxl},
                           {Key::KDot, Key::KNum0, Key::KMinus, Key::KEnt}};
    const char* padl[4][4] = {{"1", "2", "3", "UP"}, {"4", "5", "6", "DOWN"}, {"7", "8", "9", "CXL"}, {".", "0", "-", "ENT"}};
    const char* padh[4][4] = {{"1", "2", "3", "UP"}, {"4", "5", "6", "DOWN"}, {"7", "8", "9", ""}, {".", "0", "-", "\r"}};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            key(X(kx[c]), Y(ky[r]), 9.0f, 9.0f, pad[r][c], padl[r][c], E::DarkSquare, padh[r][c], c < 3 ? 3.0f : 1.7f);

    // POWER (drawn only) and BYPASS (callouts 14, 10)
    frame(X(928), Y(150), X(972), Y(272));
    key(X(950), Y(189), 14.0f, 14.0f, -1, "", E::DarkSquare);   // a square push switch, as the drawing shows it
    text(X(950), Y(214), "POWER", 2.0f);
    key(X(950), Y(249), 15.0f, 15.0f, Key::KBypass, "", E::DarkSquare, "b");
    text(X(950), Y(233), "BYPASS", 2.0f);
    return L;
}

}  // namespace h3000plug
