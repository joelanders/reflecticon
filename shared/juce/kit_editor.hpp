// kit::Editor: a plain, software-native editor built from the machine's parameter table, the same
// for every machine. One row per parameter (slider, menu or switch) with the machine's own readout
// beside it; the front panel's display as a strip when the machine has one; factory presets; the
// ROM chooser (or drop files on the window) and a status line.
//
// A machine with a hardware panel (Info::panel) gets a toggle between that panel (kit::PanelView,
// photo-faithful, raw keys) and these easy controls; both play the same machine.
#pragma once
#include "kit_panel.hpp"
#include "kit_processor.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace kit {

// A dropdown that steps through its list under the mouse wheel, one item a notch. (JUCE's own
// ComboBox wheel is off by default, and when on takes about five notches an item on a Mac mouse
// and one on Windows.) On a trackpad an item is kTrackpadItem of scroll, and the coast after the
// fingers lift steps nothing, so a flick does not go on loading programs.
class StepCombo : public juce::ComboBox {
public:
    // What a step does, n items on (negative: back); unset, step(n). The presets menu sets it: its
    // selection does not stay.
    std::function<void(int)> onStep;
    // The selection n enabled items on, stopping at either end; listeners and onChange are told at
    // once. With nothing selected it starts from before the first item (or after the last).
    void step(int n);
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    // Fills the list: names as items 1..n, in the groups `columns` gives (a heading per name, as
    // kit::Columns), each under its heading, gathered in kit::grouped's order (the ids stay 1..n; the wheel
    // and arrows step in the menu's order). Without them the menu is one column, or JUCE's even ones where
    // the screen is too short. tail: rows the caller adds after them.
    void fill(const std::vector<std::string>& names, const Columns& columns = {}, int tail = 0, const Columns& order = {});
    // The menu's columns for a screen with free x free_h pt (the display's, less its menu bar and Dock):
    // a group to a column, its rows as tall as the tallest group lets them be (kDenseRow at the least); or,
    // where that is wider than the screen, groups stacked in fewer columns. A list without groups too tall
    // for the screen is cut into even ones without headings. Opening the menu does this.
    void arrange(int free_w, int free_h);
    int menuRow() const { return row_; }   // arrange()'s row height; 0: the look's own
    void showPopup() override;

private:
    float wheel_ = 0;             // scroll that has not made a whole item yet
    juce::uint32 wheelAt_ = 0;    // when the wheel last moved here
    struct Group {
        int first = 0, count = 0;    // its items
        juce::String heading;
        float text = -1, head = 0;   // the widest item's text and the heading's, at the menu font's full height
    };
    std::vector<Group> groups_;   // fill(): empty without columns
    std::vector<float> widths_;   // each item's text at the menu font's full height, once measured
    int tail_ = 0, row_ = 0;
};

#if JUCE_MAC
// Until this menu's window is deleted, no other window of the plugin's is told of mouse moves: the one under the menu
// would have it light a wrong row at each (kit_menu_mac.mm).
void quietWindowsUnder(juce::Component& menu);
#endif

// The editor's look (LookAndFeel_V4): a list's menu in its columns (StepCombo::fill), its rows as tall as
// the screen lets them be; a list without columns too long for the screen in JUCE's even ones. A
// column's heading is one row tall, in PopupMenu::headerTextColourId.
class ListLook : public juce::LookAndFeel_V4 {
public:
    juce::PopupMenu::Options getOptionsForComboBoxPopupMenu(juce::ComboBox&, juce::Label&) override;
    void preparePopupMenuWindow(juce::Component&) override;
    void getIdealPopupMenuSectionHeaderSizeWithOptions(const juce::String&, int standardMenuItemHeight, int& idealWidth,
                                                       int& idealHeight, const juce::PopupMenu::Options&) override;
    void drawPopupMenuSectionHeaderWithOptions(juce::Graphics&, const juce::Rectangle<int>& area, const juce::String& name,
                                               const juce::PopupMenu::Options&) override;
};

// A small arrow key beside a long list: one item back (dir -1) or on (+1). It is drawn in its
// list's colours, so it dims with the list.
class StepButton : public juce::Button {
public:
    StepButton(juce::ComboBox& list, int dir);
    void paintButton(juce::Graphics&, bool over, bool down) override;
    const int dir;

private:
    juce::ComboBox& list_;
};

class Editor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer {
public:
    explicit Editor(Processor& p);
    ~Editor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return !proc_.info().roms.empty(); }
    void filesDropped(const juce::StringArray& files, int, int) override;

private:
    struct Row;
    void timerCallback() override;
    struct PresetMenu;
    PresetMenu& addMenu();
    void refreshPresets();
    // A presets menu's arrows and wheel: n of its presets on from the one shown (or the one last applied),
    // stopping at either end
    void stepPreset(PresetMenu& m, int n);
    void applyPresetAt(int k);
    int matchingPreset() const;   // the preset the parameters hold now: the one last applied first; -1 none
    void showPreset(int k);       // its name in its menu's box (-1: none; the others their own names), the arrows' ends
    void placePresets(juce::Rectangle<int> r);   // the menus side by side and, when there is room, their arrows
    void forgetPresets();                        // other ROMs: the list goes until the machine runs
    void chooseRoms();
    void setMode(bool hardware);
    void layoutSize();
    bool steadyWindow() const;
    void layoutNative();
    int easyHeight() const;   // the rows' part of the easy layout
    // Box columns: two when two boxes or a wide one are shown; with Info::hide_unused and no wide
    // box, three narrower ones where two would make the window taller than kMaxEditorH (kit_editor.cpp)
    int columns() const;
    int boxW() const;
    int chromeH() const;   // the window's height outside the rows (title, page buttons, presets, status)
    bool hardwareTwoRows() const;   // the hardware view's bar takes two rows (a narrow panel)
    int titleW(float size) const;   // the plugin's name's width at that size
    void layoutHardware();
    std::vector<int> groupCounts(int& shared) const;   // rows shown, per group
    std::vector<int> shownGroups() const;              // the groups with rows shown, in order
    std::vector<Row*> boxRows(int g) const;            // a box's rows shown, in order
    int boxBodyH(int g) const;                         // their height, sub-headings (Param::section) included
    bool isWide(int g) const { return g >= 0 && g < int(groupWide_.size()) && groupWide_[size_t(g)]; }
    // Info::wide_groups: where a wide box's rows go on to its right half (an index into boxRows), the
    // halves' heights chosen as even as the rows allow, the left one the taller
    size_t wideSplit(int g, int* leftH = nullptr, int* rightH = nullptr) const;
    // where a wide box's rows break into its columns (Info::wide_columns - 1 breaks), and its tallest column
    std::vector<size_t> wideSplits(int g, int* tallest = nullptr) const;
    int segmentH(const std::vector<Row*>& rows, size_t from, size_t to) const;   // rows [from, to) as one column
    // Info::hide_unused: boxes stacked in each column on their own (each to the shorter column), so
    // a short box leaves no gap beside a tall one; {group, column (-1: wide), y, height}, and the total height
    struct Placed {
        int group, col, y, h;
    };
    std::vector<Placed> stacked(int& height, int cols = 0) const;   // cols 0: columns()
    std::vector<std::vector<int>> gridRows() const;    // without hide_unused: boxes two to a row, a wide one alone
    bool groupOnPage(int g) const;
    bool pageHasRows(int page) const;                  // Info::hide_unused: a row of the page's own boxes is shown
    bool rowShown(const Row& r) const;
    void showRows();                                   // components' visibility from mode, page, hidden
    void setPage(int page);
    bool pagesShown() const { return !pageButtons_.empty() && haveShown_; }   // Info::pages, once a machine runs
    // Info::units: the box Units::group as a strip over the page buttons, in the easy controls while a machine runs
    struct Strip;
    bool stripShown() const;
    int stripH() const;
    void layoutStrip(juce::Rectangle<int> box);
    void stripRows(std::vector<Row*>& line, std::vector<Row*>& runs, std::vector<Row*>& rest) const;
    void updateStrip(const Readouts& r);   // the routing drawn, which processors are silenced, whose page shows, the cards' notes

    // A momentary parameter's button: on while held, and for at least half a second (a click still
    // does the job). The release is owned here, so one still due, or a button still held, when the
    // editor closes happens then: not later, on a parameter that may be gone with the plugin.
    struct Momentary : juce::Timer {
        juce::AudioProcessorParameter* param = nullptr;
        juce::uint32 pressedAt = 0;   // while held
        bool on = false;              // its change gesture is open
        void down() {
            if (on || param->getValue() >= 0.5f) return;
            on = true;
            pressedAt = juce::jmax(juce::uint32(1), juce::Time::getMillisecondCounter());
            param->beginChangeGesture();
            param->setValueNotifyingHost(1.0f);
        }
        void up() {
            if (!on || !pressedAt) return;
            const auto held = juce::Time::getMillisecondCounter() - pressedAt;
            pressedAt = 0;
            if (held >= 500) finish();
            else startTimer(int(500 - held));
        }
        void finish() {
            stopTimer();
            if (!on) return;
            on = false;
            pressedAt = 0;
            param->setValueNotifyingHost(0.0f);
            param->endChangeGesture();
        }
        void timerCallback() override { finish(); }
        ~Momentary() override { finish(); }
    };

    struct Row {
        juce::Label name, readout;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<StepCombo> combo;
        std::unique_ptr<juce::ToggleButton> toggle;
        std::unique_ptr<Momentary> momentary;     // push's parameter (outlives push, whose callback uses it)
        std::unique_ptr<juce::TextButton> push;   // Param::momentary
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sa;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> ca;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> ba;
        std::unique_ptr<StepCombo> sync;   // Param::tempo_sync: Free or a note value
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> syncA;
        bool readoutRed = false;   // synced to a note the machine cannot reach at this tempo (Processor::syncFits())
        bool syncGone = false;   // Param::sync_listed: no time now, no Sync menu (its column stays, the rows aligned)
        int group = -1;   // index in groups_, or -1: the shared controls under the boxes
        int pos = 0;      // order in its box (Param::group_pos)
        juce::String section;       // the sub-heading shown over it: Param::section, or the machine's (Readouts::Choice)
        juce::String baseSection;   // Param::section
        bool hidden = false;   // Info::hide_unused: the readout says it does nothing now
        bool soft = false;     // Param::soft: named by the machine (Readouts::label)
        bool meter = false;    // Readouts::Choice::meter: the readout alone, no control
        bool stripOnly = false;   // Info::units: a processor's Bypass or Solo, on its card (Strip), in no box
        int unit = -1;            // Info::units: the processor whose program this is (Unit::runs), its list on its card
        juce::String name0;    // the table's name, for a soft row the machine gives none
        // Readouts::choices: the machine's names for the values, a list in place of the slider while
        // it gives them; and the slider's range cut to what does anything now
        std::unique_ptr<StepCombo> named;
        std::vector<std::string> namesShown;
        Columns columnsShown;             // Readouts::Choice::columns
        std::vector<float> valuesShown;   // Readouts::Choice::values: the plain value of each name, or empty
        bool useNamed = false;
        // arrow keys beside the list (combo or named) while it holds kStepItems or more
        std::unique_ptr<StepButton> prev, next;
        bool steps = false;
        bool arrowsRight = false;   // they stand in the readout's column, which is blank: the list keeps its width
        StepCombo* list() const { return useNamed && named ? named.get() : slider ? nullptr : combo.get(); }   // the list shown, or null
        int topShown = -1;
        juce::NormalisableRange<double> fullRange;
        // drawn dimmed: the name (unused by the program), and the control that is (unused, or
        // tempo-synced); the control a row shows can change (slider or list), so it is kept by pointer
        bool nameDim = false;
        juce::Component* dimmed = nullptr;
        juce::Component* control() const {
            return useNamed && named ? (juce::Component*)named.get()
                   : slider ? (juce::Component*)slider.get()
                   : combo ? (juce::Component*)combo.get()
                   : push  ? (juce::Component*)push.get()
                           : toggle.get();
        }
    };

    ListLook look_;   // first: it outlives every component that draws with it
    Processor& proc_;
    juce::Label title_, status_;
    // A presets menu (Preset::menu): its box, its arrows, and its presets (presetList_ indices, in list order;
    // the box's item k + 1 is items[k]). The first is always there; the ROM chooser is its last item.
    struct PresetMenu {
        juce::String name;   // Preset::menu
        StepCombo box;
        StepButton prev{box, -1}, next{box, 1};
        bool arrowsFit = false;   // the layout left room for them
        std::vector<int> items;
        juce::String idle() const { return name.isEmpty() ? juce::String("Presets") : name; }   // its text holding none
    };
    std::vector<std::unique_ptr<PresetMenu>> menus_;
    int presetShown_ = -1;           // the preset whose name a menu box shows
    std::vector<juce::RangedAudioParameter*> paramPtrs_;   // the machine's parameters, in table order
    juce::TextButton romsButton_{"Choose ROMs..."};
    juce::TextButton modeButton_;
    std::unique_ptr<PanelView> panelView_;
    juce::TooltipWindow tooltips_{this, 600};
    std::vector<std::unique_ptr<Row>> rows_;
    std::unique_ptr<Strip> strip_;   // Info::units (after the rows: it goes first)
    int stripGroup_ = -1;
    juce::Rectangle<int> stripBox_;   // its box in the native layout (empty while not shown)
    // the kit's Mix row (the last row, after the machine's), or null when the unit mixes itself
    Row* mixRow() const;
    std::vector<Preset> presetList_;
    std::unique_ptr<juce::FileChooser> chooser_;
    bool romsShown_ = true;                     // the ROM button, while the ROMs need attention
    static constexpr int kChooseRomsItem = 100000;   // the presets menu's last item
    std::vector<juce::String> groups_;          // Param::group names, in order
    std::vector<std::pair<juce::Rectangle<int>, int>> boxes_;   // boxes shown and their group, in the native layout
    std::vector<std::pair<juce::Rectangle<int>, juce::String>> subheads_;   // sub-headings shown, in the native layout
    std::vector<int> groupPage_;                // per group: its page (Info::pages), or -1: every page
    std::vector<juce::String> groupTitle_;      // per group: the name shown (a page's prefix taken off)
    std::vector<bool> groupWide_;               // per group: Info::wide_groups
    std::vector<std::unique_ptr<juce::TextButton>> pageButtons_;
    int nativeW_ = 0, nativeH_ = 0;   // the layout's own size; the window shows it scaled
    int keepW_ = 0, keepH_ = 0;       // Info::steady_window: the largest easy-controls size yet
    uint64_t seenUpdates_ = ~0ull;
    bool haveShown_ = false;   // a machine was running at the last timer tick

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};

}  // namespace kit
