// Hauptfenster: Zustand aus dem Prozessor lesen (Timer) – Texte, Pads, Display, Mischpult
#include "PluginEditor.h"
#include "Theme.h"
#include "Ui/Drawing.h"
#include "Ui/EditorLayout.h"
#include "Ui/EditorTexts.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

void DigAudioProcessorEditor::updateRecordTexts (const RecordStatus& s)
{
    using State = RecordStatus::State;
    infoIsError = false;
    // eigene Dateien ohne Endung im großen Titel (Format steht in der Metazeile); voller Name im Tooltip
    const auto fileTitle = titleWithoutExtension (s.fileName);   // nur echte Endungen
    juce::String titleTip;

    switch (s.state)
    {
        case State::empty:
            // der Hinweis steht nur einmal – in der Drop-Fläche
            titleLine = "No record yet";
            infoLine = {};
            break;
        case State::loading:
            titleLine = fileTitle;
            titleTip = s.fileName;
            infoLine = text ("loading …");
            break;
        case State::error:
            titleLine = fileTitle;
            titleTip = s.fileName;
            infoLine = s.missingPath.isNotEmpty() ? text ("Record missing – removed from Crate Cat's cache") : "Error: " + s.error;
            infoIsError = true;
            break;
        case State::ready:
            if (s.info != nullptr && s.info->headline().isNotEmpty())
                titleLine = s.info->headline();
            else
            {
                titleLine = fileTitle;
                titleTip = s.fileName;
            }
            if (s.error.isNotEmpty())
            {
                infoLine = s.missingPath.isNotEmpty()
                               ? text ("\"") + juce::File (s.missingPath).getFileName() + text ("\" missing – removed from Crate Cat's cache")
                               : s.error;
                infoIsError = true;
                break;
            }
            if (s.chopsDroppedVersion != 0 && s.chopsDroppedVersion == s.chopVersion)
            {
                // bis zur nächsten Chop-Änderung sagen, warum die Projekt-Chops weg sind
                infoLine = text ("Project chops didn't fit – record has a different length · new chops");
                infoIsError = true;
                break;
            }
            // Geholte Platte: Jahr · Land · Style statt Abtastrate/Stereo
            infoLine = (s.info != nullptr && s.info->details().isNotEmpty()
                            ? s.info->details() + text (" · ") + formatTime (s.lengthSeconds)
                            : formatTime (s.lengthSeconds) + text (" · ") + formatSampleRate (s.fileSampleRate, s.sampleRate)
                                  + text (" · ") + (s.stereo ? "Stereo" : "Mono"))
                       + text (" · ")
                       + (s.bpm > 0.0 ? formatBpm (s.bpm) + text (" BPM")
                                      : text ("no beat found · 7 chops of ") + formatTime (s.lengthSeconds / dig::kNumPads))
                       + (s.key.isNotEmpty() ? text (" · key ≈") + s.key : juce::String());
            break;
    }
    if (folderError.isNotEmpty() && s.path != folderErrorPath)
        folderError = {};   // andere Platte: Hinweis erledigt
    if (folderError.isNotEmpty())
    {
        infoLine = folderError;
        infoIsError = true;
    }
    if (titleArea.getTooltip() != titleTip)
        titleArea.setTooltip (titleTip);

    const bool ready = s.state == State::ready;
    for (int i = 0; i < dig::kNumPads; ++i)
    {
        const auto idx = (size_t) i;
        juce::String chopLabel = text ("–");
        if (ready)
            chopLabel = s.chopBars[idx] > 0
                            ? juce::String (s.chopBars[idx]) + (s.chopBars[idx] == 1 ? " bar" : " bars") + text (" · ") + formatTime (s.chopStartSeconds[idx])
                            : formatTime (s.chopStartSeconds[idx]) + text (" – ") + formatTime (s.chopEndSeconds[idx]);
        pads[idx]->setRecordView (ready ? s.peaks : nullptr, s.chopStartFrame[idx], s.chopEndFrame[idx], chopLabel,
                                  ready ? s.beats : nullptr, ready ? s.barStarts : nullptr);
        pads[idx]->setDiceState (ready, ready && s.chopIsAlternative[idx]);
    }
    overview.setRecordView (s);
}

void DigAudioProcessorEditor::refreshFromProcessor()
{
    const auto layout = computeLayout (content.getLocalBounds());
    seqView.refresh();   // auch unsichtbar: holt während REC die Aufnahme ab

    // Pads
    const int active = digProcessor.getActivePad();
    const float progress = digProcessor.getPadProgress();
    for (int i = 0; i < dig::kNumPads; ++i)
        pads[(size_t) i]->setPlayState (i == active, i == active ? progress : 0.0f);
    overview.setPlayState (active, progress);

    // Datei
    const auto s = digProcessor.getRecordStatus();
    const bool chopsChanged = s.chopVersion != shownChopVersion;
    if (firstRefresh || chopsChanged || s.state != shownState || s.path != shownPath || s.error != shownError
        || s.missingPath != shownMissingPath
        || std::abs (s.lengthSeconds - shownLength) > 1.0e-9)
    {
        shownChopVersion = s.chopVersion;
        shownState = s.state;
        shownPath = s.path;
        shownError = s.error;
        shownMissingPath = s.missingPath;
        shownLength = s.lengthSeconds;
        updateRecordTexts (s);
        shownInfo = s.state == RecordStatus::State::ready ? s.info : nullptr;
        historyText = s.state == RecordStatus::State::ready ? digProcessor.getHistoryPosition() : juce::String();
        backButton.setEnabled (digProcessor.canDigBack());
        forwardButton.setEnabled (digProcessor.hasDigForward());
        updateRecordLinks();
        content.repaint (layout.display);
    }

    // Stems: nur für die gerade gezeigte Platte
    {
        auto stems = digProcessor.getStemStatus();
        if (s.state != RecordStatus::State::ready || stems.recordId != s.recordId)
            stems = {};
        const bool badgeWasVisible = stemBadge.isVisible();
        stemBadge.setStatus (stems);
        if (stemBadge.isVisible() != badgeWasVisible)
            content.repaint (layout.statusRow);   // Statustext links macht Platz / bekommt ihn zurück

        // vox-Tags der Pads: neu bestimmen, wenn Platte oder Chops wechseln; offene Pads nachfragen, bis getrennt
        const bool stemsThere = stems.state == StemStatus::State::running || stems.state == StemStatus::State::ready;
        const void* stemsNow = stemsThere ? digProcessor.getStems().get() : nullptr;
        if (s.recordId != vocalsRecordId || s.chopVersion != vocalsChopVersion || stemsNow != vocalsStems)
        {
            vocalsRecordId = s.recordId;
            vocalsChopVersion = s.chopVersion;
            vocalsStems = stemsNow;
            shownPadVocals.fill (-1);
        }
        for (int i = 0; i < dig::kNumPads; ++i)
        {
            auto& v = shownPadVocals[(size_t) i];
            if (v < 0 && stemsNow != nullptr)
                v = digProcessor.getPadVocals (i);
            pads[(size_t) i]->setHasVocals (v == 1);
        }

        // Mixer-Zeile: an/aus/Solo aus den Parametern, Pegel mit sanftem Abfall (wirkt, sobald die Pad-Stellen getrennt sind)
        const bool ready = stems.padsDone > 0;
        stemLock.setLocked (digProcessor.isStemLock());
        // VOX leer: ganze Platte unter 2 % VOX und kein Pad mit Gesang
        bool anyVoxPad = false;
        for (int v : shownPadVocals)
            anyVoxPad = anyVoxPad || v == 1;
        const bool voxEmpty = stems.state == StemStatus::State::ready && stems.voxShare >= 0.0
                              && stems.voxShare < dig::kVoxEmptyShare && ! anyVoxPad;
        for (int st = 0; st < dig::kNumStems; ++st)
        {
            auto& shown = shownStemLevels[(size_t) st];
            shown = std::max (digProcessor.takeStemLevel (st), shown * 0.8f);
            if (shown < 1.0e-4f)
                shown = 0.0f;
            StemChannel::View v;
            v.on = digProcessor.isStemOn (st);
            v.solo = digProcessor.isStemSolo (st);
            v.audible = digProcessor.isStemAudible (st);
            v.ready = ready;
            v.empty = st == dig::kStemVox && voxEmpty;
            v.level = ready ? shown : 0.0f;
            auto& channel = *stemChannels[(size_t) st];
            channel.setView (v);
            const juce::String name (dig::stemName (st));
            channel.setTooltip (v.empty ? text ("No vocals found – VOX stays empty on this record")
                                : ! ready ? name + text (" – works once the stems are separated")
                                : stems.padsReady ? name + text (" on/off · S = hear only this track")
                                                  : name + text (" on/off · S = hear only this track (already works on ")
                                                        + juce::String (stems.padsDone) + text (" of 7 pads)"));
        }
    }

    // NEXT RECORD: Holen im Hintergrund
    {
        const auto dig = digProcessor.getDigStatus();
        const bool busy = dig.isBusy();
        if (busy)
            ++digFrame;
        if (dig.state == dig::fetch::Status::State::error && shownDig.state != dig::fetch::Status::State::error)
            digErrorPath = s.path;   // Fehler gehört zu dieser Platte; eine andere Platte räumt ihn weg
        const bool changed = firstRefresh || dig.state != shownDig.state || dig.step != shownDig.step
                             || dig.generation != shownDig.generation || dig.message != shownDig.message
                             || std::abs (dig.progress - shownDig.progress) > 0.01 || dig.release.id != shownDig.release.id;
        if (changed || (busy && digFrame % 8 == 0))
        {
            const bool redigBusyChanged = (shownDig.isBusy() && shownDig.redownload) != (busy && dig.redownload);
            shownDig = dig;
            if (redigBusyChanged)
                updateRecordLinks();   // RE-DIG verschwindet, solange die Platte neu geholt wird
            nextButton.setButtonText (busy ? juce::String ("STOP") : juce::String ("NEXT RECORD"));
            content.repaint (layout.statusRow);
        }
        // LED über NEXT RECORD: nächste Platte kommt sofort (vorgeladen oder vorwärts im Verlauf)
        const bool ready = ! busy && digProcessor.isNextRecordReady();
        if (firstRefresh || ready != nextButton.getToggleState())
        {
            nextButton.setToggleState (ready, juce::dontSendNotification);
            nextButton.setTooltip (nextTooltip (ready));
        }
        overview.setDigging (busy, getDigStatusText(), digFrame);
    }

    // Filterleiste, Zählzeile im offenen Sheet
    if (filterSheet.isVisible())
        filterSheet.setCount (digProcessor.getCatalogCount());
    if (firstRefresh || digProcessor.getDigSelectionVersion() != shownFilterVersion)
    {
        shownFilterVersion = digProcessor.getDigSelectionVersion();
        filterBar.setText (FilterBar::textFor (digProcessor.getDigSelection()));
    }

    // Crate
    // „behalten“ nur neu prüfen, wenn sich Crate oder Platte geändert haben (nicht 30×/s alle Einträge)
    const int crateVersionNow = digProcessor.getCrateVersion();
    if (firstRefresh || crateVersionNow != keptCrateVersion || s.path != keptPath)
    {
        keptCrateVersion = crateVersionNow;
        keptPath = s.path;
        keptNow = digProcessor.isCurrentRecordKept();
    }
    const bool kept = keptNow;
    if (firstRefresh || crateVersionNow != shownCrateVersion || kept != shownKept
        || keepButton.isEnabled() != (s.state == RecordStatus::State::ready))
    {
        shownCrateVersion = crateVersionNow;
        shownKept = kept;
        const auto count = (int) digProcessor.getCrateEntries().size();
        crateButton.setButtonText (text ("CRATE ") + juce::String (count));
        crateButton.setEnabled (count > 0);
        keepButton.setButtonText (kept ? text ("★") : text ("☆"));
        keepButton.setTooltip (kept ? text ("Kept (in the crate) – click = don't keep · key K")
                                    : text ("keep: keep the record – it goes into the crate (saved with the project) · key K"));
        keepButton.setToggleState (kept, juce::dontSendNotification);
        keepButton.setEnabled (s.state == RecordStatus::State::ready);
    }

    // Gewähltes Pad für ½ / 2x
    const int selected = digProcessor.getSelectedPad();
    // Rahmen am gewählten Pad – nur mit Platte (ohne gibt es nichts zu wählen). während eine
    // neue Platte lädt, bleibt er, wie er war (sonst verschwindet er kurz und kommt wieder)
    if (s.state != RecordStatus::State::loading)
        padSelectionShown = s.state == RecordStatus::State::ready;
    for (int i = 0; i < dig::kNumPads; ++i)
        pads[(size_t) i]->setSelected (i == selected && padSelectionShown);
    // Inspektor: Farbquadrat leuchtet, solange das gewählte Pad klingt
    if (active != shownActivePad)
    {
        shownActivePad = active;
        content.repaint (layout.hintCell);
    }
    if (firstRefresh || chopsChanged || selected != shownSelectedPad || padSelectionShown != shownPadSelection)
    {
        shownSelectedPad = selected;
        shownPadSelection = padSelectionShown;
        halfButton.setEnabled (digProcessor.canResizeChop (selected, false));
        doubleButton.setEnabled (digProcessor.canResizeChop (selected, true));
        pickButton.setEnabled (s.state == RecordStatus::State::ready);
        content.repaint (layout.hintCell);
        content.repaint (layout.statusRow);
    }

    // Pitch + TAPE
    const float pitch = digProcessor.getPitch();
    const bool tape = digProcessor.isTapeOn();
    const int keyLock = digProcessor.getKeyLock();
    if (firstRefresh || std::abs (pitch - shownPitch) > 1.0e-4f || tape != shownTape || keyLock != shownKeyLock)
    {
        shownPitch = pitch;
        shownTape = tape;
        shownKeyLock = keyLock;
        tapeButton.setToggleState (tape, juce::dontSendNotification);
        // Key-Lock ohne TAPE: der Regler hat nichts zu tun (Tonart ist fest) -> abgeblendet
        const bool pitchActive = ! dig::isKeyLocked (keyLock) || tape;
        pitchSlider.setEnabled (pitchActive);
        pitchSlider.setAlpha (pitchActive ? 1.0f : 0.4f);
        content.repaint (layout.ton);
        content.repaint (layout.tempo);   // U2b: Key-Feld liegt in 02
    }

    // OUTPUT-Anzeige unter dem Knopf
    if (const float out = digProcessor.getOutputDb(); firstRefresh || std::abs (out - shownOutputDb) > 1.0e-4f)
    {
        shownOutputDb = out;
        content.repaint (layout.outputLabel);
    }

    // Key-Feld: hörbare Tonart + LED
    {
        const auto sounding = digProcessor.getSoundingKey();
        const auto newText = sounding.isNotEmpty() ? text ("≈") + sounding : text ("–");
        const bool locked = dig::isKeyLocked (keyLock);
        if (firstRefresh || newText != keyField.getKeyText() || locked != keyField.isLocked() || chopsChanged)
        {
            keyField.setState (newText, locked);
            juce::String tip;
            if (s.key.isEmpty())
                tip = text ("No key found · click: key lock (TAPE then changes only the tempo)");
            else if (dig::keyLockTarget (keyLock) >= 0)
                tip = text ("Original ≈") + s.key + text (" · key lock to ") + sounding + text (" · click: change");
            else if (locked)
                tip = text ("Key lock holds ≈") + s.key + text (" · click: change");
            else
                tip = text ("Key of the record (≈ = estimated) · click: key lock / target key");
            keyField.setTooltip (tip);
        }
    }

    // Modus
    const auto mode = digProcessor.getPlayMode();
    const bool gate = digProcessor.isGateOn();
    if (firstRefresh || mode != shownMode || gate != shownGate)
    {
        shownMode = mode;
        shownGate = gate;
        loopButton.setToggleState (mode == dig::PlayMode::loop, juce::dontSendNotification);
        trigButton.setToggleState (mode == dig::PlayMode::trig, juce::dontSendNotification);
        gateButton.setToggleState (gate, juce::dontSendNotification);
        content.repaint (layout.statusRow);
    }

    // Tempo / SYNC
    {
        const bool synced = digProcessor.isSyncedToHost();
        const bool hasHost = digProcessor.getHostBpm() > 0.0;
        syncButton.setEnabled (hasHost);   // ohne DAW-Tempo gibt es nichts, dem die Platte folgen könnte
        syncButton.setToggleState (synced, juce::dontSendNotification);
        syncButton.setTooltip (! hasHost ? text ("No DAW tempo to follow")
                               : synced  ? text ("On: the record follows your DAW's tempo · click = play it at its own tempo")
                                         : text ("Off: the record plays at its own tempo · click = follow your DAW"));
        const bool nowPlaying = digProcessor.isHostPlaying();
        const double target = digProcessor.getTargetBpm();
        const double original = digProcessor.getRecordBpm();
        const bool manual = digProcessor.getManualBpm() > 0.0;

        const auto newValue = target > 0.0 ? formatBpm (target) : text ("–");
        juce::String newStatus;
        if (synced)
            newStatus = text ("SYNC · DAW TEMPO");   // U2d: kurz, passt in 02 („in time with your DAW“ im Tooltip)
        else if (s.state != RecordStatus::State::ready)
            newStatus = hasHost ? "sync off" : "no host tempo";
        else if (! (original > 0.0))
            newStatus = "no tempo found";
        else if (manual)
            newStatus = "Original " + formatBpm (original);   // U2d: „double-click“ steht im Tooltip
        else
            newStatus = "original tempo";

        const bool editable = ! synced && original > 0.0 && s.state == RecordStatus::State::ready;
        if (firstRefresh || newValue != bpmField.getValueText() || newStatus != tempoStatus || synced != tempoSynced
            || nowPlaying != playing || editable != bpmField.isEditable())
        {
            bpmField.setValueText (newValue);
            bpmField.setEditable (editable);
            bpmField.setTooltip (synced ? text ("SYNC: tempo comes from the DAW – in time with your DAW")
                                        : text ("Drag = change tempo · double-click = the record's original tempo"));
            bpmMinus.setVisible (editable);
            bpmPlus.setVisible (editable);
            tempoStatus = newStatus;
            tempoSynced = synced;
            playing = nowPlaying;
            content.repaint (layout.tempo);
        }
    }

    // Modus-Erklärung nur, solange die Statuszeile den Modus zeigt (nicht bei Graben / Fehler / TAP A PAD)
    {
        const auto tip = statusShowsMode() ? modeTitle (shownMode, shownGate) + text (": ") + modeExplanation (shownMode, shownGate)
                                           : juce::String();
        if (statusArea.getTooltip() != tip)
            statusArea.setTooltip (tip);
    }

    firstRefresh = false;
}

bool DigAudioProcessorEditor::statusShowsMode() const
{
    // gleiche Reihenfolge wie die Statuszeile in paintContent
    return ! shownDig.isBusy() && getDigStatusText().isEmpty() && shownState == RecordStatus::State::ready;
}

juce::String DigAudioProcessorEditor::getDigStatusText() const
{
    using State = dig::fetch::Status::State;
    const auto& d = shownDig;
    if (d.isBusy())
    {
        juce::String t = d.step;
        if (d.state == State::downloading && d.release.id != 0)
            t << text (" · ") << juce::String::fromUTF8 (d.release.artist.c_str()) << text (" – ")
              << juce::String::fromUTF8 (d.release.title.c_str());
        return t;
    }
    if (d.state == State::error && shownPath == digErrorPath)
        return d.message;
    return {};
}
