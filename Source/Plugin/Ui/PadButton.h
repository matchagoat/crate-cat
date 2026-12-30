#pragma once

#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/Ui/Controls.h"
#include "Plugin/Ui/ExportGrip.h"

#include <memory>
#include <vector>

// Eine Pad-Karte: Maus drücken = Note an, loslassen = Note aus.
class PadButton final : public juce::Component, public juce::SettableTooltipClient
{
public:
    PadButton (DigAudioProcessor& processor, int padIndex);
    ~PadButton() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    // Mit der Maus gehaltene Note loslassen (Fenster zu / Fokus weg, ohne mouseUp)
    void releaseHeld();
    bool isHeld() const noexcept { return held; }

    void setPlayState (bool shouldBeLit, float newProgress);
    // Wellenform + Zeitbereich des Chops (peaks == nullptr: keine Datei); beats/bars für das Taktraster (optional)
    void setRecordView (std::shared_ptr<const dig::PeakMap> newPeaks, int64_t startFrame, int64_t endFrame,
                        const juce::String& newChopText,
                        std::shared_ptr<const std::vector<int64_t>> newBeats = {},
                        std::shared_ptr<const std::vector<int64_t>> newBars = {});
    bool isLit() const noexcept { return lit; }
    // Gewähltes Pad (½ / 2×, Leertaste „gewähltes Pad“): weißer Rahmen außen um das Gummi-Pad
    void setSelected (bool shouldBeSelected);
    bool isSelected() const noexcept { return selected; }
    bool hasWaveform() const noexcept { return peaks != nullptr; }
    const juce::String& getChopText() const noexcept { return chopText; }
    void setDiceState (bool hasRecord, bool alternative);
    DiceButton& getDiceButton() noexcept { return dice; }
    ExportGrip& getWavGrip() noexcept { return wavGrip; }
    ExportGrip& getMidiGrip() noexcept { return midiGrip; }
    // Unten rechts: Rolle/Stem-Tag (Loops: „vox“ mit Gesang, sonst leer; Pad 6 „drums“, Pad 7 „wild“)
    void setHasVocals (bool hasVocals);
    juce::String getTag() const;
    // Gedruckt neben der Ziffer: Tastenbuchstabe, dann (falls vorhanden) der Tag – der Notenname steht nur im Tooltip (U2e)
    juce::StringArray getHeadLabels() const;
    // ohne Tastaturfokus bei Crate Cat ist die Tasten-Plakette gedimmt, der Tooltip sagt, wie man sie weckt
    void setKeysDim (bool shouldBeDim);
    bool areKeysDim() const noexcept { return keysDim; }
    juce::String getTooltip() override;
    // Anzahl der Beat-Striche innerhalb des Chops (für Tests)
    int countBeatTicks() const;

private:
    DigAudioProcessor& processor;
    const int index;
    bool held = false;   // Note-On per Maus gesendet, Note-Off steht noch aus
    bool lit = false;
    bool selected = false;
    bool keysDim = false;
    float progress = 0.0f;
    juce::String chopText;
    std::shared_ptr<const dig::PeakMap> peaks;
    std::shared_ptr<const std::vector<int64_t>> beats, bars;
    int64_t chopStart = 0, chopEnd = 0;
    bool vocals = false;
    DiceButton dice;
    ExportGrip wavGrip { "WAV" };
    ExportGrip midiGrip { "MIDI" };
};
