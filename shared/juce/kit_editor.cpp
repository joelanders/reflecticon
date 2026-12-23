#include "kit_editor.hpp"
#include <limits>
#include "../core/routing.hpp"

namespace kit {

namespace {
const juce::Colour kBg{0xff1d1f22}, kBox{0xff25282c}, kText{0xffe6e6e6}, kDim{0xff7a7d82},
    kAccent{0xffd9a441};
constexpr int kW = 560, kRowH = 30, kPad = 16, kNameW = 150, kReadW = 130;
// grouped controls: boxes kBoxW wide, kGap apart; the shared controls in columns as wide below
constexpr int kBoxW = 520, kGap = 16, kBoxHead = 28, kBoxFoot = 8, kBoxNameW = 104, kBoxInset = 10, kSubH = 18;
constexpr int kSoftNameW = 170;   // the name column of a box with soft rows: the machine's names are longer
constexpr float kPanelPxPerMm = 2.4f;   // the hardware panel's scale (a 19" face is ~1160 px)
float panelScale(const kit::PanelLayout& L) { return L.px_per_mm > 0 ? L.px_per_mm : kPanelPxPerMm; }   // a 1U panel asks for more
// The hardware view: the panel runs to the window's top and sides, a rule under it, then the bar (the
// plugin's name, Mix, the presets, the ROMs button, the mode button) kBarTop below it and kBarH tall,
// the status line under that. The name in the bar is kBarTitle points; the easy view's heading kTitle.
constexpr int kBarTop = 10, kBarH = 28, kModeW = 140, kPresetsW = 320;
constexpr float kTitle = 22.0f, kBarTitle = 17.0f;
const juce::Colour kRule{0xff3a3e43};   // the boxes' outline
constexpr int kPagesH = 30, kPageW = 120;   // the page buttons (Info::pages)
// The tallest an easy-controls window may be, in points: a 14-inch MacBook Pro's screen (1512 x
// 982) shows 947 below the menu bar, and a plugin window's title bar takes about 28 of that; 900
// leaves the rest for the Dock's edge. Three columns of kBoxW3 fit its 1512 width.
constexpr int kMaxEditorH = 900, kBoxW3 = 482;
// Info::units, the strip: its inset, the gap between its lines, a card's height, the routing drawing's width
constexpr int kStripInset = 6, kStripGap = 4, kCardH = 38, kRoutingW = 220, kRestPerLine = 3;

// The arrow keys: beside a list of at least kStepItems (shorter lists are quick to open), kStepW
// wide each
constexpr int kStepItems = 20, kStepW = 22;
// The mouse wheel over a list (StepCombo): what JUCE reports for one notch, where its size is fixed
// (Windows: WHEEL_DELTA; Linux: a wheel button press); macOS scales a notch from a tenth of a
// line to several by the wheel's speed, so there each notch is one item. A trackpad: an item
// every 48 points of scroll (JUCE reports 0.5/256 a point).
#if JUCE_WINDOWS
constexpr float kWheelNotch = 0.5f * 120.0f / 256.0f;
#else
constexpr float kWheelNotch = 50.0f / 256.0f;
#endif
constexpr float kTrackpadItem = 48.0f * 0.5f / 256.0f;
// A list's menu: in its columns (StepCombo::arrange), rows no shorter than kDenseRow, so a bank of 50 and
// its heading fit a 14-inch MacBook Pro's screen above the Dock; a list without columns too long for the
// screen in up to kMaxColumns even ones of JUCE's (ListLook)
constexpr int kDenseRow = 16, kMaxColumns = 7;

// Dims a control a program does not use, by its colours. Not Component::setAlpha: that paints the
// component through a transparency layer of its own, and the SP2016's 80 unused rows made one full
// repaint of the window take seconds.
constexpr float kDimAlpha = 0.4f;
void dimControl(juce::Component& c, bool dim) {
    static const int ids[] = {
        juce::Slider::thumbColourId,        juce::Slider::trackColourId,        juce::Slider::backgroundColourId,
        juce::ComboBox::backgroundColourId, juce::ComboBox::textColourId,       juce::ComboBox::outlineColourId,
        juce::ComboBox::arrowColourId,      juce::TextButton::buttonColourId,   juce::TextButton::textColourOffId,
        juce::ToggleButton::textColourId,   juce::ToggleButton::tickColourId,   juce::ToggleButton::tickDisabledColourId,
    };
    auto& lf = c.getLookAndFeel();
    for (int id : ids) {
        if (!lf.isColourSpecified(id)) continue;
        if (!dim) c.removeColour(id);
        else if (id == juce::Slider::thumbColourId)   // opaque, or the track shows through the thumb
            c.setColour(id, lf.findColour(id).interpolatedWith(kBox, 1.0f - kDimAlpha));
        else c.setColour(id, lf.findColour(id).withMultipliedAlpha(kDimAlpha));
    }
}

// A routing (Readouts::routing, shared/core/routing.hpp) drawn to fit r: each lane's input and output labels (shared
// ones once, forking and joining), a box per processor (its tags; dimmed while all its units are silenced, outlined
// while its card is marked), the wires with arrows; series left to right, side by side stacked, a feedback loop
// under what it goes round.
namespace draw {
constexpr float kBw = 34, kBh = 22, kLetter = 12, kLead = 13, kVGap = 6, kLoop = 9, kFork = 9, kLaneGap = 6, kHead = 5;
struct Size {
    float w = 0, up = 0, down = 0;   // width; above and below the line through it
};
inline float boxW(const kit::routing::Node& n) { return kBw + kLetter * float(std::max<size_t>(1, n.units.size()) - 1); }
inline Size measure(const kit::routing::Node& n) {
    using N = kit::routing::Node;
    Size s;
    switch (n.kind) {
    case N::Box: s = {boxW(n), kBh / 2, kBh / 2}; break;
    case N::Series:
        for (size_t k = 0; k < n.kids.size(); k++) {
            const Size c = measure(n.kids[k]);
            s.w += c.w + (k ? kLead : 0), s.up = std::max(s.up, c.up), s.down = std::max(s.down, c.down);
        }
        break;
    case N::Parallel: {
        float h = 0;
        for (size_t k = 0; k < n.kids.size(); k++) {
            const Size c = measure(n.kids[k]);
            s.w = std::max(s.w, c.w), h += c.up + c.down + (k ? kVGap : 0);
        }
        s.w += 2 * (kFork + kLead), s.up = s.down = h / 2;
        break;
    }
    case N::Loop: {
        const Size c = measure(n.kids[0]);
        s = {c.w + 2 * kLead, c.up, c.down + kLoop + 2};
        break;
    }
    }
    return s;
}
struct Pen {
    juce::Graphics& g;
    const std::vector<juce::String>& tags;   // the cards' tags, in order
    const std::vector<bool>& silent;
    int marked;
    void seg(juce::Point<float> a, juce::Point<float> b) {
        g.setColour(kDim);
        g.drawLine({a, b}, 1.5f);
    }
    void arrow(juce::Point<float> a, juce::Point<float> b) {
        seg(a, b);
        const auto d = (b - a) / std::max(1.0f, a.getDistanceFrom(b));
        const juce::Point<float> nrm{-d.y, d.x};
        juce::Path p;
        p.addTriangle(b, b - d * kHead * 1.4f + nrm * kHead, b - d * kHead * 1.4f - nrm * kHead);
        g.fillPath(p);
    }
    void box(const kit::routing::Node& n, juce::Rectangle<float> b) {
        bool dim = true, mark = false;
        for (char ch : n.units)
            for (size_t k = 0; k < tags.size(); k++)
                if (tags[k] == juce::String::charToString(ch)) {
                    dim = dim && k < silent.size() && silent[k];
                    mark = mark || int(k) == marked;
                }
        g.setColour(dim ? kBox : juce::Colour(0xff34373c));
        g.fillRoundedRectangle(b, 4.0f);
        g.setColour(dim ? kDim.withAlpha(0.5f) : mark ? kAccent : kAccent.withAlpha(0.55f));
        g.drawRoundedRectangle(b.reduced(0.75f), 4.0f, mark ? 2.0f : 1.5f);
        g.setColour(kText.withAlpha(dim ? 0.35f : 1.0f));
        g.drawText(juce::String(n.units), b, juce::Justification::centred);
    }
    // n drawn from x along the line at y: its input at (x, y), its output at (x + width, y)
    void node(const kit::routing::Node& n, float x, float y) {
        using N = kit::routing::Node;
        const Size s = measure(n);
        switch (n.kind) {
        case N::Box: box(n, {x, y - kBh / 2, s.w, kBh}); break;
        case N::Series:
            for (size_t k = 0; k < n.kids.size(); k++) {
                const float w = measure(n.kids[k]).w;
                node(n.kids[k], x, y);
                x += w;
                if (k + 1 < n.kids.size()) arrow({x, y}, {x + kLead, y}), x += kLead;
            }
            break;
        case N::Parallel: {
            float top = y - s.up;
            const float fx = x + kFork, jx = x + s.w - kFork;
            std::vector<float> ys;
            for (size_t k = 0; k < n.kids.size(); k++) {
                const Size c = measure(n.kids[k]);
                const float ky = top + c.up;
                ys.push_back(ky);
                node(n.kids[k], fx + kLead, ky);
                arrow({fx, ky}, {fx + kLead, ky});
                seg({fx + kLead + c.w, ky}, {jx, ky});
                top += c.up + c.down + kVGap;
            }
            seg({x, y}, {fx, y});
            seg({fx, ys.front()}, {fx, ys.back()});
            seg({jx, ys.front()}, {jx, ys.back()});
            seg({jx, y}, {x + s.w, y});
            break;
        }
        case N::Loop: {
            const Size c = measure(n.kids[0]);
            node(n.kids[0], x + kLead, y);
            seg({x, y}, {x + kLead, y});
            seg({x + kLead + c.w, y}, {x + s.w, y});
            const float ly = y + c.down + kLoop, ox = x + s.w - kLead / 2, ix = x + kLead / 2;
            seg({ox, y}, {ox, ly});
            seg({ox, ly}, {ix, ly});
            arrow({ix, ly}, {ix, y + 2.0f});
            break;
        }
        }
    }
};
}  // namespace draw

void drawRouting(juce::Graphics& g, juce::Rectangle<float> r, const std::vector<kit::routing::Lane>& lanes,
                 const std::vector<juce::String>& tags, const std::vector<bool>& silent, int marked) {
    if (lanes.empty()) return;
    const juce::Font font(juce::FontOptions(13.0f, juce::Font::bold));
    float inW = 0, outW = 0, bodyW = 0, h = 0;
    std::vector<draw::Size> sz;
    for (auto& l : lanes) {
        sz.push_back(draw::measure(l.body));
        inW = std::max(inW, float(juce::GlyphArrangement::getStringWidthInt(font, juce::String(l.in))) + 4);
        outW = std::max(outW, float(juce::GlyphArrangement::getStringWidthInt(font, juce::String(l.out))) + 4);
        bodyW = std::max(bodyW, sz.back().w);
        h += sz.back().up + sz.back().down;
    }
    h += draw::kLaneGap * float(lanes.size() - 1);
    // a shared label stands once, its lanes forking from it or joining into it: room for the fork
    auto shared = [&](bool in) {
        for (size_t a = 0; a < lanes.size(); a++)
            for (size_t b = a + 1; b < lanes.size(); b++)
                if ((in ? lanes[a].in : lanes[a].out) == (in ? lanes[b].in : lanes[b].out)) return true;
        return false;
    };
    const float forkIn = shared(true) ? draw::kFork : 0, forkOut = shared(false) ? draw::kFork : 0;
    const float w = inW + forkIn + draw::kLead + bodyW + draw::kLead + forkOut + outW;
    const float scale = std::min({1.0f, r.getWidth() / w, r.getHeight() / h});
    juce::Graphics::ScopedSaveState keep(g);
    g.addTransform(juce::AffineTransform::scale(scale).translated(r.getCentreX() - w * scale / 2, r.getCentreY() - h * scale / 2));
    g.setFont(font);
    draw::Pen pen{g, tags, silent, marked};
    std::vector<float> ys;
    float top = 0;
    for (size_t k = 0; k < lanes.size(); k++) ys.push_back(top + sz[k].up), top += sz[k].up + sz[k].down + draw::kLaneGap;
    const float bx = inW + forkIn + draw::kLead, ox = w - outW;
    for (size_t k = 0; k < lanes.size(); k++) {
        const float y = ys[k], x = bx + (bodyW - sz[k].w) / 2;
        pen.node(lanes[k].body, x, y);
        pen.arrow({inW + forkIn, y}, {x, y});
        pen.arrow({x + sz[k].w, y}, {ox - forkOut, y});
    }
    // the labels: each once, at the middle of its lanes, wired to them
    auto labels = [&](bool in) {
        std::vector<bool> done(lanes.size(), false);
        for (size_t k = 0; k < lanes.size(); k++) {
            if (done[k]) continue;
            const std::string& t = in ? lanes[k].in : lanes[k].out;
            float lo = ys[k], hi = ys[k];
            for (size_t j = k; j < lanes.size(); j++)
                if ((in ? lanes[j].in : lanes[j].out) == t) done[j] = true, lo = std::min(lo, ys[j]), hi = std::max(hi, ys[j]);
            const float mid = (lo + hi) / 2, x = in ? inW : ox - forkOut;
            if (hi > lo) {
                pen.seg({x + (in ? forkIn : 0), lo}, {x + (in ? forkIn : 0), hi});
                pen.seg(in ? juce::Point<float>{x, mid} : juce::Point<float>{x, mid}, {x + (in ? forkIn : forkOut), mid});
            } else if (in ? forkIn > 0 : forkOut > 0) {
                pen.seg({x, mid}, {x + (in ? forkIn : forkOut), mid});
            }
            g.setColour(kDim);
            g.drawText(juce::String(t), juce::Rectangle<float>(in ? 0 : ox, mid - 8, in ? inW - 2 : outW, 16),
                       in ? juce::Justification::centredRight : juce::Justification::centredLeft);
        }
    };
    labels(true);
    labels(false);
}

// A row placed in r: its name nameW wide, its readout readW (0: none), its control between (a long list's arrows
// at its right end)
void placeIn(juce::Label& name, juce::Label& readout, juce::Component& control, juce::Component* prev, juce::Component* next,
             juce::Rectangle<int> r, int nameW, int readW) {
    name.setBounds(r.removeFromLeft(nameW));
    readout.setBounds(readW > 0 ? r.removeFromRight(readW) : juce::Rectangle<int>());
    auto c = r.reduced(4, 3);
    if (prev && next && prev->isVisible()) {
        auto a = c.removeFromRight(2 * kStepW + 2);
        c.removeFromRight(4);
        prev->setBounds(a.removeFromLeft(kStepW));
        a.removeFromLeft(2);
        next->setBounds(a);
    }
    control.setBounds(c);
}
}  // namespace

// Info::units: behind the strip's rows (it takes no clicks itself): a card per processor (its label, a button to its
// first page; a note where its program's list is not shown; its Bypass and Solo, the parameters' own switches) and
// the routing drawn
struct Editor::Strip : juce::Component {
    struct Card {
        juce::TextButton label, bypass{"Bypass"}, solo{"Solo"};
        juce::Label note;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> ba, sa;
        juce::RangedAudioParameter *bypassP = nullptr, *soloP = nullptr;
        int bypassRow = -1, soloRow = -1, runsRow = -1;
        juce::String tag;
        juce::Rectangle<int> box;   // in the strip
    };
    std::vector<std::unique_ptr<Card>> cards;
    std::string line;                          // Readouts::routing drawn
    std::vector<kit::routing::Lane> lanes;
    juce::Rectangle<int> drawing;              // in the strip
    int marked = -1;
    std::vector<bool> silent;
    void paint(juce::Graphics& g) override {
        for (size_t k = 0; k < cards.size(); k++) {
            const auto r = cards[k]->box.toFloat();
            g.setColour(juce::Colour(0xff2c2f34));
            g.fillRoundedRectangle(r, 5.0f);
            g.setColour(int(k) == marked ? kAccent.withAlpha(0.8f) : juce::Colour(0xff3a3e43));
            g.drawRoundedRectangle(r.reduced(0.5f), 5.0f, int(k) == marked ? 1.5f : 1.0f);
        }
        std::vector<juce::String> tags;
        for (auto& c : cards) tags.push_back(c->tag);
        drawRouting(g, drawing.toFloat(), lanes, tags, silent, marked);
    }
};

void StepCombo::step(int n) {
    const int count = getNumItems();
    if (count == 0 || n == 0) return;
    const int dir = n > 0 ? 1 : -1;
    int at = getSelectedItemIndex();
    if (at < 0) at = dir > 0 ? -1 : count;
    for (int left = std::abs(n); left > 0; left--) {
        int k = at + dir;
        while (k >= 0 && k < count && !isItemEnabled(getItemId(k))) k += dir;
        if (k < 0 || k >= count) break;   // the end: no further, and no wrapping round
        at = k;
    }
    if (at >= 0 && at < count && at != getSelectedItemIndex()) setSelectedItemIndex(at, juce::sendNotificationSync);
}

void StepCombo::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (isPopupActive() || !isEnabled() || e.eventComponent != this || w.deltaY == 0.0f) {
        juce::ComboBox::mouseWheelMove(e, w);   // its own wheel is off: this hands the event on
        return;
    }
    if (w.isInertial) return;   // a trackpad coasting on
    const auto now = juce::Time::getMillisecondCounter();
    if (now - wheelAt_ > 400 || (wheel_ != 0.0f && (wheel_ > 0.0f) != (w.deltaY > 0.0f))) wheel_ = 0.0f;   // a new turn, or back
    wheelAt_ = now;
    int n = 0;   // items on; turning the wheel down (deltaY < 0) goes down the list, as JUCE's own does
#if JUCE_MAC
    if (!w.isSmooth) n = w.deltaY < 0.0f ? 1 : -1;
    else
#endif
    {
        wheel_ += w.deltaY;
        const float item = w.isSmooth ? kTrackpadItem : kWheelNotch;
        while (wheel_ >= item * 0.999f) wheel_ -= item, n--;
        while (wheel_ <= -item * 0.999f) wheel_ += item, n++;
    }
    if (n != 0) onStep ? onStep(n) : step(n);
}

void StepCombo::fill(const std::vector<std::string>& names, const Columns& columns, int tail, const Columns& heads) {
    clear(juce::dontSendNotification);
    groups_.clear();
    widths_.clear();
    tail_ = tail, row_ = 0;
    const bool cols = columns.size() == names.size() && !names.empty();
    std::vector<size_t> order;   // the items gathered under their headings (kit::grouped); their ids stay k + 1
    if (cols) order = grouped(columns, heads);
    else
        for (size_t k = 0; k < names.size(); k++) order.push_back(k);
    for (size_t at = 0; at < order.size(); at++) {
        const size_t k = order[at];
        if (cols && (at == 0 || columns[k] != columns[order[at - 1]])) {   // a group starts, under its heading
            groups_.push_back({getNumItems(), 0, juce::String::fromUTF8(columns[k].c_str())});
            if (groups_.back().heading.isNotEmpty()) getRootMenu()->addSectionHeader(groups_.back().heading);
        }
        if (names[k].empty()) continue;   // as ComboBox::addItem leaves it out
        addItem(juce::String::fromUTF8(names[k].c_str()), int(k) + 1);
        if (cols) groups_.back().count++;
    }
}

void StepCombo::arrange(int free_w, int free_h) {
    row_ = 0;
    const int count = getNumItems();
    // groups left from an earlier fill (clear() keeps them) no longer describe the items: drop them
    if (count == 0 || (!groups_.empty() && groups_.back().first + groups_.back().count > count)) groups_.clear(), widths_.clear();
    int normal = getHeight() - 2;   // as the look sizes a row: the box's text label (LookAndFeel_V4::positionComboBoxText)
    for (auto* c : getChildren())
        if (auto* l = dynamic_cast<juce::Label*>(c)) normal = l->getHeight();
    const int room_h = free_h - 24 - 2 * 2, room_w = free_w - 24;   // JUCE's margin; the menu's border, 2 pt a side
    const int dense = std::min(kDenseRow, normal);
    std::vector<Group> even;   // a list without columns too tall for the screen: even ones, no headings
    if (groups_.empty()) {
        if (count == 0 || (count + tail_) * normal <= room_h) {   // one column, as JUCE lays it out
            for (juce::PopupMenu::MenuItemIterator it(*getRootMenu()); it.next();) it.getItem().shouldBreakAfter = false;
            return;
        }
        const int cols = ((count + tail_) * normal + room_h - 1) / room_h, per = (count + cols - 1) / cols;
        for (int k = 0; k < count; k += per) even.push_back({k, std::min(per, count - k), {}});
    }
    auto& gs = even.empty() ? groups_ : even;
    auto font = getLookAndFeel().getPopupMenuFont();
    const float full = font.getHeight();
    if (int(widths_.size()) != count) {   // measured once: widths scale with the font's height
        widths_.clear();
        for (int k = 0; k < count; k++) widths_.push_back(juce::GlyphArrangement::getStringWidth(font, getItemText(k)));
    }
    for (auto& g : gs)
        if (g.text < 0) {
            g.text = 0;
            for (int k = g.first; k < g.first + g.count; k++) g.text = std::max(g.text, widths_[size_t(k)]);
            g.head = juce::GlyphArrangement::getStringWidth(font.boldened(), g.heading);
        }
    auto rows = [&](const Group& g) { return g.count + (g.heading.isNotEmpty() ? 1 : 0); };
    // the menu's width with rows h tall, its columns starting at the groups (of `of`, else gs) `starts` marks
    auto width = [&](int h, const std::vector<bool>& starts, const std::vector<Group>& of = {}) {
        const auto& G = of.empty() ? gs : of;
        const float scale = std::min(full, float(h) / 1.3f) / full;   // the font the look shrinks to fit the row
        float total = 0, col = 0;
        for (size_t g = 0; g < G.size(); g++) {
            if (starts[g]) total += col, col = 0;
            const float item = G[g].text * scale + float(2 * h), head = (G[g].head * scale + float(2 * h)) * 1.125f;
            col = std::max({col, item + 4.0f, G[g].heading.isNotEmpty() ? head + 4.0f : 0.0f});
        }
        return std::max(float(getWidth()), total + col);   // no narrower than the box
    };
    std::vector<bool> starts(gs.size(), true), best;
    std::vector<Group> laid;   // the groups as the columns take them
    int tallest = 0;
    for (size_t g = 0; g < gs.size(); g++) tallest = std::max(tallest, rows(gs[g]) + (g + 1 == gs.size() ? tail_ : 0));
    // the rows a column holds at row height h: a row spare, as JUCE's menu comes out a few points shorter than room_h
    // (a column of room_h / h rows scrolls by its last)
    auto cap_at = [&](int h) { return std::max(1, room_h / h - 1); };
    // a group to a column, at the tallest rows that fit the screen's height and width
    for (int h = normal; h >= dense && best.empty(); h--)
        if (tallest <= cap_at(h) && width(h, starts) <= float(room_w)) best = starts, row_ = h, laid = gs;
    // else groups stacked: as many to a column as its height takes, at the tallest rows that fit the width; a group
    // taller than a column starts one and runs on at the top of the next (its heading once)
    for (int h = normal; h >= dense && best.empty(); h--) {
        const int cap = cap_at(h);
        std::vector<Group> ps;
        std::vector<bool> st;
        int used = 0;
        for (size_t g = 0; g < gs.size(); g++) {
            const int tail = g + 1 == gs.size() ? tail_ : 0, r = rows(gs[g]) + tail;
            if (r <= cap) {
                st.push_back(g == 0 || used + r > cap);
                used = st.back() ? r : used + r;
                ps.push_back(gs[g]);
                continue;
            }
            for (int at = gs[g].first, left = gs[g].count; left > 0;) {
                Group piece = gs[g];
                if (at != gs[g].first) piece.heading = {};
                piece.first = at, piece.count = std::min(left, cap - (piece.heading.isNotEmpty() ? 1 : 0));
                at += piece.count, left -= piece.count;
                ps.push_back(piece), st.push_back(true);
                used = rows(piece) + (left == 0 ? tail : 0);
            }
        }
        if (width(h, st, ps) <= float(room_w) || h == dense) best = st, row_ = h, laid = ps;
    }
    // the breaks: after each column's last item
    std::vector<bool> breakAfter(size_t(getNumItems()), false);
    for (size_t g = 1; g < laid.size(); g++)
        if (best[g] && laid[g].first > 0) breakAfter[size_t(laid[g].first - 1)] = true;
    int k = 0;
    for (juce::PopupMenu::MenuItemIterator it(*getRootMenu()); it.next();) {
        auto& item = it.getItem();
        item.shouldBreakAfter = false;
        if (item.itemID != 0 && !item.isSectionHeader && !item.isSeparator && k < int(breakAfter.size())) item.shouldBreakAfter = breakAfter[size_t(k++)];
    }
}

void StepCombo::showPopup() {
    if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds())) {
        // the screen's free area in the menu's own points, as JUCE lays it out (scaled with the window)
        const float scale = juce::Component::getApproximateScaleFactorForComponent(this);
        arrange(juce::roundToInt(float(d->userArea.getWidth()) / scale), juce::roundToInt(float(d->userArea.getHeight()) / scale));
    }
    juce::ComboBox::showPopup();
}

// The menu's window kept out of the accessibility tree. JUCE's menu highlights its first item when an accessibility
// client focuses the window while no item is highlighted (MenuWindow's focus action, selectNextItem), as happens
// between rows: in Live the highlight jumped back to the first preset while the mouse moved, and went to the row
// under it only once the mouse stopped. Hovering, clicking and the arrow keys work as before. The cost: screen
// readers (VoiceOver) cannot read these menus; the boxes themselves stay readable. Not confirmed in Live yet.
void ListLook::preparePopupMenuWindow(juce::Component& window) {
    LookAndFeel_V4::preparePopupMenuWindow(window);
    window.setAccessible(false);
}

juce::PopupMenu::Options ListLook::getOptionsForComboBoxPopupMenu(juce::ComboBox& box, juce::Label& label) {
    auto o = LookAndFeel_V4::getOptionsForComboBoxPopupMenu(box, label).withMaximumNumColumns(kMaxColumns);
    // laid out in columns: the menu placed whole on the screen, not slid to line its ticked item up with the box
    // (as JUCE does for one column, scrolling the rest)
    if (auto* list = dynamic_cast<StepCombo*>(&box); list && list->menuRow() > 0)
        o = o.withStandardItemHeight(list->menuRow()).withItemThatMustBeVisible(0);
    return o;
}

void ListLook::getIdealPopupMenuSectionHeaderSizeWithOptions(const juce::String& text, int standardMenuItemHeight, int& idealWidth,
                                                             int& idealHeight, const juce::PopupMenu::Options& options) {
    // JUCE passes -1 here, so the heading sized at the full font; one row tall, as arrange() counts it
    (void)standardMenuItemHeight;
    getIdealPopupMenuItemSizeWithOptions(text, false, options.getStandardItemHeight(), idealWidth, idealHeight, options);
    idealWidth += idealWidth / 8;   // bold
}

void ListLook::drawPopupMenuSectionHeaderWithOptions(juce::Graphics& g, const juce::Rectangle<int>& area, const juce::String& name,
                                                     const juce::PopupMenu::Options&) {
    // the font and left edge LookAndFeel_V4 gives an item's text in a row this tall, bold
    const float h = float(area.getHeight() - 2) / 1.3f;
    auto font = getPopupMenuFont();
    if (font.getHeight() > h) font.setHeight(h);
    g.setFont(font.boldened());
    g.setColour(findColour(juce::PopupMenu::headerTextColourId));
    const int left = 1 + std::min(5, area.getWidth() / 20) + juce::roundToInt(h);
    g.drawFittedText(name, area.withTrimmedLeft(left).withTrimmedRight(4), juce::Justification::centredLeft, 1);
}

StepButton::StepButton(juce::ComboBox& list, int d) : juce::Button(d < 0 ? "previous" : "next"), dir(d), list_(list) {
    setWantsKeyboardFocus(false);
}

void StepButton::paintButton(juce::Graphics& g, bool over, bool down) {
    // the list's box and arrow, as LookAndFeel_V4 draws a ComboBox (3 pt corners, a 2 pt chevron)
    const auto r = getLocalBounds().toFloat();
    auto bg = list_.findColour(juce::ComboBox::backgroundColourId);
    if (isEnabled() && (over || down)) bg = bg.brighter(down ? 0.35f : 0.18f);
    g.setColour(bg);
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(list_.findColour(juce::ComboBox::outlineColourId));
    g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1.0f);
    const float cx = r.getCentreX(), cy = r.getCentreY(), dx = 2.5f * float(dir), dy = 3.5f;
    juce::Path p;
    p.startNewSubPath(cx - dx, cy - dy);
    p.lineTo(cx + dx, cy);
    p.lineTo(cx - dx, cy + dy);
    auto arrow = list_.findColour(juce::ComboBox::arrowColourId);
    g.setColour(isEnabled() ? arrow : arrow.withMultipliedAlpha(0.3f));
    g.strokePath(p, juce::PathStrokeType(2.0f));
}

Editor::Editor(Processor& p) : AudioProcessorEditor(p), proc_(p) {
    const auto& info = proc_.info();
    setLookAndFeel(&look_);
    auto& lf = look_;
    lf.setColour(juce::PopupMenu::headerTextColourId, kAccent);
    lf.setColour(juce::Slider::thumbColourId, kAccent);
    lf.setColour(juce::Slider::trackColourId, kAccent.withAlpha(0.6f));
    lf.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff34373c));
    lf.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff2a2d31));
    lf.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff3c4045));
    lf.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2a2d31));

    title_.setText(info.name, juce::dontSendNotification);
    title_.setFont(juce::FontOptions(kTitle, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(title_);


    for (auto& g : info.groups) groups_.push_back(juce::String(g));
    for (auto& prm : info.params) {
        auto r = std::make_unique<Row>();
        if (!prm.group.empty()) {
            const juce::String g(prm.group);
            auto at = std::find(groups_.begin(), groups_.end(), g);
            r->group = int(at - groups_.begin());
            r->pos = prm.group_pos;
            r->section = r->baseSection = juce::String(prm.section);
            if (at == groups_.end()) groups_.push_back(g);
        }
        r->name0 = r->group >= 0 && !prm.short_name.empty() ? prm.short_name : prm.name;
        r->name.setText(r->name0, juce::dontSendNotification);
        r->soft = prm.soft;
        r->name.setColour(juce::Label::textColourId, kText);
        r->readout.setColour(juce::Label::textColourId, kAccent);
        r->readout.setJustificationType(juce::Justification::centredRight);
        r->readout.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        addAndMakeVisible(r->name);
        addAndMakeVisible(r->readout);
        if (prm.kind == Param::Choice) {
            r->combo = std::make_unique<StepCombo>();
            r->combo->fill(prm.choices, prm.choice_columns, 0, proc_.info().column_order);
            r->ca = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.params, prm.id, *r->combo);
            r->steps = r->combo->getNumItems() >= kStepItems;
        } else if (prm.kind == Param::Bool && prm.momentary) {
            r->push = std::make_unique<juce::TextButton>(prm.button.empty() ? prm.name : prm.button);
            r->momentary = std::make_unique<Momentary>();
            r->momentary->param = proc_.params.getParameter(prm.id);
            r->push->onStateChange = [b = r->push.get(), m = r->momentary.get()] { b->isDown() ? m->down() : m->up(); };
        } else if (prm.kind == Param::Bool) {
            r->toggle = std::make_unique<juce::ToggleButton>();
            r->ba = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc_.params, prm.id, *r->toggle);
        } else {
            r->slider = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
            r->sa = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc_.params, prm.id, *r->slider);
            if (prm.no_default) r->slider->setDoubleClickReturnValue(false, 0.0);   // after the attachment, which sets it
            r->fullRange = r->slider->getNormalisableRange();
            r->named = std::make_unique<StepCombo>();
            r->named->setTooltip(prm.help);
            r->named->onChange = [this, row = r.get(), id = prm.id, lo = prm.min] {
                auto* p = dynamic_cast<juce::RangedAudioParameter*>(proc_.params.getParameter(id));
                const int k = row->named->getSelectedId() - 1;
                if (!p || k < 0) return;
                // the plain value the name stands for: Readouts::Choice::values, or min + its place
                const float plain = k < int(row->valuesShown.size()) ? row->valuesShown[size_t(k)] : lo + float(k);
                const float v = p->convertTo0to1(plain);
                if (std::abs(v - p->getValue()) < 1e-6f) return;
                p->beginChangeGesture();
                p->setValueNotifyingHost(v);
                p->endChangeGesture();
            };
            addChildComponent(*r->named);
        }
        addAndMakeVisible(r->control());
        if (StepCombo* list = r->combo ? r->combo.get() : r->named.get()) {   // its arrow keys, shown while it is long
            r->prev = std::make_unique<StepButton>(*list, -1);
            r->next = std::make_unique<StepButton>(*list, 1);
            for (auto* b : {r->prev.get(), r->next.get()}) {
                b->onClick = [list, d = b->dir] { list->step(d); };
                b->setTooltip(b->dir < 0 ? "The item above in the list (the mouse wheel over the list steps too)"
                                         : "The item below in the list (the mouse wheel over the list steps too)");
                addChildComponent(*b);
            }
        }
        if (prm.tempo_sync) {
            r->sync = std::make_unique<StepCombo>();
            r->sync->addItemList(Processor::syncChoices(), 1);
            r->syncA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.params, Processor::syncId(prm), *r->sync);
            r->sync->setTooltip(prm.unit == "Hz"
                                    ? "Follow the host tempo: one cycle per this note value (T triplet, D dotted), within "
                                      "the control's range. Off: the control sets it."
                                    : "Follow the host tempo: the time is this note value (T triplet, D dotted), as near as "
                                      "the control's steps and range allow. Off: the control sets it.");
            addAndMakeVisible(*r->sync);
        }
        r->name.setTooltip(prm.help);
        if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(r->control())) tc->setTooltip(prm.help);
        rows_.push_back(std::move(r));
    }
    if (!info.own_mix) {   // the kit's wet/dry, after the machine's own controls
        auto r = std::make_unique<Row>();
        r->name.setText("Mix", juce::dontSendNotification);
        r->name.setColour(juce::Label::textColourId, kText);
        r->readout.setColour(juce::Label::textColourId, kAccent);
        r->readout.setJustificationType(juce::Justification::centredRight);
        r->readout.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        r->slider = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
        r->sa = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc_.params, "mix", *r->slider);
        if (!info.mix_group.empty()) {
            auto at = std::find(groups_.begin(), groups_.end(), juce::String(info.mix_group));
            r->group = int(at - groups_.begin());
            r->pos = 1 << 20;   // last in its box
            if (at == groups_.end()) groups_.push_back(juce::String(info.mix_group));
        }
        const char* help = "Dry signal against the effect, after the machine: 100 % is the effect alone, as the hardware gives it.";
        r->name.setTooltip(help);
        r->slider->setTooltip(help);
        addAndMakeVisible(r->name);
        addAndMakeVisible(r->readout);
        addAndMakeVisible(r->control());
        rows_.push_back(std::move(r));
    }

    // pages: which boxes each shows, and the boxes' names without the page's prefix
    groupPage_.assign(groups_.size(), -1);
    groupTitle_ = groups_;
    for (size_t g = 0; g < groups_.size(); g++)
        for (size_t k = 0; k < info.pages.size(); k++) {
            const juce::String pre(info.pages[k].prefix);
            if (pre.isNotEmpty() && groups_[g].startsWith(pre)) {
                groupPage_[g] = int(k);
                groupTitle_[g] = groups_[g].substring(pre.length());
                break;
            }
        }
    groupWide_.assign(groups_.size(), false);
    for (auto& w : info.wide_groups) {
        auto at = std::find(groups_.begin(), groups_.end(), juce::String(w));
        if (at != groups_.end()) groupWide_[size_t(at - groups_.begin())] = true;
    }
    // Info::units: the strip's cards, behind its rows
    const auto& units = info.units;
    if (auto at = std::find(groups_.begin(), groups_.end(), juce::String(units.group)); !units.units.empty() && at != groups_.end()) {
        stripGroup_ = int(at - groups_.begin());
        strip_ = std::make_unique<Strip>();
        strip_->setInterceptsMouseClicks(false, true);
        for (size_t k = 0; k < units.units.size(); k++) {
            const auto& u = units.units[k];
            auto c = std::make_unique<Strip::Card>();
            c->tag = juce::String(u.tag);
            c->label.setButtonText(juce::String(u.label));
            c->label.setTooltip("Show " + juce::String(u.label) + "'s page");
            c->label.onClick = [this, page = u.page] {
                if (page >= 0) setPage(page);
            };
            c->note.setColour(juce::Label::textColourId, kDim);
            c->note.setJustificationType(juce::Justification::centredLeft);
            for (size_t i = 0; i < info.params.size(); i++) {
                const auto& prm = info.params[i];
                if (prm.id == u.runs) rows_[i]->unit = int(k), c->runsRow = int(i);
                juce::TextButton* b = prm.id == u.bypass ? &c->bypass : prm.id == u.solo ? &c->solo : nullptr;
                if (!b) continue;
                (b == &c->bypass ? c->bypassRow : c->soloRow) = int(i);
                rows_[i]->stripOnly = true;
                b->setClickingTogglesState(true);
                b->setTooltip(prm.help);
                b->setColour(juce::TextButton::buttonOnColourId, b == &c->bypass ? juce::Colour(0xffc2573f) : kAccent.withAlpha(0.85f));
                b->setColour(juce::TextButton::textColourOnId, kBg);
                (b == &c->bypass ? c->ba : c->sa) = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc_.params, prm.id, *b);
                (b == &c->bypass ? c->bypassP : c->soloP) = dynamic_cast<juce::RangedAudioParameter*>(proc_.params.getParameter(prm.id));
            }
            for (juce::Component* b : {static_cast<juce::Component*>(&c->label), static_cast<juce::Component*>(&c->bypass),
                                       static_cast<juce::Component*>(&c->solo), static_cast<juce::Component*>(&c->note)})
                strip_->addAndMakeVisible(*b);
            strip_->cards.push_back(std::move(c));
        }
        addChildComponent(*strip_);
        strip_->toBack();
    }

    for (size_t k = 0; k < info.pages.size(); k++) {
        auto b = std::make_unique<juce::TextButton>(juce::String(info.pages[k].label));
        b->setRadioGroupId(1);
        b->setClickingTogglesState(true);
        b->setColour(juce::TextButton::buttonOnColourId, kAccent.withAlpha(0.85f));
        b->setColour(juce::TextButton::textColourOnId, kBg);
        b->setToggleState(int(k) == proc_.editorPage, juce::dontSendNotification);
        b->onClick = [this, k] { setPage(int(k)); };
        addAndMakeVisible(*b);
        pageButtons_.push_back(std::move(b));
    }

    addMenu().box.setTextWhenNoChoicesAvailable("(load the ROMs first)");
    for (auto& prm : info.params) paramPtrs_.push_back(dynamic_cast<juce::RangedAudioParameter*>(proc_.params.getParameter(prm.id)));
    romsButton_.onClick = [this] { chooseRoms(); };
    addAndMakeVisible(romsButton_);
    status_.setColour(juce::Label::textColourId, kDim);
    status_.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(status_);

    if (proc_.hasPanel()) {
        panelView_ = std::make_unique<PanelView>(proc_);
        panelView_->setTooltip(juce::String::fromUTF8(info.panel.notes.c_str()));
        addChildComponent(*panelView_);
        modeButton_.onClick = [this] { setMode(!proc_.hardwareMode()); };
        modeButton_.setTooltip("Switch between the hardware panel (the real keys, displays and LEDs) and the easy controls");
        addAndMakeVisible(modeButton_);
    }
    timerCallback();
    setResizable(true, true);   // scaled as a whole, its proportions kept (layoutSize)
    setMode(proc_.hardwareMode());
    startTimerHz(30);
}

void Editor::setMode(bool hardware) {
    proc_.setHardwareMode(hardware);
    hardware = proc_.hardwareMode();
    modeButton_.setButtonText(hardware ? "Easy controls" : "Hardware panel");
    if (panelView_) {
        panelView_->setVisible(hardware);
        if (!hardware) panelView_->releaseAll();
    }
    showRows();
    layoutSize();
}

bool Editor::groupOnPage(int g) const {
    return g < 0 || g >= int(groupPage_.size()) || groupPage_[size_t(g)] < 0 || groupPage_[size_t(g)] == proc_.editorPage;
}

bool Editor::pageHasRows(int page) const {
    for (auto& r : rows_)
        if (r->group >= 0 && r->group < int(groupPage_.size()) && groupPage_[size_t(r->group)] == page && !r->hidden) return true;
    return false;
}

bool Editor::rowShown(const Row& r) const {
    if (proc_.hardwareMode()) return &r == mixRow();   // the kit's Mix is not on any panel: it stays
    if (r.stripOnly) return false;                      // on its card
    return !r.hidden && groupOnPage(r.group);
}

void Editor::showRows() {
    for (auto& r : rows_) {
        const bool show = rowShown(*r);
        r->name.setVisible(show);
        r->readout.setVisible(show);
        r->control()->setVisible(show && !r->meter);
        if (r->named) (r->useNamed ? (juce::Component*)r->slider.get() : r->named.get())->setVisible(false);
        if (r->sync) r->sync->setVisible(show && !proc_.hardwareMode() && !r->syncGone);
        if (r->prev) {
            const bool steps = show && !r->meter && r->steps && r->list() && !proc_.hardwareMode();
            r->prev->setVisible(steps);
            r->next->setVisible(steps);
        }
    }
    if (strip_) {
        strip_->setVisible(stripShown());
        for (auto& r : rows_)   // a processor's list on its card: no name, no readout, no arrows
            if (r->unit >= 0 && stripShown()) {
                r->name.setVisible(false);
                r->readout.setVisible(false);
                if (r->prev) r->prev->setVisible(false), r->next->setVisible(false);
            }
    }
    const bool hideEmpty = proc_.info().hide_unused;
    for (size_t k = 0; k < pageButtons_.size(); k++)
        pageButtons_[k]->setVisible(!proc_.hardwareMode() && pagesShown() && (!hideEmpty || pageHasRows(int(k))));
}

void Editor::setPage(int page) {
    proc_.editorPage = std::clamp(page, 0, std::max(0, int(pageButtons_.size()) - 1));
    for (size_t k = 0; k < pageButtons_.size(); k++) pageButtons_[k]->setToggleState(int(k) == proc_.editorPage, juce::dontSendNotification);
    showRows();
    layoutSize();
}

// Info::steady_window, once a machine runs: with no ROMs the editor stays compact (the ROM button, Bypass, Mix)
bool Editor::steadyWindow() const { return proc_.info().steady_window && proc_.host().has_machine(); }

// The layout is made at a native size (one per mode) and drawn scaled to the window: the window
// keeps the native proportions, between half and three times the native size.
void Editor::layoutSize() {
    if (proc_.hardwareMode()) {
        const auto& L = proc_.info().panel;
        const int w = int(std::lround(L.width * panelScale(L))), h = int(std::lround(L.height * panelScale(L)));
        nativeW_ = w;
        nativeH_ = h + kBarTop + (hardwareTwoRows() ? kBarH + 8 : 0) + kBarH + 4 + 20 + 8;
    } else {
        const int g = int(groups_.size());
        nativeW_ = g ? 2 * kPad + columns() * boxW() + (columns() - 1) * kGap : kW;
        nativeH_ = chromeH() + easyHeight();
        if (steadyWindow()) {
            nativeW_ = std::max({nativeW_, keepW_, proc_.info().easy_min_w});
            nativeH_ = std::max({nativeH_, keepH_, proc_.info().easy_min_h});
            keepW_ = nativeW_, keepH_ = nativeH_;
        }
    }
    const float scale = std::clamp(proc_.editorScale, 0.5f, 3.0f);
    setResizeLimits(nativeW_ / 2, nativeH_ / 2, nativeW_ * 3, nativeH_ * 3);
    if (auto* c = getConstrainer()) c->setFixedAspectRatio(double(nativeW_) / double(nativeH_));
    setSize(int(std::lround(nativeW_ * scale)), int(std::lround(nativeH_ * scale)));
    resized();
}

// The hardware view's bar in one row: the name, Mix with room for a short slider, the presets, the mode
// button. Under a panel too narrow for that (the DRE-2000's remote, 170 mm) the name and the mode button
// take a row of their own above the rest.
bool Editor::hardwareTwoRows() const {
    const auto& L = proc_.info().panel;
    const int bar = int(std::lround(L.width * panelScale(L))) - 2 * kPad;
    const int need = titleW(kBarTitle) + 20 + (mixRow() ? 48 + 160 + 10 + 96 + 12 : 0) + kPresetsW + 12 + kModeW;
    return bar < need;
}

int Editor::titleW(float size) const {   // the name's width in the title label, its border included
    const juce::Font f(juce::FontOptions(size, juce::Font::bold));
    return juce::GlyphArrangement::getStringWidthInt(f, title_.getText()) + title_.getBorderSize().getLeftAndRight() + 4;
}

int Editor::chromeH() const {
    return kPad + 30 + 12 + (stripShown() ? stripH() + 12 : 0) + (pagesShown() ? kPagesH + 12 : 0) + 12 + 28 + 8 + 20 + kPad;
}

bool Editor::stripShown() const {
    if (!strip_ || proc_.hardwareMode() || !haveShown_) return false;
    for (auto& r : rows_)
        if (r->group == stripGroup_ && rowShown(*r)) return true;
    return false;
}

// the strip's rows: its first line (Units::first_line, else its first two rows), each card's program, the rest
void Editor::stripRows(std::vector<Row*>& line, std::vector<Row*>& runs, std::vector<Row*>& rest) const {
    const auto& u = proc_.info().units;
    const auto& params = proc_.info().params;
    runs.assign(strip_->cards.size(), nullptr);
    auto id = [&](const Row& r) {   // rows_ holds them in table order, the kit's Mix last
        for (size_t k = 0; k < rows_.size(); k++)
            if (rows_[k].get() == &r) return k < params.size() ? params[k].id : std::string("mix");
        return std::string();
    };
    for (auto* r : boxRows(stripGroup_)) {
        if (r->unit >= 0 && r->unit < int(runs.size())) runs[size_t(r->unit)] = r;
        else if (u.first_line.empty() ? line.size() < 2 : std::find(u.first_line.begin(), u.first_line.end(), id(*r)) != u.first_line.end())
            line.push_back(r);
        else rest.push_back(r);
    }
}

int Editor::stripH() const {
    std::vector<Row*> line, runs, rest;
    stripRows(line, runs, rest);
    const int per = std::max(1, proc_.info().units.per_row), n = int(strip_->cards.size());
    const int cardLines = (n + per - 1) / per, restLines = (int(rest.size()) + kRestPerLine - 1) / kRestPerLine;
    return 2 * kStripInset + kRowH + cardLines * (kStripGap + kCardH) + restLines * (kStripGap + kRowH);
}

void Editor::layoutStrip(juce::Rectangle<int> box) {
    stripBox_ = box;
    auto in = box.reduced(kBoxInset, kStripInset);
    std::vector<Row*> line, runs, rest;
    stripRows(line, runs, rest);
    const int per = std::max(1, proc_.info().units.per_row), n = int(strip_->cards.size()), cardLines = (n + per - 1) / per;
    auto upper = in.removeFromTop(kRowH + cardLines * (kStripGap + kCardH));
    strip_->setBounds(upper);
    const auto at = upper.getPosition();
    strip_->drawing = upper.removeFromRight(kRoutingW).translated(-at.x, -at.y);
    upper.removeFromRight(12);
    auto nameW = [](Row& r) { return juce::GlyphArrangement::getStringWidthInt(r.name.getFont(), r.name.getText()) + 12; };
    auto first = upper.removeFromTop(kRowH);   // the first line, its first row the wider
    for (size_t k = 0; k < line.size(); k++) {
        Row& r = *line[k];
        auto cell = k + 1 == line.size() ? first : first.removeFromLeft(first.getWidth() * 58 / 100);
        if (k + 1 < line.size()) first.removeFromLeft(16);
        placeIn(r.name, r.readout, *r.control(), r.prev.get(), r.next.get(), cell, nameW(r), r.list() ? 0 : 84);   // a slider says its value
    }
    const int w = (upper.getWidth() - 12 * (per - 1)) / per;
    for (int k = 0; k < n; k++) {
        if (k % per == 0) upper.removeFromTop(kStripGap);
        auto lineR = upper.withHeight(kCardH);
        auto& c = *strip_->cards[size_t(k)];
        auto cr = lineR.withX(lineR.getX() + (k % per) * (w + 12)).withWidth(k % per == per - 1 ? lineR.getRight() - (lineR.getX() + (k % per) * (w + 12)) : w);
        if (k % per == per - 1 || k + 1 == n) upper.removeFromTop(kCardH);
        c.box = cr.translated(-at.x, -at.y);
        auto inner = cr.reduced(6, 5);
        const int lw = std::max(44, juce::GlyphArrangement::getStringWidthInt(getLookAndFeel().getTextButtonFont(c.label, inner.getHeight()),
                                                                               c.label.getButtonText()) + 22);
        c.label.setBounds(inner.removeFromLeft(lw).translated(-at.x, -at.y));
        inner.removeFromLeft(6);
        c.solo.setBounds(inner.removeFromRight(52).translated(-at.x, -at.y));
        inner.removeFromRight(4);
        c.bypass.setBounds(inner.removeFromRight(66).translated(-at.x, -at.y));
        inner.removeFromRight(8);
        c.note.setBounds(inner.translated(-at.x, -at.y));
        if (Row* r = runs[size_t(k)]) r->control()->setBounds(inner);
    }
    for (size_t k = 0; k < rest.size(); k += kRestPerLine) {   // the rest across, three to a line
        in.removeFromTop(kStripGap);
        auto across = in.removeFromTop(kRowH);
        const int m = int(std::min<size_t>(kRestPerLine, rest.size() - k)), cw = (across.getWidth() - 16 * (kRestPerLine - 1)) / kRestPerLine;
        for (int j = 0; j < m; j++) {
            Row& r = *rest[k + size_t(j)];
            auto cell = across.removeFromLeft(cw);
            across.removeFromLeft(16);
            const bool readout = !r.list();
            placeIn(r.name, r.readout, *r.control(), r.prev.get(), r.next.get(), cell, std::min(nameW(r), cell.getWidth() * 2 / 5), readout ? 84 : 0);
        }
    }
}

void Editor::updateStrip(const Readouts& r) {
    if (!strip_) return;
    if (r.routing != strip_->line) strip_->line = r.routing, strip_->lanes = kit::routing::parse(r.routing), strip_->repaint();
    const size_t n = strip_->cards.size();
    auto inUse = [&](int row) { return row >= 0 && !rows_[size_t(row)]->hidden; };
    auto on = [](juce::RangedAudioParameter* p) { return p && p->getValue() >= 0.5f; };
    std::vector<bool> silent(n, false);
    for (size_t k = 0; k < n; k++) {
        bool otherSolo = false;
        for (size_t j = 0; j < n; j++) otherSolo = otherSolo || (j != k && inUse(strip_->cards[j]->soloRow) && on(strip_->cards[j]->soloP));
        auto& c = *strip_->cards[k];
        silent[k] = (inUse(c.bypassRow) && on(c.bypassP)) || (otherSolo && !(inUse(c.soloRow) && on(c.soloP)));
        // a switch whose parameter does nothing here is not shown; the note where the program's list is not
        c.bypass.setVisible(inUse(c.bypassRow));
        c.solo.setVisible(inUse(c.soloRow));
        const juce::String note = k < r.unit_notes.size() ? juce::String(r.unit_notes[k]) : juce::String();
        const bool list = c.runsRow >= 0 && !rows_[size_t(c.runsRow)]->hidden;
        if (c.note.getText() != note) c.note.setText(note, juce::dontSendNotification);
        c.note.setVisible(!list && note.isNotEmpty());
        // its label opens its page only while that page has a button (a unit joined to another has none)
        const int pg = k < proc_.info().units.units.size() ? proc_.info().units.units[k].page : -1;
        c.label.setEnabled(pg >= 0 && size_t(pg) < pageButtons_.size() && pageButtons_[size_t(pg)]->isVisible());
    }
    int marked = -1;   // the processor whose page shows
    const auto& info = proc_.info();
    if (proc_.editorPage >= 0 && proc_.editorPage < int(info.pages.size()))
        for (size_t k = 0; k < info.units.units.size(); k++)
            if (juce::String(info.pages[size_t(proc_.editorPage)].label).startsWith(juce::String(info.units.units[k].label))) marked = int(k);
    if (silent != strip_->silent || marked != strip_->marked) {
        strip_->silent = silent, strip_->marked = marked;
        strip_->repaint();
    }
}

int Editor::columns() const {
    const auto gs = shownGroups();
    for (int g : gs)
        if (isWide(g)) return proc_.info().wide_columns == 3 ? 3 : 2;   // a wide box takes them all
    const int n = int(gs.size()), two = std::min(2, n);
    if (!proc_.info().hide_unused || n < 3) return two;
    int shared = 0;
    groupCounts(shared);
    auto tall = [&](int cols) {
        int h = 0;
        stacked(h, cols);
        if (shared) h += 12 + (shared + cols - 1) / cols * kRowH;
        return chromeH() + h;
    };
    return tall(2) > kMaxEditorH ? 3 : 2;
}

int Editor::boxW() const { return columns() == 3 ? kBoxW3 : kBoxW; }

std::vector<int> Editor::groupCounts(int& shared) const {
    std::vector<int> n(groups_.size(), 0);
    shared = 0;
    const bool strip = stripShown();   // the strip's box is over the pages, in no column
    for (auto& r : rows_)
        if (rowShown(*r) && !(strip && r->group == stripGroup_)) r->group >= 0 ? n[size_t(r->group)]++ : shared++;
    return n;
}

std::vector<int> Editor::shownGroups() const {
    int shared = 0;
    const auto n = groupCounts(shared);
    std::vector<int> out;
    for (size_t g = 0; g < n.size(); g++)
        if (n[g] > 0) out.push_back(int(g));
    return out;
}

// Info::hide_unused: each box goes under the last one in its column, in the groups' order. First
// each to the shorter column; then, with two columns, any choice of columns that makes the page
// shorter, the first two boxes heading the two columns. Boxes whose titles differ only in a
// trailing number ("Delay 1", "Delay 2") keep reading order: a later one never in a column left
// of an earlier one.
std::vector<Editor::Placed> Editor::stacked(int& height, int cols) const {
    const auto gs = shownGroups();
    const size_t n = gs.size();
    if (cols <= 0) cols = std::max(1, columns());
    std::vector<int> h(n), run(n, -1);
    std::vector<char> wide(n);
    auto stem = [this](int g) {
        const juce::String t = groupTitle_[size_t(g)];
        int k = t.length();
        while (k > 0 && juce::CharacterFunctions::isDigit(t[k - 1])) k--;
        return k < t.length() && k > 1 && t[k - 1] == ' ' ? t.substring(0, k - 1) : juce::String();
    };
    for (size_t i = 0; i < n; i++) {
        h[i] = kBoxHead + boxBodyH(gs[i]) + kBoxFoot;
        wide[i] = isWide(gs[i]);
        if (i > 0 && !wide[i] && !wide[i - 1] && stem(gs[i]).isNotEmpty() && stem(gs[i]) == stem(gs[i - 1]))
            run[i] = 1;   // follows the box before
    }
    // a wide box under everything so far, across both columns
    auto under = [&](std::vector<int>& colH, size_t i) {
        const int top = *std::max_element(colH.begin(), colH.end());
        const int y = top ? top + kGap : 0;
        std::fill(colH.begin(), colH.end(), y + h[i]);
        return y;
    };
    auto pack = [&](const std::vector<int>& col, std::vector<Placed>* out) {
        std::vector<int> colH(size_t(cols), 0);
        for (size_t i = 0; i < n; i++) {
            if (wide[i]) {
                const int y = under(colH, i);
                if (out) out->push_back({gs[i], -1, y, h[i]});
                continue;
            }
            const int c = col[i];
            const int y = colH[size_t(c)] ? colH[size_t(c)] + kGap : 0;
            if (out) out->push_back({gs[i], c, y, h[i]});
            colH[size_t(c)] = y + h[i];
        }
        return *std::max_element(colH.begin(), colH.end());
    };
    auto inOrder = [&](const std::vector<int>& col) {
        for (size_t i = 1; i < n; i++)
            if (run[i] > 0 && col[i] < col[i - 1]) return false;
        return true;
    };
    std::vector<int> best(n, 0);
    {
        std::vector<int> colH(size_t(cols), 0);
        for (size_t i = 0; i < n; i++) {
            if (wide[i]) {
                under(colH, i);
                continue;
            }
            int c = int(std::min_element(colH.begin(), colH.end()) - colH.begin());
            if (run[i] > 0) c = std::max(c, best[i - 1]);
            best[i] = c;
            colH[size_t(c)] += (colH[size_t(c)] ? kGap : 0) + h[i];
        }
    }
    int bestH = pack(best, nullptr);
    if (cols == 2 && n >= 2 && n <= 16) {
        std::vector<int> col(n);
        for (uint32_t m = 0; m < (1u << n); m++) {
            if ((m & 3u) != 2u) continue;   // the first box on the left, the second on the right
            for (size_t i = 0; i < n; i++) col[i] = int(m >> i & 1u);
            if (!inOrder(col)) continue;
            const int ht = pack(col, nullptr);
            if (ht < bestH) bestH = ht, best = col;
        }
    }
    if (cols == 3 && n >= 3 && n <= 11) {   // the first three boxes heading the three columns
        std::vector<int> col(n);
        uint32_t all = 1;
        for (size_t i = 3; i < n; i++) all *= 3;
        for (uint32_t m = 0; m < all; m++) {
            col[0] = 0, col[1] = 1, col[2] = 2;
            for (size_t i = 3, r = m; i < n; i++, r /= 3) col[i] = int(r % 3);
            if (!inOrder(col)) continue;
            const int ht = pack(col, nullptr);
            if (ht < bestH) bestH = ht, best = col;
        }
    }
    std::vector<Placed> out;
    height = n ? pack(best, &out) : 0;
    return out;
}

std::vector<Editor::Row*> Editor::boxRows(int g) const {
    std::vector<Row*> members;
    for (auto& r : rows_)
        if (r->group == g && rowShown(*r)) members.push_back(r.get());
    std::stable_sort(members.begin(), members.end(), [](Row* a, Row* b) { return a->pos < b->pos; });
    return members;
}

int Editor::segmentH(const std::vector<Row*>& rows, size_t from, size_t to) const {
    int h = 0;
    for (size_t i = from; i < to; i++) {   // a sub-heading over the first of each run, and atop the column
        if (rows[i]->section.isNotEmpty() && (i == from || rows[i]->section != rows[i - 1]->section)) h += kSubH;
        h += kRowH;
    }
    return h;
}

size_t Editor::wideSplit(int g, int* leftH, int* rightH) const {
    const auto rows = boxRows(g);
    size_t s = 0;   // the fewest rows on the left that leave it at least as tall as the right
    while (s < rows.size() && segmentH(rows, 0, s) < segmentH(rows, s, rows.size())) s++;
    if (leftH) *leftH = segmentH(rows, 0, s);
    if (rightH) *rightH = segmentH(rows, s, rows.size());
    return s;
}

std::vector<size_t> Editor::wideSplits(int g, int* tallest) const {
    if (columns() != 3) {
        int l = 0, r = 0;
        const size_t s = wideSplit(g, &l, &r);
        if (tallest) *tallest = std::max(l, r);
        return {s};
    }
    // three columns: the breaks that make the tallest column shortest, the left columns the fuller on a tie. A
    // short list may take columns up to about ten rows to keep its sub-headings' runs whole (a break inside a run
    // counting as two rows more: "levels" not split over two columns); a long one is balanced as it is (the page's
    // height is the limit there)
    const auto rows = boxRows(g);
    const size_t n = rows.size();
    auto mid = [&](size_t k) { return k > 0 && k < n && rows[k]->section == rows[k - 1]->section ? 2 * kRowH : 0; };
    int lowest = std::numeric_limits<int>::max();
    for (size_t i = 0; i <= n; i++)
        for (size_t j = i; j <= n; j++)
            lowest = std::min(lowest, std::max({segmentH(rows, 0, i), segmentH(rows, i, j), segmentH(rows, j, n)}));
    const int room = std::max(lowest, 10 * kRowH + 3 * kSubH);
    size_t b1 = n, b2 = n;
    int best = std::numeric_limits<int>::max(), bestH = 0;
    for (size_t i = 0; i <= n; i++)
        for (size_t j = i; j <= n; j++) {
            const int h = std::max({segmentH(rows, 0, i), segmentH(rows, i, j), segmentH(rows, j, n)});
            if (h > room) continue;
            const int cost = (lowest < room ? h + mid(i) + (j > i ? mid(j) : 0) : h);
            if (cost < best || (cost == best && (i > b1 || (i == b1 && j > b2)))) best = cost, bestH = h, b1 = i, b2 = j;
        }
    if (tallest) *tallest = n ? bestH : 0;
    return {b1, b2};
}

int Editor::boxBodyH(int g) const {
    if (isWide(g)) {
        int h = 0;
        wideSplits(g, &h);
        return h;
    }
    const auto rows = boxRows(g);
    return segmentH(rows, 0, rows.size());
}

std::vector<std::vector<int>> Editor::gridRows() const {
    std::vector<std::vector<int>> out;
    std::vector<int> row;
    const int cols = std::max(1, columns());
    for (int g : shownGroups()) {
        if (isWide(g)) {
            if (!row.empty()) out.push_back(row), row.clear();
            out.push_back({g});
            continue;
        }
        row.push_back(g);
        if (int(row.size()) == cols) out.push_back(row), row.clear();
    }
    if (!row.empty()) out.push_back(row);
    return out;
}

// Boxes two to a row (each row as tall as its tallest box; with Info::hide_unused stacked per
// column instead), then the shared controls in as many columns.
int Editor::easyHeight() const {
    if (groups_.empty()) return int(std::count_if(rows_.begin(), rows_.end(), [this](auto& r) { return rowShown(*r); })) * kRowH;
    int shared = 0;
    auto n = groupCounts(shared);
    if (proc_.info().hide_unused) {
        int h = 0;
        stacked(h);
        const int cols = std::max(1, columns());
        if (shared) h += 12 + (shared + cols - 1) / cols * kRowH;
        return h;
    }

    const int cols = std::max(1, columns());
    int h = 0;
    for (auto& gr : gridRows()) {
        int most = 0;
        for (int g : gr) most = std::max(most, boxBodyH(g));
        h += (h ? kGap : 0) + kBoxHead + most + kBoxFoot;
    }
    if (shared) h += 12 + (shared + cols - 1) / cols * kRowH;
    return h;
}

Editor::~Editor() {
    stopTimer();
    setLookAndFeel(nullptr);
}

void Editor::paint(juce::Graphics& g) {
    g.fillAll(kBg);
    if (nativeW_ <= 0) return;
    if (proc_.hardwareMode()) {   // a rule where the panel meets the bar, whatever the panel's colour
        if (!panelView_) return;
        g.addTransform(juce::AffineTransform::scale(float(getWidth()) / float(nativeW_)));
        g.setColour(kRule);
        g.fillRect(juce::Rectangle<float>(0.0f, float(panelView_->getBottom()), float(nativeW_), 1.0f));
        return;
    }
    if (boxes_.empty() && stripBox_.isEmpty()) return;
    g.addTransform(juce::AffineTransform::scale(float(getWidth()) / float(nativeW_)));   // as the children
    if (!stripBox_.isEmpty()) {   // the strip: a box with no heading
        g.setColour(kBox);
        g.fillRoundedRectangle(stripBox_.toFloat(), 6.0f);
        g.setColour(juce::Colour(0xff3a3e43));
        g.drawRoundedRectangle(stripBox_.toFloat().reduced(0.5f), 6.0f, 1.0f);
    }
    for (auto& [rect, grp] : boxes_) {
        auto box = rect.toFloat();
        g.setColour(kBox);
        g.fillRoundedRectangle(box, 6.0f);
        g.setColour(juce::Colour(0xff3a3e43));
        g.drawRoundedRectangle(box.reduced(0.5f), 6.0f, 1.0f);
        g.setColour(kText);
        g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        g.drawText(groupTitle_[size_t(grp)], rect.withHeight(kBoxHead).reduced(kBoxInset, 0), juce::Justification::centredLeft);
    }
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    for (auto& [rect, text] : subheads_) {   // a sub-heading: small, dimmed, with a rule to the box's edge
        g.setColour(kText.withAlpha(0.6f));
        g.drawText(text, rect.withTrimmedTop(3), juce::Justification::centredLeft);
        const float x = float(rect.getX()) + juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), text) + 8.0f;
        g.setColour(juce::Colour(0xff3a3e43));
        g.drawHorizontalLine(rect.getY() + 1 + (rect.getHeight() + 3) / 2, x, float(rect.getRight()));
    }
}

void Editor::resized() {
    if (nativeW_ <= 0 || nativeH_ <= 0) return;
    const float scale = float(getWidth()) / float(nativeW_);
    proc_.editorScale = scale;
    layoutNative();
    repaint();   // the boxes
    // The resize corner is placed by JUCE in window coordinates, so it stays unscaled.
    for (auto* c : getChildren())
        if (c != &tooltips_ && c != resizableCorner.get()) c->setTransform(juce::AffineTransform::scale(scale));
}

// The hardware view: the panel at the window's top and sides, so its own edges are the window's (in a
// frame of the window's colour the black faces most units have lost theirs); under it the bar, then
// the status line.
void Editor::layoutHardware() {
    const auto& L = proc_.info().panel;
    const int h = int(std::lround(L.height * panelScale(L)));
    panelView_->setBounds(0, 0, int(std::lround(L.width * panelScale(L))), h);
    auto b = juce::Rectangle<int>(0, h, nativeW_, nativeH_ - h).reduced(kPad, 0);
    b.removeFromTop(kBarTop);
    title_.setFont(juce::FontOptions(kBarTitle, juce::Font::bold));
    auto* m = mixRow();
    if (hardwareTwoRows()) {
        auto top = b.removeFromTop(kBarH);
        modeButton_.setBounds(top.removeFromRight(kModeW));
        title_.setBounds(top);
        b.removeFromTop(8);
        auto bar = b.removeFromTop(kBarH);
        if (romsShown_) {
            romsButton_.setBounds(bar.removeFromRight(140));
            bar.removeFromRight(8);
        }
        // The presets menu at the right end, the kit's wet/dry at the left. Too narrow for both at
        // full width (the DRE-2000's remote is 170 mm) the menu keeps only room for its word and
        // arrow (the list it opens is as wide as its names), or gives way to the ROMs button, which
        // does its job until the ROMs load; the readout room for "100 % wet"; and the slider takes
        // what is left.
        const bool narrow = m && bar.getWidth() < 48 + 280 + 10 + 96 + 12 + kPresetsW;
        placePresets(bar.removeFromRight(!narrow ? kPresetsW : romsShown_ ? 0 : 120));
        if (m) {
            const int readW = narrow ? 80 : 96;
            m->name.setBounds(bar.removeFromLeft(48));
            m->control()->setBounds(bar.removeFromLeft(std::clamp(bar.getWidth() - 10 - readW - 12, 0, 280)));
            bar.removeFromLeft(10);
            m->readout.setBounds(bar.removeFromLeft(readW));
        }
    } else {
        // One row: the name, Mix, the presets, the ROMs button while it is wanted, the mode button.
        // The presets keep their width while the slider has 100 points; past that (the ROMs button
        // in the bar) they give way first.
        auto bar = b.removeFromTop(kBarH);
        modeButton_.setBounds(bar.removeFromRight(kModeW));
        bar.removeFromRight(12);
        if (romsShown_) {
            romsButton_.setBounds(bar.removeFromRight(140));
            bar.removeFromRight(8);
        }
        title_.setBounds(bar.removeFromLeft(titleW(kBarTitle)));
        bar.removeFromLeft(20);
        const int mixW = m ? 48 + 100 + 10 + 96 + 12 : 0;
        placePresets(bar.removeFromRight(std::clamp(bar.getWidth() - mixW, 120, kPresetsW)));
        if (m) {
            m->name.setBounds(bar.removeFromLeft(48));
            m->control()->setBounds(bar.removeFromLeft(std::clamp(bar.getWidth() - 10 - 96 - 12, 0, 280)));
            bar.removeFromLeft(10);
            m->readout.setBounds(bar.removeFromLeft(96));
        }
    }
    b.removeFromTop(4);
    status_.setBounds(b.removeFromTop(20));
}

void Editor::layoutNative() {
    stripBox_ = {};
    if (proc_.hardwareMode() && panelView_) {
        layoutHardware();
        return;
    }
    title_.setFont(juce::FontOptions(kTitle, juce::Font::bold));
    auto b = juce::Rectangle<int>(nativeW_, nativeH_).reduced(kPad);
    auto top = b.removeFromTop(30);
    if (panelView_) modeButton_.setBounds(top.removeFromRight(140).reduced(0, 2));
    title_.setBounds(top);
    b.removeFromTop(12);
    if (stripShown()) {
        layoutStrip(b.removeFromTop(stripH()));
        b.removeFromTop(12);
    }
    if (pagesShown()) {
        auto bar = b.removeFromTop(kPagesH);
        for (auto& pb : pageButtons_) {
            if (!pb->isVisible()) continue;   // a page with nothing to show
            pb->setBounds(bar.removeFromLeft(kPageW));
            bar.removeFromLeft(8);
        }
        b.removeFromTop(12);
    }
    auto place = [](Row& r, juce::Rectangle<int> row, int nameW) {
        r.name.setBounds(row.removeFromLeft(nameW));
        r.readout.setBounds(row.removeFromRight(kReadW));
        if (r.sync) r.sync->setBounds(row.removeFromRight(76).reduced(2, 3));
        auto c = row.reduced(6, 3);
        if (r.toggle) c = c.withWidth(40);
        if (r.push) c = c.withWidth(140);
        if (r.prev && r.prev->isVisible()) {   // a long list (showRows): its arrow keys just right of it
            juce::Rectangle<int> a;
            if (r.arrowsRight) a = {c.getRight() + 4, c.getY(), 2 * kStepW + 2, c.getHeight()};   // over the blank readout
            else {
                a = c.removeFromRight(2 * kStepW + 2);
                c.removeFromRight(4);
            }
            r.prev->setBounds(a.removeFromLeft(kStepW));
            a.removeFromLeft(2);
            r.next->setBounds(a);
        }
        r.control()->setBounds(c);
    };
    boxes_.clear();
    subheads_.clear();
    if (groups_.empty()) {
        for (auto& r : rows_)
            if (rowShown(*r)) place(*r, b.removeFromTop(kRowH), kNameW);
    } else {
        const int cols = std::max(1, columns());
        auto rows = b.removeFromTop(easyHeight());
        int nShared = 0;
        auto n = groupCounts(nShared);
        const auto gs = shownGroups();
        std::vector<Row*> shared;
        for (auto& r : rows_)
            if (r->group < 0 && rowShown(*r)) shared.push_back(r.get());
        const int bw = boxW();   // narrower in three columns
        auto fill = [&](juce::Rectangle<int> box, int g) {
            boxes_.push_back({box, g});
            bool soft = false;   // the machine names this box's rows (Param::soft): a wider name column
            for (auto& r : rows_) soft |= r->group == g && r->soft;
            const auto members = boxRows(g);
            auto column = [&](juce::Rectangle<int> in, size_t from, size_t to) {
                in.removeFromTop(kBoxHead);
                for (size_t k = from; k < to; k++) {
                    auto* r = members[k];
                    if (r->section.isNotEmpty() && (k == from || r->section != members[k - 1]->section))
                        subheads_.push_back({in.removeFromTop(kSubH), r->section});
                    place(*r, in.removeFromTop(kRowH), soft ? kSoftNameW : kBoxNameW);
                }
            };
            // a wide box: down its left column, then the next, each lined up with a column's boxes
            std::vector<size_t> at{0};
            if (isWide(g))
                for (size_t s : wideSplits(g)) at.push_back(s);
            at.push_back(members.size());
            for (size_t c = 0; c + 1 < at.size(); c++)
                if (c == 0 || at[c] < at[c + 1])
                    column(box.withTrimmedLeft(int(c) * (bw + kGap)).withWidth(bw).reduced(kBoxInset, 0), at[c], at[c + 1]);
        };
        if (proc_.info().hide_unused) {
            int h = 0;
            for (auto& p : stacked(h))
                fill({rows.getX() + std::max(0, p.col) * (bw + kGap), rows.getY() + p.y, p.col < 0 ? columns() * bw + (columns() - 1) * kGap : bw, p.h},
                     p.group);
            rows.removeFromTop(h);
        }
        bool first = true;
        for (auto& gr : proc_.info().hide_unused ? std::vector<std::vector<int>>{} : gridRows()) {
            int most = 0;
            for (int g : gr) most = std::max(most, boxBodyH(g));
            if (!first) rows.removeFromTop(kGap);
            first = false;
            auto area = rows.removeFromTop(kBoxHead + most + kBoxFoot);
            for (int g : gr) {
                auto box = area.removeFromLeft(isWide(g) ? columns() * bw + (columns() - 1) * kGap : bw);
                area.removeFromLeft(kGap);
                fill(box, g);
            }
        }
        if (!shared.empty()) {
            rows.removeFromTop(12);
            const int per = (int(shared.size()) + cols - 1) / cols;
            for (int k = 0; k < cols; k++) {
                auto col = rows.removeFromLeft(boxW()).reduced(kBoxInset, 0);
                rows.removeFromLeft(kGap);
                for (int j = k * per; j < std::min(int(shared.size()), (k + 1) * per); j++)
                    place(*shared[size_t(j)], col.removeFromTop(kRowH), kNameW);
            }
        }
    }
    b.removeFromTop(12);
    if (steadyWindow()) {   // the bar at the window's foot, wherever the rows end
        b = juce::Rectangle<int>(nativeW_, nativeH_).reduced(kPad);
        b = b.removeFromBottom(28 + 8 + 20);
    }
    auto bar = b.removeFromTop(28);
    if (romsShown_) {
        romsButton_.setBounds(bar.removeFromRight(140));
        bar.removeFromRight(8);
    }
    placePresets(bar);
    b.removeFromTop(8);
    status_.setBounds(b.removeFromTop(20));
}

// The menus side by side, each with its arrows at its right end while it is wide enough to keep a name
// readable beside them (under the DRE-2000's narrow panel it is not: the menu keeps its whole width).
void Editor::placePresets(juce::Rectangle<int> all) {
    const int n = int(menus_.size()), gap = 8, w = (all.getWidth() - gap * (n - 1)) / std::max(1, n);
    for (int i = 0; i < n; i++) {
        PresetMenu& m = *menus_[size_t(i)];
        auto r = i + 1 == n ? all : all.removeFromLeft(w);
        all.removeFromLeft(gap);
        m.arrowsFit = r.getWidth() >= 200;
        if (m.arrowsFit) {
            m.next.setBounds(r.removeFromRight(kStepW));
            r.removeFromRight(2);
            m.prev.setBounds(r.removeFromRight(kStepW));
            r.removeFromRight(4);
        }
        m.box.setBounds(r);
        const bool show = m.arrowsFit && !m.items.empty();
        m.prev.setVisible(show);
        m.next.setVisible(show);
    }
}

void Editor::timerCallback() {
    if (panelView_ && panelView_->isVisible()) panelView_->refresh();
    auto r = proc_.host().readouts();
    const auto& info = proc_.info();
    bool have = proc_.host().has_machine();
    bool relayout = false;
    for (size_t i = 0; i < rows_.size(); i++) {
        auto& row = *rows_[i];
        juce::String text;
        bool used = true;
        const juce::String id = i < info.params.size() ? juce::String(info.params[i].id) : juce::String("mix");
        if (have && i < info.params.size() && i < r.param.size()) {
            text = r.param[i];
            used = !text.isEmpty();
            if (text.trim().isEmpty()) text = {};   // only spaces: in use, the control says it
        } else if (i < info.params.size()) {   // no machine: the value itself, plainly
            const auto& prm = info.params[i];
            const float v = proc_.params.getRawParameterValue(id)->load();
            const auto span = prm.max - prm.min;
            if (prm.kind == Param::Int) text = juce::String(juce::roundToInt(v));
            else if (prm.kind == Param::Float) text = juce::String(v, span >= 100 ? 0 : span >= 10 ? 1 : 2);
            if (text.isNotEmpty() && !prm.unit.empty()) text << " " << juce::String::fromUTF8(prm.unit.c_str());
        } else if (auto* prm = proc_.params.getParameter(id)) {
            text = prm->getCurrentValueAsText();
        }
        bool unnamed = false;   // a soft slot the machine gives no name now
        if (row.soft) {   // the machine's name for it now (Readouts::label), else the table's
            const juce::String label = have && i < r.label.size() ? juce::String::fromUTF8(r.label[i].c_str()).trim() : juce::String();
            unnamed = label.isEmpty();
            const juce::String name = label.isEmpty() ? row.name0 : label;
            if (row.name.getText() != name) row.name.setText(name, juce::dontSendNotification);
            if (!have) text = {};   // a slot's number means nothing without the machine
        }
        if (row.group >= 0 && i < info.params.size()) {   // the machine's sub-heading for it now
            const Readouts::Choice* ch = have && r.choices && i < r.choices->size() ? &(*r.choices)[i] : nullptr;
            const juce::String sec = ch && ch->section ? juce::String::fromUTF8(ch->section->c_str()) : row.baseSection;
            if (sec != row.section) row.section = sec, relayout = true;
        }
        if (i < info.params.size()) {   // a meter: the readout alone (Readouts::Choice::meter)
            const bool m = have && r.choices && i < r.choices->size() && (*r.choices)[i].meter;
            if (m != row.meter) row.meter = m, relayout = true;
        }
        if (row.named && i < info.params.size()) {   // the machine's names and live range (Readouts::choices)
            const Readouts::Choice* ch = have && r.choices && i < r.choices->size() ? &(*r.choices)[i] : nullptr;
            const bool want = ch && !ch->names.empty();
            static const std::vector<float> kNone;   // values that do not match the names are not used
            const auto& vals = want && ch->values.size() == ch->names.size() ? ch->values : kNone;
            if (want && (row.namesShown != ch->names || row.valuesShown != vals || row.columnsShown != ch->columns)) {
                row.named->fill(ch->names, ch->columns, 0, info.column_order);
                row.namesShown = ch->names;
                row.valuesShown = vals;
                row.columnsShown = ch->columns;
            }
            if (want != row.useNamed) row.useNamed = want, relayout = true;
            if (want && !row.named->isPopupActive()) {
                auto* p = dynamic_cast<juce::RangedAudioParameter*>(proc_.params.getParameter(id));
                const float plain = p ? p->convertFrom0to1(p->getValue()) : info.params[i].min;
                int sel = int(std::lround(plain - info.params[i].min)) + 1;
                if (!row.valuesShown.empty()) {   // the name whose value is nearest
                    sel = 1;
                    for (size_t k = 1; k < row.valuesShown.size(); k++)
                        if (std::abs(row.valuesShown[k] - plain) < std::abs(row.valuesShown[size_t(sel - 1)] - plain)) sel = int(k) + 1;
                }
                row.named->setSelectedId(sel >= 1 && sel <= int(ch->names.size()) ? sel : 0, juce::dontSendNotification);
            }
            const int top = ch ? ch->top : -1;
            if (top != row.topShown) {
                row.topShown = top;
                auto range = row.fullRange;
                if (top > range.start && top < range.end) range.end = top;
                const double v = row.slider->getValue();
                row.slider->setNormalisableRange(range);
                row.slider->setValue(v, juce::dontSendNotification);
            }
        }
        if (row.prev) {   // arrow keys while the list shown is long; each greyed at its end
            auto* list = row.list();
            const bool want = list && list->getNumItems() >= kStepItems;
            if (want != row.steps) row.steps = want, relayout = true;
            if (want) {
                const int at = list->getSelectedItemIndex();
                row.prev->setEnabled(at != 0);
                row.next->setEnabled(at != list->getNumItems() - 1);
            }
        }
        const int sc = row.sync ? proc_.syncChoice(i) : 0;
        if (row.sync) {   // a listed time's menu while it is one (or synced)
            const bool gone = !proc_.syncOffered(i);
            if (gone != row.syncGone) row.syncGone = gone, relayout = true;
        }
        // a dropdown's readout that only says what the dropdown says ("Room 3", "1 AMBIENCE") is left blank;
        // not while synced: the dropdown shows its own setting, the readout the tempo's ("1/8 · 240 ms")
        auto* list = row.useNamed ? row.named.get() : row.combo.get();
        if (sc > 0 && used) text = Processor::syncChoices()[sc] + juce::String(juce::CharPointer_UTF8(" \xc2\xb7 ")) + text;
        else if (used && list && list->getText().isNotEmpty() && text.endsWith(list->getText())) text = {};
        row.readout.setText(used ? text : juce::String(juce::CharPointer_UTF8("\xe2\x80\x94")), juce::dontSendNotification);
        if (row.prev) {   // a list's arrows go in the readout's column while it says nothing (it seldom does)
            const bool right = !row.sync && row.readout.getText().isEmpty();
            if (right != row.arrowsRight) row.arrowsRight = right, relayout = relayout || row.steps;
        }
        const bool nameDim = !used;
        if (nameDim != row.nameDim) {
            row.nameDim = nameDim;
            row.name.setColour(juce::Label::textColourId, kText.withMultipliedAlpha(nameDim ? kDimAlpha : 1.0f));
        }
        juce::Component* dim = !used || sc != 0 ? row.control() : nullptr;   // synced: the tempo sets it
        if (dim != row.dimmed) {
            if (row.dimmed) dimControl(*row.dimmed, false);
            if (dim) dimControl(*dim, true);
            row.dimmed = dim;
            if (row.prev) row.prev->repaint(), row.next->repaint();   // drawn in the list's colours
        }
        // with no machine nothing says what is used: the paged boxes (one engine's, one
        // algorithm's...) go, the rest stays, so the window is the ROM button and a few controls
        const bool paged = row.group >= 0 && row.group < int(groupPage_.size()) && groupPage_[size_t(row.group)] >= 0;
        // a soft slot means nothing without the machine or its name for it: never shown as "Param 3"
        // Param::listed: a list or nothing, never its bare number (no machine, or no names from it)
        const bool bare = i < info.params.size() && info.params[i].listed &&
                          !(have && r.choices && i < r.choices->size() && !(*r.choices)[i].names.empty());
        const bool hide = (i < info.params.size() && info.params[i].hidden) ||
                          (info.hide_unused && (have ? !used || unnamed : paged || row.soft)) || bare;
        if (hide != row.hidden) row.hidden = hide, relayout = true;
    }
    if (have != haveShown_) haveShown_ = have, relayout = true;   // the page buttons come and go with it
    // a page left with nothing to show (a unit joined to another) gives way to the first page with rows
    if (have && info.hide_unused && !pageButtons_.empty() && !pageHasRows(proc_.editorPage))
        for (int k = 0; k < int(pageButtons_.size()); k++)
            if (pageHasRows(k)) {
                proc_.editorPage = k;   // the buttons' check below shows it
                break;
            }
    // a state restored while open (the host's undo, a preset) can change the page or the mode
    if (!pageButtons_.empty() && !pageButtons_[size_t(std::clamp(proc_.editorPage, 0, int(pageButtons_.size()) - 1))]->getToggleState()) {
        setPage(proc_.editorPage);
        relayout = false;
    }
    if (panelView_ && panelView_->isVisible() != proc_.hardwareMode()) {
        setMode(proc_.hardwareMode());
        relayout = false;
    }
    if (relayout) {
        showRows();
        layoutSize();
    }
    updateStrip(r);
    // only when something needs attention (no ROMs, a ROM problem, the machine's own notes); the
    // ROM set in use is on the ROM button's tooltip
    juce::String st = proc_.statusOk() ? juce::String() : proc_.status();
    if (!r.status.empty()) st += (st.isEmpty() ? "" : "  |  ") + juce::String(r.status);
    status_.setText(st, juce::dontSendNotification);
    romsButton_.setTooltip(proc_.statusOk() ? "In use: " + proc_.status() : juce::String("Choose the ROM files or their folder, or drop them on the window"));
    if (have && menus_[0]->box.getNumItems() == 0) refreshPresets();
    bool open = false;
    for (auto& m : menus_) open = open || m->box.isPopupActive();
    if (!open) showPreset(matchingPreset());
    // Once a full ROM set runs, the button goes: choosing other ROMs is the presets menu's last item
    // (or a drop on the window).
    if (romsShown_ != !proc_.statusOk()) {
        romsShown_ = !proc_.statusOk();
        romsButton_.setVisible(romsShown_);
        resized();
    }
}

Editor::Row* Editor::mixRow() const {
    return !proc_.info().own_mix && rows_.size() > proc_.info().params.size() ? rows_.back().get() : nullptr;
}

// A menu box applies a preset and keeps no selection (the same one can be chosen again); it shows the
// name of the preset the parameters hold, if it is one of its own, which its arrows and wheel step from.
Editor::PresetMenu& Editor::addMenu() {
    menus_.push_back(std::make_unique<PresetMenu>());
    PresetMenu& m = *menus_.back();
    m.box.setTextWhenNothingSelected(m.idle());
    m.box.onChange = [this, &m] {
        const int id = m.box.getSelectedId();
        m.box.setSelectedId(0, juce::dontSendNotification);
        if (id == kChooseRomsItem) {
            chooseRoms();
            return;
        }
        if (id >= 1 && id <= int(m.items.size())) applyPresetAt(m.items[size_t(id - 1)]);
    };
    m.box.onStep = [this, &m](int n) { stepPreset(m, n); };
    addAndMakeVisible(m.box);
    for (auto* b : {&m.prev, &m.next}) {
        b->onClick = [this, &m, d = b->dir] { stepPreset(m, d); };
        b->setTooltip(b->dir < 0 ? "The preset before (the mouse wheel over the menu steps too)"
                                 : "The next preset (the mouse wheel over the menu steps too)");
        addChildComponent(*b);
    }
    return m;
}

void Editor::refreshPresets() {
    presetList_ = proc_.host().presets();
    std::vector<juce::String> names;   // the menus, as the presets first name each
    for (const auto& pr : presetList_)
        if (std::find(names.begin(), names.end(), juce::String::fromUTF8(pr.menu.c_str())) == names.end())
            names.push_back(juce::String::fromUTF8(pr.menu.c_str()));
    if (names.empty()) names.push_back({});
    const size_t before = menus_.size();
    while (menus_.size() < names.size()) addMenu();
    while (menus_.size() > names.size()) menus_.pop_back();
    const bool chooser = !proc_.info().roms.empty();   // a unit with no ROMs has no ROM chooser
    for (size_t i = 0; i < menus_.size(); i++) {
        PresetMenu& m = *menus_[i];
        m.name = names[i];
        m.items.clear();
        std::vector<std::string> shown;
        Columns columns;
        for (size_t k = 0; k < presetList_.size(); k++)
            if (juce::String::fromUTF8(presetList_[k].menu.c_str()) == m.name)
                m.items.push_back(int(k)), shown.push_back(presetList_[k].name), columns.push_back(presetList_[k].column);
        bool any = false;   // in columns only if a preset has one
        for (const auto& c : columns) any = any || !c.empty();
        if (any) {   // in the menu's order, so its arrows and wheel step through the presets as the menu lists them
            const auto order = grouped(columns, proc_.info().column_order);
            std::vector<int> items;
            std::vector<std::string> sh;
            Columns co;
            for (size_t k : order) items.push_back(m.items[k]), sh.push_back(shown[k]), co.push_back(columns[k]);
            m.items = std::move(items), shown = std::move(sh), columns = std::move(co);
        }
        const bool here = chooser && i == 0;   // the separator and ROM chooser below the first menu's presets
        m.box.fill(shown, any ? columns : Columns{}, here ? 2 : 0, proc_.info().column_order);
        if (here) {
            if (!m.items.empty()) m.box.addSeparator();
            m.box.addItem("Choose other ROMs...", kChooseRomsItem);
        }
    }
    if (menus_.size() != before) resized();
    for (auto& m : menus_) {
        const bool arrows = m->arrowsFit && !m->items.empty();
        m->prev.setVisible(arrows);
        m->next.setVisible(arrows);
    }
    showPreset(matchingPreset());
}

// A preset's values are the plain values of the machine's first parameters (Preset::values); it is
// held while each parameter it names is within a hair of its value. The kit's Mix is left out: it blends the
// machine with the dry signal and is not one of the machine's settings.
int Editor::matchingPreset() const {
    auto holds = [this](const Preset& p) {
        if (p.values.empty()) return false;
        for (size_t i = 0; i < p.values.size() && i < paramPtrs_.size(); i++) {
            auto* prm = paramPtrs_[i];
            if (std::isnan(p.values[i])) continue;
            if (!prm || std::abs(prm->convertTo0to1(p.values[i]) - prm->getValue()) > 1e-4f) return false;
        }
        return true;
    };
    const int last = proc_.lastPreset, count = int(presetList_.size());
    if (last >= 0 && last < count && holds(presetList_[size_t(last)])) return last;
    for (int k = 0; k < count; k++)
        if (holds(presetList_[size_t(k)])) return k;
    return -1;
}

void Editor::showPreset(int k) {
    const int count = int(presetList_.size());
    presetShown_ = k >= 0 && k < count ? k : -1;
    for (auto& mp : menus_) {
        PresetMenu& m = *mp;
        auto at = [&](int p) { return int(std::find(m.items.begin(), m.items.end(), p) - m.items.begin()); };   // its place
        const int n = int(m.items.size()), shown = at(presetShown_);
        juce::String text = m.idle();
        if (shown < n) {
            const Preset& p = presetList_[size_t(presetShown_)];
            text = juce::String::fromUTF8((p.shown.empty() ? p.name : p.shown).c_str());
        }
        if (m.box.getTextWhenNothingSelected() != text) m.box.setTextWhenNothingSelected(text);
        const int from = shown < n ? shown : at(proc_.lastPreset);   // where the arrows step from (n: none of its own)
        m.prev.setEnabled(n > 0 && from != 0);
        m.next.setEnabled(n > 0 && from != n - 1);
    }
}

void Editor::applyPresetAt(int k) {
    if (k < 0 || k >= int(presetList_.size())) return;
    proc_.applyPreset(presetList_[size_t(k)]);
    proc_.lastPreset = k;
    showPreset(k);   // the timer confirms it once the parameters are read again
}

// Through the menu's own presets: from the one shown, else the one last applied (its settings since
// changed), else from before its first (or after its last).
void Editor::stepPreset(PresetMenu& m, int n) {
    const int count = int(m.items.size());
    if (count == 0 || n == 0) return;
    auto at = [&](int p) { return int(std::find(m.items.begin(), m.items.end(), p) - m.items.begin()); };
    int from = at(presetShown_ >= 0 ? presetShown_ : proc_.lastPreset);
    if (from >= count) from = n > 0 ? -1 : count;
    const int to = std::clamp(from + n, 0, count - 1);
    if (to != from) applyPresetAt(m.items[size_t(to)]);
}

void Editor::chooseRoms() {
    chooser_ = std::make_unique<juce::FileChooser>("Choose the ROM files or their folder", juce::File(), "*");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::canSelectDirectories |
                              juce::FileBrowserComponent::canSelectMultipleItems,
                          [this](const juce::FileChooser& fc) {
                              juce::StringArray paths;
                              for (auto& f : fc.getResults()) paths.add(f.getFullPathName());
                              if (!paths.isEmpty()) {
                                  proc_.loadRoms(paths);
                                  forgetPresets();
                              }
                          });
}

void Editor::filesDropped(const juce::StringArray& files, int, int) {
    proc_.loadRoms(files);
    forgetPresets();
}

// Other ROMs: another preset list, read again once the machine runs (the timer)
void Editor::forgetPresets() {
    presetList_.clear();
    while (menus_.size() > 1) menus_.pop_back();
    PresetMenu& m = *menus_[0];
    m.name = {};
    m.items.clear();
    m.box.clear(juce::dontSendNotification);
    proc_.lastPreset = -1;
    m.prev.setVisible(false);
    m.next.setVisible(false);
    resized();
    showPreset(-1);
}

}  // namespace kit
