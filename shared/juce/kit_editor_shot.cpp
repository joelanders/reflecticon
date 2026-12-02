// <target>_editor_shot OUT.png [param=value ...] [hardware] [press=K1,K2,...]: the editor on a booted
// machine, offscreen, then a saved-state round trip into a fresh instance (ROMs from $<rom_env> or
// the remembered paths). Not shipped. Values are plain (e.g. decay=20). `hardware` shows the
// hardware panel; `press=` presses panel keys (decimal or 0x ids) in turn, 150 ms each, 250 ms
// apart, with audio running, then lets 1.5 s pass and adopts what the panel set. `wait=3` plays 3 s more first; `bpm=120` plays as
// a host at that tempo (for the Sync menus, e.g. delayASync=6). `preset=3` applies the machine's third preset
// (1-based, after the other settings) and lists them all. `page=1` shows the editor's second page.
// Before the shot it adopts what the unit holds, as the plugin's timer does, so sliders show it.
// `fit`: no shot; each factory preset in turn (`fit=5`: every 5th), each editor page on it, and fails
// (exit 1) where the easy-controls window is over 900 x 1512 points (a 14-inch MacBook Pro's
// screen below the menu bar, with the window's title bar; kit_editor.cpp, kMaxEditorH).
#include "kit_processor.hpp"
#include <juce_audio_utils/juce_audio_utils.h>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

struct FixedTempo : juce::AudioPlayHead {
    double bpm = 0;
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo p;
        if (bpm > 0) p.setBpm(bpm);
        return p;
    }
};

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    std::unique_ptr<kit::Processor> proc(dynamic_cast<kit::Processor*>(createPluginFilter()));
    proc->setPlayConfigDetails(2, 2, 48000, 512);
    proc->prepareToPlay(48000, 512);
    juce::StringArray presses;
    FixedTempo tempo;
    double wait = 0;   // `wait=3`: seconds more of audio before the snapshot
    int preset = 0;    // `preset=3`: 1-based
    int fit = 0;       // `fit` / `fit=5`: the layout-fit check, every n-th preset
    proc->setPlayHead(&tempo);
    for (int i = 2; i < argc; i++) {
        juce::String a(argv[i]);
        if (a == "hardware") {
            proc->setHardwareMode(true);
            continue;
        }
        if (a.startsWith("page=")) {   // the editor's page (Info::pages), 0-based
            proc->editorPage = a.fromFirstOccurrenceOf("=", false, false).getIntValue();
            continue;
        }
        if (a.startsWith("wait=")) {
            wait = a.fromFirstOccurrenceOf("=", false, false).getDoubleValue();
            continue;
        }
        if (a == "fit" || a.startsWith("fit=")) {
            fit = a == "fit" ? 1 : std::max(1, a.fromFirstOccurrenceOf("=", false, false).getIntValue());
            continue;
        }
        if (a.startsWith("preset=")) {
            preset = a.fromFirstOccurrenceOf("=", false, false).getIntValue();
            continue;
        }
        if (a.startsWith("bpm=")) {
            tempo.bpm = a.fromFirstOccurrenceOf("=", false, false).getDoubleValue();
            continue;
        }
        if (a.startsWith("press=")) {
            presses.addTokens(a.fromFirstOccurrenceOf("=", false, false), ",", "");
            continue;
        }
        if (auto* p = proc->params.getParameter(a.upToFirstOccurrenceOf("=", false, false)))
            p->setValueNotifyingHost(p->convertTo0to1(a.fromFirstOccurrenceOf("=", false, false).getFloatValue()));
    }
    proc->updateSynced();
    proc->host().sync();
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    auto run = [&](double seconds) {
        for (int k = 0; k < int(seconds * 48000 / 512) + 1; k++) {
            for (int i = 0; i < 512; i++) buf.setSample(0, i, 0.1f * std::sin(float(i) * 0.05f)), buf.setSample(1, i, 0.f);
            proc->processBlock(buf, midi);
        }
    };
    run(0.43);
    if (fit) {
        constexpr int kMaxW = 1512, kMaxH = 900;
        const int pages = std::max(1, int(proc->info().pages.size()));
        auto ps = proc->host().presets();
        int over = 0, tallest = 0, widest = 0, shown = 0;
        std::string tallest_at;
        auto measure = [&](const std::string& name) {
            proc->host().refresh_panel();
            proc->adoptPanelSettings();
            proc->host().sync();
            run(0.1);
            proc->host().refresh_readouts();
            for (int pg = 0; pg < pages; pg++) {
                proc->editorPage = pg;
                proc->editorScale = 1.0f;
                std::unique_ptr<juce::AudioProcessorEditor> ed(proc->createEditor());
                const int w = ed->getWidth(), h = ed->getHeight();
                shown++;
                if (h > tallest) tallest = h, tallest_at = name + ", page " + std::to_string(pg + 1);
                widest = std::max(widest, w);
                if (w > kMaxW || h > kMaxH) {
                    over++;
                    std::printf("  FAIL %s, page %d: %d x %d points\n", name.c_str(), pg + 1, w, h);
                }
            }
        };
        measure("the defaults");
        for (size_t i = 0; i < ps.size(); i += size_t(fit)) {
            proc->applyPreset(ps[i]);
            proc->updateSynced();
            proc->host().sync();
            run(2.0);
            measure(ps[i].name);
        }
        std::printf("  %s easy controls within %d x %d points on %d pages (the defaults and %s of %zu presets): tallest %d (%s), widest %d\n",
                    over ? "FAIL" : "ok  ", kMaxW, kMaxH, shown, fit == 1 ? "all" : ("every " + std::to_string(fit) + "th").c_str(),
                    ps.size(), tallest, tallest_at.c_str(), widest);
        return over ? 1 : 0;
    }
    if (preset > 0) {
        auto ps = proc->host().presets();
        for (size_t i = 0; i < ps.size(); i++) std::printf("  preset %zu: %s%s\n", i + 1, ps[i].name.c_str(), int(i) + 1 == preset ? "  <-" : "");
        if (preset <= int(ps.size())) proc->applyPreset(ps[size_t(preset - 1)]);
        proc->updateSynced();
        proc->host().sync();
        run(0.5);
    }
    for (auto& t : presses) {
        int id = t.trim().startsWithIgnoreCase("0x") ? t.trim().substring(2).getHexValue32() : t.trim().getIntValue();
        proc->host().panel_key(id, true);
        proc->host().refresh_panel();
        run(0.15);
        proc->host().panel_key(id, false);
        proc->host().refresh_panel();
        run(0.25);
    }
    if (!presses.isEmpty()) {
        run(1.5);
        proc->host().refresh_panel();
        proc->adoptPanelSettings();
        proc->host().sync();
        run(0.5);
    }
    run(wait);
    if (!presses.isEmpty() && wait > 0) {   // panels that time keys by the clock (a held reverb clear)
        juce::Thread::sleep(int(wait * 1000));
        proc->host().refresh_panel();
        proc->adoptPanelSettings();
        proc->host().sync();
        run(0.1);
    }
    proc->host().refresh_panel();
    proc->adoptPanelSettings();   // as the plugin's timer does: the sliders follow what the unit holds
    proc->host().sync();
    run(0.1);
    proc->host().refresh_panel();
    proc->host().refresh_readouts();
    std::unique_ptr<juce::AudioProcessorEditor> ed(proc->createEditor());
    ed->setVisible(true);
    if (const char* sc = std::getenv("KIT_SHOT_SCALE"))   // the window resized by the user
        ed->setSize(int(ed->getWidth() * std::atof(sc)), int(ed->getHeight() * std::atof(sc)));
    auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 2.0f);
    juce::File out(juce::File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? argv[1] : "editor.png"));
    out.deleteFile();
    {
        juce::FileOutputStream os(out);
        juce::PNGImageFormat().writeImageToStream(img, os);
    }
    auto before = proc->host().readouts();
    std::printf("%s, latency %d, status: %s\n  panel [%s]\n", out.getFullPathName().toRawUTF8(), proc->getLatencySamples(),
                proc->status().toRawUTF8(), before.panel.c_str());
    std::printf("  machine status [%s] readouts:", before.status.c_str());
    for (size_t i = 0; i < before.param.size() && i < proc->info().params.size(); i++)
        if (!before.param[i].empty()) std::printf(" %s=[%s]", proc->info().params[i].id.c_str(), before.param[i].c_str());
    std::printf("\n");
    if (proc->hasPanel()) {
        auto ps = proc->host().panel();
        std::printf("  hardware panel: valid %d, alpha [%s], LEDs lit:", int(ps.valid), ps.alpha.c_str());
        for (size_t i = 0; i < ps.leds.size(); i++)
            if (ps.leds[i]) std::printf(" %d", int(i));
        std::printf(", adopt serial %u\n  params:", ps.adopt_serial);
        for (auto& prm : proc->info().params)
            std::printf(" %s=%s", prm.id.c_str(), proc->params.getParameter(prm.id)->getCurrentValueAsText().toRawUTF8());
        std::printf("\n");
    }
    ed.reset();

    juce::MemoryBlock st;
    proc->getStateInformation(st);
    std::unique_ptr<kit::Processor> p2(dynamic_cast<kit::Processor*>(createPluginFilter()));
    p2->setStateInformation(st.getData(), int(st.getSize()));
    p2->setPlayConfigDetails(2, 2, 44100, 256);
    p2->prepareToPlay(44100, 256);
    auto after = p2->host().readouts();
    bool same = before.panel == after.panel && before.param == after.param;
    std::printf("state %d bytes; restored panel [%s]: %s\n", int(st.getSize()), after.panel.c_str(), same ? "same" : "DIFFERENT");
    if (!same)
        for (size_t i = 0; i < before.param.size() && i < after.param.size(); i++)
            if (before.param[i] != after.param[i])
                std::printf("  %s: [%s] -> [%s]\n", proc->info().params[i].id.c_str(), before.param[i].c_str(), after.param[i].c_str());
    p2.reset();
    proc.reset();
    return same ? 0 : 1;
}
