// The TC 2290's front panel for the kit's hardware mode (kit::PanelLayout). Positions are the front
// panel drawing's (schematics p38, "860405 jpb"): the key/LED/display layout with every key and LED
// numbered as the firmware's matrix numbers them, measured on the scan at 0.1947 mm a pixel (its
// outline is 461 x 89 mm, the panel between the rack ears). Legends and section names are the owner's
// manual's front-panel figures (chapter 5). No photographs were used, so what the drawing leaves out is
// placed from the manual's figures: the INPUT GAIN knob (fig. 3.2: under DELAY ON, the strip's width)
// and the legends' exact places. On the drawing the select, waveform and ERR / S.NO / S.VAL LEDs sit
// behind the display windows with their legends; the kit draws a window as glass over the printing,
// so here each window covers its digits only and those LEDs and legends are on the face beside it. LED colours: the manual names the PPM's +3 dB LED red, the access LEDs
// ("green LED flashing") green and OSC./THRESHOLD yellow; the others are drawn red (assumed). The
// maker's name and logo are not drawn. 19" 2U, millimetres.
//
// Ids:
//   keys     100 + the drawing's key number (row * 10 + column of the key matrix); 142 = LEARN
//   LEDs     the drawing's LED number (phase * 10 + bit of the LED scan), 0-67
//   digits   0-5 = d00-d05 (FEEDBACK, OUTPUT, MODULATION: the low nibbles of scan phases 0-5),
//            6-11 = d10-d15 (DELAY, PRESET: the high nibbles)
//   input    the INPUT GAIN knob is the "input" parameter
#pragma once
#include "../../shared/core/panel.hpp"
#include <string>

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
    L.legend_weight = 500;
    L.leds = kPanelLeds;
    L.digits = kPanelDigits;
    // the drawing's pixels to panel millimetres: its left half (the "fp_l" crop) and right half
    // ("fp_r", 1265 px further right), its top edge at y 105
    auto X = [](float px) { return 11.0f + (px - 135.0f) * 0.1947f; };
    auto XR = [&](float px) { return X(px + 1265.0f); };
    auto Y = [](float px) { return (px - 105.0f) * 0.1947f; };
    const uint32_t red = 0xffff2a1a, green = 0xff38e050, yellow = 0xffffc020;

    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 1.9f, int just = E::Centre) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto window = [&](float x0, float y0, float x1, float y1) {
        E e;
        e.kind = E::Window;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
        add(e);
    };
    auto frame = [&](float x0, float y0, float x1, float y1) {
        E e;
        e.kind = E::Frame;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t col, float d = 2.3f) {   // the drawing's circles
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.id = id, e.colour = col;
        add(e);
    };
    auto bar = [&](float cx, float cy, int id, uint32_t col, float w = 4.6f, float h = 2.4f) {   // its rectangles
        E e;
        e.kind = E::Led;
        e.style = E::LedBar;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = col;
        add(e);
    };
    auto key = [&](float cx, float cy, int id, const char* legend = "", const char* hot = "", float s = 11.2f) {
        E e;
        e.kind = E::Key;
        e.x = cx - s / 2, e.y = cy - s / 2, e.w = e.h = s, e.id = id, e.text = legend, e.style = E::DarkSquare,
        e.colour = 0xfff2f2ec, e.hotkey = hot;
        add(e);
    };
    auto digit = [&](float cx, float cy, int id) {
        E d;
        d.kind = E::Digit;
        d.w = 7.2f, d.h = 11.6f, d.x = cx - d.w / 2, d.y = cy - d.h / 2, d.id = id, d.colour = red;
        add(d);
    };
    auto hole = [&](float cx, float cy) {
        E e;
        e.kind = E::Hole;
        e.x = cx - 5.0f, e.y = cy - 3.2f, e.w = 10.0f, e.h = 6.4f, e.style = 0;
        add(e);
    };
    const char* up = "\xCE\x9B";   // the up keys' chevron (fig. 5.2 and on): a capital lambda
    const char* down = "V";

    // rack-ear slots (no handles)
    hole(5.5f, 6.35f), hole(477.5f, 6.35f), hole(5.5f, 82.55f), hole(477.5f, 82.55f);
    // the model strip along the top (fig. 5.0)
    text(44.0f, 5.2f, "2290  dynamic digital delay + effects control processor", 2.2f, E::Left);

    // INPUT (5.1): the PPM column, DELAY ON, the INPUT GAIN knob
    frame(45.0f, 9.5f, 76.5f, 84.0f);
    text(60.7f, 13.6f, "INPUT", 2.0f);
    const float ppm_y[5] = {Y(232), Y(265), Y(295), Y(322), Y(350)};
    const int ppm_id[5] = {51, 41, 31, 21, 11};
    const char* ppm_lab[5] = {"+3", "0", "-3", "-10", "-20"};
    for (int i = 0; i < 5; i++) {
        bar(X(358), ppm_y[i], ppm_id[i], i == 0 ? red : green, 2.4f, 4.4f);
        text(X(358) - 2.4f, ppm_y[i], ppm_lab[i], 1.7f, E::Right);
    }
    bar(X(437), Y(232), 24, red);
    text(X(437), Y(232) + 3.0f, "DELAY ON", 1.6f);
    key(X(435), Y(296) + 1.0f, 101, "", "");
    text(60.7f, 53.0f, "INPUT GAIN", 1.7f);
    {
        E p;
        p.kind = E::Pot;
        const float d = 19.0f;
        p.x = 60.7f - d / 2, p.y = 69.5f - d / 2, p.w = p.h = d, p.param = "input", p.style = E::Dial300;
        add(p);
    }

    // FEEDBACK (5.2)
    frame(X(478), 9.5f, X(680), 84.0f);
    text((X(478) + X(680)) / 2, 13.6f, "FEEDBACK", 2.0f);
    window(X(485), Y(198), X(594), Y(318));
    digit(X(515), Y(262), 0), digit(X(565), Y(262), 1);
    led(X(510) + 3.2f, Y(308), 5, red, 1.1f);   // d00's decimal point
    const char* fbsel[3] = {"LEVEL", "HIGH", "LOW"};
    const int fbled[3] = {20, 10, 0};
    for (int i = 0; i < 3; i++) {
        led(X(645), Y(245 + 29 * i), fbled[i], red);
        text(X(645) - 2.0f, Y(245 + 29 * i), fbsel[i], 1.5f, E::Right);
    }
    bar(X(515), Y(350), 3, green);
    key(X(515), Y(413), 111, up, "");
    key(X(515), Y(480), 104, down, "");
    bar(X(585), Y(412), 1, red);
    text(X(580), Y(412) + 3.3f, "INV.", 1.5f);
    text(X(643), Y(412) + 3.3f, "SELECT", 1.5f);
    key(X(580), Y(480), 154);
    key(X(643), Y(480), 124);

    // OUTPUT VOLUMES (5.3)
    frame(X(690), 9.5f, X(906), 84.0f);
    text((X(690) + X(912)) / 2, 13.6f, "OUTPUT VOLUMES", 2.0f);
    window(X(697), Y(198), X(806), Y(318));
    digit(X(727), Y(262), 2), digit(X(777), Y(262), 3);
    const char* outsel[3] = {"DELAY", "DIRECT", "PAN"};
    const int outled[3] = {50, 40, 30};
    for (int i = 0; i < 3; i++) {
        led(X(863), Y(247 + 27 * i), outled[i], red);
        text(X(863) - 2.0f, Y(247 + 27 * i), outsel[i], 1.5f, E::Right);
    }
    bar(X(898), Y(283), 34, red, 2.0f, 9.5f);   // drawn tall beside the window; its use is not documented
    bar(X(727), Y(350), 13, green);
    key(X(727), Y(413), 114, up, "");
    key(X(727), Y(480), 134, down, "");
    bar(X(800), Y(412), 52, red);
    text(X(790), Y(412) + 3.3f, "INV.", 1.5f);
    text(X(857), Y(412) + 3.3f, "SELECT", 1.5f);
    key(X(790), Y(480), 144);
    key(X(857), Y(480), 130);

    // MODULATION (5.4)
    frame(X(912), 9.5f, X(1168), 84.0f);
    text(X(1112), 13.6f, "MODULATION", 2.0f);
    bar(X(935), Y(175), 61, yellow);
    text(X(935) + 3.4f, Y(175), "OSC./THRESHOLD", 1.5f, E::Left);
    window(X(925), Y(198), X(1028), Y(318));
    digit(X(945), Y(262), 4), digit(X(995), Y(262), 5);
    led(X(968) + 2.6f, Y(304), 45, red, 1.1f);   // d04's decimal point
    const char* waves[4] = {"SINE", "RAND", "ENV", "TRIG"};
    const int waveled[4] = {35, 25, 15, 55};
    for (int i = 0; i < 4; i++) {
        led(X(1110), Y(216 + 27.3f * i), waveled[i], red, 2.0f);
        text(X(1110) - 1.8f, Y(216 + 27.3f * i), waves[i], 1.4f, E::Right);
    }
    const char* sets[3] = {"DELAY", "PAN", "DYN"};
    const int setled[3] = {27, 17, 7};
    for (int i = 0; i < 3; i++) led(X(1145), Y(243 + 27.5f * i), setled[i], red, 2.0f);
    for (int i = 0; i < 3; i++) text(X(1145), Y(243 + 27.5f * i) - 2.3f, sets[i], 1.2f);
    bar(X(942), Y(348), 53, green);
    bar(X(1005), Y(348), 43, green);
    text(X(945), Y(348) + 3.0f, "SPEED", 1.5f);
    text(X(1008), Y(348) + 3.0f, "DEPTH", 1.5f);
    key(X(945), Y(413), 110, up, "");
    key(X(1008), Y(413), 100, up, "");
    key(X(945), Y(478), 120, down, "");
    key(X(1008), Y(478), 150, down, "");
    text(X(1070), Y(413) + 1.4f, "WAVE", 1.5f);
    text(X(1070), Y(413) + 4.0f, "FORM", 1.5f);
    text(X(1132), Y(413) + 4.0f, "SELECT", 1.5f);
    key(X(1070), Y(478), 140);
    key(X(1132), Y(478), 135);

    // PAN (5.5): MOD, DELAY-DIRECT
    frame(X(1180), 9.5f, X(1252), 84.0f);
    text(X(1216), 13.6f, "PAN", 2.0f);
    bar(X(1215), Y(226), 44, red);
    text(X(1215), Y(226) + 3.0f, "MOD", 1.5f);
    key(X(1215), Y(296), 105);
    led(X(1198), Y(384), 12, red);
    text(X(1198) + 2.0f, Y(384), "DELAY", 1.5f, E::Left);
    led(X(1198), Y(410), 2, red);
    text(X(1198) + 2.0f, Y(410), "DIRECT", 1.5f, E::Left);
    key(X(1215), Y(474), 145);

    // DYN (5.6): MOD, REVERSE
    frame(X(1264), 9.5f, XR(70), 84.0f);
    text((X(1264) + XR(70)) / 2, 13.6f, "DYN", 2.0f);
    bar(X(1298), Y(226), 4, red);
    text(X(1298), Y(226) + 3.0f, "MOD", 1.5f);
    key(X(1300), Y(296), 115);
    bar(X(1300), Y(410), 42, red);
    text(X(1300), Y(410) + 3.0f, "REVERSE", 1.5f);
    key(X(1300), Y(474), 155);

    // DELAY (5.7)
    frame(XR(88), 9.5f, XR(350), 84.0f);
    text(XR(219), 13.6f, "DELAY", 2.0f);
    bar(XR(110), Y(177), 54, red);
    text(XR(110) + 3.4f, Y(177), "TIME", 1.5f, E::Left);
    window(XR(95), Y(198), XR(290), Y(318));
    digit(XR(125), Y(262), 6), digit(XR(172), Y(262), 7), digit(XR(222), Y(262), 8), digit(XR(265), Y(262), 9);
    led(XR(188), Y(312), 14, red, 1.1f);   // the decimal points between the digits
    led(XR(240), Y(312), 23, red, 1.1f);
    const char* fn[3] = {"ERR", "S.NO", "S.VAL"};
    const int fnled[3] = {47, 57, 37};
    const float fny[3] = {Y(222), Y(255), Y(290)};
    for (int i = 0; i < 3; i++) {
        bar(XR(318), fny[i] - 1.0f, fnled[i], red, 5.2f, 2.4f);
        text(XR(318), fny[i] + 1.6f, fn[i], 1.2f);
    }
    bar(XR(120), Y(346), 33, green);
    key(XR(122), Y(410), 125, up, "UP");
    key(XR(122), Y(476), 153, down, "DOWN");
    bar(XR(190), Y(412), 32, red);
    bar(XR(238), Y(412), 22, red);
    text(XR(185), Y(412) + 3.3f, "MOD", 1.5f);
    text(XR(248), Y(412) + 3.3f, "SAMPLE", 1.5f);
    text(XR(310), Y(412) + 3.3f, "LEARN", 1.5f);
    key(XR(185), Y(476), 143);
    key(XR(248), Y(476), 152);
    key(XR(310), Y(476), 142);

    // the keyboard (fig. 3.4: "KEYBOARD")
    frame(XR(360), 9.5f, XR(560), 84.0f);
    text(XR(460), 13.6f, "KEYBOARD", 2.0f);
    const float kx[3] = {XR(398), XR(462), XR(520)}, ky[4] = {Y(238), Y(298), Y(362), Y(423)};
    const char* kl[4][3] = {{"7", "8", "9"}, {"4", "5", "6"}, {"1", "2", "3"}, {"0", ".", "ENTER"}};
    const int kid[4][3] = {{113, 112, 117}, {103, 102, 107}, {123, 122, 127}, {133, 132, 137}};
    const char* khot[4][3] = {{"7", "8", "9"}, {"4", "5", "6"}, {"1", "2", "3"}, {"0", ".", "\r"}};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++) key(kx[c], ky[r], kid[r][c], kl[r][c], khot[r][c]);
    L.elements.back().size = 1.7f;   // ENTER, smaller on its cap

    // PRESET (5.9)
    frame(XR(568), 9.5f, XR(710), 84.0f);
    text(XR(639), 13.6f, "PRESET", 2.0f);
    window(XR(575), Y(198), XR(703), Y(318));
    digit(XR(605), Y(262), 10), digit(XR(668), Y(262), 11);
    bar(XR(606), Y(346), 16, green);
    text(XR(610), Y(412) + 3.3f, "PRESET", 1.5f);
    text(XR(670), Y(412) + 3.3f, "STORE", 1.5f);
    key(XR(610), Y(476), 147);
    key(XR(670), Y(476), 157);

    // ASSIGN (5.10) over MIDI (5.11)
    frame(XR(722), 9.5f, XR(862), 46.0f);
    text(XR(792), 13.6f, "ASSIGN", 2.0f);
    bar(XR(762), Y(228), 46, red);
    bar(XR(822), Y(228), 36, red);
    text(XR(762), Y(228) + 2.9f, "KEY A", 1.5f);
    text(XR(822), Y(228) + 2.9f, "KEY B", 1.5f);
    key(XR(762), Y(296), 116);
    key(XR(822), Y(296), 106);
    frame(XR(722), 48.0f, XR(862), 84.0f);
    text(XR(792), 52.0f, "MIDI", 2.0f);
    bar(XR(762), Y(413), 62, green);
    bar(XR(822), Y(413), 6, red);
    text(XR(762), Y(413) + 3.0f, "CHANNEL", 1.5f);
    text(XR(822), Y(413) + 3.0f, "ENABLE", 1.5f);
    key(XR(762), Y(476), 156);
    key(XR(822), Y(476), 146);

    // EXT. EFFECTS (5.12)
    frame(XR(872), 9.5f, XR(945), 84.0f);
    text(XR(908), 13.6f, "EXT. EFFECTS", 1.4f);
    for (int i = 0; i < 5; i++) {
        bar(XR(888), Y(197 + 25 * i) + 1.4f, 63 + i, red, 3.6f, 2.0f);
        text(XR(888) + 3.0f, Y(197 + 25 * i) + 1.4f, "", 1.4f, E::Left);
        L.elements.back().text = std::string(1, char('1' + i));
    }
    bar(XR(908), Y(346), 26, green);
    text(XR(905), Y(412) + 3.3f, "CHANGE", 1.5f);
    key(XR(905), Y(476), 136);

    // SPEC (5.13)
    frame(XR(957), 9.5f, XR(1035), 84.0f);
    text(XR(996), 13.6f, "SPEC", 2.0f);
    bar(XR(995), Y(228), 56, red);
    key(XR(995), Y(296), 126);

    L.notes = "Keys go straight to the firmware's key scan, as on the unit (shift-click latches a key down for "
              "chords; computer keys: digits, . and Return for ENTER, arrows for the DELAY up/down keys). The "
              "INPUT GAIN knob is the plugin's Input. The PPM LEDs are the firmware's own, from the input "
              "detectors it reads. Not drawn: the rear panel (MIDI, the remote and external-effect jacks), which "
              "the emulation does not connect.";
    return L;
}

}  // namespace tc2290plug
