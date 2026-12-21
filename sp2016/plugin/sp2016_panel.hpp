// The SP2016 front panel for the kit's hardware mode (kit::PanelLayout), measured from a straight-on
// reference photo (the SP2016 project's photos/sp2016_front_straight_lit-display, about 5.26 photo px
// per mm, with the lit-display photos for the meter and status legends; local reference only:
// nothing of them is shipped, this is a vector drawing at their positions). 19" 2U, millimetres.
// No maker's name or logo is drawn.
//
// The unit's processor is not emulated: the program ROMs' DSP code is, and the control keys, the
// ADJUST/SELECT slider and the display are driven by the plugin as the owner's manual describes them
// (sp2016_machine.cpp). The faders are host parameters; the slider is a panel input.
//
// Ids:
//   keys     1 SOFT KEY, 2 DEFINE, 3 EXECUTE, 4 COMMAND, 5 PROGRAM, 6 PARAMETER, 7 MONITOR (the plugin's
//            own: the meters); power drawn only (-1)
//   LEDs     0-9 meter channel 1 (bottom, -48 dB, to LIMIT), 10-19 channel 2, 20 STEREO, 21 MONO,
//            22 16 KHZ, 23 8 KHZ (the four lit legends), 24 COMMAND, 25 PROGRAM, 26 PARAMETER, 27 the SOFT
//            KEY triangle and 28 the DEFINE triangle (at the ends of the display), 29 slider - and 30 slider +
//            (lit legends above the slider's ends), 31 OVERFLOW (behind the panel above the meter: the
//            manual's "where you can't see it until it flashes"; its exact place is a guess)
//   alpha    the display: 16 characters, a '.' after one lights its decimal point
//   inputs   1 ADJUST/SELECT (0-1, centre 0.5)
#pragma once
#include "../../shared/core/panel.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace sp2016plug {

enum SpKey { KeySoft = 1, KeyDefine = 2, KeyExecute = 3, KeyCommand = 4, KeyProgram = 5, KeyParameter = 6, KeyMonitor = 7 };
enum SpLed {
    LedMeter1 = 0, LedMeter2 = 10, NumMeterLeds = 10, LedStereo = 20, LedMono = 21, Led16k = 22, Led8k = 23,
    LedCommand = 24, LedProgram = 25, LedParameter = 26, LedSoftTri = 27, LedDefineTri = 28, LedMinus = 29, LedPlus = 30,
    LedOverflow = 31, NumSpLeds = 32
};
enum SpInput { InputAdjust = 1 };
constexpr int kDisplayChars = 16;
constexpr int kDisplayRoom = 32;   // the display string: 16 characters, each with its '.' (alpha style 1)
// the meter's segments, bottom to top, in dB under the converters' full scale (the top one is LIMIT)
constexpr float kMeterDb[NumMeterLeds] = {-48, -36, -24, -18, -12, -9, -6, -3, -1, 0};
constexpr double kMonitorSeconds = 10.0;   // MONITOR shows the outputs this long (manual 2/7)

inline kit::PanelLayout sp2016_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff0e0e0e;
    L.ink = 0xffe6e6e0;
    L.legend_face = kit::Grotesque, L.legend_weight = 700;   // Helvetica: the section heads bold, SIGNAL PROCESSOR regular
    L.leds = NumSpLeds;
    L.alpha = kDisplayRoom;
    // colours sampled from the photos: the keys' warm grey (the two dealer photos' average), EXECUTE's red, the
    // faders' light grey caps (the owner's lit photo), the ADJUST/SELECT cap's near black
    constexpr uint32_t kKeyCap = 0xffa3a199, kExecuteCap = 0xffe2261e, kFaderCap = 0xff8e8c8a, kSliderCap = 0xff2a2a2a;
    L.inputs = {{InputAdjust, "Adjust/select", 0.0f, 1.0f, 0.5f}};
    L.notes = "The control keys, slider and display follow the owner's manual; the unit's own control processor is not "
              "emulated. The status legends light behind the panel, as on the unit. MONITOR shows the outputs on the "
              "meters for 10 seconds (a second press goes back sooner). OVERFLOW, hidden above the meter until it "
              "lights, comes on when an input after its fader passes full scale, where the processor clips. Power is "
              "drawn only.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.3f, int just = E::Centre, int font = 0) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.font = font;
        add(e);
    };
    auto frame = [&](float x0, float y0, float x1, float y1, const char* caption) {
        E e;
        e.kind = E::Frame, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = caption, e.size = 2.4f;
        add(e);
    };
    auto bar = [](float x0, float x1, float y) {   // a printed line's path, 0.34 mm thick
        return "M" + std::to_string(x0) + " " + std::to_string(y - 0.17f) + "H" + std::to_string(x1) + "V" + std::to_string(y + 0.17f) +
               "H" + std::to_string(x0) + "Z";
    };
    auto rule = [&](float x0, float x1, float y) {   // a printed line (a caption's dashes)
        E e;
        e.kind = E::Path, e.x = x0, e.y = y - 0.17f, e.w = x1 - x0, e.h = 0.34f, e.text = bar(x0, x1, y);
        add(e);
    };
    // printed ticks: the same spans (x from, x to) on each row
    auto ticks = [&](const std::vector<std::pair<float, float>>& spans, const std::vector<float>& rows) {
        E t;
        t.kind = E::Path;
        float x0 = 1e9f, x1 = -1e9f;
        for (float y : rows)
            for (auto [a, b] : spans) t.text += bar(a, b, y), x0 = std::min(x0, a), x1 = std::max(x1, b);
        t.x = x0, t.y = rows.front() - 0.17f, t.w = x1 - x0, t.h = rows.back() - rows.front() + 0.34f;
        add(t);
    };
    auto slot = [&](float cx, float cy) {   // a rack-ear slot: a square cut-out, its corners a little round
        E e;
        e.kind = E::Hole, e.style = 0, e.size = 0.5f, e.x = cx - 6.5f, e.y = cy - 3.3f, e.w = 13.0f, e.h = 6.6f;
        add(e);
    };
    auto screw = [&](float cx, float cy) {   // a Phillips pan head, dull bronze-grey in the photos
        E e;
        e.kind = E::Hole, e.style = 2, e.colour = 0xff6c5e56, e.x = cx - 4.0f, e.y = cy - 4.0f, e.w = e.h = 8.0f;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t colour = 0xffff2a1a, float d = 1.6f) {
        E e;
        e.kind = E::Led, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = id, e.colour = colour;
        add(e);
    };
    auto ledBar = [&](float cx, float cy, float w, float h, int id) {   // a rectangular red LED
        E e;
        e.kind = E::Led, e.style = E::LedBar, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = 0xffff2a1a;
        add(e);
    };
    // a legend lit from behind the panel, unseen when dark: centred at (cx, cy), cap height `size`
    auto litLegend = [&](float cx, float cy, const char* s, float size, int id, uint32_t colour) {
        E e;
        e.kind = E::Led, e.style = E::LedLegend, e.text = s, e.size = size, e.id = id, e.colour = colour;
        e.x = cx - 6.0f, e.y = cy - size, e.w = 12.0f, e.h = 2 * size;
        add(e);
    };
    // a key: the cap's flat top light over its darker sloping front, warm grey (EXECUTE red), as in the photos
    auto key = [&](float x0, float y0, float x1, float y1, int id, uint32_t cap, const char* hotkey) {
        E e;
        e.kind = E::Key, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.id = id, e.style = E::SlopedFront, e.colour2 = cap;
        e.hotkey = hotkey;
        add(e);
    };
    // a fader: its slot centre, the cap's travel (top and bottom of the cap), its width; a grey wedge cap
    auto fader = [&](float cx, float y0, float y1, float w, const char* param) {
        E f;
        f.kind = E::Fader, f.x = cx - w / 2, f.y = y0, f.w = w, f.h = y1 - y0, f.param = param, f.style = 1, f.colour = kFaderCap;
        f.size = 11.0f;   // the caps' length (the photos: 11-12 mm)
        add(f);
    };
    // the faders' printed scales (the straight photo): ten ticks 5.14 mm apart from 25.2 mm down, clear of the MAX and
    // OFF legends at the slots' ends; each tick from 1.25 to 6.5 mm out from its slot, and between the two faders of an
    // output pair one line from slot to slot
    std::vector<float> faderRows;
    for (int i = 0; i < 10; i++) faderRows.push_back(25.2f + 5.14f * float(i));
    auto tickSpans = [](float a, float b) {   // a pair (b = 0: a single fader)
        if (b == 0) return std::vector<std::pair<float, float>>{{a - 6.5f, a - 1.25f}, {a + 1.25f, a + 6.5f}};
        return std::vector<std::pair<float, float>>{{a - 6.5f, a - 1.25f}, {a + 1.25f, b - 1.25f}, {b + 1.25f, b + 6.5f}};
    };

    slot(9.0f, 6.35f), slot(9.0f, 82.55f), slot(474.0f, 6.35f), slot(474.0f, 82.55f);
    screw(25.7f, 17.3f), screw(25.7f, 69.6f), screw(457.4f, 18.1f), screw(457.8f, 70.6f);

    // INPUT LEVEL: two faders and the meter between them
    frame(37.6f, 11.5f, 121.3f, 82.1f, "INPUT LEVEL");
    ticks(tickSpans(47.1f, 0), faderRows), ticks(tickSpans(111.4f, 0), faderRows);
    fader(47.1f, 17.5f, 77.5f, 11.0f, "input1");
    fader(111.4f, 17.5f, 77.5f, 11.0f, "input2");
    text(54.6f, 20.2f, "MAX", 1.7f), text(103.2f, 20.4f, "MAX", 1.7f);
    text(54.6f, 74.6f, "OFF", 1.7f), text(103.2f, 74.6f, "OFF", 1.7f);
    text(47.1f, 82.1f, "1", 2.0f), text(111.4f, 82.1f, "2", 2.0f);
    {   // the meter (the straight photo): two red strips, one per channel (66.95-71.95 and 87.75-92.75 mm), each a
        // column of ten bar LEDs, one on each row of the scale printed on the face between them: LIMIT, 0, 6, 12, 24,
        // 48 on every other row from the top, a long tick each side of a number, short ones on the rows between
        constexpr float mx = 79.85f, row0 = 36.06f, pitch = 2.571f;   // the scale's middle, its top row (LIMIT)
        for (float x0 : {66.95f, 87.75f}) {
            E w;
            w.kind = E::Window, w.x = x0, w.y = row0 - 1.45f, w.w = 5.0f, w.h = 9 * pitch + 2.75f, w.colour = 0xff200606;
            add(w);
        }
        std::vector<float> longRows, shortRows;
        for (int j = 0; j < 10; j++) (j % 2 ? longRows : shortRows).push_back(row0 + pitch * float(j));
        ticks({{mx - 7.9f, mx - 2.15f}, {mx + 2.15f, mx + 7.9f}}, longRows);
        ticks({{mx - 7.9f, mx - 4.0f}, {mx + 4.0f, mx + 7.9f}}, shortRows);
        const char* marks[] = {"LIMIT", "0", "6", "12", "24", "48"};
        for (int i = 0; i < 6; i++) text(mx, row0 + pitch * float(i == 0 ? 0 : 2 * i - 1), marks[i], 1.9f);
        for (int j = 0; j < NumMeterLeds; j++) {   // top to bottom: LIMIT down to -48
            const float y = row0 + pitch * float(j);
            ledBar(69.45f, y, 4.5f, 2.3f, LedMeter1 + NumMeterLeds - 1 - j);
            ledBar(90.25f, y, 4.5f, 2.3f, LedMeter2 + NumMeterLeds - 1 - j);
        }
    }
    {   // OVERFLOW: a lamp behind the panel, centred over the meter
        E e;
        e.kind = E::Led, e.style = E::LedHidden, e.id = LedOverflow, e.colour = 0xffff2a1a;
        e.x = 79.85f - 1.0f, e.y = 31.4f - 1.0f, e.w = e.h = 2.0f;
        add(e);
    }
    text(79.8f, 74.2f, "MONITOR", 2.3f);
    led(90.2f, 72.5f, -1, 0xffb83058, 3.6f);   // the small round button's purple-red cap (the manual gives it no lamp)
    {
        E e;
        e.kind = E::Key, e.style = E::Printed, e.id = KeyMonitor, e.hotkey = "m";
        e.x = 90.2f - 2.3f, e.y = 72.5f - 2.3f, e.w = e.h = 4.6f;
        add(e);
    }

    // OUTPUT: level and mix, channels 1 and 2
    frame(126.0f, 12.3f, 192.9f, 82.5f, "OUTPUT");
    text(143.9f, 17.4f, "LEVEL", 2.2f), text(174.5f, 17.4f, "MIX", 2.2f);
    rule(130.0f, 138.0f, 17.4f), rule(150.0f, 158.0f, 17.4f), rule(162.5f, 169.5f, 17.4f), rule(179.5f, 188.5f, 17.4f);
    text(143.9f, 21.2f, "MAX", 1.6f), text(174.5f, 21.2f, "EFFECT", 1.6f);
    text(143.9f, 75.0f, "OFF", 1.6f), text(174.5f, 75.0f, "DRY", 1.6f);
    ticks(tickSpans(135.4f, 151.9f), faderRows), ticks(tickSpans(167.1f, 182.3f), faderRows);
    fader(135.4f, 22.5f, 77.5f, 10.0f, "output1");
    fader(151.9f, 22.5f, 77.5f, 10.0f, "output2");
    fader(167.1f, 22.5f, 77.5f, 10.0f, "mix1");
    fader(182.3f, 22.5f, 77.5f, 10.0f, "mix2");
    text(135.4f, 82.5f, "1", 1.9f), text(151.9f, 82.5f, "2", 1.9f), text(167.1f, 82.5f, "1", 1.9f), text(182.3f, 82.5f, "2", 1.9f);

    // STATUS: legends lit amber from behind the panel, unseen when off (the lit photos: MONO and STEREO centred one
    // above the other, 16 KHZ right of the middle under BANDWIDTH; no photo shows 8 KHZ lit: drawn level with it, left)
    frame(197.5f, 12.9f, 241.8f, 82.5f, "STATUS");
    text(219.6f, 17.6f, "INPUT MODE", 2.2f);
    litLegend(219.65f, 23.9f, "MONO", 1.75f, LedMono, 0xffffb020), litLegend(219.65f, 31.5f, "STEREO", 1.75f, LedStereo, 0xffffb020);
    text(219.6f, 39.8f, "BANDWIDTH", 2.2f);
    litLegend(210.7f, 47.1f, "8 KHZ", 1.75f, Led8k, 0xffffb020), litLegend(228.6f, 47.1f, "16 KHZ", 1.75f, Led16k, 0xffffb020);

    // PROCESSOR CONTROL
    frame(246.6f, 13.3f, 427.4f, 82.5f, "PROCESSOR CONTROL");
    text(261.6f, 17.9f, "SOFT KEY", 2.2f), text(411.8f, 17.9f, "DEFINE", 2.2f);
    key(252.9f, 22.7f, 270.3f, 40.2f, KeySoft, kKeyCap, "s");
    key(403.0f, 23.1f, 420.5f, 40.2f, KeyDefine, kKeyCap, "d");
    {   // the display: dead-front, its characters lighting behind the face with no window edge showing
        E a;
        a.kind = E::Alpha, a.x = 285.2f, a.y = 30.3f, a.w = 101.6f, a.h = 5.0f, a.id = 0, a.count = kDisplayChars, a.style = 1;
        add(a);
    }
    for (auto [cx, id] : {std::pair{278.6f, int(LedSoftTri)}, std::pair{395.2f, int(LedDefineTri)}}) {
        // the triangles at the ends of the character row, both pointing left (every photo)
        E t;
        t.kind = E::Led, t.style = E::LedTriangle, t.size = 270.0f, t.id = id, t.colour = 0xffff2a1a;
        t.x = cx - 2.7f, t.y = 32.9f - 3.1f, t.w = 5.4f, t.h = 6.2f;
        add(t);
    }
    text(315.0f, 43.4f, "CONTROL MODE", 2.1f);
    rule(286.0f, 300.5f, 43.4f), rule(329.5f, 345.0f, 43.4f);
    text(261.8f, 49.0f, "EXECUTE", 2.2f);
    text(292.0f, 49.0f, "COMMAND", 2.2f), text(314.8f, 49.0f, "PROGRAM", 2.2f), text(337.6f, 49.0f, "PARAMETER", 2.2f);
    key(252.9f, 61.0f, 270.3f, 78.7f, KeyExecute, kExecuteCap, "\r");
    key(283.3f, 61.5f, 300.8f, 78.7f, KeyCommand, kKeyCap, "c");
    key(306.1f, 61.5f, 323.6f, 78.7f, KeyProgram, kKeyCap, "p");
    key(328.9f, 61.5f, 346.4f, 78.7f, KeyParameter, kKeyCap, "a");
    ledBar(292.05f, 57.7f, 4.2f, 1.5f, LedCommand), ledBar(314.85f, 57.7f, 4.2f, 1.5f, LedProgram);
    ledBar(337.65f, 57.7f, 4.2f, 1.5f, LedParameter);
    text(390.3f, 49.2f, "ADJUST/SELECT", 2.2f);
    rule(360.0f, 377.0f, 49.2f), rule(403.5f, 420.5f, 49.2f);
    // the rate lamps: a "-" and a "+" lit from behind above the slider's ends (the official photo shows them faintly
    // orange; unseen when off in the owner's)
    litLegend(364.8f, 57.8f, "\xe2\x88\x92", 4.6f, LedMinus, 0xffff6020), litLegend(415.9f, 57.8f, "+", 4.6f, LedPlus, 0xffff6020);
    {
        // the slider's printed scale (the official straight photo): seven ticks under the slot on the left and eight
        // over it on the right, closer together and shorter toward the middle
        const float lx[] = {361.4f, 366.5f, 370.5f, 374.1f, 377.0f, 379.6f, 381.9f};
        const float rx[] = {397.9f, 400.6f, 403.1f, 405.5f, 408.0f, 410.9f, 414.3f, 419.4f};
        std::string d;
        auto tick = [&](float x, float y0, float y1) {
            d += "M" + std::to_string(x - 0.28f) + " " + std::to_string(y0) + "H" + std::to_string(x + 0.28f) + "V" +
                 std::to_string(y1) + "H" + std::to_string(x - 0.28f) + "Z";
        };
        for (int i = 0; i < 7; i++) tick(lx[i], 72.2f, 72.2f + 6.4f - 3.8f * float(i) / 6.0f);
        for (int i = 0; i < 8; i++) tick(rx[i], 68.8f - 2.6f - 4.0f * float(i) / 7.0f, 68.8f);
        E t;
        t.kind = E::Path, t.x = 361.0f, t.y = 62.0f, t.w = 59.0f, t.h = 17.0f, t.text = d;
        add(t);
        for (float sx : {359.5f, 421.3f}) {   // the slot's two silver Phillips screws
            E s;
            s.kind = E::Hole, s.style = 2, s.colour = 0xffb8b8b4, s.x = sx - 2.5f, s.y = 68.0f, s.w = s.h = 5.0f;
            add(s);
        }
        E f;   // the cap rides between the screws
        f.kind = E::Fader, f.x = 362.4f, f.y = 64.6f, f.w = 56.0f, f.h = 12.0f, f.id = InputAdjust, f.style = 1, f.colour = kSliderCap;
        f.size = 11.6f;
        add(f);
    }

    // the badge (no maker's name) and power
    text(436.0f, 39.0f, "SIGNAL", 4.0f, E::Left, kit::lettering(kit::Grotesque, 400));
    text(436.0f, 45.0f, "PROCESSOR", 4.0f, E::Left, kit::lettering(kit::Grotesque, 400));
    text(436.0f, 51.6f, "MODEL SP 2016", 2.7f, E::Left, kit::lettering(kit::Grotesque, 400));
    text(436.0f, 57.0f, "POWER", 2.2f, E::Left, kit::lettering(kit::Grotesque, 400));
    {   // a black rocker in a raised bezel (the straight photo: 14.8 x 21.2 mm, the rocker 9.9 x 14.7 in its middle)
        E b;
        b.kind = E::Frame, b.style = 3, b.colour = 0xff1c1c1c, b.size = 0.8f, b.x = 436.5f, b.y = 59.8f, b.w = 14.8f, b.h = 21.2f;
        add(b);
        E p;
        p.kind = E::Key, p.x = 439.0f, p.y = 63.05f, p.w = 9.9f, p.h = 14.7f, p.id = -1, p.style = E::DarkSquare;
        add(p);
    }
    return L;
}

}  // namespace sp2016plug
