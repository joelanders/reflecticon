// The H3000 SE's front panel for the kit's hardware mode (kit::PanelLayout). 19" 2U, millimetres.
//
// Drawn from photographs of H3000 SEs: one straight on of a powered unit, its LCD lit, which gives every position, and
// two by daylight of unpowered units for the colours and the parts' shapes (the knob's turned rim, the keys' raised pads,
// the rocker). In the front photograph the face spans 1818 x 326 px; x = (px - 74.5) * 483 / 1818 and
// y = (py - 188.5) * 88.9 / 326 mm. X() and Y() below take that photograph's pixels, so every number here can be laid
// back on it. The frame lines, keys, slots, screws, meter segments and letters were found by scanning the photograph's
// brightness (each edge at half its contrast), to about 0.3 mm; the colours are sampled from the photographs. The two
// lines of model lettering, Helvetica Light on the unit, are traced as strokes of the measured width over each
// letter's measured extent (the kit's faces would draw them half again too heavy). The maker's name and logo are
// left off.
//
// Ids:
//   keys     the key matrix as the OS scans it, 8 * row + column bit (h3000::Key in core/engine.hpp);
//            the knob is an Encoder: one detent anticlockwise = key 64, clockwise = 65 (one OS count each)
//   LEDs     0-19: the two input bargraphs, 10 segments each, bottom to top (left 0-9, right 10-19). Analog:
//            U6/U7 LM3915 in bar mode on the pre-emphasised input after the input level (service manual sheet 5,
//            sheet 14 U4B / U11B "MIX OUT (ALSO VU)"), 3 dB a segment, the top about 2.7 dB under converter
//            full scale (core/board.hpp kBarTopDb). The OS does not drive them. Their diffusers are cream when dark
//            (both photographs); the lit colours are not in any photograph used.
//            20: the LED in the LINE key, the "BYPASS INDICATOR (IN SWITCH)" (sheet 5: +5 V, the LED, R2 220R, J1
//            pin 5 BYPASS LAMP). On the main board BYPASS LAMP is the collector of Q20, the transistor that energises
//            the bypass relay K1 (sheet 4), so the LED is lit while the relay is energised: the unit in line, as the
//            panel's "IN ● OUT ○" says.
//   pixels   the LCD, an Optrex DMC40267-YU-NEG (sheet 5): 40 x 2 characters of 5 x 8 dots (core/hd44780.hpp), the
//            OS's own glyphs included. NEG: a negative LCD, its characters lit yellow-green through dark glass, as the
//            front photograph shows.
// Drawn but not driven (artwork): the power switch, a rocker shown on.
#pragma once
#include "../../shared/core/hd44780.hpp"
#include "../../shared/core/panel.hpp"
#include "../core/engine.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace h3000plug {

constexpr int kBarLeds = 10, LedLine = 2 * kBarLeds, NumLeds = LedLine + 1;
// The glass in dot pitches over the whole window (154.9 x 17.9 mm): 40 cells of 5 x 8, a dot between cells, the lines
// 9 rows apart; the first character 7 dots in, its top 3 rows down. That is a 0.617 x 0.714 mm pitch, characters
// 3.70 mm apart and lines 6.4 mm apart, where the front photograph puts the text.
constexpr kit::hd44780::Glass kLcdGlass{40, 2, 7, 3, 9, 251, 25};

namespace detail {

struct Pt {
    float x, y;
};
// a polygon as SVG path data, wound clockwise on the panel (y down), or anticlockwise as a hole: every stroke of a
// letter wound the same way, so that where they overlap they still fill (non-zero winding)
inline std::string poly(std::vector<Pt> p, bool hole = false) {
    double a = 0;
    for (size_t i = 0; i < p.size(); i++) {
        const Pt &q = p[i], &r = p[(i + 1) % p.size()];
        a += double(q.x) * double(r.y) - double(r.x) * double(q.y);
    }
    if ((a < 0) != hole) std::reverse(p.begin(), p.end());
    std::string s;
    char b[48];
    for (size_t i = 0; i < p.size(); i++) {
        std::snprintf(b, sizeof b, "%c%.3f %.3f ", i ? 'L' : 'M', double(p[i].x), double(p[i].y));
        s += b;
    }
    return s + "Z ";
}

// monoline strokes t wide, for traced lettering
struct Strokes {
    float t;
    std::string d;
    void rect(float x0, float y0, float x1, float y1) { d += poly({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}); }
    void vbar(float x, float y0, float y1) { rect(x - t / 2, y0, x + t / 2, y1); }   // about its centreline x
    void hbar(float y, float x0, float x1) { rect(x0, y - t / 2, x1, y + t / 2); }
    // half the horizontal width of a stroke that runs `run` across in `rise` down
    float half(float run, float rise) const { return t / 2 * std::hypot(run, rise) / std::abs(rise); }
    // a slanted stroke cut level at both ends, its centreline from (x0, y0) to (x1, y1)
    void diag(float x0, float y0, float x1, float y1) {
        const float hw = half(x1 - x0, y1 - y0);
        d += poly({{x0 - hw, y0}, {x0 + hw, y0}, {x1 + hw, y1}, {x1 - hw, y1}});
    }
    // an elliptic arc on centreline radii (rx, ry) from a0 to a1 degrees (0 = right, 90 = down), its ends cut square
    void arc(float cx, float cy, float rx, float ry, float a0, float a1) {
        std::vector<Pt> p;
        const int n = std::max(4, int(std::abs(a1 - a0) / 5.0f));
        for (int k = 0; k <= 2 * n + 1; k++) {
            const int i = k <= n ? k : 2 * n + 1 - k;
            const float o = k <= n ? t / 2 : -t / 2, a = (a0 + (a1 - a0) * float(i) / float(n)) * 3.14159265f / 180.0f;
            p.push_back({cx + (rx + o) * std::cos(a), cy + (ry + o) * std::sin(a)});
        }
        d += poly(p);
    }
    void ring(float cx, float cy, float rx, float ry) {
        for (const bool hole : {false, true}) {
            std::vector<Pt> p;
            const float o = hole ? -t / 2 : t / 2;
            for (int i = 0; i < 72; i++) {
                const float a = float(i) * 3.14159265f / 36.0f;
                p.push_back({cx + (rx + o) * std::cos(a), cy + (ry + o) * std::sin(a)});
            }
            d += poly(p, hole);
        }
    }
    // a capital (or figure) of Helvetica Light, its outside edges on x0..x1 and yt..yb
    void glyph(char c, float x0, float x1, float yt, float yb) {
        const float h = t / 2, w = x1 - x0, C = yb - yt, cx = (x0 + x1) / 2, cy = (yt + yb) / 2;
        switch (c) {
        case 'M': {
            vbar(x0 + h, yt, yb), vbar(x1 - h, yt, yb);
            const float hw = half(cx - x0, C);
            diag(x0 + hw, yt, cx, yb), diag(x1 - hw, yt, cx, yb);
            break;
        }
        case 'N': {
            vbar(x0 + h, yt, yb), vbar(x1 - h, yt, yb);
            const float hw = half(w, C);
            diag(x0 + hw, yt, x1 - hw, yb);
            break;
        }
        case 'O':
        case '0': ring(cx, cy, w / 2 - h, C / 2 - h); break;
        case 'D': {
            const float xc = x0 + 0.45f * w;
            vbar(x0 + h, yt, yb), hbar(yt + h, x0, xc), hbar(yb - h, x0, xc);
            arc(xc, cy, x1 - h - xc, C / 2 - h, -90, 90);
            break;
        }
        case 'E': vbar(x0 + h, yt, yb), hbar(yt + h, x0, x1 - 0.03f * w), hbar(cy, x0, x1 - 0.08f * w), hbar(yb - h, x0, x1); break;
        case 'L': vbar(x0 + h, yt, yb), hbar(yb - h, x0, x1); break;
        case 'H': vbar(x0 + h, yt, yb), vbar(x1 - h, yt, yb), hbar(cy, x0, x1); break;
        case 'I': vbar(cx, yt, yb); break;
        case 'T': hbar(yt + h, x0, x1), vbar(cx, yt, yb); break;
        case 'Z': {
            const float r = x1 - 0.03f * w, hw = half(r - x0, C - t);
            hbar(yt + h, x0 + 0.05f * w, r), hbar(yb - h, x0, x1);
            diag(r - hw, yt + h, x0 + hw, yb - h);
            break;
        }
        case 'A': {
            const float hw = half(w / 2, C), yc = yt + 0.7f * C, f = 0.7f;
            diag(cx, yt, x0 + hw, yb), diag(cx, yt, x1 - hw, yb);
            hbar(yc, cx - (cx - x0 - hw) * f, cx + (x1 - hw - cx) * f);
            break;
        }
        case 'U': {
            const float rx = w / 2 - h, ry = 0.85f * rx, yc = yb - h - ry;
            vbar(x0 + h, yt, yc), vbar(x1 - h, yt, yc);
            arc(cx, yc, rx, ry, 0, 180);
            break;
        }
        case 'R': {
            const float yj = yt + 0.52f * C, ry = (yj - yt - h) / 2, rx = std::min(1.05f * ry, 0.45f * w),
                        xr = x1 - 0.05f * w - h - rx;
            vbar(x0 + h, yt, yb), hbar(yt + h, x0, xr), hbar(yj, x0, xr);
            arc(xr, yt + h + ry, rx, ry, -90, 90);
            const float hw = half(x1 - xr, yb - yj);
            diag(xr, yj, x1 - hw, yb);
            break;
        }
        case '3': {   // two bowls, the upper the narrower, joined by a short middle stroke
            const float yj = yt + 0.46f * C, rl = w / 2 - h, ryl = (yb - h - yj) / 2, ru = 0.86f * rl, ryu = (yj - yt - h) / 2;
            const float cxu = x1 - 0.05f * w - h - ru;
            arc(cxu, yt + h + ryu, ru, ryu, 200, 450);
            arc(cx, yj + ryl, rl, ryl, -90, 152);
            hbar(yj, x0 + 0.36f * w, std::max(cx, cxu));
            break;
        }
        case 'S': {   // two bowls meeting at the spine
            const float yj = yt + 0.48f * C, rx = w / 2 - h, ryu = (yj - yt - h) / 2, ryl = (yb - h - yj) / 2;
            arc(cx, yt + h + ryu, 0.94f * rx, ryu, 90, 333);
            arc(cx, yj + ryl, rx, ryl, -90, 152);
            break;
        }
        case 'P': {
            const float yj = yt + 0.54f * C, ry = (yj - yt - h) / 2, rx = std::min(1.1f * ry, 0.5f * w), xr = x1 - h - rx;
            vbar(x0 + h, yt, yb), hbar(yt + h, x0, xr), hbar(yj, x0, xr);
            arc(xr, yt + h + ry, rx, ry, -90, 90);
            break;
        }
        case 'F': vbar(x0 + h, yt, yb), hbar(yt + h, x0, x1), hbar(yt + 0.48f * C, x0, x1 - 0.1f * w); break;
        case 'C': arc(cx, cy, w / 2 - h, C / 2 - h, 38, 322); break;
        case 'G': {
            const float rx = w / 2 - h, ry = C / 2 - h, yg = cy + 0.08f * C;
            arc(cx, cy, rx, ry, 8, 322);
            vbar(x1 - h, yg, cy + ry * std::sin(8 * 3.14159265f / 180.0f) + h);
            hbar(yg, cx + 0.02f * w, x1);
            break;
        }
        case 'V': {
            const float hw = half(w / 2, C);
            diag(x0 + hw, yt, cx, yb), diag(x1 - hw, yt, cx, yb);
            break;
        }
        case 'W': {
            const float hw = half(w / 4, C);
            diag(x0 + hw, yt, x0 + 0.25f * w, yb), diag(cx, yt, x0 + 0.25f * w, yb);
            diag(cx, yt, x0 + 0.75f * w, yb), diag(x1 - hw, yt, x0 + 0.75f * w, yb);
            break;
        }
        case 'K': {
            vbar(x0 + h, yt, yb);
            const float ya = yt + 0.66f * C, ha = half(x1 - x0 - t, ya - yt), xl = x0 + 0.36f * w, yl = yt + 0.43f * C;
            diag(x1 - ha, yt, x0 + t, ya);
            diag(xl, yl, x1 - half(x1 - xl, yb - yl), yb);
            break;
        }
        case 'Y': {
            const float yj = yt + 0.55f * C, hw = half(w / 2, yj - yt);
            diag(x0 + hw, yt, cx, yj), diag(x1 - hw, yt, cx, yj), vbar(cx, yj, yb);
            break;
        }
        case '-': hbar(yt + 0.625f * C, x0, x1); break;
        default: break;
        }
    }
    // a word or two of Helvetica Condensed capitals, `C` high, centred on (cx, cy), drawn `width` wide over all
    // (0: its own width): the letters' widths are the face's, in cap heights, then the whole fitted to the width
    void word(const std::string& s, float cx, float cy, float C, float width = 0) {
        auto ink = [&](char c) {
            switch (c) {
            case 'I': return 0.0f;
            case 'E': return 0.48f;
            case 'F': case 'L': return 0.45f;
            case 'P': case 'S': case 'T': return 0.52f;
            case 'K': case 'R': return 0.55f;
            case 'U': return 0.56f;
            case 'C': case 'D': case 'H': case 'N': case 'V': case 'Y': return 0.58f;
            case 'A': return 0.6f;
            case 'G': return 0.62f;
            case 'O': return 0.64f;
            case 'M': return 0.74f;
            case 'W': return 0.86f;
            default: return 0.25f;   // a space, less the gaps beside it
            }
        };
        constexpr float gap = 0.17f;
        float n = 0;
        for (size_t i = 0; i < s.size(); i++) n += std::max(ink(s[i]) * C, t) + (i ? gap * C : 0);
        const float k = width > 0 ? width / n : 1;   // fitted along the line only
        float x = cx - n * k / 2;
        for (char c : s) {
            const float wc = std::max(ink(c) * C, t) * k;
            if (c == 'I') glyph(c, x + wc / 2 - t / 2, x + wc / 2 + t / 2, cy - C / 2, cy + C / 2);
            else glyph(c, x, x + wc, cy - C / 2, cy + C / 2);
            x += wc + gap * C * k;
        }
    }
};

}  // namespace detail

inline kit::PanelLayout h3000_layout() {
    using E = kit::PanelElement;
    using h3000::Key;
    using detail::Strokes;
    // the front photograph's pixels in panel millimetres
    auto X = [](float px) { return (px - 74.5f) * 483.0f / 1818.0f; };
    auto Y = [](float py) { return (py - 188.5f) * 88.9f / 326.0f; };
    // the photographs' colours: the face and its print by daylight; the LCD from the powered unit, whose characters are
    // too blurred to sample whole: their colour is the strokes' excess over the glass, a pale yellow-green
    constexpr uint32_t kFace = 0xff575754, kInk = 0xffd0d1cc, kDiffuser = 0xffb2b094, kCream = 0xffeeefe1, kBlack = 0xff0b0b0c,
                       kScrew = 0xff222220, kGlass = 0xff343c21, kLit = 0xffd6e290, kRed = 0xffff2030;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = kFace;
    L.brushed = false;   // painted: no grain in any of the photographs
    L.ink = kInk;
    L.legend_face = kit::Grotesque;
    L.legend_weight = 400;
    L.key_lettering = kit::lettering(kit::Grotesque, 400);
    L.leds = NumLeds;
    L.pixel_w = kLcdGlass.w;
    L.pixel_h = kLcdGlass.h;
    L.notes = "Drawn from photographs of H3000 SEs. The input bargraphs follow the service manual's LM3915 circuit; "
              "their lit colours are not from photographs. The LED in the LINE key lights with the bypass relay, as "
              "the unit's does. The power switch is drawn only. The maker's name and logo are left off.";
    auto add = [&](const E& e) { L.elements.push_back(e); };
    const int kCondensed = kit::lettering(kit::Condensed, 700);
    auto text = [&](float px, float py, const std::string& t, float size, int font = 0, float tracking = 0) {
        E e;
        e.kind = E::Text, e.x = X(px), e.y = Y(py), e.text = t, e.size = size, e.font = font, e.tracking = tracking;
        add(e);
    };
    auto path = [&](float x0, float y0, float x1, float y1, const std::string& d, uint32_t colour) {
        E e;
        e.kind = E::Path, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = d, e.colour = colour;
        add(e);
    };
    auto rect = [](float x0, float y0, float x1, float y1) { return detail::poly({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}); };
    auto round_rect = [](float x0, float y0, float x1, float y1, float r, bool hole = false) {
        std::vector<detail::Pt> p;
        const float cs[4][2] = {{x1 - r, y0 + r}, {x1 - r, y1 - r}, {x0 + r, y1 - r}, {x0 + r, y0 + r}};
        for (int c = 0; c < 4; c++)
            for (int i = 0; i <= 6; i++) {
                const float a = (-90.0f + 90.0f * float(c) + 15.0f * float(i)) * 3.14159265f / 180.0f;
                p.push_back({cs[c][0] + r * std::cos(a), cs[c][1] + r * std::sin(a)});
            }
        return detail::poly(p, hole);
    };
    auto circle = [](float cx, float cy, float r, bool hole = false) {
        std::vector<detail::Pt> p;
        for (int i = 0; i < 48; i++) {
            const float a = float(i) * 3.14159265f / 24.0f;
            p.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
        }
        return detail::poly(p, hole);
    };
    // a label of Helvetica Condensed traced in strokes 0.12 of its cap height C (the kit's condensed face is bold):
    // centred on the photograph's (px, py), `width` mm over all as measured there (0: the face's own width)
    auto label = [&](float px, float py, const std::string& t, float C, float width = 0) {
        Strokes s{0.12f * C, {}};
        s.word(t, X(px), Y(py), C, width);
        const float w = width > 0 ? width : 0.8f * C * float(t.size());
        path(X(px) - w / 2 - 0.5f, Y(py) - C / 2 - 0.5f, X(px) + w / 2 + 0.5f, Y(py) + C / 2 + 0.5f, s.d, kInk);
    };
    // a printed frame on the photograph's line centres: 0.55 mm lines, corners of 2.6 mm
    auto frame = [&](float px0, float py0, float px1, float py1) {
        constexpr float t = 0.55f, r = 2.6f;
        const float x0 = X(px0) - t / 2, y0 = Y(py0) - t / 2, x1 = X(px1) + t / 2, y1 = Y(py1) + t / 2;
        path(x0, y0, x1, y1, round_rect(x0, y0, x1, y1, r) + round_rect(x0 + t, y0 + t, x1 - t, y1 - t, r - t, true), kInk);
    };
    // a key of measured cap w x h mm centred on the photograph's (px, py); the element is 0.25 mm wider all round
    auto key = [&](float px, float py, float w, float h, int id, int style, const std::string& hot, const std::string& legend = "",
                   float size = 0, int font = 0) {
        E e;
        e.kind = E::Key, e.x = X(px) - w / 2 - 0.25f, e.y = Y(py) - h / 2 - 0.25f, e.w = w + 0.5f, e.h = h + 0.5f, e.id = id;
        e.style = style, e.hotkey = hot, e.text = legend, e.size = size, e.font = font;
        e.colour = style == E::KeypadCream ? 0xff1a1a1a : kInk;
        if (style == E::KeypadCream) e.colour2 = kCream;
        add(e);
    };

    // the rack ears' slots (the lower ones sit 1.9 mm further in, in both photographs) and the black Phillips screws
    for (const auto& s : {std::pair{97.5f, 208.0f}, {104.5f, 497.0f}, {1867.0f, 209.0f}, {1860.0f, 493.0f}}) {
        E h;
        h.kind = E::Hole, h.w = 8.8f, h.h = 7.1f, h.x = X(s.first) - h.w / 2, h.y = Y(s.second) - h.h / 2;
        add(h);
    }
    for (const auto& s : {std::pair{164.0f, 257.5f}, {168.0f, 449.0f}, {1804.5f, 257.0f}, {1799.5f, 448.0f}}) {
        E h;
        h.kind = E::Hole, h.style = E::HolePhillips, h.colour = kScrew, h.w = h.h = 8.3f, h.x = X(s.first) - 4.15f, h.y = Y(s.second) - 4.15f;
        add(h);
    }

    frame(187.3f, 238.0f, 286.0f, 501.0f);    // the input levels
    frame(302.2f, 238.5f, 1155.0f, 498.5f);   // the display and its keys
    frame(1171.0f, 238.0f, 1669.3f, 462.0f);  // the knob and keypad
    frame(1685.2f, 238.0f, 1780.3f, 498.5f);  // power and line

    // the input bargraphs (callout 13): two columns of ten segments, cream diffusers in the face, each lit from behind;
    // CLIP over the top ones
    for (int c = 0; c < 2; c++) {
        const float x0 = X(c ? 243.5f : 202.5f), x1 = X(c ? 264.5f : 223.5f);
        for (int k = 0; k < kBarLeds; k++) {   // k = 0 the bottom segment
            const float y0 = Y(261.5f + 9.58f * float(kBarLeds - 1 - k)), y1 = y0 + 2.12f;
            path(x0, y0, x1, y1, rect(x0, y0, x1, y1), kDiffuser);
            E e;
            e.kind = E::Led, e.style = E::LedHiddenBar, e.id = c * kBarLeds + k;
            e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
            e.colour = k >= kBarLeds - 1 ? 0xffff3030 : k >= kBarLeds - 3 ? 0xffffc020 : 0xff30e050;   // [no photograph]
            add(e);
        }
    }
    label(233.5f, 265.8f, "CLIP", 1.9f, 4.0f);   // midway between the columns (the photograph leans: its columns' tops sit to the left)
    label(235.0f, 364.5f, "INPUT LEVELS", 1.9f, 15.4f);
    key(238.5f, 430.5f, 17.3f, 17.3f, Key::KLevels, E::DarkPad, "l");   // callout 9
    label(238.0f, 472.5f, "LEVELS", 2.55f, 10.1f);

    // the model, traced: MODEL H3000 SE over the display's frame, ULTRA-HARMONIZER® under the keypad's
    {
        struct Run {
            char c;
            float a, b;   // the photograph's columns
        };
        auto lettering = [&](const std::vector<Run>& runs, float pyt, float pyb, float t) {
            Strokes s{t, {}};
            for (const Run& r : runs) s.glyph(r.c, X(r.a - 0.5f), X(r.b + 0.5f), Y(pyt), Y(pyb));
            path(X(runs.front().a - 1), Y(pyt) - 0.5f, X(runs.back().b + 1), Y(pyb) + 0.5f, s.d, kInk);
        };
        lettering({{'M', 860, 883}, {'O', 888, 910}, {'D', 916, 936}, {'E', 942, 957}, {'L', 964, 979}, {'H', 999, 1018},
                   {'3', 1024, 1039}, {'0', 1044, 1059}, {'0', 1065, 1080}, {'0', 1086, 1101}, {'S', 1112, 1129}, {'E', 1134, 1150}},
                  209.5f, 231.5f, 0.6f);
        lettering({{'U', 1189, 1214}, {'L', 1224, 1243}, {'T', 1241, 1263}, {'R', 1270, 1293}, {'A', 1299, 1326}, {'-', 1328, 1336},
                   {'H', 1344, 1369}, {'A', 1376, 1403}, {'R', 1410, 1434}, {'M', 1443, 1473}, {'O', 1481, 1512}, {'N', 1519, 1545},
                   {'I', 1555, 1558}, {'Z', 1563, 1588}, {'E', 1595, 1618}, {'R', 1625, 1649}},
                  470.5f, 498.5f, 0.7f);
        // the registration mark: a ring with an R in it
        const float cx = X(1658.5f), cy = Y(476.0f), r = 1.5f;
        Strokes m{0.28f, {}};
        m.ring(cx, cy, r - 0.14f, r - 0.14f);
        m.glyph('R', cx - 0.55f, cx + 0.6f, cy - 0.75f, cy + 0.75f);
        path(cx - r, cy - r, cx + r, cy + r, m.d, kInk);
    }

    // the display (callout 11): the LCD's glass filling the window
    {
        E w;
        w.kind = E::Window, w.x = X(354.5f), w.y = Y(275.0f), w.w = X(937.5f) - w.x, w.h = Y(340.5f) - w.y, w.colour = kGlass;
        add(w);
        E p;
        p.kind = E::Pixels, p.x = w.x, p.y = w.y, p.w = w.w, p.h = w.h, p.colour = kLit, p.style = int(kGlass);
        add(p);
    }
    // the soft keys (callout 12) and their legend between two rules
    {
        const float sx[4] = {428.5f, 574.5f, 719.0f, 861.5f};
        const int sid[4] = {Key::KSoft1, Key::KSoft2, Key::KSoft3, Key::KSoft4};
        for (int k = 0; k < 4; k++) key(sx[k], 429.0f, 17.3f, 17.3f, sid[k], E::DarkPad, std::string(1, char('a' + k)));
        text(647.5f, 478.0f, "SOFT KEYS", 3.7f, 0, 0.12f);
        const float y = Y(479.25f), t = 0.35f;
        path(X(398.5f), y - t / 2, X(891.5f), y + t / 2,
             rect(X(398.5f), y - t / 2, X(570.5f), y + t / 2) + rect(X(721.5f), y - t / 2, X(891.5f), y + t / 2), kInk);
    }
    // PROGRAM, FUNCTION, PARAMETER (callouts 1-3): oblong keys, their legends under them
    {
        const float py[3] = {283.0f, 362.0f, 440.5f}, lx[3] = {1096.0f, 1095.0f, 1094.5f}, ly[3] = {310.0f, 388.5f, 467.5f},
                    lw[3] = {13.25f, 12.75f, 16.1f};
        const int id[3] = {Key::KProgram, Key::KFunction, Key::KParameter};
        const char *legend[3] = {"PROGRAM", "FUNCTION", "PARAMETER"}, *hot[3] = {"p", "f", "m"};
        for (int k = 0; k < 3; k++) {
            key(1095.0f, py[k], 16.5f, 9.4f, id[k], E::DarkPad, hot[k]);
            label(lx[k], ly[k], legend[k], 2.55f, lw[k]);
        }
    }

    // the knob (callout 4): a 43 mm black cap in its turned rim, the rim's bright band 46.2 mm across in the front
    // photograph (its foot, turned down out of the light, 48)
    {
        E k;
        constexpr float d = 48.0f * 1.1f;   // with room for its shadow
        k.kind = E::Encoder, k.id = Key::kKnobDown, k.style = E::EncoderSpinner, k.colour = 0xff060708;
        k.x = X(1294.5f) - d / 2, k.y = Y(356.5f) - d / 2, k.w = d, k.h = d;
        add(k);
    }
    // the keypad (callouts 5-8): cream caps 8.9 x 7.8 mm, each in a black well 0.6 mm wider all round
    {
        const float kx[4] = {1476.25f, 1529.25f, 1582.25f, 1635.75f}, ky[4] = {279.0f, 328.0f, 376.5f, 425.5f};
        const int pad[4][4] = {{Key::KNum1, Key::KNum2, Key::KNum3, Key::KUp},
                               {Key::KNum4, Key::KNum5, Key::KNum6, Key::KDown},
                               {Key::KNum7, Key::KNum8, Key::KNum9, Key::KCxl},
                               {Key::KDot, Key::KNum0, Key::KMinus, Key::KEnt}};
        const char* legend[4][4] = {{"1", "2", "3", "\xe2\x86\x91"},
                                    {"4", "5", "6", "\xe2\x86\x93"},
                                    {"7", "8", "9", "CXL"},
                                    {"\xe2\x80\xa2", "0", "\xe2\x80\x93", "ENT"}};
        const char* hot[4][4] = {{"1", "2", "3", "UP"}, {"4", "5", "6", "DOWN"}, {"7", "8", "9", ""}, {".", "0", "-", "\r"}};
        constexpr float w = 8.9f, h = 7.8f, m = 0.6f;
        std::string wells;
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) wells += rect(X(kx[c]) - w / 2 - m, Y(ky[r]) - h / 2 - m, X(kx[c]) + w / 2 + m, Y(ky[r]) + h / 2 + m);
        path(X(kx[0]) - w / 2 - m, Y(ky[0]) - h / 2 - m, X(kx[3]) + w / 2 + m, Y(ky[3]) + h / 2 + m, wells, kBlack);
        const int kExtended = kit::lettering(kit::Extended, 700);
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) {
                const bool word = r >= 2 && c == 3, arrow = r < 2 && c == 3;
                key(kx[c], ky[r], w, h, pad[r][c], E::KeypadCream, hot[r][c], legend[r][c], word ? 3.2f : arrow ? 4.0f : 3.6f,
                    word ? kCondensed : arrow ? 0 : kExtended);
            }
    }

    // POWER (callout 14, artwork): a black rocker in its bezel, pressed in at the top ("1", on), so its lower half
    // stands out of the bezel and the slope between catches the light: in the front photograph the bezel's top edge
    // and that slope are all that show of it, the slope brightening downwards to a sharp lower edge. The switch is
    // symmetrical and centred on its printed POWER: the photographs see the bezel's side and the rocker set into it at
    // an angle (from the left in the front one, the opening 4.3 mm from the bezel's left edge and 1.7 from its right; from
    // the right in the SN5126 one, the other way round), so only the parts' sizes are taken from them
    {
        const float cx = X(1734.0f), bw = 60.5f * 483.0f / 1818.0f, ow = 38.0f * 483.0f / 1818.0f, sw = 33.5f * 483.0f / 1818.0f;
        const float x0 = cx - bw / 2, y0 = Y(261.0f), x1 = cx + bw / 2, y1 = Y(341.0f);
        path(x0, y0, x1, y1, round_rect(x0, y0, x1, y1, 1.0f), 0xff09090a);   // the bezel, 16.1 x 21.8 mm
        path(x0 + 0.7f, y0 + 0.2f, x1 - 0.7f, y0 + 0.6f, rect(x0 + 0.7f, y0 + 0.2f, x1 - 0.7f, y0 + 0.6f), 0x80e8ecf0);   // its lit top edge
        const float ox0 = cx - ow / 2, oy0 = Y(272.0f), ox1 = cx + ow / 2, oy1 = Y(330.0f);
        path(ox0, oy0, ox1, oy1, round_rect(ox0, oy0, ox1, oy1, 0.8f), 0xff060607);   // the opening round the rocker, 10.1 x 15.8 mm
        const uint32_t slope[6] = {0xff0e0f10, 0xff141618, 0xff1c1f22, 0xff24282c, 0xff32373d, 0xff444a54};
        const float sx0 = cx - sw / 2, sx1 = cx + sw / 2, sy0 = Y(302.0f), sy1 = Y(319.5f);
        for (int k = 0; k < 6; k++) {
            const float a = sy0 + (sy1 - sy0) * float(k) / 6.0f, b = k == 5 ? sy1 : sy0 + (sy1 - sy0) * float(k + 1) / 6.0f + 0.05f;
            path(sx0, a, sx1, b, k == 5 ? round_rect(sx0, a - 0.3f, sx1, b, 0.3f) : rect(sx0, a, sx1, b), slope[k]);
        }
        text(1770.5f, 273.0f, "1", 1.7f);
        text(1768.5f, 334.5f, "O", 2.0f);
        label(1734.0f, 350.5f, "POWER", 2.55f, 9.55f);
    }
    // LINE (callout 10, the manual's "Bypass Button"): its LED in the cap's upper right, lit in line
    label(1733.5f, 387.3f, "LINE", 2.55f, 5.55f);
    key(1732.0f, 428.5f, 17.3f, 17.3f, Key::KBypass, E::DarkPad, "b");
    {
        E l;
        l.kind = E::Led, l.id = LedLine, l.colour = kRed, l.w = l.h = 3.0f;
        l.x = X(1754.0f) - 1.5f, l.y = Y(412.5f) - 1.5f;
        add(l);
    }
    label(1708.0f, 468.5f, "IN", 1.9f);
    label(1740.0f, 468.5f, "OUT", 1.9f);
    {
        const float y = Y(468.5f), xa = X(1721.0f), xb = X(1757.0f), r = 0.75f;
        path(xa - r, y - r, xb + r, y + r, circle(xa, y, r) + circle(xb, y, r) + circle(xb, y, r - 0.3f, true), kInk);
    }
    return L;
}

}  // namespace h3000plug
