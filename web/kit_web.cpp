// One kit machine behind a small C API for the browser (built by web/build.sh with emscripten).
// The machine is chosen at link time: the build adds a file defining kw_machine_type().
//
// The page uses one instance on the main thread (the parameter table, ROM recognition) and one in
// the AudioWorklet (boot, parameters, audio, readouts). Everything runs on the calling thread: the
// kit's Host and its worker thread are not used, so set_params() runs between audio blocks.
//
// Strings come back as pointers to static buffers, valid until the next call of the same function.
#include "../shared/core/machine.hpp"
#include <emscripten/emscripten.h>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

const kit::MachineType& kw_machine_type();

namespace {

constexpr int kMaxBlock = 1024;

struct State {
    std::vector<kit::RomFile> files;
    std::unique_ptr<kit::Machine> m;
    std::string err;
    std::vector<float> params;
    float buf[4][kMaxBlock] = {};   // in L, in R, out L, out R
};
State& st() {
    static State s;
    return s;
}

std::string q(const std::string& s) {   // a JSON string
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                o += b;
            } else o += char(c);
        }
    }
    return o + "\"";
}
// raw bytes as a JSON string, one character per byte (a byte above 0x7f as \u00XX), so the page's charCodeAt
// reads each byte back: the alpha displays' characters are the codes the unit's display was sent, not UTF-8 (an LCD's
// 0xDF degree sign, 0xFF full cell)
std::string q_bytes(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += char(c);
        else if (c < 0x20 || c >= 0x80) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        } else o += char(c);
    }
    return o + "\"";
}
// a number: a whole one exactly (an ARGB colour 0xffRRGGBB needs 10 digits), others to float precision
std::string num(double v) {
    char b[32];
    if (v == std::floor(v) && std::fabs(v) < 9007199254740992.0) std::snprintf(b, sizeof b, "%.0f", v);
    else std::snprintf(b, sizeof b, "%.9g", v);
    return b;
}
std::string strs(const std::vector<std::string>& v) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) o += (i ? "," : "") + q(v[i]);
    return o + "]";
}

// ---- the panel's kinds and styles by name (core/panel.hpp), for page/panel.mjs (kw_panel_layout's "enums") ----
// Each name comes from a switch over the C++ enum with no default, and a switch that misses an enumerator is an
// error here: a kind or style added to panel.hpp fails the web build until it is named below, and then
// tests/node_check.mjs fails until panel.mjs draws it.
#pragma clang diagnostic error "-Wswitch"
using E = kit::PanelElement;
const char* name(kit::Param::Kind v) {
    switch (v) {
    case kit::Param::Int: return "int";
    case kit::Param::Choice: return "choice";
    case kit::Param::Bool: return "bool";
    case kit::Param::Float: return "float";
    }
    return "?";
}
const char* name(E::Kind v) {
    switch (v) {
    case E::Frame: return "frame";
    case E::Window: return "window";
    case E::Text: return "text";
    case E::Key: return "key";
    case E::Led: return "led";
    case E::Digit: return "digit";
    case E::Alpha: return "alpha";
    case E::Pot: return "pot";
    case E::Switch: return "switch";
    case E::Hole: return "hole";
    case E::Path: return "path";
    case E::Fader: return "fader";
    case E::Pixels: return "pixels";
    case E::Encoder: return "encoder";
    }
    return nullptr;
}
const char* name(E::FrameStyle v) {
    switch (v) {
    case E::FrameOutline: return "FrameOutline";
    case E::FramePlate: return "FramePlate";
    case E::FrameInset: return "FrameInset";
    case E::FrameBlock: return "FrameBlock";
    }
    return nullptr;
}
const char* name(E::WindowStyle v) {
    switch (v) {
    case E::WindowRound: return "WindowRound";
    case E::WindowGlassPrint: return "WindowGlassPrint";
    }
    return nullptr;
}
const char* name(E::Justify v) {
    switch (v) {
    case E::Centre: return "Centre";
    case E::Left: return "Left";
    case E::Right: return "Right";
    }
    return nullptr;
}
const char* name(E::KeyStyle v) {
    switch (v) {
    case E::DarkSquare: return "DarkSquare";
    case E::KeypadCream: return "KeypadCream";
    case E::LightSquare: return "LightSquare";
    case E::ColourSquare: return "ColourSquare";
    case E::Printed: return "Printed";
    case E::DarkRound: return "DarkRound";
    case E::AmsFunction: return "AmsFunction";
    case E::KeyboardCap: return "KeyboardCap";
    case E::SquareDisc: return "SquareDisc";
    case E::SlopedFront: return "SlopedFront";
    case E::StadiumDish: return "StadiumDish";
    case E::DarkPad: return "DarkPad";
    }
    return nullptr;
}
const char* name(E::LedStyle v) {
    switch (v) {
    case E::LedRound: return "LedRound";
    case E::LedBar: return "LedBar";
    case E::LedClear: return "LedClear";
    case E::LedHidden: return "LedHidden";
    case E::LedHiddenBar: return "LedHiddenBar";
    case E::LedClearBar: return "LedClearBar";
    case E::LedTriangle: return "LedTriangle";
    case E::LedLegend: return "LedLegend";
    }
    return nullptr;
}
const char* name(E::DigitStyle v) {
    switch (v) {
    case E::Seven: return "Seven";
    case E::Sign: return "Sign";
    }
    return nullptr;
}
const char* name(E::AlphaStyle v) {
    switch (v) {
    case E::AlphaDots: return "AlphaDots";
    }
    return nullptr;
}
const char* name(E::DialStyle v) {
    switch (v) {
    case E::DialTop: return "DialTop";
    case E::Dial300: return "Dial300";
    case E::DialMask: return nullptr;   // the bits the dial styles take (exported as "mask")
    }
    return nullptr;
}
const char* name(E::PotStyle v) {
    switch (v) {
    case E::PotSpun: return "PotSpun";
    case E::PotWideCap: return "PotWideCap";
    case E::PotSkirted: return "PotSkirted";
    case E::PotNoPointer: return "PotNoPointer";
    }
    return nullptr;
}
const char* name(E::SwitchStyle v) {
    switch (v) {
    case E::SwitchDownOn: return "SwitchDownOn";
    case E::SwitchUpOn: return "SwitchUpOn";
    case E::SlideLeftOn: return "SlideLeftOn";
    case E::SlideRightOn: return "SlideRightOn";
    case E::ThrowRightOn: return "ThrowRightOn";
    case E::ThrowLeftOn: return "ThrowLeftOn";
    }
    return nullptr;
}
const char* name(E::HoleStyle v) {
    switch (v) {
    case E::HoleSlot: return "HoleSlot";
    case E::HoleScrew: return "HoleScrew";
    case E::HolePhillips: return "HolePhillips";
    }
    return nullptr;
}
const char* name(E::FaderStyle v) {
    switch (v) {
    case E::FaderRidged: return "FaderRidged";
    case E::FaderWedge: return "FaderWedge";
    }
    return nullptr;
}
const char* name(E::EncoderStyle v) {
    switch (v) {
    case E::EncoderPush: return "EncoderPush";
    case E::EncoderDimple: return "EncoderDimple";
    case E::EncoderSpun: return "EncoderSpun";
    case E::EncoderFlat: return "EncoderFlat";
    case E::EncoderKnurled: return "EncoderKnurled";
    case E::EncoderSmooth: return "EncoderSmooth";
    case E::EncoderSpinner: return "EncoderSpinner";
    }
    return nullptr;
}
// The values below 256 an enum names, {"name": value, ...}. (The enums' values are small; panel.mjs's check
// sees a style above them as unknown.)
constexpr int kNamed = 256;
static_assert(E::Encoder < 32 && E::DarkPad < kNamed && E::EncoderSpinner < kNamed && E::PotNoPointer < kNamed &&
                  E::LedLegend < kNamed && E::ThrowLeftOn < kNamed,
              "a panel enum outgrew the range kit_web.cpp names");
template <class T>
std::string names() {
    std::string o = "{";
    for (int v = 0; v < kNamed; v++)
        if (const char* n = name(T(v))) o += (o.size() > 1 ? ",\"" : "\"") + std::string(n) + "\":" + std::to_string(v);
    return o + "}";
}
// What an element's `style` holds, by kind: one of `values` (in the bits `mask`, if given), plus any of `bits`; or
// a colour; {} = nothing (0)
std::string style_of(E::Kind k) {
    switch (k) {
    case E::Frame: return "{\"values\":" + names<E::FrameStyle>() + "}";
    case E::Window: return "{\"bits\":" + names<E::WindowStyle>() + "}";
    case E::Text: return "{\"values\":" + names<E::Justify>() + "}";
    case E::Key: return "{\"values\":" + names<E::KeyStyle>() + "}";
    case E::Led: return "{\"values\":" + names<E::LedStyle>() + "}";
    case E::Digit: return "{\"values\":" + names<E::DigitStyle>() + "}";
    case E::Alpha: return "{\"bits\":" + names<E::AlphaStyle>() + "}";
    case E::Pot:
        return "{\"values\":" + names<E::DialStyle>() + ",\"mask\":" + std::to_string(int(E::DialMask)) + ",\"bits\":" + names<E::PotStyle>() + "}";
    case E::Switch: return "{\"values\":" + names<E::SwitchStyle>() + "}";
    case E::Hole: return "{\"values\":" + names<E::HoleStyle>() + "}";
    case E::Path: return "{}";
    case E::Fader: return "{\"values\":" + names<E::FaderStyle>() + "}";
    case E::Pixels: return "{\"colour\":true}";
    case E::Encoder: return "{\"bits\":" + names<E::EncoderStyle>() + "}";
    }
    return "{}";
}
// {kinds: [name by value], styles: {kind: style_of}}
std::string panel_enums() {
    std::string kinds = "[", styles = "{";
    for (int v = 0; v < 32; v++) {
        const char* n = name(E::Kind(v));
        if (!n) break;   // the kinds are numbered from 0 without gaps
        kinds += (v ? ",\"" : "\"") + std::string(n) + "\"";
        styles += (v ? ",\"" : "\"") + std::string(n) + "\":" + style_of(E::Kind(v));
    }
    return "{\"kinds\":" + kinds + "],\"styles\":" + styles + "}}";
}

}  // namespace

extern "C" {

// {name, about, inputs, tail, params:[{id,name,kind,min,max,def,choices,unit}], roms:[{role,sizes,known,hints}]}
EMSCRIPTEN_KEEPALIVE const char* kw_info() {
    static std::string o;
    const kit::Info& i = kw_machine_type().info;
    o = "{\"name\":" + q(i.name) + ",\"about\":" + q(i.about) + ",\"tag\":" + q(i.state_tag) +
        ",\"inputs\":" + num(i.inputs) + ",\"tail\":" + num(i.tail_seconds) + ",\"params\":[";
    for (size_t k = 0; k < i.params.size(); k++) {
        const auto& p = i.params[k];
        o += (k ? "," : "") + std::string("{\"id\":") + q(p.id) + ",\"name\":" + q(p.name) + ",\"kind\":\"" +
             name(p.kind) + "\",\"min\":" + num(p.min) + ",\"max\":" + num(p.max) + ",\"def\":" + num(p.def) +
             ",\"choices\":" + strs(p.choices) + ",\"unit\":" + q(p.unit) + "}";
    }
    o += "],\"roms\":[";
    for (size_t k = 0; k < i.roms.size(); k++) {
        const auto& r = i.roms[k];
        o += (k ? "," : "") + std::string("{\"role\":") + q(r.role) + ",\"sizes\":[";
        for (size_t j = 0; j < r.sizes.size(); j++) o += (j ? "," : "") + num(double(r.sizes[j]));
        o += "],\"known\":[";
        for (size_t j = 0; j < r.known.size(); j++) o += (j ? "," : "") + q(r.known[j].label);
        o += "],\"hints\":" + strs(r.name_hints) + "}";
    }
    return (o += "]}").c_str();
}

// true if a file of this size could fill some role (the page skips other files)
EMSCRIPTEN_KEEPALIVE int kw_size_fits(int len) { return kit::any_size_fits(kw_machine_type().info.roms, size_t(len)); }

EMSCRIPTEN_KEEPALIVE void kw_files_clear() { st().files.clear(); }
EMSCRIPTEN_KEEPALIVE void kw_file_add(const char* name, const uint8_t* data, int len) {
    st().files.push_back({name, name, std::vector<uint8_t>(data, data + len)});
}

// {complete, describe, slots:[{role, found, known, label, file}]}
EMSCRIPTEN_KEEPALIVE const char* kw_recognise() {
    static std::string o;
    const auto& specs = kw_machine_type().info.roms;
    kit::RomSet set = kit::recognise(specs, st().files);
    o = std::string("{\"complete\":") + (set.complete() ? "true" : "false") + ",\"describe\":" + q(set.describe(specs)) +
        ",\"slots\":[";
    for (size_t k = 0; k < set.slots.size(); k++) {
        const auto& s = set.slots[k];
        o += (k ? "," : "") + std::string("{\"role\":") + q(specs[k].role) + ",\"found\":" + (s.found ? "true" : "false") +
             ",\"known\":" + (s.known ? "true" : "false") + ",\"label\":" + q(s.label) + ",\"file\":" + q(s.file.name) + "}";
    }
    return (o += "]}").c_str();
}

// Boot from the files added; 1 = running. The files are dropped afterwards.
EMSCRIPTEN_KEEPALIVE int kw_boot(const char* state) {
    State& s = st();
    const auto& t = kw_machine_type();
    kit::RomSet set = kit::recognise(t.info.roms, s.files);
    s.m.reset();
    s.err.clear();
    if (!set.complete()) {
        s.err = "missing: " + set.describe(t.info.roms);
    } else {
        s.m = t.boot(set, state ? state : "", &s.err);
    }
    s.files.clear();
    s.files.shrink_to_fit();
    s.params.clear();
    for (auto& p : t.info.params) s.params.push_back(p.def);
    if (s.m)   // the panel inputs at their defaults, as kit::Host does on install
        for (auto& in : t.info.panel.inputs) s.m->panel_input(in.id, in.def);
    return s.m ? 1 : 0;
}
EMSCRIPTEN_KEEPALIVE const char* kw_error() { return st().err.c_str(); }

EMSCRIPTEN_KEEPALIVE void kw_prepare(int rate) {
    if (st().m) st().m->prepare(rate, kMaxBlock);
}
EMSCRIPTEN_KEEPALIVE int kw_latency() { return st().m ? int(st().m->latency()) : 0; }
EMSCRIPTEN_KEEPALIVE int kw_live_readouts() { return st().m && st().m->live_readouts() ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int kw_max_block() { return kMaxBlock; }

// The parameter values (plain, table order): write them here, then call kw_set_params().
EMSCRIPTEN_KEEPALIVE float* kw_params() {
    State& s = st();
    s.params.resize(kw_machine_type().info.params.size());
    return s.params.data();
}
EMSCRIPTEN_KEEPALIVE void kw_set_params() {
    if (st().m) st().m->set_params(st().params);
}

// 0, 1 = inputs L/R, 2, 3 = outputs L/R; kMaxBlock floats each.
EMSCRIPTEN_KEEPALIVE float* kw_buf(int i) { return st().buf[i & 3]; }
EMSCRIPTEN_KEEPALIVE void kw_process(int n) {
    State& s = st();
    if (!s.m || n <= 0 || n > kMaxBlock) return;
    for (int c = 0; c < 2; c++)   // a sample that is not a number counts as silence (as kit::Host does)
        for (int i = 0; i < n; i++)
            if (!std::isfinite(s.buf[c][i])) s.buf[c][i] = 0.0f;
    if (kw_machine_type().info.inputs == 1)
        for (int i = 0; i < n; i++) s.buf[0][i] = 0.5f * (s.buf[0][i] + s.buf[1][i]);
    const float* in[2] = {s.buf[0], s.buf[1]};
    s.m->process(in, s.buf[2], s.buf[3], n);
}

// {param:[...], panel, status}
EMSCRIPTEN_KEEPALIVE const char* kw_readouts() {
    static std::string o;
    if (!st().m) return "{\"param\":[],\"panel\":\"\",\"status\":\"\"}";
    kit::Readouts r = st().m->readouts();
    o = "{\"param\":" + strs(r.param) + ",\"panel\":" + q(r.panel) + ",\"status\":" + q(r.status) + "}";
    return o.c_str();
}

// [{name, values:[...]}]
EMSCRIPTEN_KEEPALIVE const char* kw_presets() {
    static std::string o;
    o = "[";
    if (st().m) {
        auto ps = st().m->presets();
        for (size_t k = 0; k < ps.size(); k++) {
            o += (k ? "," : "") + std::string("{\"name\":") + q(ps[k].name) + ",\"values\":[";
            for (size_t j = 0; j < ps[k].values.size(); j++) o += (j ? "," : "") + num(ps[k].values[j]);
            o += "]}";
        }
    }
    return (o += "]").c_str();
}

// ---- hardware panel (core/panel.hpp) ----
// {width, height, face, ink, weight, lettering, keyLettering, tracking, leds, digits, alpha, notes, pixelW, pixelH,
//  enums (the kinds and styles by name: panel_enums), inputs:[{id,name,min,max,def}],
//  elements:[{k, x, y, w, h, id, param, text, colour, colour2, size, style, count, hotkey, font, tracking}]}; colours as ARGB
// numbers; empty elements = no hardware panel
EMSCRIPTEN_KEEPALIVE const char* kw_panel_layout() {
    static std::string o;
    const kit::PanelLayout& L = kw_machine_type().info.panel;
    o = "{\"width\":" + num(L.width) + ",\"height\":" + num(L.height) + ",\"face\":" + num(L.face) + ",\"ink\":" + num(L.ink) + ",\"weight\":" + num(L.legend_weight) + ",\"lettering\":" + num(L.legend_face) +
        ",\"keyLettering\":" + num(L.key_lettering) + ",\"tracking\":" + num(L.legend_tracking) +
        ",\"leds\":" + num(L.leds) + ",\"digits\":" + num(L.digits) + ",\"alpha\":" + num(L.alpha) + ",\"notes\":" + q(L.notes) +
        ",\"pixelW\":" + num(L.pixel_w) + ",\"pixelH\":" + num(L.pixel_h) + ",\"enums\":" + panel_enums() + ",\"inputs\":[";
    for (size_t k = 0; k < L.inputs.size(); k++) {
        const auto& in = L.inputs[k];
        o += (k ? "," : "") + std::string("{\"id\":") + num(in.id) + ",\"name\":" + q(in.name) + ",\"min\":" + num(in.min) +
             ",\"max\":" + num(in.max) + ",\"def\":" + num(in.def) + "}";
    }
    o += "],\"elements\":[";
    for (size_t k = 0; k < L.elements.size(); k++) {
        const auto& e = L.elements[k];
        o += (k ? "," : "") + std::string("{\"k\":\"") + (name(e.kind) ? name(e.kind) : "?") + "\",\"x\":" + num(e.x) + ",\"y\":" + num(e.y) +
             ",\"w\":" + num(e.w) + ",\"h\":" + num(e.h) + ",\"id\":" + num(e.id) + ",\"param\":" + q(e.param) +
             ",\"text\":" + q(e.text) + ",\"colour\":" + num(e.colour) + ",\"colour2\":" + num(e.colour2) + ",\"size\":" + num(e.size) + ",\"style\":" + num(e.style) +
             ",\"count\":" + num(e.count) + ",\"hotkey\":" + q(e.hotkey) + ",\"font\":" + num(e.font) + ",\"tracking\":" + num(e.tracking) + "}";
    }
    return (o += "]}").c_str();
}
// A panel key down/up, or a panel input's value; between audio blocks (the machine queues it).
EMSCRIPTEN_KEEPALIVE void kw_panel_key(int id, int down) {
    if (st().m) st().m->panel_key(id, down != 0);
}
EMSCRIPTEN_KEEPALIVE void kw_panel_input(int id, float v) {
    if (st().m) st().m->panel_input(id, v);
}
// {valid, digits:[], leds:[], alpha, pixels ('0'/'1' a dot), held:[], locked:[], adopt:[] (null = leave), serial}
EMSCRIPTEN_KEEPALIVE const char* kw_panel() {
    static std::string o;
    if (!st().m) return "{\"valid\":false}";
    kit::PanelState p = st().m->panel();
    auto ints = [](const auto& v) {
        std::string r = "[";
        for (size_t i = 0; i < v.size(); i++) r += (i ? "," : "") + std::to_string(int(v[i]));
        return r + "]";
    };
    auto pixels = [](const std::vector<uint8_t>& v) {   // a Pixels display's dots as '0' and '1'
        std::string r(v.size(), '0');
        for (size_t i = 0; i < v.size(); i++) r[i] = v[i] ? '1' : '0';
        return r;
    };
    o = std::string("{\"valid\":") + (p.valid ? "true" : "false") + ",\"digits\":" + ints(p.digits) + ",\"leds\":" + ints(p.leds) +
        ",\"alpha\":" + q_bytes(p.alpha) + ",\"pixels\":\"" + pixels(p.pixels) + "\",\"held\":" + ints(p.held) + ",\"locked\":" + ints(p.locked) + ",\"adopt\":[";
    for (size_t i = 0; i < p.adopt.size(); i++) o += (i ? "," : "") + (std::isnan(p.adopt[i]) ? std::string("null") : num(p.adopt[i]));
    return (o += "],\"serial\":" + std::to_string(p.adopt_serial) + "}").c_str();
}

}  // extern "C"
