#include "PluginEditor.h"
#include "Theme.h"
#include "Exporter.h"
#include "Ui/Drawing.h"
#include "Ui/EditorLayout.h"
#include "Ui/EditorTexts.h"
#include "Core/BuildInfo.h"
#include "Core/Paths.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

DigAudioProcessorEditor::DigAudioProcessorEditor (DigAudioProcessor& p)
    : AudioProcessorEditor (&p), digProcessor (p), seqView (p)
{
    content.setInterceptsMouseClicks (false, true);   // Klick ins Leere geht ans Fenster (Tastatur-Fokus)
    content.onPaint = [this] (juce::Graphics& g) { paintContent (g); };
    content.onPaintOver = [this] (juce::Graphics& g) { paintContentOver (g); };
    addAndMakeVisible (content);
    setLookAndFeel (&lookAndFeel);
    for (int i = 0; i < dig::kNumPads; ++i)
    {
        pads[(size_t) i] = std::make_unique<PadButton> (digProcessor, i);
        content.addAndMakeVisible (*pads[(size_t) i]);
    }
    // nimmt die Maus nur für den Tooltip (Board 04); Klicks gehen ans Fenster weiter (Tastatur-Fokus)
    overview.setInterceptsMouseClicks (true, false);
    overview.setTooltip (text ("The whole record – flags 1–7 show where the pad chops sit · drag a flag to move that chop "
                               "(snaps to the beat) · the pad's dice brings the old spot back"));
    overview.previewMove = [this] (int pad, int64_t start) { return digProcessor.previewChopMove (pad, start); };
    overview.move = [this] (int pad, int64_t start)
    {
        digProcessor.moveChop (pad, start);
        refreshFromProcessor();
    };
    content.addAndMakeVisible (overview);
    content.addAndMakeVisible (logoArea);   // Tooltip am Logo (Text unten, sobald der Host bekannt ist); unter den Sheets
    statusArea.onClick = [this] { grabKeyboardFocus(); };
    content.addAndMakeVisible (statusArea);   // Tooltip: was der Modus tut (refreshFromProcessor)
    titleArea.onClick = [this] { grabKeyboardFocus(); };
    content.addAndMakeVisible (titleArea);    // Tooltip: voller Dateiname (Q3); recordLink liegt darüber

    nextButton.setButtonText ("NEXT RECORD");
    nextButton.setTooltip (nextTooltip (false));
    filterBar.onClick = [this] { filterSheet.open (digProcessor.getDigSelection()); };
    content.addAndMakeVisible (filterBar);
    filterSheet.onDone = [this] (const dig::filter::Selection& s) { digProcessor.setDigSelection (s); refreshFromProcessor(); };
    filterSheet.onDig = [this] (const dig::filter::Selection& s)
    {
        digProcessor.setDigSelection (s);
        if (! dig::setup::readyToDig())
            openSetup();   // Token / yt-dlp fehlen – erst einrichten
        else if (! digProcessor.getDigStatus().isBusy())
            digProcessor.digNextRecord (false);
        refreshFromProcessor();
    };
    filterSheet.onCount = [this] (const dig::filter::Selection& s) { return digProcessor.requestCatalogCount (s); };
    content.addChildComponent (filterSheet);
    setupSheet.onClose = [this] { grabKeyboardFocus(); refreshFromProcessor(); };
    content.addChildComponent (setupSheet);
    nextButton.onClick = [this]
    {
        if (digProcessor.getDigStatus().isBusy())
            digProcessor.cancelDig();
        else if (! dig::setup::readyToDig())
            openSetup();   // erst einrichten statt Fehlermeldung
        else
            digProcessor.digNextRecord();
        refreshFromProcessor();
    };
    styleButton (nextButton, true, true);   // LED: nächste Platte liegt bereit
    nextButton.getProperties().set ("textSize", 12.5f);   // U2a: einzige Signal-Taste, etwas größer
    content.addAndMakeVisible (nextButton);

    // Titel/Cover und „Data provided by Discogs“ öffnen die Discogs-Seite der Platte (Credits, Label → Samples klären)
    for (auto* link : { &recordLink, &discogsCredit })
    {
        link->setMouseCursor (juce::MouseCursor::PointingHandCursor);
        link->setWantsKeyboardFocus (false);
        link->setMouseClickGrabsKeyboardFocus (false);
        link->onClick = [link] { if (link->url.isNotEmpty()) dig::web::open (juce::URL (link->url)); };
        content.addChildComponent (*link);
    }
    // V4: fehlende Projekt-Platte (Cache geräumt) – ein Klick holt dasselbe Video an dieselbe Stelle, die Chops passen wieder
    redigButton.accent = true;
    redigButton.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    redigButton.setWantsKeyboardFocus (false);
    redigButton.setMouseClickGrabsKeyboardFocus (false);
    redigButton.setTooltip (text ("Download this record again from YouTube – same place, your chops come back"));
    redigButton.onClick = [this]
    {
        if (! dig::setup::readyToRedig())
            openSetup();   // ohne yt-dlp: erst einrichten
        else
            digProcessor.redigMissingRecord();
        refreshFromProcessor();
    };
    content.addChildComponent (redigButton);
    recordLink.setTooltip (text ("Open this record on discogs.com – credits, label, everything you need to clear a sample"));
    discogsCredit.setTooltip (text ("Data provided by Discogs – opens this record on discogs.com"));

    backButton.setTooltip (text ("◀ Previous record – comes instantly from the history · key ←"));
    backButton.onClick = [this] { digProcessor.digBack(); refreshFromProcessor(); };
    backButton.setWantsKeyboardFocus (false);
    content.addAndMakeVisible (backButton);
    forwardButton.setTooltip (text ("▶ Next record in the history (doesn't dig – NEXT RECORD gets new ones) · key →"));
    forwardButton.onClick = [this] { digProcessor.digForward(); refreshFromProcessor(); };
    forwardButton.setWantsKeyboardFocus (false);
    content.addAndMakeVisible (forwardButton);

    loadButton.setButtonText (text ("Load …"));
    loadButton.setTooltip (text ("Load an audio file (or just drop it on the window)"));
    loadButton.onClick = [this] { openFileChooser(); };

    loopButton.setButtonText ("LOOP");
    loopButton.setTooltip ("Pad loops");
    loopButton.onClick = [this] { digProcessor.setPlayMode (dig::PlayMode::loop); refreshFromProcessor(); };

    trigButton.setButtonText ("TRIG");
    trigButton.setTooltip ("Pad plays once per hit");
    trigButton.onClick = [this] { digProcessor.setPlayMode (dig::PlayMode::trig); refreshFromProcessor(); };

    gateButton.setButtonText ("GATE");
    gateButton.setTooltip ("On: sounds only while held");
    gateButton.onClick = [this] { digProcessor.setGateOn (! digProcessor.isGateOn()); refreshFromProcessor(); };


    pickButton.setTooltip (text ("Rolls new chops from the same record – for all pads · key P"));
    pickButton.onClick = [this] { digProcessor.pickAllChops(); refreshFromProcessor(); };
    content.addAndMakeVisible (pickButton);

    halfButton.setButtonText (text ("½"));
    halfButton.setTooltip (text ("½ shorter: halves the length of the selected pad · key , (comma)"));
    halfButton.onClick = [this] { digProcessor.resizeSelectedChop (false); refreshFromProcessor(); };
    doubleButton.setButtonText (text ("2×"));
    doubleButton.setTooltip (text ("2× longer: doubles the length of the selected pad · key . (period)"));
    doubleButton.onClick = [this] { digProcessor.resizeSelectedChop (true); refreshFromProcessor(); };
    halfButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    doubleButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    // Tilt dark ↔ bright: Doppelklick = neutral, als Parameter automatisierbar
    tiltSlider.setDoubleClickReturnValue (true, 0.0);
    tiltSlider.setTooltip (text ("Tone: left darker, right brighter · double-click = neutral"));
    tiltSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    tiltSlider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    tiltSlider.setWantsKeyboardFocus (false);
    tiltSlider.setMouseClickGrabsKeyboardFocus (false);
    tiltAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        digProcessor.parameters, DigAudioProcessor::kTiltParamId, tiltSlider);
    content.addAndMakeVisible (tiltSlider);

    // OUTPUT: Abhörlautstärke −24 … +6 dB (Doppelklick = 0 dB); Platten sind beim Laden schon angeglichen
    outputSlider.setDoubleClickReturnValue (true, 0.0);
    outputSlider.setTooltip (text ("Output volume · every record is matched in loudness when it loads · double-click = 0 dB"));
    outputSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    outputSlider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    outputSlider.setWantsKeyboardFocus (false);
    outputSlider.setMouseClickGrabsKeyboardFocus (false);
    outputAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        digProcessor.parameters, DigAudioProcessor::kOutputParamId, outputSlider);
    outputSlider.onValueChange = [this] { refreshFromProcessor(); };
    content.addAndMakeVisible (outputSlider);

    // Pitch −12 … +12 st (Doppelklick = 0) + TAPE (Tonhöhe und Tempo zusammen, wie eine schneller gedrehte Platte)
    pitchSlider.setTooltip (text ("Pitch −12 … +12 semitones · double-click = 0"));
    pitchSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    pitchSlider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    pitchSlider.setWantsKeyboardFocus (false);
    pitchSlider.setMouseClickGrabsKeyboardFocus (false);
    pitchAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        digProcessor.parameters, DigAudioProcessor::kPitchParamId, pitchSlider);
    pitchSlider.onValueChange = [this] { refreshFromProcessor(); };
    content.addAndMakeVisible (pitchSlider);

    tapeButton.setButtonText ("TAPE");
    tapeButton.setTooltip (text ("On: pitch and tempo change together – like a record spun faster"));
    tapeButton.onClick = [this] { digProcessor.setTapeOn (! digProcessor.isTapeOn()); refreshFromProcessor(); };

    // Key-Lock: Klick auf das Key-Feld öffnet das Menü
    keyField.setWantsKeyboardFocus (false);
    keyField.setMouseClickGrabsKeyboardFocus (false);
    keyField.onClick = [this]
    {
        juce::Component::SafePointer<DigAudioProcessorEditor> safe (this);
        buildKeyMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&keyField),
                                      [safe] (int result)
                                      {
                                          if (safe != nullptr && result > 0)
                                              safe->chooseKeyLock (result - 1);
                                      });
    };
    content.addAndMakeVisible (keyField);
    for (int st = 0; st < dig::kNumStems; ++st)
    {
        auto channel = std::make_unique<StemChannel> (st);
        channel->onToggle = [this, st] { digProcessor.setStemOn (st, ! digProcessor.isStemOn (st)); refreshFromProcessor(); };
        channel->onSolo = [this, st] { digProcessor.setStemSolo (st, ! digProcessor.isStemSolo (st)); refreshFromProcessor(); };
        content.addAndMakeVisible (*channel);
        stemChannels[(size_t) st] = std::move (channel);
    }
    stemLock.onClick = [this] { digProcessor.setStemLock (! digProcessor.isStemLock()); refreshFromProcessor(); };
    content.addAndMakeVisible (stemLock);
    content.addChildComponent (stemBadge);   // sichtbar, sobald eine Platte da ist

    // SYNC / BPM: mit Host-Tempo folgt Crate Cat dem Projekt; sonst Zahl ziehen, −/+, Doppelklick = Original
    syncButton.setButtonText ("SYNC");
    syncButton.onClick = [this] { digProcessor.setSyncOn (! digProcessor.isSyncOn()); refreshFromProcessor(); };
    bpmField.onDragSteps = [this] (int steps) { nudgeBpm (steps); };
    bpmField.onReset = [this] { digProcessor.setManualBpm (0.0); refreshFromProcessor(); };
    content.addAndMakeVisible (bpmField);
    bpmMinus.setButtonText (text ("−"));
    bpmPlus.setButtonText ("+");
    bpmMinus.setTooltip (text ("1 BPM slower"));
    bpmPlus.setTooltip (text ("1 BPM faster"));
    bpmMinus.onClick = [this] { nudgeBpm (-1); };
    bpmPlus.onClick = [this] { nudgeBpm (1); };

    // Settings
    settingsButton.setWantsKeyboardFocus (false);
    settingsButton.setMouseClickGrabsKeyboardFocus (false);
    content.addAndMakeVisible (settingsButton);
    settingsButton.setTooltip (text ("Settings: setup (Discogs token, tools), pad engine, space bar, size, keys, export folder"));
    settingsButton.onClick = [this]
    {
        juce::Component::SafePointer<DigAudioProcessorEditor> safe (this);
        buildSettingsMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&settingsButton),
                                           [safe] (int result)
                                           {
                                               if (safe != nullptr && result > 0)
                                                   safe->chooseSettingsItem (result);
                                           });
    };

    // PADS | SEQ
    padsPageButton.setButtonText ("PADS");
    seqPageButton.setButtonText ("SEQ");
    padsPageButton.setTooltip (text ("PADS: the 7 pads (main view)"));
    seqPageButton.setTooltip (text ("SEQ: record your pad playing as a take, edit it on the grid, drag it out as WAV/MIDI"));
    for (auto* b : { &padsPageButton, &seqPageButton })
    {
        styleButton (*b, true);
        content.addAndMakeVisible (*b);
    }
    padsPageButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    seqPageButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    padsPageButton.onClick = [this] { showSeqPage (false); };
    seqPageButton.onClick = [this] { showSeqPage (true); };
    content.addChildComponent (seqView);
    showSeqPage (false);

    // Hinweis einmalig beim ersten Öffnen (liegt über allem, deshalb als letztes Kind)
    samplesHint.onDismiss = [this]
    {
        digProcessor.setSamplesHintSeen (true);
        showSamplesHint (false);
    };

    // Crate: ☆ keep behält die Platte, CRATE zeigt alle behaltenen (Klick = laden)
    keepButton.setButtonText (text ("☆"));
    keepButton.setTooltip (text ("Keep the record – it goes into the crate (saved with the project); again = don't keep · key K"));
    keepButton.onClick = [this] { digProcessor.toggleKeepCurrentRecord(); refreshFromProcessor(); };
    crateButton.setTooltip (text ("Crate: all kept records – click one to load it again"));
    crateButton.onClick = [this]
    {
        juce::Component::SafePointer<DigAudioProcessorEditor> safe (this);
        buildCrateMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&crateButton),
                                        [safe] (int result)
                                        {
                                            if (safe != nullptr && result > 0)
                                                safe->chooseCrateItem (result);
                                        });
    };

    for (auto* b : { &loadButton, &loopButton, &trigButton, &gateButton, &halfButton, &doubleButton, &tapeButton, &syncButton,
                     &bpmMinus, &bpmPlus, &keepButton, &crateButton })
    {
        const bool withLed = b == &loopButton || b == &trigButton || b == &gateButton || b == &tapeButton || b == &syncButton || b == &keepButton;
        styleButton (*b, withLed);
        content.addAndMakeVisible (*b);
    }

    const auto wrapper = juce::String (juce::AudioProcessor::getWrapperTypeDescription (digProcessor.wrapperType));
    if (digProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        hostText = "Standalone app";
    else if (digProcessor.wrapperType == juce::AudioProcessor::wrapperType_Undefined)
        hostText = "Test environment";
    else
        hostText = wrapper + " in " + juce::String (juce::PluginHostType().getHostDescription());
    logoArea.setTooltip (getBuildDetails());
    logoArea.onClick = [this] { grabKeyboardFocus(); };
    setupSheet.setBuildInfo (getBuildDetails());

    setWantsKeyboardFocus (true);
    // Fenster an der Ecke größer/kleiner ziehen, Seitenverhältnis bleibt; Größe gilt für alle Projekte.
    // U3: feste Stufen 100 / 150 / 200 % (der Griff rastet ein; auch im ⚙-Menü unter „Size“)
    const float scale = AppSettings::nearestScaleStep (digProcessor.getSettings().windowScale);   // vor den Grenzen lesen
    stepConstrainer.setSizeLimits (juce::roundToInt (kWidth * AppSettings::kMinScale), juce::roundToInt (kHeight * AppSettings::kMinScale),
                                   juce::roundToInt (kWidth * AppSettings::kMaxScale), juce::roundToInt (kHeight * AppSettings::kMaxScale));
    stepConstrainer.setFixedAspectRatio ((double) kWidth / (double) kHeight);
    setConstrainer (&stepConstrainer);
    // Host darf nicht frei ziehen (VST3-Wrapper prüft dort nur Min/Max/Seitenverhältnis, nicht die Stufen);
    // der Ecken-Griff und ⚙ ▸ Size ändern die Größe weiter, der Wrapper meldet sie per resizeView an den Host.
    // Muss NACH setConstrainer stehen (setConstrainer setzt resizableByHost wieder auf true).
    setResizable (false, true);
    setSize (juce::roundToInt (kWidth * scale), juce::roundToInt (kHeight * scale));
    sizeReady = true;   // ab jetzt ist jede neue Größe die vom Nutzer (oder der DAW) gewählte
    if (! digProcessor.getSettings().samplesHintSeen)
        showSamplesHint (true);
    refreshFromProcessor();
    showKeyboardFocus (hasKeyboardFocus (false));   // frisch geöffnet meist ohne Fokus -> gedimmt
    startTimerHz (30);
    digProcessor.setExportPreRenderActive (true);   // Griffe sichtbar -> Pad-/Take-WAV vorab rendern
}

void DigAudioProcessorEditor::parentHierarchyChanged()
{
    AudioProcessorEditor::parentHierarchyChanged();
    showKeyboardFocus (hasKeyboardFocus (false));   // Host hängt das Fenster ein – Fokus erst bei Klick
}

DigAudioProcessorEditor::~DigAudioProcessorEditor()
{
    stopTimer();
    digProcessor.setExportPreRenderActive (false);   // ohne Fenster keine Griffe -> nichts vorab rendern
    setLookAndFeel (nullptr);
    fileChooser.reset();
    releaseAllHeldNotes();
    digProcessor.saveWindowScaleNow();   // Größe beim Schließen merken (beim Ziehen nur per Timer)
}

void DigAudioProcessorEditor::releaseAllHeldNotes()
{
    for (int i = 0; i < dig::kNumPads; ++i)
        if (std::exchange (keyIsDown[(size_t) i], false))
            digProcessor.keyboardState.noteOff (1, dig::noteForPad (i), 0.0f);
    if (spacePad >= 0)
    {
        digProcessor.keyboardState.noteOff (1, dig::noteForPad (spacePad), 0.0f);
        spacePad = -1;
    }
    seqView.releaseHeldPad();
    for (auto& pad : pads)
        if (pad != nullptr)
            pad->releaseHeld();
}

void DigAudioProcessorEditor::focusLost (FocusChangeType)
{
    shortcutDown = 0;
    releaseAllHeldNotes();
    showKeyboardFocus (false);
}

void DigAudioProcessorEditor::focusGained (FocusChangeType)
{
    showKeyboardFocus (true);
}

void DigAudioProcessorEditor::showKeyboardFocus (bool hasFocus)
{
    // in Hosts geht der Fokus beim Klick in die DAW weg – dann spielen Q W E R nichts; das soll man sehen
    for (auto& pad : pads)
        if (pad != nullptr)
            pad->setKeysDim (! hasFocus);
    seqView.setKeysDim (! hasFocus);
}

void DigAudioProcessorEditor::showSamplesHint (bool shouldShow)
{
    if (shouldShow)
    {
        if (samplesHint.getParentComponent() == nullptr)
            content.addChildComponent (samplesHint);
        samplesHint.toFront (false);
    }
    samplesHint.setVisible (shouldShow);
}

void DigAudioProcessorEditor::showSeqPage (bool shouldShowSeq)
{
    seqPage = shouldShowSeq;
    padsPageButton.setToggleState (! seqPage, juce::dontSendNotification);
    seqPageButton.setToggleState (seqPage, juce::dontSendNotification);
    for (auto& pad : pads)
        pad->setVisible (! seqPage);
    halfButton.setVisible (! seqPage);
    doubleButton.setVisible (! seqPage);
    for (auto* b : std::initializer_list<juce::Component*> { &loopButton, &trigButton, &gateButton, &pickButton })
        b->setVisible (! seqPage);   // U2c: Modusleiste – auf der SEQ-Seite nur PADS / SEQ
    seqView.setVisible (seqPage);
    seqView.refresh();
    repaint();
}

void DigAudioProcessorEditor::nudgeBpm (int steps)
{
    if (steps == 0 || digProcessor.isSyncedToHost())
        return;
    const double original = digProcessor.getRecordBpm();
    const double manual = digProcessor.getManualBpm();
    const double base = manual > 0.0 ? manual : original;
    if (! (base > 0.0))
        return;
    digProcessor.setManualBpm (std::round (base) + steps);
    refreshFromProcessor();
}

juce::String DigAudioProcessorEditor::getOutputText() const
{
    if (auto* p = digProcessor.parameters.getParameter (DigAudioProcessor::kOutputParamId))
        return p->getText (p->convertTo0to1 (shownOutputDb), 16);
    return {};
}

juce::String DigAudioProcessorEditor::getPitchText() const
{
    if (auto* p = digProcessor.parameters.getParameter (DigAudioProcessor::kPitchParamId))
        return p->getText (p->convertTo0to1 (shownPitch), 16);
    return {};
}

juce::String DigAudioProcessorEditor::getPitchHint() const
{
    if (dig::isKeyLocked (shownKeyLock))
    {
        // Key-Lock: TAPE ändert nur das Tempo, ohne TAPE ist die Tonart fest
        if (! shownTape)
            return text ("key fixed (key lock)");
        return shownPitch > 0.0f ? text ("faster only") : (shownPitch < 0.0f ? text ("slower only") : juce::String());
    }
    if (shownTape)
        return shownPitch > 0.0f ? text ("faster + higher") : (shownPitch < 0.0f ? text ("slower + lower") : juce::String());
    return std::abs (shownPitch) > 0.0f ? text ("tempo stays") : juce::String();
}

juce::PopupMenu DigAudioProcessorEditor::buildSettingsMenu() const
{
    const auto& st = digProcessor.getSettings();
    juce::PopupMenu menu;
    menu.addItem (31, text ("Setup … (Discogs token, yt-dlp, stem engine)"));
    menu.addSeparator();
    menu.addSectionHeader (text ("Pad engine (time-stretch for pitch / SYNC)"));
    menu.addItem (1, text ("High – best quality"), true, st.padEngine == AppSettings::PadEngine::high);
    menu.addItem (2, text ("Realtime – less CPU"), true, st.padEngine == AppSettings::PadEngine::realtime);
    menu.addSectionHeader (text ("Space bar"));
    menu.addItem (11, text ("Stops what's playing"), true, st.spaceBar == AppSettings::SpaceBar::stop);
    menu.addItem (12, text ("Plays the selected pad (hold)"), true, st.spaceBar == AppSettings::SpaceBar::lastPad);
    menu.addItem (13, text ("Passes it on to the DAW (DAW play/stop)"), true, st.spaceBar == AppSettings::SpaceBar::daw);
    {
        juce::PopupMenu size;   // U3: feste Fensterstufen
        for (size_t i = 0; i < AppSettings::kScaleSteps.size(); ++i)
        {
            const float step = AppSettings::kScaleSteps[i];
            size.addItem (41 + (int) i, juce::String (juce::roundToInt (step * 100.0f)) + " %", true,
                          std::abs (contentScale - step) < 0.01f);
        }
        menu.addSubMenu (text ("Size"), size);
    }
    {
        juce::PopupMenu tap;   // Raster für Antippen bei laufendem Transport (DAW-Noten bleiben genau)
        const auto q = digProcessor.getTapQuantize();
        tap.addItem (kTapMenuBase + 0, text ("1/4"), true, q == dig::TapQuantize::quarter);
        tap.addItem (kTapMenuBase + 1, text ("1/8"), true, q == dig::TapQuantize::eighth);
        tap.addItem (kTapMenuBase + 2, text ("1/16"), true, q == dig::TapQuantize::sixteenth);
        tap.addItem (kTapMenuBase + 3, text ("Off – plays at once"), true, q == dig::TapQuantize::off);
        menu.addSubMenu (text ("Tap quantize"), tap);
    }
    {
        juce::PopupMenu keys;   // nur zum Nachlesen
        const auto lines = getShortcutLines();
        for (int i = 0; i < lines.size(); ++i)
            keys.addItem (kKeysMenuBase + i, lines[i], false);
        menu.addSubMenu (text ("Keys"), keys);
    }
    menu.addSeparator();
    menu.addItem (51, text ("Show export folder"));   // wo gezogene WAV/MIDI liegen
    {
        juce::PopupMenu recent;   // zuletzt gezogene Dateien, Klick = im Finder / Explorer zeigen
        const auto files = digProcessor.getRecentExports();
        for (size_t i = 0; i < files.size(); ++i)
            recent.addItem (kRecentMenuBase + (int) i, files[i].getFileName(), files[i].existsAsFile());
        if (files.empty())
            recent.addItem (kRecentMenuBase - 1, text ("No exports yet"), false);
        menu.addSubMenu (text ("Recent exports"), recent);
    }
    menu.addItem (21, text ("Note: samples not cleared …"));
    return menu;
}

void DigAudioProcessorEditor::showExportFolder()
{
    const auto dir = dig::exporter::getDirectory();
    bool ok = dir.createDirectory().wasOk() && dir.isDirectory();
    if (ok)
    {
        if (const auto* hook = testShowFolder.load (std::memory_order_acquire))
            ok = (*hook) (dir);
        else
            ok = dir.startAsProcess();   // Ordner selbst öffnen (Finder / Explorer), nicht nur im übergeordneten markieren
    }
    // nicht stumm scheitern (z. B. Musik-Ordner auf nicht verbundenem OneDrive) – Hinweis im Display
    const auto s = digProcessor.getRecordStatus();
    folderError = ok ? juce::String() : text ("Export folder couldn't be opened: ") + dir.getFullPathName();
    folderErrorPath = s.path;
    updateRecordTexts (s);
    content.repaint();
}

juce::StringArray DigAudioProcessorEditor::getShortcutLines() const
{
    // gleiche Tasten wie triggerShortcut / keyStateChanged (dig::kPadKeys) / handleSpaceBar
    juce::String padKeys;
    for (int i = 0; i < dig::kNumPads; ++i)
        padKeys << (i == 0 ? "" : (i == 4 ? text (" · ") : juce::String (" "))) << juce::String::charToString (dig::kPadKeys[i]).toUpperCase();
    const auto space = digProcessor.getSettings().spaceBar;
    return { padKeys + text (" – play pads"),
             text ("N – next record"),
             text ("K – keep (crate)"),
             text ("P – pick all chops"),
             text ("1–7 – select pad"),
             text (", . – ½ / 2× chop"),
             text ("← → – previous / next record"),
             text ("Space – ") + (space == AppSettings::SpaceBar::stop      ? text ("stops what's playing")
                                  : space == AppSettings::SpaceBar::lastPad ? text ("plays the selected pad")
                                                                            : text ("goes to the DAW")) };
}

void DigAudioProcessorEditor::chooseSettingsItem (int itemId)
{
    switch (itemId)
    {
        case 1:  digProcessor.setPadEngine (AppSettings::PadEngine::high); break;
        case 2:  digProcessor.setPadEngine (AppSettings::PadEngine::realtime); break;
        case 11: digProcessor.setSpaceBar (AppSettings::SpaceBar::stop); break;
        case 12: digProcessor.setSpaceBar (AppSettings::SpaceBar::lastPad); break;
        case 13: digProcessor.setSpaceBar (AppSettings::SpaceBar::daw); break;
        case 21: showSamplesHint (true); break;
        case 31: openSetup(); break;
        case kTapMenuBase: case kTapMenuBase + 1: case kTapMenuBase + 2: case kTapMenuBase + 3:
            digProcessor.setTapQuantize (dig::tapQuantizeFromInt (itemId - kTapMenuBase)); break;
        case 51: showExportFolder(); break;
        case 41: case 42: case 43:
        {
            const float step = AppSettings::kScaleSteps[(size_t) (itemId - 41)];
            setSize (juce::roundToInt (kWidth * step), juce::roundToInt (kHeight * step));
            break;
        }
        default:
            if (itemId >= kRecentMenuBase && itemId < kRecentMenuBase + (int) dig::RecentExports::kMaxEntries)
            {
                const auto files = digProcessor.getRecentExports();
                if (const auto i = (size_t) (itemId - kRecentMenuBase); i < files.size() && files[i].existsAsFile())
                {
                    if (const auto* hook = testRevealFile.load (std::memory_order_acquire))
                        (*hook) (files[i]);
                    else
                        files[i].revealToUser();
                }
            }
            break;
    }
}

void DigAudioProcessorEditor::updateRecordLinks()
{
    // Nur Platten von Discogs (eigene Dateien haben keine Seite); nur echte Discogs-Adressen öffnen
    const auto url = shownInfo != nullptr ? juce::String::fromUTF8 (shownInfo->webUrl.c_str()) : juce::String();
    const bool show = url.startsWith ("https://www.discogs.com/");
    recordLink.url = discogsCredit.url = show ? url : juce::String();
    recordLink.setVisible (show);
    discogsCredit.setVisible (show);
    using dig::theme::pixelWidth;
    const auto l = computeLayout (content.getLocalBounds());
    auto meta = l.metaRow;
    if (historyText.isNotEmpty())
        meta.removeFromRight (pixelWidth (historyText, 1) + 12);
    if (show)
        discogsCredit.setBounds (meta.removeFromRight (pixelWidth (discogsCredit.getPixelText(), 1) + 6).expanded (0, 4));
    // V4 RE-DIG: rechts in der Infozeile, solange die Platte fehlt und nicht gerade neu geholt wird
    const bool redig = shownMissingPath.isNotEmpty() && ! (shownDig.isBusy() && shownDig.redownload);
    if (redig)
    {
        meta.removeFromRight (show ? 8 : 0);
        redigButton.setBounds (meta.removeFromRight (pixelWidth (redigButton.getPixelText(), 1) + 14).expanded (0, 4));
    }
    redigButton.setVisible (redig);
    if (! show)
        return;
    // Titel + Cover: so breit wie der Titel wirklich ist (rechts daneben öffnet ein Klick nichts)
    int width = pixelWidth (titleLine, 2);
    if (isCoverShown())
        width += dig::kCoverCells * juce::jmax (1, (l.metaRow.getBottom() - l.titleRow.getY()) / dig::kCoverCells) + 10;
    auto title = l.titleRow.withWidth (juce::jmin (width, l.titleRow.getWidth()));
    if (isCoverShown())
        title = title.withBottom (l.metaRow.getY() - 2);
    recordLink.setBounds (title.expanded (2, 2));
}

juce::StringArray DigAudioProcessorEditor::getInspectorLines() const
{
    if (! padSelectionShown || shownSelectedPad < 0 || shownSelectedPad >= dig::kNumPads)
        return juce::StringArray { text ("PAD –"), text ("–"), juce::String() };
    const auto sep = text (" · ");
    const auto chop = pads[(size_t) shownSelectedPad]->getChopText();
    const auto role = shownSelectedPad < 5 ? juce::String ("LOOP") : (shownSelectedPad == 5 ? juce::String ("DRUM BREAK")
                                                                                             : juce::String ("WILD"));
    // „2 bars · 1:23“ -> Länge „2 BARS“, Nebenzeile „1:23 · LOOP“ (ohne Takte steht dort „1:23 – 1:30“ als Länge)
    const auto length = chop.contains (sep) ? chop.upToFirstOccurrenceOf (sep, false, false) : chop;
    const auto where = chop.contains (sep) ? chop.fromFirstOccurrenceOf (sep, false, false) + sep : juce::String();
    return juce::StringArray { "PAD " + juce::String (shownSelectedPad + 1), (length.isEmpty() ? text ("–") : length).toUpperCase(),
                               where + role };
}

juce::String DigAudioProcessorEditor::getBuildText() const
{
    return "B" + juce::String (dig::build::number());
}

juce::String DigAudioProcessorEditor::getBuildDetails() const
{
    return "Crate Cat v" + juce::String (dig::build::version()) + text (" · Build ") + juce::String (dig::build::number())
           + text (" · ") + dig::build::time() + text (" · ") + hostText;
}

void DigAudioProcessorEditor::openSetup()
{
    filterSheet.close();
    setupSheet.open();
}

bool DigAudioProcessorEditor::handleSpaceBar (bool down)
{
    switch (digProcessor.getSettings().spaceBar)
    {
        case AppSettings::SpaceBar::daw:
            return false;   // nicht verbrauchen: die DAW bekommt die Taste
        case AppSettings::SpaceBar::stop:
            if (down)
                digProcessor.stopAllSound();
            return true;
        case AppSettings::SpaceBar::lastPad:
            if (down && spacePad < 0)
            {
                spacePad = digProcessor.getSelectedPad();
                digProcessor.keyboardState.noteOn (1, dig::noteForPad (spacePad), 1.0f);
            }
            else if (! down && spacePad >= 0)
            {
                digProcessor.keyboardState.noteOff (1, dig::noteForPad (spacePad), 0.0f);
                spacePad = -1;
            }
            return true;
    }
    return false;
}

juce::PopupMenu DigAudioProcessorEditor::buildCrateMenu() const
{
    juce::PopupMenu menu;
    const auto entries = digProcessor.getCrateEntries();
    const auto current = digProcessor.getRecordStatus().path;
    menu.addSectionHeader (text ("MY CRATE – ") + juce::String ((int) entries.size())
                           + (entries.size() == 1 ? text (" record") : text (" records")));
    juce::PopupMenu remove;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const auto path = juce::String::fromUTF8 (entries[i].path.c_str());
        const auto line = juce::String::fromUTF8 (dig::crateLine (entries[i]).c_str());
        const bool absolute = dig::paths::isLocalAbsolutePath (path);
        const bool exists = absolute && juce::File (path).existsAsFile();
        // aus Crate Cats Cache geräumt -> trotzdem wählbar, das Display bietet dann RE-DIG an
        const bool redig = ! exists && dig::fetch::redigVideoIdOfPath (path, dig::fetch::RecordFetcher::getCacheDirectory()).isNotEmpty();
        menu.addItem ((int) i + 1, exists ? line : line + (redig ? text (" (removed from cache – RE-DIG)") : text (" (file missing)")),
                      exists || redig,
                      current.isNotEmpty() && DigAudioProcessor::isSameCrateRecord (entries[i].path, current.toStdString()));
        remove.addItem (kCrateRemoveBase + (int) i, line);
    }
    if (! entries.empty())
    {
        menu.addSeparator();
        menu.addSubMenu (text ("Remove from the crate"), remove);
    }
    return menu;
}

void DigAudioProcessorEditor::chooseCrateItem (int itemId)
{
    const auto entries = digProcessor.getCrateEntries();
    if (itemId >= kCrateRemoveBase)
    {
        const auto i = (size_t) (itemId - kCrateRemoveBase);
        if (i < entries.size())
            digProcessor.removeFromCrate (juce::String::fromUTF8 (entries[i].path.c_str()));
    }
    else if (itemId >= 1 && (size_t) itemId <= entries.size())
    {
        // Pfad vom anderen Betriebssystem nie als juce::File – Cache-Platte im eigenen Cache suchen
        const auto path = juce::String::fromUTF8 (entries[(size_t) itemId - 1].path.c_str());
        const auto cacheDir = dig::fetch::RecordFetcher::getCacheDirectory();
        const auto id = dig::fetch::redigVideoIdOfPath (path, cacheDir);
        juce::File file;
        if (dig::paths::isLocalAbsolutePath (path))
            file = juce::File (path);
        else if (id.isNotEmpty())
            file = cacheDir.getChildFile (id).getChildFile (juce::File::createLegalFileName (
                       path.replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false)));
        // die gerade geladene (abgehakte) Platte nicht neu laden – das würfelte gezogene Chops und den Stem-Mix weg
        const auto status = digProcessor.getRecordStatus();
        const bool isCurrent = status.state != RecordStatus::State::error && status.state != RecordStatus::State::empty
                               && juce::File::isAbsolutePath (status.path) && juce::File (status.path) == file;
        if (file != juce::File() && (file.existsAsFile() || id.isNotEmpty()) && ! isCurrent)
            digProcessor.loadFile (file);
    }
    refreshFromProcessor();
}

juce::PopupMenu DigAudioProcessorEditor::buildKeyMenu() const
{
    const auto s = digProcessor.getRecordStatus();
    const int current = digProcessor.getKeyLock();
    const bool known = s.keyTonic >= 0;
    const auto suffix = s.keyMinor ? juce::String ("m") : juce::String();

    juce::PopupMenu menu;
    menu.addItem (dig::kKeyLockOff + 1, text ("Key lock off"), true, current == dig::kKeyLockOff);
    menu.addItem (dig::kKeyLockHold + 1,
                  known ? text ("Hold the key (≈") + s.key + ")" : text ("Hold the key"),
                  true, current == dig::kKeyLockHold);
    menu.addSectionHeader (known ? text ("Target key (record ≈") + s.key + ")"
                                 : text ("Target key (no key found)"));
    for (int pc = 0; pc < 12; ++pc)
    {
        const int choice = dig::kKeyLockFirstTarget + pc;
        juce::String label = juce::String (dig::pitchClassName (pc)) + suffix;
        if (known)
        {
            const int shift = dig::keyShiftSemitones (s.keyTonic, pc);
            label += shift == 0 ? text ("  (same)") : text ("  (") + (shift > 0 ? "+" : "") + juce::String (shift) + " st)";
        }
        menu.addItem (choice + 1, label, known, current == choice);
    }
    return menu;
}

void DigAudioProcessorEditor::chooseKeyLock (int choice)
{
    if (choice < 0 || choice >= dig::kKeyLockChoices)
        return;
    digProcessor.setKeyLock (choice);
    refreshFromProcessor();
}

void DigAudioProcessorEditor::StepConstrainer::checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>& previous,
                                                            const juce::Rectangle<int>& limits, bool isStretchingTop,
                                                            bool isStretchingLeft, bool isStretchingBottom, bool isStretchingRight)
{
    juce::ComponentBoundsConstrainer::checkBounds (bounds, previous, limits, isStretchingTop, isStretchingLeft, isStretchingBottom,
                                                   isStretchingRight);
    // U3: auf die nächste Stufe einrasten; die gezogene Kante bewegt sich, die gegenüberliegende bleibt stehen
    const float step = AppSettings::nearestScaleStep ((float) bounds.getWidth() / (float) kWidth);
    const int w = juce::roundToInt (kWidth * step), h = juce::roundToInt (kHeight * step);
    bounds = { isStretchingLeft ? bounds.getRight() - w : bounds.getX(), isStretchingTop ? bounds.getBottom() - h : bounds.getY(), w, h };
}

void DigAudioProcessorEditor::resized()
{
    // Inhalt bleibt in Grundgröße, wird als Ganzes aufs Fenster skaliert (Seitenverhältnis fest)
    contentScale = juce::jmax (0.1f, (float) getWidth() / (float) kWidth);
    content.setBounds (0, 0, kWidth, kHeight);
    content.setTransform (juce::AffineTransform::scale (contentScale));
    if (sizeReady)
        digProcessor.setWindowScale (contentScale);

    const auto l = computeLayout (content.getLocalBounds());
    const auto withLed = [] (juce::Rectangle<int> r) { return r.withTop (r.getY() - DigLookAndFeel::kLedSpace); };
    updateRecordLinks();

    loadButton.setBounds (l.loadButton);
    nextButton.setBounds (withLed (l.nextButton));
    // ◀ ▶ 24 px breit treffbar (Pfeil bleibt mittig, gleiche Stelle)
    backButton.setBounds (l.historyBack.expanded (1, 0));
    forwardButton.setBounds (l.historyForward.expanded (1, 0));
    keepButton.setBounds (withLed (l.keepButton));
    settingsButton.setBounds (l.settingsButton);
    logoArea.setBounds (l.logo);
    statusArea.setBounds (l.statusRow.expanded (0, 4));
    titleArea.setBounds (l.titleRow);
    crateButton.setBounds (l.crateButton);
    padsPageButton.setBounds (withLed (l.padsPage));
    seqPageButton.setBounds (withLed (l.seqPage));
    loopButton.setBounds (withLed (l.loopButton));
    trigButton.setBounds (withLed (l.trigButton));
    gateButton.setBounds (withLed (l.gateButton));
    pickButton.setBounds (l.pickButton);
    halfButton.setBounds (l.halfButton);
    doubleButton.setBounds (l.doubleButton);
    tiltSlider.setBounds (l.tiltSlider);
    pitchSlider.setBounds (l.pitchSlider);
    outputSlider.setBounds (l.outputSlider);
    tapeButton.setBounds (withLed (l.tapeButton));
    syncButton.setBounds (withLed (l.syncButton));
    keyField.setBounds (l.keyField);
    for (int st = 0; st < dig::kNumStems; ++st)
        stemChannels[(size_t) st]->setBounds (l.stemChannels[(size_t) st]);
    stemLock.setBounds (l.stemLock);
    stemBadge.setBounds (l.stemBadge);
    bpmField.setBounds (l.bpmField);
    bpmMinus.setBounds (l.bpmMinus);
    bpmPlus.setBounds (l.bpmPlus);

    overview.setBounds (l.overview);
    seqView.setBounds (l.padArea);
    samplesHint.setBounds (content.getLocalBounds());
    filterBar.setBounds (l.filterBar);
    filterSheet.setBounds (content.getLocalBounds());
    setupSheet.setBounds (content.getLocalBounds());
    const auto area = l.padArea;
    const int cellW = (area.getWidth() - 3 * 8) / 4;
    const int cellH = (area.getHeight() - 8) / 2;
    for (int i = 0; i < dig::kNumPads; ++i)
    {
        const int row = i / 4;
        const int col = i % 4;
        pads[(size_t) i]->setBounds (area.getX() + col * (cellW + 8), area.getY() + row * (cellH + 8), cellW, cellH);
    }
}

void DigAudioProcessorEditor::openFileChooser()
{
    auto startDir = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    const auto current = digProcessor.getRecordStatus().path;
    if (juce::File::isAbsolutePath (current) && juce::File (current).getParentDirectory().isDirectory())
        startDir = juce::File (current).getParentDirectory();

    fileChooser = std::make_unique<juce::FileChooser> (text ("Choose an audio file for Crate Cat"), startDir,
                                                       digProcessor.getSupportedWildcard());
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& chooser)
                              {
                                  const auto file = chooser.getResult();
                                  if (file.existsAsFile())
                                      digProcessor.loadFile (file);
                                  refreshFromProcessor();
                              });
}

juce::File DigAudioProcessorEditor::firstSupportedFile (const juce::StringArray& files) const
{
    for (const auto& path : files)
    {
        const juce::File f (path);
        if (digProcessor.isSupportedFile (f))
            return f;
    }
    return {};
}

bool DigAudioProcessorEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    return firstSupportedFile (files) != juce::File();
}

void DigAudioProcessorEditor::fileDragEnter (const juce::StringArray&, int, int)
{
    dragOver = true;
    repaint();
}

void DigAudioProcessorEditor::fileDragExit (const juce::StringArray&)
{
    dragOver = false;
    repaint();
}

void DigAudioProcessorEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    const auto file = firstSupportedFile (files);
    if (file != juce::File())
        digProcessor.loadFile (file);
    refreshFromProcessor();
    repaint();
}

//==============================================================================
void DigAudioProcessorEditor::mouseDown (const juce::MouseEvent&)
{
    grabKeyboardFocus();
}

namespace
{
    bool hasHostModifier (const juce::ModifierKeys& mods)
    {
        return mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown();
    }

    bool keyCurrentlyDown (int code)
    {
        if (const auto* hook = DigAudioProcessorEditor::testKeyDown.load (std::memory_order_acquire))
            return (*hook) (code);
        return juce::KeyPress::isKeyCurrentlyDown (code);
    }

    juce::ModifierKeys currentModifiers()
    {
        if (const auto* hook = DigAudioProcessorEditor::testModifiers.load (std::memory_order_acquire))
            return (*hook)();
        return juce::ModifierKeys::getCurrentModifiersRealtime();
    }
}

bool DigAudioProcessorEditor::keyPressed (const juce::KeyPress& key)
{
    // mit ⌘/Strg/Alt gehört jede Taste dem Host (⌘S speichert, ⌘W schließt …) – auch bei offenem Sheet.
    // Verbraucht Crate Cat sie, meldet JUCE sie unter macOS als erledigt und das DAW-Menü bekommt sie nie.
    if (hasHostModifier (key.getModifiers()))
        return false;
    if (setupSheet.isVisible() || filterSheet.isVisible())
    {
        // Leertaste bei offenem Sheet: wie eingestellt, nur ohne Pad zu spielen (Pads sind gesperrt, solange das Sheet offen ist)
        if (key == juce::KeyPress::spaceKey)
        {
            const auto mode = digProcessor.getSettings().spaceBar;
            if (mode == AppSettings::SpaceBar::stop)
                digProcessor.stopAllSound();
            return mode != AppSettings::SpaceBar::daw;
        }
        return setupSheet.isVisible() ? setupSheet.keyPressed (key) : filterSheet.keyPressed (key);
    }
    // Leertaste: je nach Settings (Loslassen passiert in keyStateChanged)
    if (key == juce::KeyPress::spaceKey)
    {
        if (spacePad >= 0)
            return true;   // Tasten-Wiederholung beim Halten
        return handleSpaceBar (true);
    }
    if (handleShortcut (key))
        return true;
    // Pad-Tasten verbrauchen (Note an/aus passiert in keyStateChanged).
    const auto c = key.getTextCharacter();
    return c < 128 && dig::padForKey (static_cast<char> (c)) >= 0;
}

bool DigAudioProcessorEditor::handleShortcut (const juce::KeyPress& key)
{
    // Kürzel neben den Pad-Tasten (Pad-Tasten Q W E R / A S D bleiben frei). Mit ⌘/Strg/Alt gehört die Taste dem Host;
    // was gerade nicht geht (Taste gesperrt), wird nicht verbraucht.
    const auto mods = key.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
        return false;
    // nur der erste Druck löst aus. Hält man die Taste, wiederholt das Betriebssystem sie – das wird verbraucht,
    // ohne erneut auszulösen (sonst kippt K hin und her, P würfelt mehrmals). Zurückgesetzt in keyStateChanged / focusLost.
    const int code = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) key.getKeyCode());
    if (shortcutDown != 0 && code == shortcutDown)
        return true;
    const bool used = triggerShortcut (key);
    if (used)
        shortcutDown = code;
    return used;
}

bool DigAudioProcessorEditor::triggerShortcut (const juce::KeyPress& key)
{
    const auto press = [] (juce::Button& b)
    {
        if (! b.isEnabled() || ! b.isVisible() || b.onClick == nullptr)
            return false;
        // bewusst onClick() statt triggerClick(). triggerClick() ist in JUCE asynchron (Klick kommt erst mit der
        // nächsten Nachricht – in den Tests ohne Nachrichtenschleife nie). onClick() umgeht aber Button::Listener,
        // Bedienungshilfen und clickingTogglesState: Kürzel-Tasten dürfen deshalb nur onClick benutzen und nicht selbst
        // umschalten (der Zustand kommt aus dem Prozessor, z. B. ★ über refreshFromProcessor).
        jassert (! b.getClickingTogglesState());
        b.onClick();
        return true;
    };
    if (key.isKeyCode (juce::KeyPress::leftKey))
        return press (backButton);
    if (key.isKeyCode (juce::KeyPress::rightKey))
        return press (forwardButton);
    switch (juce::CharacterFunctions::toLowerCase (key.getTextCharacter()))
    {
        case 'n':
            // N gräbt nur – ein laufendes Graben bricht sie nie ab (Abbrechen bleibt bei der Maus)
            if (digProcessor.getDigStatus().isBusy())
                return false;
            return press (nextButton);
        case 'k': return press (keepButton);
        case 'p': return press (pickButton);
        // , und . liegen auf deutscher und US-Tastatur ohne Zusatztaste ([ ] bräuchten ⌥ / AltGr)
        case ',': return press (halfButton);
        case '.': return press (doubleButton);
        case '1': case '2': case '3': case '4': case '5': case '6': case '7':
            // ohne Platte gibt es nichts zu wählen (kein Rahmen) -> Ziffer bleibt beim Host
            if (digProcessor.getRecordStatus().state != RecordStatus::State::ready)
                return false;
            digProcessor.selectPad ((int) (key.getTextCharacter() - '1'));   // wählen, ohne zu spielen
            refreshFromProcessor();
            return true;
        default: return false;
    }
}

bool DigAudioProcessorEditor::keyStateChanged (bool)
{
    if (shortcutDown != 0)
    {
        // Kürzel-Taste losgelassen? (Buchstaben melden manche Systeme groß, manche klein)
        const int upper = juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) shortcutDown);
        if (! keyCurrentlyDown (shortcutDown) && ! keyCurrentlyDown (upper))
            shortcutDown = 0;
    }
    if (filterSheet.isVisible() || setupSheet.isVisible())
    {
        // Sheet offen (Suchfeld): Pads spielen nicht; gehaltene Pads loslassen
        for (int i = 0; i < dig::kNumPads; ++i)
            if (std::exchange (keyIsDown[(size_t) i], false))
                digProcessor.keyboardState.noteOff (1, dig::noteForPad (i), 0.0f);
        return false;
    }
    bool handled = false;
    if (spacePad >= 0 && ! keyCurrentlyDown (juce::KeyPress::spaceKey))
        handled = handleSpaceBar (false);

    // mit ⌘/Strg/Alt gedrückte Pad-Tasten (⌘S, ⌘W …) spielen nicht – auch nicht, wenn ⌘ vor der Taste
    // losgelassen wird (gesperrt bis zum Loslassen der Taste). Loslassen wirkt immer, sonst hingen Noten.
    const bool hostModifier = hasHostModifier (currentModifiers());
    for (int i = 0; i < dig::kNumPads; ++i)
    {
        const int lower = dig::kPadKeys[i];
        const int upper = lower - 'a' + 'A';
        const bool down = keyCurrentlyDown (lower) || keyCurrentlyDown (upper);
        if (! down)
            keyBlocked[(size_t) i] = false;
        else if (! keyIsDown[(size_t) i] && (hostModifier || keyBlocked[(size_t) i]))
        {
            keyBlocked[(size_t) i] = true;
            continue;
        }

        if (down != keyIsDown[(size_t) i])
        {
            keyIsDown[(size_t) i] = down;
            handled = true;
            if (down)
                digProcessor.keyboardState.noteOn (1, dig::noteForPad (i), 1.0f);
            else
                digProcessor.keyboardState.noteOff (1, dig::noteForPad (i), 0.0f);
        }
    }

    return handled;
}
