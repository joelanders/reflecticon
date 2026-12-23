#include "kit_processor.hpp"
#include "kit_editor.hpp"

namespace kit {

static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout(const Info& info, const Processor* proc) {
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    for (size_t i = 0; i < info.params.size(); i++) {
        auto& p = info.params[i];
        ParameterID id{p.id, 1};
        switch (p.kind) {
        case Param::Choice: {
            StringArray c;
            for (auto& s : p.choices) c.add(s);
            l.add(std::make_unique<AudioParameterChoice>(id, p.name, c, int(p.def)));
            break;
        }
        case Param::Bool: l.add(std::make_unique<AudioParameterBool>(id, p.name, p.def > 0.5f)); break;
        case Param::Int: {
            auto a = AudioParameterIntAttributes().withLabel(p.unit);
            if (p.soft)   // the machine's name and text for the value it holds
                a = a.withStringFromValueFunction([proc, i](int v, int) { return proc->softText(i, float(v)); });
            l.add(std::make_unique<AudioParameterInt>(id, p.name, int(p.min), int(p.max), int(p.def), a));
            break;
        }
        case Param::Float: {
            auto a = AudioParameterFloatAttributes().withLabel(p.unit);
            if (p.soft)
                a = a.withStringFromValueFunction([proc, i](float v, int) { return proc->softText(i, v); });
            l.add(std::make_unique<AudioParameterFloat>(id, p.name, NormalisableRange<float>(p.min, p.max), p.def, a));
            break;
        }
        }
    }
    // Sync menus for the times that may follow the host tempo
    for (auto& p : info.params)
        if (p.tempo_sync)
            l.add(std::make_unique<AudioParameterChoice>(ParameterID{Processor::syncId(p), 1}, p.name + " sync",
                                                         Processor::syncChoices(), 0));
    // The kit's own: wet/dry, after the machine (the hardware gives the effect only), unless the unit
    // has its own direct/effect mix.
    if (!info.own_mix)
        l.add(std::make_unique<AudioParameterFloat>(
        ParameterID{"mix", 1}, "Mix", NormalisableRange<float>(0.0f, 100.0f), 100.0f,
        AudioParameterFloatAttributes().withLabel("%").withStringFromValueFunction(
            [](float v, int) { return String(roundToInt(v)) + " % wet"; })));
    return l;
}

// A soft parameter's host text: "label value" as the machine shows it while v is the value it holds,
// else the number.
juce::String Processor::softText(size_t i, float v) const {
    const auto& p = type_.info.params[i];
    const auto num = p.kind == Param::Int ? juce::String(juce::roundToInt(v)) : juce::String(v, 3);
    const auto* now = host_ ? params.getRawParameterValue(p.id) : nullptr;
    if (!now || std::abs(now->load() - v) > 1e-4f * std::max(1.0f, p.max - p.min)) return num;
    auto [text, label] = host_->readout(i);
    const auto t = juce::String(text).trim(), l = juce::String(label).trim();
    if (t.isEmpty()) return num;
    return l.isEmpty() ? t : l + " " + t;
}

Processor::Processor(const MachineType& type)
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      params(*this, nullptr, "params", makeLayout(type.info, this)), type_(type) {
    std::vector<const std::atomic<float>*> raw;
    for (size_t i = 0; i < type_.info.params.size(); i++) {
        auto& p = type_.info.params[i];
        raw.push_back(params.getRawParameterValue(p.id));
        if (p.tempo_sync) {   // the machine reads the synced value, which is the control's when off
            auto s = std::make_unique<Synced>();
            s->index = i;
            s->knob = raw.back();
            s->choice = params.getRawParameterValue(syncId(p));
            if (!p.sync_by.empty()) s->by = params.getRawParameterValue(p.sync_by);
            s->listed = p.sync_listed;
            s->value = s->knob->load();
            raw.back() = &s->value;
            synced_.push_back(std::move(s));
        }
    }
#ifdef JucePlugin_WantsMidiInput
    jassert(type_.info.midi_input == bool(JucePlugin_WantsMidiInput));   // Info::midi_input needs MIDI_INPUT in kit.cmake, and the reverse
#endif
    host_ = std::make_unique<Host>(type_, raw);
    mix_ = params.getRawParameterValue("mix");
    // a new instance opens the easy editor; KIT_EDITOR=hardware opens the panel (tests, pluginval)
    if (const char* ed = std::getenv("KIT_EDITOR"); ed && std::string(ed) == "hardware") hardware_ = true;
    findRomsAtStart();
    refreshSyncLimits();   // the machine's steps from the start, not the timer's first tick
    startTimerHz(10);
}

Processor::~Processor() { stopTimer(); }

// Move a settings file from where an older release kept it to where it now lives, once: only when there is no
// new one yet. Its folder goes too if nothing else is left in it (a user may have put ROMs there; then it stays,
// and the remembered paths still find them).
[[maybe_unused]] static void moveOldSettings(const juce::File& old, const juce::File& now) {
    if (now.exists() || !old.existsAsFile()) return;
    if (!now.getParentDirectory().createDirectory() || !old.moveFileTo(now)) return;
    auto folder = old.getParentDirectory();
    if (folder.getNumberOfChildFiles(juce::File::findFilesAndDirectories) == 0) folder.deleteFile();
}

juce::PropertiesFile& Processor::settings() {
    if (!settings_) {
        const juce::String name = type_.info.settings_name;
        juce::PropertiesFile::Options o;
        o.applicationName = name;
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
#if JUCE_LINUX || JUCE_BSD
        // On Linux PropertiesFile puts folderName straight under the home folder, so name ~/.config ourselves, as
        // JUCE's standalone wrapper does (it ignores $XDG_CONFIG_HOME, as JUCE's userApplicationDataDirectory
        // does). Up to v0.5.0-alpha.1 the settings were in ~/<name>/; bring them across so the ROMs stay found.
        o.folderName = "~/.config/" + name;
        moveOldSettings(juce::File("~/" + name).getChildFile(name + ".settings"), o.getDefaultFile());
#else
        o.folderName = name;
#endif
        settings_ = std::make_unique<juce::PropertiesFile>(o);
    }
    return *settings_;
}

void Processor::findRomsAtStart() {
    if (type_.info.roms.empty()) {   // a unit with no ROMs
        roms_ = recognise({}, {});
        boot({});
        return;
    }
    juce::StringArray tries;
    if (const char* env = std::getenv(type_.info.rom_env.c_str()); env && *env) tries.add(env);
    juce::StringArray remembered;
    remembered.addLines(settings().getValue("romPaths"));
    remembered.removeEmptyStrings();
    RomSet set;
    if (!tries.isEmpty() && readRoms(tries, set) && set.complete()) {
        roms_ = set;
        romPaths_ = tries;
    } else if (!remembered.isEmpty() && readRoms(remembered, set) && set.complete()) {
        roms_ = set;
        romPaths_ = remembered;
    } else {
        status_ = juce::String("no ROMs: choose or drop the files (or set ") + type_.info.rom_env + ")";
        statusOk_ = false;
        return;
    }
    boot({});
}

bool Processor::readRoms(const juce::StringArray& paths, RomSet& out) {
    std::vector<RomFile> files;
    auto add = [&](const juce::File& f) {
        if (!any_size_fits(type_.info.roms, size_t(f.getSize()))) return;
        juce::MemoryBlock mb;
        if (!f.loadFileAsData(mb)) return;
        auto* p = static_cast<const uint8_t*>(mb.getData());
        files.push_back({f.getFileName().toStdString(), f.getFullPathName().toStdString(),
                         std::vector<uint8_t>(p, p + mb.getSize())});
    };
    for (auto& path : paths) {
        juce::File f(path);
        if (f.isDirectory())
            for (auto& c : f.findChildFiles(juce::File::findFiles, false)) add(c);
        else if (f.existsAsFile())
            add(f);
    }
    out = recognise(type_.info.roms, files);
    return !files.empty();
}

void Processor::loadRoms(const juce::StringArray& paths) {
    if (type_.info.roms.empty()) return;   // nothing to load (a drop on the window does nothing)
    RomSet set;
    if (!readRoms(paths, set) || !set.complete()) {
        status_ = "not loaded: " + juce::String(set.describe(type_.info.roms));
        statusOk_ = false;
        return;
    }
    std::string err;
    if (!type_.boot(set, {}, &err)) {   // try it before forgetting the old set
        status_ = "cannot run: " + juce::String(err);
        statusOk_ = false;
        return;
    }
    roms_ = set;
    romPaths_ = paths;
    settings().setValue("romPaths", paths.joinIntoString("\n"));
    settings().saveIfNeeded();
    boot({});
}

void Processor::boot(const std::string& state) {
    if (!roms_.complete()) return;
    std::string err;
    auto m = type_.boot(roms_, state, &err);
    if (!m) {
        status_ = "cannot run: " + juce::String(err);
        statusOk_ = false;
        return;
    }
    host_->install(std::move(m));
    settledSerial_.store(0);
    adoptedSerial_ = 0;   // a new machine counts its offers from 0 (PanelState::adopt_serial)
    host_->refresh_readouts();   // its readouts, not the machine's before it
    {   // a new machine: the lists the last one had are no history for its own (a session's, restored)
        std::lock_guard<std::mutex> g(listedM_);
        for (auto& s : synced_) s->seenState = 0, s->seenTimes.clear(), s->seenLists.reset(), s->stale.store(false), s->state.store(0);
    }
    setLatencySamples(int(host_->latency()));
    status_ = juce::String(roms_.describe(type_.info.roms));
    statusOk_ = true;
}

const juce::StringArray& Processor::syncChoices() {
    static const juce::StringArray c{"Free", "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8", "1/8D",
                                     "1/4T", "1/4",  "1/4D",  "1/2T", "1/2",   "1/2D", "1/1",
                                     "2/1",  "4/1"};   // append only: sessions save the index
    return c;
}

double Processor::syncBeats(int choice) {
    static const double b[] = {0,         0.125, 0.25 * 2 / 3, 0.25, 0.375, 0.5 * 2 / 3, 0.5, 0.75,
                               2.0 / 3.0, 1.0,   1.5,          4.0 / 3.0, 2.0, 3.0, 4.0, 8.0, 16.0};
    return choice > 0 && choice < int(std::size(b)) ? b[choice] : 0.0;
}

int Processor::syncChoice(size_t i) const {
    for (auto& s : synced_)
        if (s->index == i) return int(std::lround(s->choice->load()));
    return 0;
}

bool Processor::syncFits(size_t i) const {
    for (auto& s : synced_)
        if (s->index == i) return s->fits.load();
    return true;
}

void Processor::updateSynced() {
    const double bpm = bpm_.load();
    for (auto& s : synced_) {
        const double beats = syncBeats(int(std::lround(s->choice->load())));
        const float by = s->by ? s->by->load() : 0.0f;
        const double unit = s->unit.load();
        if (!(beats > 0 && bpm > 0)) s->fits.store(true);
        if (s->listed) {   // the timer's value for the note (refreshSyncLimits()), while its list stands; else it waits as it is
            const float lv = s->listedValue.load();
            if (!(beats > 0 && bpm > 0)) s->value.store(s->knob->load());
            else if (s->state.load() == 2 && !s->stale.load() && s->listedChoice.load() == int(std::lround(s->choice->load())) &&
                     !std::isnan(lv))
                s->value.store(lv);
            else if (!s->held.load())
                s->value.store(s->knob->load());
            s->held.store(true);
            continue;
        }
        if (beats > 0 && bpm > 0 && std::isnan(unit)) {   // the machine's step is not known now (a memory loading): the value waits
            if (!s->held.load()) s->value.store(s->knob->load()), s->held.store(true);   // with nothing to wait at, the control's own
            continue;
        }
        s->value.store(beats > 0 && bpm > 0 ? synced_value(type_.info.params[s->index], bpm, beats, by, unit, s->top.load())
                                            : s->knob->load());
        if (beats > 0 && bpm > 0) s->fits.store(synced_fits(type_.info.params[s->index], bpm, beats, by, unit, s->top.load()));
        s->held.store(true);
    }
}

void Processor::refreshSyncLimits() {
    std::lock_guard<std::mutex> g(listedM_);
    std::shared_ptr<const std::vector<Readouts::Choice>> lists;
    bool read = false;
    for (auto& s : synced_) {
        const auto [unit, top] = host_->sync_limits(s->index);
        // An offline render runs far ahead of the timer that takes what a loaded memory set (adoptPanelSettings()). A step
        // known again after a load waits for that, or the note worked out in it is sent over the memory's own time.
        const bool wait = isNonRealtime() && !s->listed && std::isnan(s->unit.load()) && host_->adopt_serial() != settledSerial_.load();
        s->unit.store(wait ? std::nan("") : unit), s->top.store(top);
        if (!s->listed) continue;
        if (!read) lists = host_->choices(), read = true;
        if (std::isnan(unit) || !lists) {   // its list not known now (a load on its way): the value waits
            s->state.store(0);
            continue;
        }
        const Readouts::Choice* c = s->index < lists->size() ? &(*lists)[s->index] : nullptr;
        const bool timed = c && !c->sync_times.empty() && c->sync_times.size() == c->sync_values.size();
        const int st = timed ? 2 : 1;
        const int ch = int(std::lround(s->choice->load()));
        if (ch <= 0) s->stale.store(false);   // only a sync that is on goes off
        if (lists != s->seenLists || st != s->seenState) {   // the lists are made again only when they change
            if (ch > 0 && s->seenState != 0 && (st != s->seenState || (timed && c->sync_times != s->seenTimes))) s->stale.store(true);
            s->seenState = st;
            if (timed) s->seenTimes = c->sync_times;
            else s->seenTimes.clear();
            s->seenLists = lists;
        }
        const double beats = syncBeats(ch), bpm = bpm_.load();
        s->listedValue.store(timed && beats > 0 && bpm > 0
                                 ? listed_value(type_.info.params[s->index], c->sync_values, c->sync_times, bpm, beats)
                                 : std::nanf(""));
        s->fits.store(!(timed && beats > 0 && bpm > 0) || listed_fits(type_.info.params[s->index], c->sync_times, bpm, beats));
        s->listedChoice.store(ch);
        s->state.store(st);
        s->wasTime.store(timed);
    }
}

void Processor::dropStaleSyncs() {
    for (auto& s : synced_) {
        if (!s->listed) continue;
        if (std::lround(s->choice->load()) <= 0) {
            s->stale.store(false);
            continue;
        }
        if (!s->stale.load() && s->state.load() != 1) continue;
        const auto& info = type_.info.params[s->index];
        const float held = s->value.load();
        if (auto* prm = dynamic_cast<juce::RangedAudioParameter*>(params.getParameter(info.id))) {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(prm->convertTo0to1(held));
            prm->endChangeGesture();
        }
        if (auto* sp = params.getParameter(syncId(info))) {
            sp->beginChangeGesture();
            sp->setValueNotifyingHost(0.0f);
            sp->endChangeGesture();
        }
        s->stale.store(false);
    }
}

bool Processor::syncOffered(size_t i) const {
    for (auto& s : synced_)
        if (s->index == i) return !s->listed || s->wasTime.load() || std::lround(s->choice->load()) > 0;
    return false;
}

void Processor::timerCallback() {
    refreshSyncLimits();
    updateSynced();
    dropStaleSyncs();
    int l = int(host_->latency());
    if (l != getLatencySamples()) setLatencySamples(l);
    adoptPanelSettings();
}

void Processor::adoptPanelSettings() {
    if (!hasPanel()) return;
    const PanelState ps = host_->panel();
    if (ps.adopt_serial == adoptedSerial_) return;
    adoptedSerial_ = ps.adopt_serial;
    if (ps.adopt.empty()) {
        settledSerial_.store(ps.adopt_serial);
        return;
    }
    host_->adopt([&] {
        for (size_t i = 0; i < ps.adopt.size() && i < type_.info.params.size(); i++) {
            if (std::isnan(ps.adopt[i])) continue;
            auto* prm = dynamic_cast<juce::RangedAudioParameter*>(params.getParameter(type_.info.params[i].id));
            if (!prm) continue;
            if (syncChoice(i) > 0) {   // following the tempo: a new time set on the panel turns that off
                float now = 0;
                bool listed = false;
                for (auto& s : synced_)
                    if (s->index == i) now = s->value.load(), listed = s->listed;
                bool same = std::abs(ps.adopt[i] - now) < 0.5f;
                if (listed) {   // the same entry of its list (a soft slot's values are fractions of its range)
                    const auto lists = host_->choices();
                    const Readouts::Choice* c = lists && i < lists->size() ? &(*lists)[i] : nullptr;
                    same = c && !c->sync_values.empty() ? listed_entry(c->sync_values, ps.adopt[i]) == listed_entry(c->sync_values, now)
                                                        : std::abs(ps.adopt[i] - now) < 1e-6f;
                }
                if (same) continue;
                if (auto* sp = params.getParameter(syncId(type_.info.params[i]))) {
                    sp->beginChangeGesture();
                    sp->setValueNotifyingHost(0.0f);
                    sp->endChangeGesture();
                }
            }
            const float v = prm->convertTo0to1(prm->getNormalisableRange().snapToLegalValue(ps.adopt[i]));
            if (std::abs(v - prm->getValue()) < 1e-6f) continue;
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(v);
            prm->endChangeGesture();
        }
        // a tempo-synced parameter reaches the host as its synced value, which the timer refreshes: refresh
        // it now, or the host takes the old value as adopted and the machine is set back to it until the
        // next tick (the TC 2290 typed its old delay over one set on the panel)
        settledSerial_.store(ps.adopt_serial);
        refreshSyncLimits();
        updateSynced();
    }, &ps.adopt);
}

void Processor::applyPreset(const Preset& p) {
    auto set = [](juce::RangedAudioParameter* prm, float plain) {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost(prm->convertTo0to1(plain));
        prm->endChangeGesture();
    };
    host_->apply_preset(p.values, [&] {
        for (size_t i = 0; i < p.values.size() && i < type_.info.params.size(); i++) {
            if (std::isnan(p.values[i])) continue;
            const auto& info = type_.info.params[i];
            if (info.tempo_sync && syncChoice(i) > 0)   // the preset's time, not the tempo's
                if (auto* sp = params.getParameter(syncId(info))) set(sp, 0.0f);
            set(params.getParameter(info.id), p.values[i]);
        }
        if (p.mix >= 0)
            if (auto* m = params.getParameter("mix")) set(m, p.mix);
        updateSynced();   // the synced values the machine reads, before it is handed the set
    });
}

void Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    maxBlock_ = std::max(1, samplesPerBlock);
    host_->prepare(int(std::lround(sampleRate)), maxBlock_);
    setLatencySamples(int(host_->latency()));
    scratch_.setSize(2, maxBlock_);
    dry_.setSize(2, kDryRing);
    dry_.clear();
    dryAt_ = 0;
    mixPrev_ = mix_ ? mix_->load() * 0.01f : 1.0f;
}

bool Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() &&
           (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono());
}

void Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), nin = getTotalNumInputChannels();
    if (buffer.getNumChannels() < 2 || n == 0) return;
    const bool mono = type_.info.inputs == 1;
    if (maxBlock_ <= 0 || scratch_.getNumSamples() < maxBlock_) {   // not prepared
        buffer.clear();
        return;
    }
    if (!synced_.empty()) {   // times that follow the tempo
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
                if (auto bpm = pos->getBpm(); bpm && *bpm > 1.0) bpm_.store(*bpm);
        if (isNonRealtime()) refreshSyncLimits();   // the timer's part, in step with the render
        updateSynced();
    }
    if (isNonRealtime()) host_->render_block(n);
    // in chunks of the prepared block (a host may exceed it); the inputs are copied or mixed into
    // scratch_ first, since the outputs overwrite the buffer in place
    for (int at = 0; at < n; at += maxBlock_) {
        const int k = std::min(maxBlock_, n - at);
        const float* l = buffer.getReadPointer(0, at);
        const float* r = nin > 1 ? buffer.getReadPointer(1, at) : l;
        float* s0 = scratch_.getWritePointer(0);
        float* s1 = scratch_.getWritePointer(1);
        if (mono) {
            for (int i = 0; i < k; i++) s0[i] = nin > 1 ? 0.5f * (l[i] + r[i]) : l[i];
        } else {
            std::copy(l, l + k, s0);
            std::copy(r, r + k, s1);
        }
        // the dry signal, for the mix: kept until the machine's latency has passed
        float* d0 = dry_.getWritePointer(0);
        float* d1 = dry_.getWritePointer(1);
        for (int i = 0; i < k; i++) {
            d0[(dryAt_ + i) & (kDryRing - 1)] = l[i];
            d1[(dryAt_ + i) & (kDryRing - 1)] = r[i];
        }
        const float* ins[2] = {s0, s1};
        float* o0 = buffer.getWritePointer(0, at);
        float* o1 = buffer.getWritePointer(1, at);
        if (type_.info.midi_input)   // this chunk's events, at their places in it (any past the block's end: its last sample)
            for (auto it = midi.findNextSamplePosition(at); it != midi.cend(); ++it) {
                const auto m = *it;
                if (m.samplePosition >= at + k && at + k < n) break;
                host_->midi(m.data, m.numBytes, std::clamp(m.samplePosition - at, 0, k - 1));
            }
        host_->process(ins, o0, o1, k);
        const float mix = mix_ ? std::clamp(mix_->load() * 0.01f, 0.0f, 1.0f) : 1.0f;
        if (mix < 1.0f || mixPrev_ < 1.0f) {
            const int lat = std::clamp(getLatencySamples(), 0, kDryRing - maxBlock_ - 1);
            for (int i = 0; i < k; i++) {
                const float m = mixPrev_ + (mix - mixPrev_) * float(i + 1) / float(k);   // no zipper
                const int j = (dryAt_ + i - lat) & (kDryRing - 1);
                o0[i] = o0[i] * m + d0[j] * (1.0f - m);
                o1[i] = o1[i] * m + d1[j] * (1.0f - m);
            }
        }
        mixPrev_ = mix;
        dryAt_ = (dryAt_ + k) & (kDryRing - 1);
    }
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }

void Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree t(juce::Identifier(type_.info.state_tag));
    t.setProperty("version", 1, nullptr);
    t.setProperty("editorScale", editorScale, nullptr);
    if (!type_.info.pages.empty()) t.setProperty("editorPage", editorPage, nullptr);
    if (bpm_.load() > 0) t.setProperty("bpm", bpm_.load(), nullptr);   // synced times are right at load
    if (!synced_.empty()) {   // and what each was sent as: sent so again until the machine says its step (Readouts::sync_unit)
        juce::ValueTree sv("syncedValues");
        for (auto& s : synced_) sv.setProperty(juce::Identifier(type_.info.params[s->index].id), s->value.load(), nullptr);
        t.appendChild(sv, nullptr);
    }
    t.setProperty("roms", romPaths_.joinIntoString("\n"), nullptr);
    if (hasPanel()) {
        t.setProperty("editor", hardware_ ? "hardware" : "easy", nullptr);
        juce::ValueTree in("panelInputs");
        for (auto& pi : type_.info.panel.inputs) in.setProperty(juce::Identifier("i" + juce::String(pi.id)), host_->panel_input_value(pi.id), nullptr);
        t.addChild(in, -1, nullptr);
    }
    std::string ms = host_->machine_state();
    if (!ms.empty()) t.setProperty("machine", juce::Base64::toBase64(ms.data(), ms.size()), nullptr);
    t.addChild(params.copyState(), -1, nullptr);
    juce::MemoryOutputStream s(destData, false);
    t.writeToStream(s);
}

void Processor::setStateInformation(const void* data, int sizeInBytes) {
    auto t = juce::ValueTree::readFromData(data, size_t(sizeInBytes));
    if (!t.hasType(juce::Identifier(type_.info.state_tag))) return;
    if (auto p = t.getChildWithName(params.state.getType()); p.isValid()) params.replaceState(p);
    if (t.hasProperty("bpm") && bpm_.load() <= 0) bpm_.store(double(t.getProperty("bpm")));
    if (t.hasProperty("editorScale")) editorScale = std::clamp(float(t.getProperty("editorScale")), 0.5f, 3.0f);
    if (t.hasProperty("editorPage")) editorPage = std::clamp(int(t.getProperty("editorPage")), 0, std::max(0, int(type_.info.pages.size()) - 1));
    if (hasPanel()) {
        hardware_ = t.getProperty("editor").toString() == "hardware";
        if (auto in = t.getChildWithName("panelInputs"); in.isValid())
            for (auto& pi : type_.info.panel.inputs)
                if (in.hasProperty(juce::Identifier("i" + juce::String(pi.id))))
                    host_->panel_input(pi.id, float(in.getProperty(juce::Identifier("i" + juce::String(pi.id)))));
    }
    std::string ms;
    juce::MemoryOutputStream mb;
    if (juce::Base64::convertFromBase64(mb, t.getProperty("machine").toString()))
        ms.assign(static_cast<const char*>(mb.getData()), mb.getDataSize());
    juce::StringArray paths;
    paths.addLines(t.getProperty("roms").toString());
    paths.removeEmptyStrings();
    RomSet set;
    if (!paths.isEmpty() && paths != romPaths_ && readRoms(paths, set) && set.complete()) {
        roms_ = set;
        romPaths_ = paths;
    }
    // the synced values before the boot, so the machine's first call carries the session's values as the host
    // will hold them, not what the processor was built with (a machine may take that call as what the host
    // holds: the DP/4's take_edits)
    if (auto sv = t.getChildWithName("syncedValues"); sv.isValid())
        for (auto& s : synced_)
            if (const juce::Identifier id(type_.info.params[s->index].id); sv.hasProperty(id)) s->value.store(float(sv.getProperty(id))), s->held.store(true);
    if (!ms.empty() || !host_->has_machine()) boot(ms);
    host_->refresh_readouts();   // a synced time in the step the booted machine counts (Readouts::sync_unit)
    refreshSyncLimits();
    updateSynced();
    host_->sync();   // the session's parameters before the next block (offline renders)
}

}  // namespace kit
