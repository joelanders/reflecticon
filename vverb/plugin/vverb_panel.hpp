// The V-Verb's front panel for the kit's hardware mode (kit::PanelLayout): a 19" 1U face in
// millimetres (483 x 44.45), brushed silver with black legends. Sections left to right as on the
// unit: the black display window (the input meter, the 128 x 64 LCD, the status LEDs), EDIT A-D,
// the three rows of four keys, the PRESET wheel, POWER.
// Positions are scaled from front-on photographs of the unit (a product photograph and owners'
// photographs), to about a millimetre; not measured from a unit. The model name is printed; the
// maker's name, logo and the 24/96 badge are left off. The keys' caps lean with the dividers on the
// unit (parallelograms); here they are upright, each row set further left as on the unit. The wheel's
// turned rings round its foot and the legends' oblique lettering are not drawn.
//
// Everything goes through the firmware's own panel chain (core/vverb_unit.hpp): keys and encoders
// are the bits the firmware scans, the LCD is what it wrote to its two controllers, the LEDs are
// the word it shifts out.
//
// Ids:
//   keys      the key's bit in the chain word (Key below)
//   encoders  100 + 10 i: i = 0 PRESET, 1..4 EDIT D..A; + 0 a detent anticlockwise, + 1 clockwise,
//             + 2 a push (EDIT A-D only; the push is the key bit TapA..TapD)
//   LEDs      Led below, each a bit of the LED word (LedBit)
#pragma once
#include "../../shared/core/panel.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace vverbplug {

// keys: their bits in the chain word [E: each pressed alone, in the context where it does something]
enum Key {
    KeyEdit = 0, KeyEngineA = 1, KeyPageBack = 2, KeyPageFwd = 4, KeyEngineB = 6, KeyGraph = 8, KeyCompare = 10,
    KeyBypass = 12, KeyCombi = 14, TapD = 15, KeyStore = 16, TapC = 17, KeySetup = 18, TapB = 19, KeyOk = 20, TapA = 21,
};
constexpr int kEncoderIds = 100;   // + 10 i (+ 0 anticlockwise, + 1 clockwise, + 2 push)
constexpr int kTap[5] = {-1, TapD, TapC, TapB, TapA};

enum Led {
    LedEngineA, LedEngineB, LedCombi, LedEdit, LedGraph, LedStore, LedCompare, LedSetup, LedBypass, LedOk,
    LedMidi, Led441, Led48, Led96, LedExternal, LedLimiter,
    LedMeterL,                    // 8 steps up: -40, -30, -24, -18, -12, -6, -3, CLIP
    LedMeterR = LedMeterL + 8,
    NumLeds = LedMeterR + 8,
};
// Each LED's bit in the LED word. The word follows the panel: the odd bits are the keys' LEDs in
// reading order (15 ENGINE A, 13 EDIT, 11 ENGINE B ... 1 STORE, then 19 SETUP, 17 OK/TAP) [E: lit
// with their key or mode], the even bits the meters, 16-30 left and 0-14 right, bottom step first
// [E: a 1 kHz tone on one input lights 1 step from -38 dB, 2 from -28, 3 from -22, 4 from -16, 5
// from -10, 6 from -5, 7 from -2 and all 8 when it clips: the unit's -40 / -30 / -24 / -18 / -12 /
// -6 / -3 / CLIP; CLIP needs a peak at full scale, 0 dBFS at the plugin's input]. MIDI IN is 21
// [E: lit on a byte], 96 kHz is 29 [E: lit at the power-on clock] and LIMITER is 31 [E: lit by a
// tone 12 dB over full scale, dark at 3.5 dB over]. The status LEDs run down the unit's column
// from bit 31: LIMITER 31, 96 kHz 29, 48 kHz 27, 44.1 kHz 25, EXTERNAL 23, MIDI IN 21; 48 kHz,
// 44.1 kHz and EXTERNAL are placed by that order [I: none of the three has been seen lit].
constexpr int kLedBit[NumLeds] = {
    15, 11, 3, 13, 9, 1, 7, 19, 5, 17,
    21, 25, 27, 29, 23, 31,
    16, 18, 20, 22, 24, 26, 28, 30,
    0, 2, 4, 6, 8, 10, 12, 14,
};

inline kit::PanelLayout vverb_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.px_per_mm = 3.05f;   // a 1U face: drawn larger than the 2U and 3U panels, so the LCD can be read; the widest that fits a 1512-point screen
    L.face = 0xffc6c6c2;
    L.ink = 0xff1a1a1a;
    L.leds = NumLeds;
    L.pixel_w = 128;
    L.pixel_h = 64;
    L.notes = "Keys, encoders, LCD and LEDs go through the firmware's own panel chain. Not driven: POWER. The 48 kHz, "
              "44.1 kHz and EXTERNAL LEDs' bits are inferred from the order of the others. CLIP lights at full scale. Drag or scroll a knob "
              "to turn it; click EDIT A-D to push.";
    const uint32_t kLight = 0xffd8d8d4, kAmber = 0xffffb020, kGreen = 0xff40e040, kBlack = 0xff0c0d0c;
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size, int just = E::Centre, uint32_t col = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.colour = col;
        add(e);
    };
    auto bar = [&](float cx, float cy, int id, uint32_t col, float w, float h) {   // the unit's LEDs are bars, their
        // lenses clear (grey when dark) [the photographs]
        E e;
        e.kind = E::Led;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = col, e.style = E::LedClearBar;
        add(e);
    };
    auto art = [&](float x, float y, float w, float h, const char* d, uint32_t col) {
        E e;
        e.kind = E::Path;
        e.x = x, e.y = y, e.w = w, e.h = h, e.text = d, e.colour = col;
        add(e);
    };
    auto plate = [&](float x, float y, float w, float h, uint32_t col, float radius = 0.6f) {
        E e;
        e.kind = E::Frame;
        e.x = x, e.y = y, e.w = w, e.h = h, e.style = 1, e.colour = col, e.size = radius;
        add(e);
    };
    auto hole = [&](float cx, float cy) {   // 10 x 7 mm, 6.3 mm in from the top and bottom edges [the product
        // photograph; the owner's photograph of the left ear]
        E e;
        e.kind = E::Hole;
        e.x = cx - 5.0f, e.y = cy - 3.5f, e.w = 10.0f, e.h = 7.0f, e.style = 0;
        add(e);
    };
    // the engraved lines between the sections lean to the right, about 10 degrees, from 3.2 to 40.8 mm down the
    // face, as on the unit [the product photograph]; `x` is where a line crosses the middle (21 mm)
    auto divider = [&](float x) {
        E e;
        e.kind = E::Path;
        constexpr float lean = 0.176f, top = 3.2f, bot = 40.8f, mid = 21.0f, hw = 0.15f;
        const float xt = x + lean * (mid - top), xb = x - lean * (bot - mid);
        char d[128];
        std::snprintf(d, sizeof d, "M%.2f %.2f L%.2f %.2f L%.2f %.2f L%.2f %.2f Z", double(xt - hw), double(top), double(xt + hw), double(top),
                      double(xb + hw), double(bot), double(xb - hw), double(bot));
        e.text = d, e.colour = 0xff6a6a66;
        e.x = xb - hw, e.y = top, e.w = xt - xb + 2 * hw, e.h = bot - top;
        add(e);
    };

    // rack ears: separate plates, a little lighter than the face, a dark seam where each meets it [the photographs]
    constexpr float kEar = 27.6f;
    plate(0.0f, 0.0f, kEar, L.height, 0x40ffffff, 0.0f);
    plate(L.width - kEar, 0.0f, kEar, L.height, 0x40ffffff, 0.0f);
    plate(kEar - 0.15f, 0.0f, 0.3f, L.height, 0xff3c3c3a, 0.0f);
    plate(L.width - kEar - 0.15f, 0.0f, 0.3f, L.height, 0xff3c3c3a, 0.0f);
    hole(8.6f, 6.3f), hole(8.6f, 38.15f), hole(L.width - 8.6f, 6.3f), hole(L.width - 8.6f, 38.15f);

    // the model name, on the left ear [the owner's photograph of the left ear]; the 24/96 badge left of the four
    // lines under it is left off
    text(2.0f, 14.6f, "V-VERB PRO", 2.4f, E::Left);
    text(1.8f, 17.95f, "MODEL REV2496", 1.2f, E::Left);
    text(12.0f, 21.4f, "ULTRA HIGH-", 1.2f, E::Left);
    text(12.0f, 23.9f, "PERFORMANCE", 1.2f, E::Left);
    text(11.7f, 26.3f, "DUAL-ENGINE", 1.2f, E::Left);
    text(11.4f, 28.95f, "REVERB MODELER", 1.2f, E::Left);

    // the black window: the input meter, the LCD, the status LEDs; the meter scale and the status legends are
    // printed on its glass
    {
        E w;
        w.kind = E::Window, w.style = E::WindowGlassPrint;
        w.x = 38.0f, w.y = 3.5f, w.w = 136.0f, w.h = 38.5f, w.colour = kBlack;
        add(w);
    }
    {
        static const char* step[8] = {"-40", "-30", "-24", "-18", "-12", "-6", "-3", "CLIP"};
        const float xl = 43.5f, xr = 57.5f, top = 8.5f, dy = 3.45f;
        for (int s = 0; s < 8; s++) {
            const float y = top + float(7 - s) * dy;
            const uint32_t col = s == 7 ? 0xffff2a1a : s >= 5 ? 0xffffc020 : kGreen;   // [I: the colours; the photographs show only the green ones lit]
            bar(xl, y, LedMeterL + s, col, 4.6f, 1.5f);
            bar(xr, y, LedMeterR + s, col, 4.6f, 1.5f);
            text((xl + xr) / 2, y, step[s], 1.35f, E::Centre, kLight);
        }
        // L and R in light rounded boxes, dark letters [the owner's photograph of the left half]
        plate(xl - 1.3f, 38.0f - 1.35f, 2.6f, 2.7f, kLight, 0.5f);
        text(xl, 38.0f, "L", 1.35f, E::Centre, kBlack);
        text((xl + xr) / 2, 38.0f, "dB", 1.35f, E::Centre, kLight);
        plate(xr - 1.3f, 38.0f - 1.35f, 2.6f, 2.7f, kLight, 0.5f);
        text(xr, 38.0f, "R", 1.35f, E::Centre, kBlack);
    }
    const float lx = 72.0f, ly = 5.5f, lw = 64.0f, lh = 32.0f;
    {
        // a negative LCD: lit dots on deep green glass [the photographs; the glass sampled between the dots of
        // the owner's close-up of the display]
        E p;
        p.kind = E::Pixels;
        p.x = lx, p.y = ly, p.w = lw, p.h = lh;
        p.colour = 0xffc4e23c, p.style = int(0xff1d3720);
        p.size = 0.92f;   // a graphic LCD's finer grid: its dots nearly touch
        add(p);
        static const char* col[4] = {"A", "B", "C", "D"};   // the four columns EDIT A-D turn, ruled off: | A | B | C | D |
        for (int c = 0; c < 4; c++) text(lx + lw / 8 + float(c) * lw / 4, 39.8f, col[c], 1.3f, E::Centre, kLight);
        for (int c = 0; c <= 4; c++) plate(lx + float(c) * lw / 4 - 0.15f, 39.8f - 1.1f, 0.3f, 2.2f, kLight, 0.1f);
    }
    {
        const float tx = 160.0f, bx = 166.0f;
        auto status = [&](float y, int id, const char* s) {
            text(tx, y, s, 1.4f, E::Right, kLight);
            bar(bx, y, id, kAmber, 4.6f, 1.5f);
        };
        auto rule = [&](float y) { plate(142.0f, y - 0.12f, 27.0f, 0.24f, 0xff8a8a86, 0.0f); };
        status(9.0f, LedLimiter, "LIMITER");
        rule(12.6f);
        status(16.2f, Led96, "96 kHz");
        status(20.2f, Led48, "48 kHz");
        status(24.2f, Led441, "44.1 kHz");
        status(28.2f, LedExternal, "EXTERNAL");
        rule(31.8f);
        status(35.4f, LedMidi, "MIDI IN");
    }

    // EDIT A-D, each in its own section: smooth dark charcoal cylinders, no pointer [the photographs; 14.4 mm across,
    // their centres 22 mm down, in the product photograph]
    const uint32_t kKnob = 0xff333333;
    for (float x : {180.0f, 206.0f, 232.0f, 258.0f, 284.0f}) divider(x);
    static const char* letter[4] = {"A", "B", "C", "D"};
    static const char* edit[4] = {"EDIT A", "EDIT B", "EDIT C", "EDIT D"};
    for (int c = 0; c < 4; c++) {
        const float cx = 194.0f + 26.0f * float(c);
        plate(cx - 10.0f, 3.3f, 4.4f, 3.6f, 0xff141414);
        text(cx - 7.8f, 5.1f, letter[c], 2.0f, E::Centre, kLight);
        text(cx - 0.5f, 5.1f, "EDIT", 1.4f, E::Left);
        E e;
        e.kind = E::Encoder;
        e.x = cx - 7.9f, e.y = 22.0f - 7.9f, e.w = e.h = 15.8f, e.id = kEncoderIds + 10 * (4 - c);
        e.style = E::EncoderPush | E::EncoderSmooth, e.colour = kKnob, e.text = edit[c];
        add(e);
    }
    // TURN -(o)- PUSH under the end of the middle divider: a knob drawn as a ring round a dot, a dash each side
    {
        const float sx = 228.9f, sy = 39.0f, ro = 1.4f, ri = 1.15f, dot = 0.6f, dash = 0.11f;
        char d[512];
        std::snprintf(d, sizeof d,
                      "M%.2f %.2f A%.2f %.2f 0 1 1 %.2f %.2f A%.2f %.2f 0 1 1 %.2f %.2f Z "
                      "M%.2f %.2f A%.2f %.2f 0 1 0 %.2f %.2f A%.2f %.2f 0 1 0 %.2f %.2f Z "
                      "M%.2f %.2f A%.2f %.2f 0 1 1 %.2f %.2f A%.2f %.2f 0 1 1 %.2f %.2f Z "
                      "M%.2f %.2f H%.2f V%.2f H%.2f Z M%.2f %.2f H%.2f V%.2f H%.2f Z",
                      double(sx - ro), double(sy), double(ro), double(ro), double(sx + ro), double(sy), double(ro), double(ro), double(sx - ro), double(sy),
                      double(sx - ri), double(sy), double(ri), double(ri), double(sx + ri), double(sy), double(ri), double(ri), double(sx - ri), double(sy),
                      double(sx - dot), double(sy), double(dot), double(dot), double(sx + dot), double(sy), double(dot), double(dot), double(sx - dot), double(sy),
                      double(sx - ro - 1.1f), double(sy - dash), double(sx - ro + 0.1f), double(sy + dash), double(sx - ro - 1.1f),
                      double(sx + ro - 0.1f), double(sy - dash), double(sx + ro + 1.1f), double(sy + dash), double(sx + ro - 0.1f));
        art(sx - ro - 1.1f, sy - ro, 2 * (ro + 1.1f), 2 * ro, d, 0);
        text(sx - ro - 1.9f, sy, "TURN", 1.35f, E::Right);
        text(sx + ro + 1.7f, sy, "PUSH", 1.35f, E::Left);
    }

    // the keys: three rows of four, the caps nearly touching, each row set 2.45 mm further left than the one above
    // (the caps lean with the dividers); legends over them, a clear LED in each cap's upper left corner [the
    // product photograph: 17.4 x 7.3 mm caps on an 18.4 mm pitch, rows 13.65 mm apart]
    {
        const float x0 = 303.3f, dx = 18.4f, shear = -2.45f, y0 = 8.1f, dy = 13.65f, w = 17.4f, h = 7.3f, above = 5.45f, lean = 0.95f;
        auto key = [&](int col, int row, int id, const char* legend, int led_id, const char* hot) {
            const float cx = x0 + float(col) * dx + float(row) * shear, cy = y0 + float(row) * dy;
            E e;
            e.kind = E::Key;
            e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.style = E::DarkSquare, e.hotkey = hot;
            add(e);
            if (led_id >= 0) bar(cx - 4.5f, cy - 1.65f, led_id, kAmber, 3.8f, 1.5f);
            if (legend[0]) text(cx + lean, cy - above, legend, 1.4f);
        };
        key(0, 0, KeyEngineA, "ENGINE A", LedEngineA, "a");
        key(1, 0, KeyEdit, "EDIT", LedEdit, "e");
        key(2, 0, KeyPageBack, "", -1, "[");
        key(3, 0, KeyPageFwd, "", -1, "]");
        {   // PAGE between the two keys' legends, a flat arrowhead over each [the product photograph]
            const float pc = x0 + 2.5f * dx + lean, py = y0 - above, aw = 1.5f, ah = 0.55f;
            text(pc, py, "PAGE", 1.4f);
            char d[160];
            std::snprintf(d, sizeof d, "M%.2f %.2f L%.2f %.2f L%.2f %.2f Z M%.2f %.2f L%.2f %.2f L%.2f %.2f Z",
                          double(pc - 9.3f - aw), double(py), double(pc - 9.3f + aw), double(py - ah), double(pc - 9.3f + aw), double(py + ah),
                          double(pc + 8.9f + aw), double(py), double(pc + 8.9f - aw), double(py - ah), double(pc + 8.9f - aw), double(py + ah));
            art(pc - 9.3f - aw, py - ah, 18.2f + 2 * aw, 2 * ah, d, 0);
        }
        key(0, 1, KeyEngineB, "ENGINE B", LedEngineB, "b");
        key(1, 1, KeyGraph, "GRAPH", LedGraph, "g");
        key(2, 1, KeyCompare, "COMPARE", LedCompare, "m");
        key(3, 1, KeyBypass, "BYPASS", LedBypass, "y");
        key(0, 2, KeyCombi, "COMBI.", LedCombi, "c");
        key(1, 2, KeyStore, "STORE", LedStore, "s");
        key(2, 2, KeySetup, "SETUP", LedSetup, "u");
        key(3, 2, KeyOk, "OK/TAP", LedOk, "\r");
    }

    // the PRESET wheel (no legend on the unit): the same smooth cylinder, its flat top 27 mm across on a wider
    // foot (34 mm) [the photographs]; drawn as one cylinder 30 mm across
    divider(373.0f);
    {
        E e;
        e.kind = E::Encoder;
        e.x = 400.0f - 16.5f, e.y = 22.5f - 16.5f, e.w = e.h = 33.0f, e.id = kEncoderIds, e.style = E::EncoderSmooth, e.colour = kKnob, e.text = "PRESET";
        add(e);
    }

    // POWER: a rocker in its bezel (drawn only), the power symbol over it, printed lighter than the legends [the
    // owner's photograph of the right half]
    divider(427.0f);
    plate(433.0f, 8.5f, 17.0f, 25.0f, 0xff101010, 1.0f);
    plate(435.5f, 11.0f, 12.0f, 20.0f, 0xff242424, 0.8f);
    plate(435.5f, 11.0f, 12.0f, 9.5f, 0xff2e2e2e, 0.8f);
    {
        const float px = 441.5f, py = 4.5f, ro = 1.7f, ri = 1.42f, gap = 0.62f, sw = 0.14f;   // gap: the opening's half-angle
        const float sg = std::sin(gap), cg = std::cos(gap);
        char d[320];
        std::snprintf(d, sizeof d, "M%.3f %.3f A%.2f %.2f 0 1 1 %.3f %.3f L%.3f %.3f A%.2f %.2f 0 1 0 %.3f %.3f Z M%.3f %.3f H%.3f V%.3f H%.3f Z",
                      double(px + ro * sg), double(py - ro * cg), double(ro), double(ro), double(px - ro * sg), double(py - ro * cg),
                      double(px - ri * sg), double(py - ri * cg), double(ri), double(ri), double(px + ri * sg), double(py - ri * cg),
                      double(px - sw), double(py - ro - 0.25f), double(px + sw), double(py - 0.1f), double(px - sw));
        art(px - ro, py - ro - 0.25f, 2 * ro, 2 * ro + 0.25f, d, 0xff8a8a86);
    }
    text(441.5f, 38.6f, "POWER", 1.4f);
    return L;
}

}  // namespace vverbplug
