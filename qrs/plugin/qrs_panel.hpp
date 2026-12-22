// The QRS front panel for the kit's hardware mode (kit::PanelLayout), measured from straight-on
// reference photos (local reference only: nothing of them is shipped, this is a vector drawing at their
// positions). 19" 2U, millimetres from the panel's top-left corner.
//
// Measured against the panel's own edges on the sharpest straight photo (5.5 px/mm), widths checked on a
// second unit's; the parts' places relative to each other as the 2026-12-10 photo sweep found them. The
// face: black anodised aluminium, a violet printed overlay over the controls with its frames drawn as
// abutting rounded outlines (where two meet, their corners make the small notches the unit shows), grey
// plates under the displays, the meters and the knob. Slate-grey parameter keys, dark brown EFFECTS keys,
// black MEMORY keys, each a square cap with a raised disc on it. The meters are bar-graph LEDs behind a
// black window, seen as lavender strips until they light. The knob is an endless knurled encoder. Left
// out: the maker's logo on the badge above the power switch.
//
// Two panels behind one drawing. With the COP PROMs (card 1, U308 / U309) the keys, knob, displays and
// LEDs are the unit's controller and panel boards at gate level (qrs/core/cop_panel.hpp): its memories,
// copying, blinking, Kill and Enter included. Without them a hand-written panel follows the owner's
// manual (pp 9-14, 22-23): each parameter's [-] / [+] steps it and assigns the central knob to it;
// MEMORY recalls the factory programs (files 7 and 8, locations 2-8): "*" toggles File mode, where a
// digit picks the file (LOC back to 1), and a digit outside it the location. There copying ("=") and
// the user memories are not modelled, and ENHANCE is drawn only.
//
// Ids:
//   keys     1-16 the parameters' [-]/[+] (2p+1 = [-], 2p+2 = [+], p in Param order: 1st reflection
//            delay, level, reverb delay, level, high end, reverb time, low end, room size),
//            20 ENT, 21 MUTE, 22 FRE, 23 ENH and 24 power (drawn only: no action); 31-38 memory
//            digits 1-8, 39 "*", 40 "=" (no action); 41 / 42 the knob turned one detent down / up
//   LEDs     0 FREEZE, 1-120 the meters (6 bars x 20 segments, top first: inputs L, R, outputs 1-4),
//            121 ENHANCE
//   digits   0-23 the eight 3-digit displays in Param order, 24 FILE, 25 LOC
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include "../../shared/core/panel.hpp"

namespace qrsplug {

enum QrsPanelParam { PReflDelay, PReflLevel, PRevDelay, PRevLevel, PHigh, PTime, PLow, PRoom, NumPanelParams };
enum QrsKey { KeyEnter = 20, KeyMute = 21, KeyFreeze = 22, KeyEnhance = 23, KeyPower = 24, KeyMem1 = 31, KeyStar = 39,
              KeyEquals = 40, KeyKnob = 41 };   // KeyKnob: a detent down; KeyKnob + 1: up
enum QrsLed { LedFreeze = 0, LedMeter0 = 1, NumMeterLeds = 20, LedEnhance = 1 + 6 * NumMeterLeds, NumQrsLeds };
enum QrsDigit { DigitFile = 24, DigitLoc = 25, NumQrsDigits = 26 };
// the meters' printed scale, by segment (top first): every other segment carries a mark, CLIP by the top
// two (0 dB = nominal = 12 dB below full scale, manual pp 3, 35)
#define QRS_MINUS "\xe2\x88\x92 "
constexpr const char* kMeterScale[NumMeterLeds] = {"", "", "+ 12", "", "+ 6", "", "0", "", QRS_MINUS "12", "", QRS_MINUS "24", "",
                                                   QRS_MINUS "36", "", QRS_MINUS "48", "", QRS_MINUS "60", "", QRS_MINUS "72", ""};
#undef QRS_MINUS

inline kit::PanelLayout qrs_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff1c1c20;   // black anodised aluminium; the overlay below is the violet print
    L.ink = 0xffececea;
    L.legend_face = kit::Extended, L.legend_weight = 800;   // bold extended grotesque capitals
    L.key_lettering = kit::lettering(kit::Grotesque, 700);
    L.leds = NumQrsLeds;
    L.digits = NumQrsDigits;
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.3f, int just = E::Centre, uint32_t col = 0, int font = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.colour = col, e.font = font;
        add(e);
    };
    auto plate = [&](float x0, float y0, float x1, float y1, uint32_t col, float corner, int style = 1) {
        E e;
        e.kind = E::Frame;
        e.style = style;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.colour = col, e.size = corner;
        add(e);
    };
    auto hole = [&](float cx, float cy, float w, float h, int style) {
        E e;
        e.kind = E::Hole;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    const uint32_t filter = 0xff34303f;   // the digits' filter: smoky violet (the lit photo)
    auto window = [&](float x0, float y0, float x1, float y1, uint32_t tint, int style = 0) {
        E e;
        e.kind = E::Window;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.colour = tint, e.style = style;
        add(e);
    };
    auto digit = [&](float cx, float cy, int id) {
        E d;
        d.kind = E::Digit;
        d.w = 4.66f, d.h = 6.9f, d.x = cx - d.w / 2, d.y = cy - d.h / 2, d.id = id, d.colour = 0xffff2a1a;
        d.size = 1.8f;
        add(d);
    };
    auto led = [&](float cx, float cy, int id, float w, float h, int style) {
        E e;
        e.kind = E::Led;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = 0xffff3020, e.style = style;
        add(e);
    };
    // a key cap with a raised disc: `cap` its colour, `ink` its legend's
    auto key = [&](float cx, float cy, int id, const char* legend, const char* hot, uint32_t cap, float size, float w = 15.3f,
                   float h = 15.3f, uint32_t ink = 0xffece9de, int font = 0) {
        E e;
        e.kind = E::Key;
        e.w = w, e.h = h, e.x = cx - w / 2, e.y = cy - h / 2, e.id = id, e.text = legend, e.style = E::SquareDisc, e.hotkey = hot;
        e.colour = ink, e.colour2 = cap, e.size = size, e.font = font;
        add(e);
    };
    // a printed outline, its centre line on the rectangle, rounded at the corners; a gap in its top edge
    // from g0 to g1 for a caption (none if g1 <= g0). Drawn as one filled path, so the renderers agree.
    const float lw = 0.55f, rad = 2.0f;
    const uint32_t line = 0xffe2e2dc;
    auto outline = [&](float x0, float y0, float x1, float y1, float g0 = 0, float g1 = 0) {
        const float h = lw / 2, ro = rad + h, ri = rad - h;
        const float ox0 = x0 - h, oy0 = y0 - h, ox1 = x1 + h, oy1 = y1 + h;   // the outer edge
        const float ix0 = x0 + h, iy0 = y0 + h, ix1 = x1 - h, iy1 = y1 - h;   // the inner
        char b[1024];
        std::string d;
        auto outer = [&](float from) {   // clockwise from (from, top) round to the top-left corner's end
            std::snprintf(b, sizeof b, "M%.3f %.3f H%.3f A%.3f %.3f 0 0 1 %.3f %.3f V%.3f A%.3f %.3f 0 0 1 %.3f %.3f H%.3f A%.3f %.3f 0 0 1 %.3f %.3f "
                "V%.3f A%.3f %.3f 0 0 1 %.3f %.3f ",
                from, oy0, ox1 - ro, ro, ro, ox1, oy0 + ro, oy1 - ro, ro, ro, ox1 - ro, oy1, ox0 + ro, ro, ro, ox0, oy1 - ro,
                oy0 + ro, ro, ro, ox0 + ro, oy0);
            d += b;
        };
        auto inner = [&](float from) {   // anticlockwise from (from, top) round to the top-right corner's end
            std::snprintf(b, sizeof b, "L%.3f %.3f H%.3f A%.3f %.3f 0 0 0 %.3f %.3f V%.3f A%.3f %.3f 0 0 0 %.3f %.3f H%.3f A%.3f %.3f 0 0 0 %.3f %.3f "
                "V%.3f A%.3f %.3f 0 0 0 %.3f %.3f ",
                from, iy0, ix0 + ri, ri, ri, ix0, iy0 + ri, iy1 - ri, ri, ri, ix0 + ri, iy1, ix1 - ri, ri, ri, ix1, iy1 - ri,
                iy0 + ri, ri, ri, ix1 - ri, iy0);
            d += b;
        };
        if (g1 > g0) {   // one contour: out round the outer edge, down the gap's side, back round the inner
            outer(g1);
            std::snprintf(b, sizeof b, "H%.3f V%.3f ", g0, iy0), d += b;
            inner(g0);
            std::snprintf(b, sizeof b, "H%.3f Z", g1), d += b;
        } else {   // a ring: the outer contour, then the inner the other way round
            outer(ox0 + ro);
            std::snprintf(b, sizeof b, "Z M%.3f %.3f ", ix1 - ri, iy0), d += b;
            inner(ix1 - ri);
            d += "Z";
        }
        E e;
        e.kind = E::Path;
        e.text = d;
        e.x = ox0, e.y = oy0, e.w = ox1 - ox0, e.h = oy1 - oy0, e.colour = line;
        add(e);
    };

    // rack-ear slots (EIA spacing) and the handle bolts (the handles themselves are left off): bright zinc socket-head
    // screws (retrogear-437, the left-half close-up)
    for (float sx : {8.95f, 474.05f})
        for (float sy : {6.35f, 82.55f}) hole(sx, sy, 8.0f, 6.0f, 0);
    for (float bx : {27.9f, 455.1f})
        for (float by : {17.0f, 72.45f}) {
            hole(bx, by, 10.0f, 10.0f, 1);
            L.elements.back().colour = 0xffb8b8b4;
        }

    // the violet overlay
    const uint32_t violet = 0xff2b2347, grey = 0xff5a5f6a, black = 0xff121114;
    plate(37.3f, 7.1f, 406.3f, 82.6f, violet, 1.4f);

    // frames: the tops at 8.5, the bottoms at 81.2
    const float top = 8.5f, bot = 81.2f;
    outline(38.7f, top, 110.0f, bot);                              // meters
    outline(116.2f, top, 142.6f, bot, 118.9f, 140.0f);             // EFFECTS: both corners whole
    outline(149.35f, top, 222.2f, 44.8f);                          // 1st reflection
    outline(149.35f, 44.8f, 222.2f, bot);                          // reverb
    outline(222.2f, top, 267.4f, bot, 225.0f, 264.6f);             // PARAMETERS: the knob
    outline(267.4f, top, 340.6f, 60.8f);                           // reverb time
    outline(267.4f, 60.8f, 340.6f, bot);                           // room size
    outline(348.6f, top, 404.85f, bot, 363.4f, 390.0f);            // MEMORY
    text(129.4f, top, "EFFECTS", 2.2f);
    text(244.8f, top, "PARAMETERS", 2.2f);
    text(376.7f, top, "MEMORY", 2.2f);

    // meters: inputs L R, outputs 1-4, on a grey plate; the bars behind a black window, lavender until lit
    plate(42.35f, 13.05f, 105.35f, 75.95f, grey, 1.8f);
    plate(43.75f, 17.25f, 104.35f, 71.05f, black, 1.0f);
    text(53.6f, 15.05f, "INPUTS", 1.8f), text(87.1f, 15.05f, "OUTPUTS", 1.8f);
    const float bx[6] = {47.9f, 57.17f, 72.14f, 81.48f, 90.86f, 100.2f};
    const char* bl[6] = {"L", "R", "1", "2", "3", "4"};
    const float bar0 = 19.05f, bar1 = 69.78f, pitch = (bar1 - bar0) / float(NumMeterLeds);
    for (int b = 0; b < 6; b++) {
        plate(bx[b] - 3.05f, bar0, bx[b] + 3.05f, bar1, 0xff574e78, 0.2f);   // 6.1 mm wide, about twice the gaps (retrogear-437)
        for (int i = 0; i < NumMeterLeds; i++)
            led(bx[b], bar0 + pitch * (i + 0.5f), LedMeter0 + b * NumMeterLeds + i, 3.9f, 1.45f, E::LedHiddenBar);
        text(bx[b], 73.6f, bl[b], 1.5f);
    }
    const float scaleX = 64.95f;
    text(scaleX, 18.7f, "dB", 2.0f);
    text(scaleX, 22.1f, "CLIP", 1.25f);
    for (int i = 0; i < NumMeterLeds; i++)
        if (*kMeterScale[i]) text(scaleX, bar0 + pitch * (i + 0.5f) + 0.15f, kMeterScale[i], 1.75f);

    // keys: rows 15.96 apart; parameter and memory caps 15.3 mm, EFFECTS 15.9 x 15.3
    const float row[4] = {20.86f, 36.82f, 52.78f, 68.74f};
    const uint32_t slate = 0xff5c5e64, brown = 0xff4a3e3a, coal = 0xff27262b;

    // effects: condensed legends; the FREEZE and ENHANCE LEDs in their keys' top-left corners
    const float fx = 128.85f;
    const char* fxl[4] = {"ENT", "MUTE", "FRE", "ENH"};
    const int fxk[4] = {KeyEnter, KeyMute, KeyFreeze, KeyEnhance};
    const char* fxh[4] = {"e", "m", "f", ""};
    for (int r = 0; r < 4; r++) key(fx, row[r], fxk[r], fxl[r], fxh[r], brown, 3.4f, 15.9f, 15.3f, 0xffe9e3c9, kit::lettering(kit::Condensed, 700));
    led(fx - 5.6f, row[2] - 5.4f, LedFreeze, 1.8f, 1.8f, E::LedRound);
    led(fx - 5.6f, row[3] - 5.4f, LedEnhance, 1.8f, 1.8f, E::LedRound);

    // parameters: each display one black glass (x0..x1, 9.1 mm tall) on a grey plate; printed on the glass the digits'
    // filter (d0..d1, the full height less the edge) and the unit (lit red) at the other end; its name under it
    auto display = [&](float x0, float x1, float d0, float d1, float row, float unitX, const char* unit, const char* name,
                       float digX, int firstDigit) {
        const float g0 = row - 5.42f, g1 = row + 3.68f, wall = 0.6f;   // the glass's edge, the cutout's wall included
        plate(x0 - 1.0f, g0 - 0.8f, x1 + 1.0f, g1 + 3.0f, grey, 1.0f);
        window(x0 + wall, g0 + wall, x1 - wall, g1 - wall, 0xff0c0b0d, E::WindowGlassPrint);
        plate(std::max(d0, x0 + wall), g0 + wall, std::min(d1, x1 - wall), g1 - wall, filter, 0.15f);
        text(unitX, row, unit, *unit == 'S' ? 1.45f : *unit == 'x' ? 2.3f : 1.75f, E::Centre, 0xffd8343a, kit::lettering(kit::Grotesque, 700));
        for (int d = 0; d < 3; d++) digit(digX + 7.09f * d, (g0 + g1) / 2 + 0.05f, firstDigit + d);
        if (*name) text((x0 + x1) / 2, g1 + 1.82f, name, 1.7f);
    };
    // left: 1st reflection delay, level; reverb delay, level
    const char* lunit[4] = {"ms", "db", "ms", "db"};
    const char* llab[4] = {"DELAY", "LEVEL", "DELAY", "LEVEL"};
    const float kl[2] = {160.55f, 176.71f}, kr[2] = {313.43f, 329.65f};
    const int thin = kit::lettering(kit::Grotesque, 400);   // the [-] / [+] signs: thin strokes
    for (int r = 0; r < 4; r++) {
        key(kl[0], row[r], 1 + 2 * r, "\xe2\x88\x92", "", slate, 7.0f, 15.3f, 15.3f, 0xffece9de, thin);   // a long minus
        key(kl[1], row[r], 2 + 2 * r, "+", "", slate, 7.0f, 15.3f, 15.3f, 0xffece9de, thin);
        display(188.2f, 218.4f, 195.4f, 217.6f, row[r], 191.05f, lunit[r], llab[r], 198.86f, 3 * r);
    }
    // right: high end, reverb time, low end, room size
    const char* runit[4] = {"x", "SEC", "x", "m\xc2\xb3"};   // cubic metres: a superscript 3
    const char* rlab[4] = {"HIGH END", "", "LOW END", ""};
    for (int r = 0; r < 4; r++) {
        display(271.2f, 301.4f, 271.4f, 293.7f, row[r], 298.3f, runit[r], rlab[r], 276.8f, 12 + 3 * r);
        key(kr[0], row[r], 9 + 2 * r, "\xe2\x88\x92", "", slate, 7.0f, 15.3f, 15.3f, 0xffece9de, thin);
        key(kr[1], row[r], 10 + 2 * r, "+", "", slate, 7.0f, 15.3f, 15.3f, 0xffece9de, thin);
    }
    // "1st" as the unit prints it: the 1 at full height, the "st" small lowercase on the same baseline (its x-height about
    // half the capitals'; the left-half close-up), ink placed as in retrogear-437 (1 at 189.3, R at 194.5, N ending 220.3)
    text(188.17f, 12.0f, "1", 2.2f, E::Left);
    text(190.43f, 12.0f + 0.487f * (2.2f - 1.55f), "st", 1.55f, E::Left);   // its baseline on the 1's (0.487 of the cap height under y)
    text(193.8f, 12.0f, "REFLECTION", 2.2f, E::Left);
    text(286.2f, 12.0f, "REVERB TIME", 2.2f);
    text(203.1f, 77.6f, "REVERB", 2.2f);
    text(285.2f, 77.6f, "ROOM SIZE", 2.2f);
    // the knob on its grey plate, assigned to the last parameter touched: endless, a detent a step
    plate(226.9f, 14.7f, 263.3f, 75.1f, grey, 1.5f);
    text(232.6f, 30.8f, "\xe2\x88\x92", 3.2f), text(256.4f, 30.8f, "+", 3.2f);
    {
        E k;
        k.kind = E::Encoder;
        const float d = 29.0f * 1.1f;   // the knob 29 mm across, with room for its shadow
        k.x = 244.5f - d / 2, k.y = 45.5f - d / 2, k.w = k.h = d, k.id = KeyKnob, k.style = E::EncoderKnurled;
        add(k);
    }

    // memory: FILE and LOC each a black cell with its digit's window; black keys
    const float mx[3] = {361.4f, 377.8f, 393.9f};
    for (int r : {0, 2}) {
        const float cy = row[r], c0 = cy - 7.65f;
        plate(mx[0] - 7.65f, c0, mx[0] + 7.65f, cy + 7.65f, black, 0.8f);
        window(mx[0] - 3.8f, c0 + 1.8f, mx[0] + 3.8f, c0 + 9.9f, filter);
        digit(mx[0], c0 + 5.85f, r == 0 ? DigitFile : DigitLoc);
        text(mx[0], c0 + 12.6f, r == 0 ? "FILE" : "LOC.", 1.6f);
    }
    key(mx[0], row[1], KeyStar, "*", "*", coal, 10.0f);   // a large star
    key(mx[0], row[3], KeyEquals, "=", "=", coal, 6.5f);
    const int dig[4][2] = {{4, 5}, {3, 6}, {2, 7}, {1, 8}};
    static const char* lg[9] = {"", "1", "2", "3", "4", "5", "6", "7", "8"};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 2; c++) {
            const int n = dig[r][c];
            // DIN-like numerals, narrower and lighter than the bold grotesque, 6.2 mm tall (retrogear-437, the lit close-up)
            key(mx[1 + c], row[r], KeyMem1 + n - 1, lg[n], lg[n], coal, 6.2f, 15.3f, 15.3f, 0xffece9de, kit::lettering(kit::Condensed, 700));
        }

    // the badge above the power switch, set into the face (the maker's logo on it left off): printed, its
    // top and left lip in shadow (a set-in Frame would raise the whole face round it in the baked finish)
    plate(420.6f, 9.4f, 446.4f, 37.2f, 0xff141417, 0.8f);
    plate(421.3f, 10.1f, 446.2f, 37.0f, 0xff222226, 0.6f);
    // power (drawn only): the red lit rocker in its white bezel, with the white "o" low on its face
    // (qrs_front_straight_retrogear-437 and the soundgas photos; a black variant exists). Artwork under a
    // Printed key, since a coloured key cap draws its legend dark
    {
        const float cx = 433.5f, cy = 61.0f, w = 20.2f, h = 24.8f, x0 = cx - w / 2, y0 = cy - h / 2;
        plate(x0 - 3.0f, y0 - 3.6f, x0 + w + 3.0f, y0 + h + 3.6f, 0xffe4e4e0, 0.4f);   // the bezel
        plate(x0 - 0.45f, y0 - 0.45f, x0 + w + 0.45f, y0 + h + 0.45f, 0xff3a0c0c, 0.5f);   // its inner edge
        plate(x0, y0, x0 + w, y0 + h, 0xffd02a26, 0.5f);                                // the face, lit
        plate(x0 + 1.0f, y0 + 1.0f, x0 + w - 1.0f, y0 + h * 0.45f, 0xffd6332d, 0.4f);   // its upper half catches the light
        plate(x0, y0 + h * 0.84f, x0 + w, y0 + h, 0xff98201c, 0.5f);                    // the rocker's lower step
        const float ry = y0 + h * 0.68f, ro = 1.7f, ri = 1.25f;                         // the "o" ring
        char d[256];
        std::snprintf(d, sizeof d, "M%.2f %.2f A%.2f %.2f 0 1 0 %.2f %.2f A%.2f %.2f 0 1 0 %.2f %.2f Z "
                                   "M%.2f %.2f A%.2f %.2f 0 1 1 %.2f %.2f A%.2f %.2f 0 1 1 %.2f %.2f Z",
                      cx - ro, ry, ro, ro, cx + ro, ry, ro, ro, cx - ro, ry,
                      cx - ri, ry, ri, ri, cx + ri, ry, ri, ri, cx - ri, ry);
        E ring;
        ring.kind = E::Path;
        ring.text = d;
        ring.x = cx - ro, ring.y = ry - ro, ring.w = ring.h = 2 * ro, ring.colour = 0xfff6dcd8;
        add(ring);
        E k;
        k.kind = E::Key;
        k.w = w, k.h = h, k.x = x0, k.y = y0, k.id = KeyPower, k.style = E::Printed;
        add(k);
    }

    L.notes = "Each parameter's - and + step it and assign the central knob to it. ENT opens the input while held "
              "in FREEZE; MUTE clears the reverb memory. MEMORY: * toggles File mode, where a digit picks the file; "
              "outside it a digit recalls that location (files 7 and 8 hold the factory programs, 2-8). Location 1 "
              "is the one you edit. With the COP ROMs this is the unit's own controller and panel, memories and "
              "copying (=) included; without them, a panel written from the manual (no copying or user memories, "
              "ENHANCE drawn only). The meters are the plugin's own (0 dB = 12 dB below converter full scale, as on "
              "the unit).";
    return L;
}

}  // namespace qrsplug
