#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "Core/PadMap.h"
#include "Core/DigFilter.h"
#include "Ui/DigLookAndFeel.h"
#include "Ui/Controls.h"
#include "Ui/TempoControls.h"
#include "Ui/StemMixer.h"
#include "Ui/ExportGrip.h"
#include "Ui/PadButton.h"
#include "Ui/OverviewWaveform.h"
#include "Ui/SeqView.h"
#include "Ui/SamplesHint.h"
#include "Ui/FilterSheet.h"
#include "Ui/SetupSheet.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>

class DigAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                      public juce::FileDragAndDropTarget,
                                      private juce::Timer
{
public:
    static constexpr int kWidth = 880;
    static constexpr int kHeight = 704;

    explicit DigAudioProcessorEditor (DigAudioProcessor&);
    ~DigAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    // alles liegt in `content` (feste Grundgröße kWidth × kHeight) und wird als Ganzes aufs Fenster skaliert
    juce::Component& getContentPane() noexcept { return content; }
    float getContentScale() const noexcept { return contentScale; }
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    // Kürzel: N, ← →, K, P, 1–7, , . – true = verbraucht
    bool handleShortcut (const juce::KeyPress&);
    bool keyStateChanged (bool isKeyDown) override;
    // Tastenzustand für keyStateChanged – Tests setzen diese Hooks statt echter Tasten (testing::setHook)
    static inline std::atomic<const std::function<bool (int)>*> testKeyDown { nullptr };
    static inline std::atomic<const std::function<juce::ModifierKeys()>*> testModifiers { nullptr };
    void focusLost (FocusChangeType) override;     // DAW angeklickt: gehaltene Tasten kommen nie mehr los -> loslassen
    void focusGained (FocusChangeType) override;   // Tasten-Plaketten wieder hell
    void parentHierarchyChanged() override;        // Plaketten nach echtem Fokus
    void showKeyboardFocus (bool hasFocus);        // Plaketten auf Pads und SEQ-Spuren hell / gedimmt
    // Alle per Tastatur/Leertaste/SEQ-Spurname gehaltenen Noten loslassen (öffentlich für Tests)
    void releaseAllHeldNotes();
    void mouseDown (const juce::MouseEvent&) override;

    // Datei per Drag & Drop aus dem Finder
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    // Liest den Zustand aus dem Prozessor (läuft per Timer; öffentlich für Snapshots/Tests).
    void refreshFromProcessor();

    // Hilfen für Tests
    juce::String getTitleLine() const { return titleLine; }
    juce::String getInfoLine() const { return infoLine; }
    bool isShowingDropHint() const noexcept { return dragOver; }
    bool isPadLit (int pad) const { return pads[(size_t) pad]->isLit(); }
    const PadButton& getPad (int pad) const { return *pads[(size_t) pad]; }
    PadButton& getPad (int pad) { return *pads[(size_t) pad]; }
    const OverviewWaveform& getOverview() const noexcept { return overview; }
    OverviewWaveform& getOverview() noexcept { return overview; }
    juce::TextButton& getLoopButton() noexcept { return loopButton; }
    juce::TextButton& getTrigButton() noexcept { return trigButton; }
    juce::TextButton& getGateButton() noexcept { return gateButton; }
    DiceButton& getPickButton() noexcept { return pickButton; }
    juce::TextButton& getHalfButton() noexcept { return halfButton; }
    juce::TextButton& getDoubleButton() noexcept { return doubleButton; }
    juce::Slider& getTiltSlider() noexcept { return tiltSlider; }
    juce::Slider& getPitchSlider() noexcept { return pitchSlider; }
    juce::TextButton& getTapeButton() noexcept { return tapeButton; }
    juce::TextButton& getSyncButton() noexcept { return syncButton; }
    BpmField& getBpmField() noexcept { return bpmField; }
    juce::TextButton& getBpmMinusButton() noexcept { return bpmMinus; }
    juce::TextButton& getBpmPlusButton() noexcept { return bpmPlus; }
    const juce::String& getTempoStatusText() const noexcept { return tempoStatus; }   // „SYNC – in time with your DAW“ …
    void nudgeBpm (int steps);   // −/+ und Ziehen: manuelles Tempo um steps BPM ändern
    juce::String getPitchText() const;       // „+3 st“
    juce::String getOutputText() const;      // „-6 dB“
    juce::Slider& getOutputSlider() noexcept { return outputSlider; }
    juce::String getPitchHint() const;       // Hinweis neben TAPE (leer, wenn alles wirkt)
    KeyField& getKeyField() noexcept { return keyField; }
    StemBadge& getStemBadge() noexcept { return stemBadge; }
    StemChannel& getStemChannel (int stem) noexcept { return *stemChannels[(size_t) stem]; }
    StemLockButton& getStemLockButton() noexcept { return stemLock; }
    GearButton& getSettingsButton() noexcept { return settingsButton; }
    // PADS | SEQ
    void showSeqPage (bool shouldShowSeq);
    bool isSeqPageShown() const noexcept { return seqPage; }
    juce::TextButton& getPadsPageButton() noexcept { return padsPageButton; }
    juce::TextButton& getSeqPageButton() noexcept { return seqPageButton; }
    SeqView& getSeqView() noexcept { return seqView; }
    // Hinweis „Samples nicht geklärt“: beim ersten Öffnen einmal, danach über ⚙ (Item 21)
    void showSamplesHint (bool shouldShow);
    bool isSamplesHintShown() const noexcept { return samplesHint.isVisible(); }
    SamplesHint& getSamplesHint() noexcept { return samplesHint; }
    // Settings-Menü: 1/2 = Pad engine Hoch/Echtzeit, 11/12/13 = Leertaste Stop/gewähltes Pad/DAW
    juce::PopupMenu buildSettingsMenu() const;
    void chooseSettingsItem (int itemId);   // … 41/42/43 = Size 100 / 150 / 200 % (U3)
    // ⚙ ▸ Keys – eine nicht wählbare Zeile je Kürzel (Item-IDs ab kKeysMenuBase); Leertaste nach Einstellung
    static constexpr int kKeysMenuBase = 61;
    static constexpr int kTapMenuBase = 81;   // Tap quantize 1/4 · 1/8 · 1/16 · off (nach den Keys-Einträgen)
    // ⚙ ▸ Recent exports – kRecentMenuBase + i = Datei i im Finder / Explorer zeigen; leer = ein
    // ausgegrauter Eintrag kRecentMenuBase - 1 („No exports yet“)
    static constexpr int kRecentMenuBase = 101;
    static inline std::atomic<const std::function<void (const juce::File&)>*> testRevealFile { nullptr };
    juce::StringArray getShortcutLines() const;
    // ⚙ ▸ Show export folder (Item 51) – legt den Export-Ordner an und öffnet ihn; Tests setzen den Hook
    static inline std::atomic<const std::function<bool (const juce::File&)>*> testShowFolder { nullptr };   // true = geöffnet
    void showExportFolder();
    // Leertaste (aus keyPressed/keyStateChanged; öffentlich für Tests): true = verbraucht
    bool handleSpaceBar (bool down);
    juce::TextButton& getKeepButton() noexcept { return keepButton; }
    juce::TextButton& getLoadButton() noexcept { return loadButton; }
    // NEXT RECORD: holt eine Platte aus Discogs + YouTube; während des Holens = STOP
    juce::TextButton& getNextButton() noexcept { return nextButton; }
    juce::String getDigStatusText() const;   // Zeile unten im Display während/nach dem Holen (leer = keine)
    bool statusShowsMode() const;            // Statuszeile zeigt „PAD n · Modus“ (sonst Graben/Fehler/TAP A PAD)
    // ◀: vorige Platte aus dem Verlauf
    juce::Button& getBackButton() noexcept { return backButton; }
    juce::Button& getForwardButton() noexcept { return forwardButton; }
    bool isCoverShown() const noexcept { return shownInfo != nullptr && shownInfo->hasCover; }
    const juce::String& getHistoryText() const noexcept { return historyText; }   // „3/5“ oder leer
    juce::TextButton& getCrateButton() noexcept { return crateButton; }
    // Filter: Leiste im Kopf, Klick öffnet das Sheet
    FilterBar& getFilterBar() noexcept { return filterBar; }
    FilterSheet& getFilterSheet() noexcept { return filterSheet; }
    SetupSheet& getSetupSheet() noexcept { return setupSheet; }
    PixelLink& getRecordLink() noexcept { return recordLink; }         // Titel/Cover → Discogs
    PixelLink& getDiscogsCredit() noexcept { return discogsCredit; }   // „Data provided by Discogs“
    PixelLink& getRedigButton() noexcept { return redigButton; }       // V4: fehlende Platte neu holen
    void openSetup();
    // Crate-Menü: Item-ID 1… = Platte laden, kCrateRemoveBase + i = aus der Crate nehmen
    static constexpr int kCrateRemoveBase = 10000;
    juce::PopupMenu buildCrateMenu() const;
    void chooseCrateItem (int itemId);
    juce::PopupMenu buildKeyMenu() const;    // Menü des Key-Felds (Item-ID = Parameterwert + 1)
    void chooseKeyLock (int choice);         // Auswahl aus dem Menü anwenden
    juce::String getBuildText() const;          // „B254“ rechts im Kopf
    juce::String getBuildDetails() const;       // „Crate Cat v0.1.0 · Build 254 · 14.12. 10:00 · VST3 in …“ (Logo-Tooltip, Setup)
    TooltipArea& getLogoArea() noexcept { return logoArea; }
    TooltipArea& getStatusArea() noexcept { return statusArea; }    // Statuszeile im Display: Modus-Erklärung als Tooltip (Q5)
    TooltipArea& getTitleArea() noexcept { return titleArea; }      // Titelzeile: voller Dateiname
    juce::String getSelectedPadText() const { return "pad " + juce::String (shownSelectedPad + 1); }
    // 8. Feld (U2e, Inspektor): „PAD 3“ · „2 BARS“ · „1:23 · LOOP“; ohne Platte „PAD –“ · „–“ · leer
    juce::StringArray getInspectorLines() const;
    bool inspectorPadSounds() const noexcept { return shownActivePad >= 0 && shownActivePad == shownSelectedPad; }

private:
    void timerCallback() override { refreshFromProcessor(); }
    void openFileChooser();
    juce::File firstSupportedFile (const juce::StringArray& files) const;
    void updateRecordTexts (const RecordStatus& s);

    // Inhalt in Grundgröße; zeichnet über das Fenster (paintContent / paintContentOver)
    struct ContentPane final : public juce::Component
    {
        std::function<void (juce::Graphics&)> onPaint, onPaintOver;
        void paint (juce::Graphics& g) override { if (onPaint) onPaint (g); }
        void paintOverChildren (juce::Graphics& g) override { if (onPaintOver) onPaintOver (g); }
    };
    void paintContent (juce::Graphics&);
    void paintContentOver (juce::Graphics&);
    // U3: Ecken-Griff und Host rasten auf die Stufen 100 / 150 / 200 % ein (Seitenverhältnis fest)
    struct StepConstrainer final : public juce::ComponentBoundsConstrainer
    {
        void checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>& previous, const juce::Rectangle<int>& limits,
                          bool isStretchingTop, bool isStretchingLeft, bool isStretchingBottom, bool isStretchingRight) override;
    };
    StepConstrainer stepConstrainer;   // vor allem anderen: lebt, solange das Fenster ihn benutzt
    ContentPane content;
    float contentScale = 1.0f;
    bool sizeReady = false;
    DigAudioProcessor& digProcessor;
    DigLookAndFeel lookAndFeel;   // vor allen Knöpfen: wird als letztes zerstört
    std::array<std::unique_ptr<PadButton>, dig::kNumPads> pads;
    OverviewWaveform overview;
    std::array<bool, dig::kNumPads> keyIsDown {};
    std::array<bool, dig::kNumPads> keyBlocked {};   // D2: mit ⌘/Strg/Alt gedrückt -> bis zum Loslassen kein Pad

    juce::TextButton loadButton, loopButton, trigButton, gateButton, halfButton, doubleButton;
    juce::TextButton keepButton, crateButton, nextButton;
    ScreenArrowButton backButton { false }, forwardButton { true };   // ◀ ▶ im Display (Verlauf)
    PixelLink recordLink, discogsCredit { "DATA PROVIDED BY DISCOGS" };
    PixelLink redigButton { "RE-DIG" };
    juce::String shownMissingPath;   // V4: fehlende Platte, die RE-DIG zurückholt (leer = keine)
    void updateRecordLinks();
    GearButton settingsButton;
    juce::TextButton padsPageButton, seqPageButton;
    SeqView seqView;
    bool seqPage = false;
    SamplesHint samplesHint;
    FilterBar filterBar;
    FilterSheet filterSheet;      // über allem (zuletzt hinzugefügt)
    SetupSheet setupSheet { digProcessor.getTokenChecker(), digProcessor.getInstaller() };
    // Ohne TooltipWindow zeigt JUCE keinen einzigen Tooltip; im Fenster selbst, damit es in jeder DAW geht
    juce::TooltipWindow tooltipWindow { this, 700 };
    int shownFilterVersion = -1;
    int spacePad = -1;            // Pad, das die gehaltene Leertaste spielt (Modus „gewähltes Pad“)
    int shortcutDown = 0;         // zuletzt ausgelöstes Kürzel, solange gehalten (keine Tasten-Wiederholung)
    bool triggerShortcut (const juce::KeyPress&);
    int shownCrateVersion = -1;
    bool shownKept = false;
    int keptCrateVersion = -1;      // Stand, für den keptNow berechnet wurde
    juce::String keptPath;
    bool keptNow = false;
    DiceButton pickButton { "PICK" };
    juce::Slider tiltSlider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Slider outputSlider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Slider pitchSlider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> pitchAttachment;
    juce::TextButton tapeButton, syncButton;
    float shownPitch = 0.0f;
    float shownOutputDb = 0.0f;
    bool shownTape = false;
    int shownKeyLock = 0;
    KeyField keyField;
    StemBadge stemBadge;
    std::array<std::unique_ptr<StemChannel>, dig::kNumStems> stemChannels;
    StemLockButton stemLock;
    std::array<float, dig::kNumStems> shownStemLevels {};
    // vox-Tags: −1 = noch offen (wird bei jedem Refresh nachgefragt, bis die Stelle getrennt ist)
    std::array<int, dig::kNumPads> shownPadVocals {};
    uint64_t vocalsRecordId = 0;
    int vocalsChopVersion = -1;
    const void* vocalsStems = nullptr;   // nur zum Vergleichen (neue Trennung -> neu bestimmen)
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> tiltAttachment, outputAttachment;
    std::unique_ptr<juce::FileChooser> fileChooser;

    juce::String hostText;
    TooltipArea logoArea, statusArea, titleArea;   // titleArea: voller Dateiname eigener Dateien
    BpmField bpmField;
    juce::TextButton bpmMinus, bpmPlus;
    juce::String tempoStatus;
    bool tempoSynced = false;
    bool playing = false;
    bool dragOver = false;

    // Zuletzt angezeigter Datei-Zustand (nur bei Änderung neu zeichnen)
    RecordStatus::State shownState = RecordStatus::State::empty;
    juce::String shownPath, shownError;
    double shownLength = -1.0;
    juce::String titleLine, infoLine;
    bool infoIsError = false;
    juce::String folderError, folderErrorPath;   // Export-Ordner ging nicht – bis zur nächsten Platte
    bool firstRefresh = true;

    // NEXT RECORD + Verlauf und Platten-Info
    std::shared_ptr<const dig::RecordInfo> shownInfo;   // Info der gezeigten Platte (nur geholte)
    juce::String historyText;
    dig::fetch::Status shownDig;
    juce::String digErrorPath;      // Fehler bleibt sichtbar, bis eine andere Platte geladen ist
    int digFrame = 0;

    int shownChopVersion = -1;
    int shownSelectedPad = -1;
    int shownActivePad = -1;          // klingendes Pad (Farbquadrat im Inspektor)
    bool shownPadSelection = false;
    bool padSelectionShown = false;   // Rahmen am gewählten Pad: mit Platte; beim Laden der nächsten bleibt er
    dig::PlayMode shownMode = dig::PlayMode::loop;
    bool shownGate = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DigAudioProcessorEditor)
};
