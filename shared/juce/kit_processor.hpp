// kit::Processor: the AudioProcessor every machine plugin shares. A machine plugin supplies only
// a kit::MachineType (machine.hpp) and a createPluginFilter() returning a Processor for it
// (KIT_DEFINE_PLUGIN below).
//
// - Host parameters come from the machine's parameter table (APVTS); the kit::Host worker hands
//   changes to the machine.
// - Bring your own ROMs: $<rom_env> (a folder), else the paths this user chose last time (any
//   instance), else the editor's chooser or a file drop. Only paths are saved, never bytes.
// - Saved state: the parameters, the ROM paths and the machine's own state.
// - MIDI from the host reaches a machine whose Info::midi_input is set (Machine::midi), at each
//   event's place in the block.
#pragma once
#include "../core/host.hpp"
#include <juce_audio_processors/juce_audio_processors.h>

namespace kit {

class Processor : public juce::AudioProcessor, private juce::Timer {
public:
    explicit Processor(const MachineType& type);
    ~Processor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return type_.info.midi_input; }   // with MIDI_INPUT in kit.cmake
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override {   // the machine's own for its settings, else the type's
        const double t = host_ ? host_->tail() : -1.0;
        return t >= 0 ? t : type_.info.tail_seconds;
    }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // ---- for the editor (message thread) ----
    juce::AudioProcessorValueTreeState params;
    const Info& info() const { return type_.info; }
    Host& host() { return *host_; }
    // A Param::soft parameter's host text for plain value v (any thread but the audio thread).
    juce::String softText(size_t i, float v) const;
    // Files or folders; boots on success and remembers the paths for new instances.
    void loadRoms(const juce::StringArray& paths);
    juce::String status() const { return status_; }
    bool statusOk() const { return statusOk_; }   // running on a full ROM set; status() names it
    // Set the parameters from a machine preset, as one gesture each (hosts record it).
    void applyPreset(const Preset& p);
    // The editor shown: true = the hardware panel (only if the machine has one). Saved with the
    // session.
    bool hasPanel() const { return !type_.info.panel.empty(); }
    bool hardwareMode() const { return hasPanel() && hardware_; }
    float editorScale = 1.0f;   // the editor window's size against its native layout (saved)
    int editorPage = 0;         // the editor's page (Info::pages; saved)
    int lastPreset = -1;        // the preset the editor last applied (index into host().presets()), or -1; not saved
    void setHardwareMode(bool on) { hardware_ = on; }
    // Take settings the panel put the machine in into the host parameters (PanelState::adopt).
    // Called by the timer; public for tools that run without a message loop.
    void adoptPanelSettings();

    // ---- tempo sync (Param::tempo_sync) ----
    // The note values of a Sync menu, index 0 = Free (the control sets it); and their length in quarter notes.
    static const juce::StringArray& syncChoices();
    static double syncBeats(int choice);
    static juce::String syncId(const Param& p) { return juce::String(p.id) + "Sync"; }
    // The note value parameter i follows, or 0 when it follows its own control.
    int syncChoice(size_t i) const;
    // Whether that note is within the machine's reach at this tempo; false: it plays the nearest end of its range.
    bool syncFits(size_t i) const;
    // Work out the values the machine gets (any thread); the host's next poll applies them.
    void updateSynced();
    // The machine's step and limit for each synced parameter, from its readouts (message thread; the
    // timer calls it before updateSynced()).
    void refreshSyncLimits();
    // A listed time (Param::sync_listed) the sync is set on whose list changed, or that is no time now: its
    // sync goes off, the control set to the value it holds, so the machine is sent nothing. The timer's.
    void dropStaleSyncs();
    // Whether parameter i's Sync menu is offered now: a listed time only while it is one (or synced), and as it
    // was while a load makes its list unknown.
    bool syncOffered(size_t i) const;

private:
    void timerCallback() override;
    bool readRoms(const juce::StringArray& paths, RomSet& out);
    void findRomsAtStart();
    void boot(const std::string& state);
    juce::PropertiesFile& settings();

    const MachineType& type_;
    std::unique_ptr<Host> host_;
    RomSet roms_;
    juce::StringArray romPaths_;
    juce::String status_ = "no ROMs";
    bool statusOk_ = false;
    std::unique_ptr<juce::PropertiesFile> settings_;
    juce::AudioBuffer<float> scratch_;   // the mono mix, and a copy of a mono input
    static constexpr int kDryRing = 1 << 16;   // the dry signal, delayed by the latency for the mix
    juce::AudioBuffer<float> dry_;
    int dryAt_ = 0;
    std::atomic<float>* mix_ = nullptr;
    float mixPrev_ = 1.0f;
    int maxBlock_ = 0;
    bool hardware_ = false;
    uint32_t adoptedSerial_ = 0;
    std::atomic<uint32_t> settledSerial_{0};   // the last panel offer the parameters have taken (an offline render waits for it)
    struct Synced {   // a time the host tempo may set: what the machine gets instead of the control
        size_t index = 0;
        const std::atomic<float>* knob = nullptr;
        const std::atomic<float>* choice = nullptr;
        const std::atomic<float>* by = nullptr;   // Param::sync_by's value: the table a coded time's note is looked up in
        std::atomic<double> unit{0.0};            // the machine's step and limit for it now (Host::sync_limits)
        std::atomic<float> top{-1.0f};
        std::atomic<float> value{0.0f};
        std::atomic<bool> fits{true};             // the note is within the machine's reach (syncFits())
        std::atomic<bool> held{false};            // value is one to wait at while the step is not known (a session's, or the last sent)
        // Param::sync_listed: its times from the machine's list (Readouts::Choice::sync_times), worked out by the
        // timer (refreshSyncLimits())
        bool listed = false;
        std::atomic<int> state{0};                // 0 its list not known now, 1 no time now, 2 a time
        std::atomic<bool> wasTime{false};         // a time when its list was last known (the editor's Sync menu, kept through a load)
        std::atomic<bool> stale{false};           // its list changed while synced: the sync goes off (dropStaleSyncs())
        std::atomic<float> listedValue{0.0f};     // its value for the note, NaN for none
        std::atomic<int> listedChoice{-1};        // ... the note value it was worked out for
        int seenState = 0;                        // the timer's, under listedM_: the list it was last known with,
        std::vector<float> seenTimes;             // and the machine's lists it was compared against (the same
        std::shared_ptr<const std::vector<Readouts::Choice>> seenLists;   // pointer until they change)
    };
    std::mutex listedM_;
    std::vector<std::unique_ptr<Synced>> synced_;
    std::atomic<double> bpm_{0.0};   // the host's tempo, 0 until a block has told us

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
};

}  // namespace kit

// In the machine plugin's one .cpp: KIT_DEFINE_PLUGIN(dn780plug::machine_type())
#define KIT_DEFINE_PLUGIN(type_expr) \
    juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new kit::Processor(type_expr); }
