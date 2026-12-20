// The hardware panel, JUCE-free: what a machine's real front panel looks like (PanelLayout, static,
// in kit::Info) and what it shows at a moment (PanelState, from Machine::panel()). The kit's JUCE
// editor and the web page draw any machine from these; a machine adds no drawing code.
//
// Two layers over one core:
//   hardware mode   the panel drawn from the photos; key down/up (holds, chords) go straight to the
//                   emulated keyboard scan through Machine::panel_key; the displays and LEDs are
//                   what the firmware wrote. Analog pots and switches move host parameters (when
//                   the machine has them as parameters) or panel inputs (pots the firmware reads).
//   easy mode       the generic editor: parameters that the machine's own driver types on the same
//                   keys, so it never reaches anything hardware mode cannot.
//
// When the panel is used directly, the machine reports the settings as parameter values
// (PanelState::adopt) and the host writes them into its parameters. A machine whose firmware took
// the keys already holds them, and they are not typed back; one whose keys only ask for a setting
// gets it back through set_params() (Machine::adopt_through_params).
//
// Coordinates are millimetres from the panel's top-left corner (a 19" 2U face is 483 x 88.9, 1U 483 x 44.45).
#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace kit {

// The faces the panel lettering is drawn in, bundled with the plugins and the web page (shared/fonts/README.md),
// each matched to the units' photos at equal cap height.
enum LegendFace {
    Geometric = 0,   // Futura (Jost: 500, 600, 700): the AMS units
    Grotesque = 1,   // Helvetica (Nimbus Sans: 400, 700): most units
    Extended = 2,    // Eurostile / Helvetica Extended Bold (Archivo Expanded: 700, 800): the H949, the QRS heads
    Condensed = 3,   // Helvetica Narrow Bold (Nimbus Sans Narrow: 700): the H949's small labels
};
// A lettering: a face and a CSS weight (400 regular .. 800 extra bold); the face's nearest cut is drawn,
// the heavier one on a tie. For PanelElement::font and PanelLayout::key_lettering.
constexpr int lettering(int face, int weight) { return face * 1000 + weight; }

struct PanelElement {
    enum Kind {
        Frame,    // a printed outline (rounded rectangle), `text` = caption in a gap in its top edge.
                  // `style` 1: a filled plate in `colour`, `size` = its corner radius (0 = 0.5 mm); `style` 2:
                  // the same plate set into the face (the face round it stands 1.6 mm proud, so the parts
                  // on the plate belong inside it; flat renderers draw a darker rim round it instead); `style`
                  // 3: the plate a block standing 2.4 mm proud of the face, its edge rounded, the keys on it
                  // standing on it (the AMS keypad's moulding; flat renderers light its top edge and shade
                  // its foot)
        Window,   // a display window (filter glass): `colour` = its tint (0 = dark red), `style` WindowStyle bits
        Text,     // a printed legend: `text`, `size` = cap height (mm, 0 = 2.1), `style` = Justify
        Key,      // a momentary key: `id` = key id for Machine::panel_key, `text` = legend on the cap
                  // (`size` = its cap height in mm, 0 = 35 % of the key's height)
                  // (`colour` = its colour, 0 = dark ink; for ColourSquare, the cap's colour),
                  // `style` = KeyStyle, `hotkey` = computer keys that press it. A Printed key is a
                  // flat membrane key: the layout's own artwork under it (Frame plates, Text) is its
                  // face, and the key draws only its press (and its legend, if `text`, in `colour`)
        Led,      // an indicator: `id` = index into PanelState::leds, `colour` = its lit colour.
                  // An LED the emulation does not drive has id -1 and is drawn dark.
                  // `style` = LedStyle: round, or a bar filling w x h, or round in a clear lens, or
                  // hidden behind the panel until lit.
                  // `colour2` non-zero: a two-colour LED, lit in `colour2` by leds[id + 1] (the
                  // brighter of the two shows)
        Digit,    // a 7-segment digit: `id` = index into PanelState::digits, `style` = DigitStyle,
                  // `size` = segment width in units of a 12 x 18 cell (0 = 1.55)
        Alpha,    // alphanumeric characters: `id` = first index into PanelState::alpha, `count` chars.
                  // `style` AlphaDots: each cell has a decimal point, lit by a '.' after its character (the '.'
                  // takes no cell; PanelLayout::alpha then counts the string's room, dots included).
                  // 14 segments, upper case. (A character LCD is a Pixels element: shared/core/hd44780.hpp.)
        Pot,      // a knob: `param` (host parameter) or `id` (PanelInput), `text` = dial numerals, or
                  // "low|high" for a label at each end, `size` = their cap height (0 = 2.2 mm), `style` =
                  // DialStyle (with PotStyle bits), `colour` = a coloured cap on a black knurled skirt (0 = the chrome knob)
        Switch,   // a toggle: `param` (a Bool host parameter) or `id` (PanelInput, 0/1); `text` =
                  // "upper|lower" position legends are separate Text elements, `style` 1 = up is on;
                  // `style` 2 / 3: a horizontal slide switch whose left / right position is on;
                  // `style` 4 / 5: a toggle thrown sideways, right / left is on (w = along the throw). One
                  // with neither `param` nor `id` is drawn only, in its on position
        Hole,     // a rack-ear slot or a screw head: `style` 0 a slot (`size` = its corner radius, 0 = round ends),
                  // 1 a screw with a hex socket, 2 a Phillips pan head; a screw's `colour` = its head (0 = zinc)
        Path,     // printed artwork (a logo): `text` = SVG path data in panel millimetres (M L H V C Q A Z,
                  // absolute or relative), filled with `colour` (non-zero winding); x/y/w/h = its bounds
        Fader,    // a slide pot: `param` (host parameter) or `id` (PanelInput); vertical when h > w (top = max),
                  // else horizontal (right = max). x/y/w/h = the cap's whole travel; the cap is the short side
                  // by `size` along the travel (0 = 0.75 of the short side). Printed scales are separate elements (Path, Text). `style` 1: a wedge cap,
                  // its top sloping down to its front (lower) end, in `colour` (the SP2016's grey caps); 0 the
                  // black cap with grip ridges
        Pixels,   // a dot-matrix display (an LCD) showing PanelState::pixels, PanelLayout::pixel_w x pixel_h
                  // dots over x/y/w/h: `colour` = a set dot (darker than the glass: a positive LCD's dark dot;
                  // brighter: a negative LCD's lit one, with a glow), `style` = the backlit glass's colour (ARGB
                  // as a number; 0 = a green backlight), `size` = a dot's share of its pitch (0 = 0.84). A
                  // character LCD's dots come from core/hd44780.hpp
        Encoder,  // an endless knob in detents: one detent counter-clockwise is a press of key `id`, one
                  // clockwise a press of `id` + 1 (Machine::panel_key); `style` EncoderPush = it can be pushed, and
                  // pushing it is key `id` + 2 (EncoderStyle bits). `colour` = a coloured cap (0 = black), `text` = its legend
    };
    enum Justify { Centre = 0, Left = 1, Right = 2 };
    enum KeyStyle { DarkSquare = 0,
                    KeypadCream = 1,   // a cream cap with a shallow dish; `colour2` = the cap's colour (0 = the RMX16's cream)
                    LightSquare = 2, ColourSquare = 3, Printed = 4,
                    DarkRound = 5,     // DarkRound: a glossy dark cap with round ends (the DP Pro)
                    AmsFunction = 6,   // a matte black cap, its sides chamfered, the upper 0.42 of its top sloping
                                       // back to the top edge (the AMS function keys; an LED on it sits in the slope)
                    KeyboardCap = 7,   // a tall light grey keyboard keycap, tapered, its dished top inset 3 mm at the
                                       // sides, 3.6 at the back, 2.1 at the front (the DMX 15-80's nudge keys)
                    SquareDisc = 8,    // a matte square cap with a raised disc on it, 0.77 of its width at the foot and
                                       // 0.66 across its flat top, the edge rounded between, the legend centred on
                                       // its own outline; `colour2` = the cap's colour (0 = slate grey), `colour` =
                                       // the legend's (the QRS keys)
                    SlopedFront = 9,   // a matte cap whose upper 0.45 is flat and whose lower part slopes down to its
                                       // front edge, so it reads light over darker; `colour2` = the cap's colour (0 =
                                       // warm grey), `colour` = the legend's (the SP2016's keys)
                    StadiumDish = 10, // a square cap with a stadium-shaped dish in its top, 0.8 of its width and 0.5 of
                                       // its height, the legend in it; `colour2` = the cap's colour (0 = charcoal),
                                       // `colour` = the legend's (the DN780's keys)
                    DarkPad = 11 };    // a glossy black cap, square-edged, with a raised pad on it: a round one 0.7 of the
                                       // short side across, drawn out along the long side into a stadium on an oblong
                                       // cap, its edge rounded (the H3000's keys)
    enum EncoderStyle { EncoderPush = 1,     // it can be pushed
                        EncoderDimple = 2,   // a smooth dome with a finger dimple, no pointer (the DP Pro's Value knob)
                        EncoderSpun = 4,     // a spun-aluminium cap on a dark knurled skirt, no pointer (the DP/4's Data Entry)
                        EncoderFlat = 8,     // a smooth flat cap (`colour`) on a ribbed skirt, no pointer (the DP/2's data entry)
                        EncoderKnurled = 16,     // turned aluminium: a flat polished top 0.8 of the width in a knurled
                                                 // band, no pointer (the QRS's knob)
                        EncoderSmooth = 32,      // a smooth flat-topped cylinder in `colour`, no pointer, no knurl
                                                 // (the V-Verb's)
                        EncoderSpinner = 64 };   // a flat glossy black cap 0.93 of the width in a bright turned
                                                 // aluminium rim, on it a short black post with a dished top, 0.27 of
                                                 // the width across, its centre 0.59 of the radius out, going round
                                                 // as it turns (the H3000's knob)
    enum LedStyle { LedRound = 0, LedBar = 1, LedClear = 2,   // LedClear: round, its lens clear (grey when unlit)
                    LedHidden = 3,     // LedHidden: a round lamp behind the panel, unseen until it lights (the SP2016's OVERFLOW)
                    LedHiddenBar = 4,     // a bar filling w x h behind a window, unseen until it lights (the QRS meters' segments)
                    LedClearBar = 5,      // a bar filling w x h, its lens clear (grey when unlit)
                    LedTriangle = 6,      // a triangular lens filling w x h, pointing `size` degrees clockwise from up
                                          // (0 up, 90 right, 180 down, 270 left); dim in its colour when unlit
                    LedLegend = 7 };      // a legend lit from behind the panel: `text` (cap height `size`, 0 = 2.1 mm,
                                          // centred in w x h) shows in `colour` when lit and is unseen when dark
    enum WindowStyle { WindowRound = 1,        // round ends
                       WindowGlassPrint = 2 };  // print listed after it (a Text, Path or filled Frame) whose middle is
                                                // on it is printed on its glass, the baked finish included (the QRS's
                                                // units and filters); without it that print is hidden there
    enum AlphaStyle { AlphaDots = 1 };   // bits
    enum DigitStyle { Seven = 0, Sign = 1 };   // Sign: a TIL327-style +/- digit (g = minus, b = vertical)
    enum DialStyle { DialTop = 0, Dial300 = 1,     // DialTop: 0 at 12 o'clock to 9 at 9 o'clock, numerals close
                     DialMask = 3 };               // round the skirt (the AMS knobs); Dial300: the usual pot, 7 to 5 o'clock
    enum PotStyle { PotSpun = 4,      // bits over the DialStyle: a spun-aluminium cap with a pointer line on a
                                      // black knurled skirt (the DP/4's level knobs); `colour` is then unused
                    PotWideCap = 8,   // a coloured cap nearly the knob's width on a thin knurled rim (the Ursa
                                      // Majors'); without it a coloured cap is about three quarters of the width
                    PotNoPointer = 32,// a coloured cap with no pointer line on it (the SG323's red caps)
                    PotSkirted = 16 };// turned aluminium: a wide shallow skirt carrying an engraved index line, a
                                      // knurled body about three quarters of the width tapering in to a chamfered spun top (the
                                      // AMS knobs); `colour` is then unused
    // The styles Frame, Switch, Hole and Fader describe above, by name (the renderers compare the numbers)
    enum FrameStyle { FrameOutline = 0, FramePlate = 1, FrameInset = 2, FrameBlock = 3 };
    enum SwitchStyle { SwitchDownOn = 0, SwitchUpOn = 1, SlideLeftOn = 2, SlideRightOn = 3, ThrowRightOn = 4, ThrowLeftOn = 5 };
    enum HoleStyle { HoleSlot = 0, HoleScrew = 1, HolePhillips = 2 };
    enum FaderStyle { FaderRidged = 0, FaderWedge = 1 };

    Kind kind = Text;
    float x = 0, y = 0, w = 0, h = 0;
    int id = -1;
    std::string param;
    std::string text;
    uint32_t colour = 0;   // ARGB; 0 = the renderer's default for the kind
    uint32_t colour2 = 0;  // Led: a two-colour LED's second colour (lit by leds[id + 1]); 0 = one colour.
                           // Key (SquareDisc, KeypadCream): the cap's colour
    float size = 0;
    int style = 0;
    int count = 1;
    std::string hotkey;    // e.g. "1", "#", "\\r" (return), "UP" (arrow), "DOWN"
    int font = 0;          // Text, Frame captions, Key legends, Pot numerals: lettering(face, weight); 0 = the
                           // layout's (legend_face at legend_weight; on a key, key_lettering)
    float tracking = 0;    // Text, Frame captions, Pot numerals: extra space after each letter (em), on top of
                           // the layout's legend_tracking
};

// A pot or switch the firmware reads that is not a host parameter (e.g. the RMX16's pots).
struct PanelInput {
    int id = 0;
    std::string name;
    float min = 0, max = 1, def = 0;
};

struct PanelLayout {
    float width = 0, height = 0;   // mm
    uint32_t face = 0xff141414;    // panel colour
    uint32_t ink = 0xffd8d8d0;     // printed legends and frames
    bool brushed = true;           // false: a painted face, matte, without the brushed grain (the SG323's)
    float px_per_mm = 0;           // the editor's scale for this panel at its natural size (0 = the kit's 2.4)
    int legend_face = Geometric;   // the printed legends' face (LegendFace) ...
    int legend_weight = 500;       // ... and weight (CSS: 400 regular, 500 medium, 600 semibold, 700 bold, 800 extra bold)
    int key_lettering = 0;         // the key caps' legends: lettering(face, weight); 0 = legend_face at 500
    float legend_tracking = 0;     // extra space after each letter, in em of the lettering (e.g. 0.04 for wide-set legends)
    std::vector<PanelElement> elements;
    std::vector<PanelInput> inputs;
    int leds = 0, digits = 0, alpha = 0;   // sizes of the PanelState vectors
    int pixel_w = 0, pixel_h = 0;          // a Pixels display's dots (PanelState::pixels: pixel_w * pixel_h)
    std::string notes;             // what the drawing does not show or drive (for the editor's tooltip)
    bool empty() const { return elements.empty(); }
};

struct PanelState {
    bool valid = false;               // false: not booted, or the firmware has stopped
    std::vector<uint8_t> digits;      // per digit: bit 0 a .. bit 6 g, bit 7 dp (1 = lit)
    std::vector<uint8_t> leds;        // per LED: 0 dark .. 255 fully lit
    std::string alpha;                // alphanumeric display text
    std::vector<uint8_t> pixels;      // a Pixels display, row by row from the top-left: 0 clear, 1 set
    std::vector<int> held;            // keys the machine's own driver (easy mode) is holding now
    std::vector<int> locked;          // keys drawn locked in: a push-on / push-off button that is on, or the
                                      // pressed one of an interlocked row (the machine knows which)
    // Settings the panel has put the machine in, as plain values for the first adopt.size()
    // parameters (NaN = leave that one); the host adopts them when adopt_serial changes.
    std::vector<float> adopt;
    uint32_t adopt_serial = 0;
};

// Panel keys from the control thread to the thread that runs the emulation: a single-producer,
// single-consumer ring (no locks, no allocation), plus the minimum hold. The emulation side calls
// poll() with its own clock at least every few milliseconds of machine time.
template <int N = 64>
class PanelKeyQueue {
public:
    // producer (control thread). false if full (the press is dropped).
    bool push(int id, bool down) {
        unsigned w = w_.load(std::memory_order_relaxed), r = r_.load(std::memory_order_acquire);
        if (w - r >= unsigned(N)) return false;
        ring_[w % N] = {id, down};
        w_.store(w + 1, std::memory_order_release);
        return true;
    }

    // consumer. Applies queued events through apply(id, down); an up comes no sooner than
    // min_hold ticks after its down. A press that follows a quick tap (its up still waiting out
    // the hold, same key or another) waits until that up is applied and min_hold/2 more, so fast
    // typing ("0 0", "3 #") reaches the machine as separate presses, not a chord or one long
    // press; keys really held together still chord. Returns true if anything was applied.
    template <class F>
    bool poll(uint64_t now, uint64_t min_hold, F&& apply) {
        bool any = false;
        unsigned r = r_.load(std::memory_order_relaxed), w = w_.load(std::memory_order_acquire);
        for (; r != w; r++) {
            Ev e = ring_[r % N];
            Pend* slot = find(e.id);
            if (e.down && (now < gap_until_ || tapped())) break;   // retried next poll
            if (e.down) {
                if (!slot) slot = find(-1);
                if (slot) *slot = {e.id, now, false};
                apply(e.id, true);
                last_key_ = e.id;
            } else if (slot) {
                if (now - slot->down_at >= min_hold) {
                    apply(e.id, false);
                    slot->id = -1;
                } else {
                    slot->up_pending = true;
                }
            } else {
                apply(e.id, false);
            }
            last_at_ = now;
            events_++;
            any = true;
        }
        r_.store(r, std::memory_order_release);
        // pending ups live in pend_ with up_pending set: release those whose hold is over
        for (auto& p : pend_)
            if (p.id >= 0 && p.up_pending && now - p.down_at >= min_hold) {
                apply(p.id, false);
                p.id = -1;
                last_at_ = now;
                gap_until_ = now + min_hold / 2;
                any = true;
            }
        return any;
    }
    // consumer: whether a key is held now (down and its up not yet applied)
    bool any_held() const {
        for (auto& p : pend_)
            if (p.id >= 0) return true;
        return false;
    }
    uint64_t last_at() const { return last_at_; }   // consumer clock of the last event
    int last_key() const { return last_key_; }      // the last key that went down
    uint64_t events() const { return events_; }

private:
    struct Ev {
        int id;
        bool down;
    };
    struct Pend {
        int id = -1;
        uint64_t down_at = 0;
        bool up_pending = false;
    };
    bool tapped() const {
        for (auto& p : pend_)
            if (p.id >= 0 && p.up_pending) return true;
        return false;
    }
    Pend* find(int id) {
        for (auto& p : pend_)
            if (p.id == id) return &p;
        return nullptr;
    }
    std::array<Ev, N> ring_{};
    std::atomic<unsigned> w_{0}, r_{0};
    std::array<Pend, 16> pend_{};
    uint64_t last_at_ = 0, events_ = 0, gap_until_ = 0;
    int last_key_ = -1;
};

// Settings a panel asks for, for a machine whose keys set parameters without holding them itself
// (Machine::adopt_through_params: the StarGate's keys, not a firmware machine's). A key asks; the
// panel shows what was asked at once; the host adopts it (PanelState::adopt) and sends it back
// through set_params(), where the machine takes it. All on the control thread.
//
//   panel_key():   panel_.ask(Mute, panel_.cur(Mute, v_) > 0.5f ? 0 : 1, v_);
//   set_params():  v_ = v; ...; panel_.host_set(v_);
//   panel():       led = panel_.cur(Mute, v_) > 0.5f; ...; panel_.report(s, NumParams);
//
// `host` is the parameter values the machine last got in set_params().
class PanelSettings {
public:
    // A key asks for `value`. Offered to the host until host_set() sees it taken or overridden.
    void ask(int param, float value, const std::vector<float>& host) {
        auto it = asked_.find(param);
        if (it != asked_.end()) it->second.value = value;   // asked again before the host took the first
        else asked_[param] = {value, host[size_t(param)]};
        serial_++;
    }
    // What the panel shows for a parameter: what a key last asked for, else the host's value.
    float cur(int param, const std::vector<float>& host) const {
        auto it = asked_.find(param);
        return it != asked_.end() ? it->second.value : host[size_t(param)];
    }
    // Every open request laid over a copy of the host's values: the settings the panel shows.
    void overlay(std::vector<float>& values) const {
        for (auto& [i, a] : asked_) values[size_t(i)] = a.value;
    }
    // The host's values have arrived. A request is done when the host holds what was asked, and
    // dropped when the host has moved that parameter somewhere else since (automation, a preset):
    // the host's value stands.
    void host_set(const std::vector<float>& host) {
        for (auto it = asked_.begin(); it != asked_.end();) {
            const float h = host[size_t(it->first)];
            const bool taken = std::abs(h - it->second.value) < 1e-4f, moved = std::abs(h - it->second.was) > 1e-4f;
            it = taken || moved ? asked_.erase(it) : std::next(it);
        }
    }
    // Into the panel state: the open requests as PanelState::adopt, and the serial.
    void report(PanelState& s, size_t params) const {
        if (!asked_.empty()) {
            s.adopt.assign(params, std::numeric_limits<float>::quiet_NaN());
            for (auto& [i, a] : asked_) s.adopt[size_t(i)] = a.value;
        }
        s.adopt_serial = serial_;
    }

private:
    struct Asked {
        float value = 0, was = 0;   // asked for; the host's value when first asked
    };
    std::map<int, Asked> asked_;
    uint32_t serial_ = 0;
};

// The settings a machine's own firmware took from its keys (the RMX16, DMX 15-80 and DN780 type
// on the unit's keys and read the result back), offered to the host as PanelState::adopt. The
// host's own value wins: if the host moves an offered parameter itself (automation, a preset)
// before the plugin has taken the offer, the offer is withdrawn, or the plugin would put the key's
// setting back over the host's when it comes to adopt. All on the control thread.
//
//   set_params():  offer_.host_set(v);
//   panel():       ... s.adopt and s.adopt_serial from the firmware ...; offer_.report(s);
class FirmwareOffer {
public:
    // The host's values have arrived.
    void host_set(const std::vector<float>& host) {
        host_ = host;
        if (serial_ != 0 && serial_ != withdrawn_ && moved()) withdrawn_ = serial_;
    }
    // The firmware's offer, filled in: a new one is noted with what the host held then; a
    // withdrawn one goes out empty (the serial still moves on, so the plugin sees it once).
    void report(PanelState& s) {
        if (s.adopt_serial != serial_) {
            serial_ = s.adopt_serial;
            offered_ = s.adopt;
            was_ = host_;
        }
        if (serial_ != 0 && serial_ == withdrawn_) s.adopt.clear();
    }

private:
    bool moved() const {
        for (size_t i = 0; i < offered_.size() && i < host_.size() && i < was_.size(); i++) {
            if (std::isnan(offered_[i])) continue;
            if (std::abs(host_[i] - was_[i]) > 1e-4f && std::abs(host_[i] - offered_[i]) > 1e-4f) return true;
        }
        return false;
    }
    std::vector<float> host_, was_, offered_;
    uint32_t serial_ = 0, withdrawn_ = 0;
};

}  // namespace kit
