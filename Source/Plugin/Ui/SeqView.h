#pragma once

#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/Ui/ExportGrip.h"

// SEQ-Seite: ● REC nimmt das Pad-Spiel als Take auf; Raster mit einer Spur je Pad (Klick = 1/16 setzen/löschen,
// Klick auf die Spur-Nummer = Pad spielen); Take WAV / Take MIDI in die DAW ziehen.
class SeqView final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit SeqView (DigAudioProcessor& processor);
    void refresh();   // vom Timer des Fensters (holt auch während REC die Aufnahme ab)
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void setKeysDim (bool shouldBeDim);   // Tastenbuchstaben der Spuren gedimmt ohne Tastaturfokus
    bool areKeysDim() const noexcept { return keysDim; }
    void releaseHeldPad();   // gedrückten Spurnamen loslassen (Fenster zu / Fokus weg)

    // Tests
    juce::TextButton& getRecButton() noexcept { return recButton; }
    juce::TextButton& getQuantButton() noexcept { return quantButton; }
    juce::TextButton& getClearButton() noexcept { return clearButton; }
    ExportGrip& getWavGrip() noexcept { return wavGrip; }
    ExportGrip& getMidiGrip() noexcept { return midiGrip; }
    const dig::Take& getShownTake() const noexcept { return shown; }
    const juce::String& getStatusText() const noexcept { return status; }
    juce::Rectangle<int> stepBounds (int pad, int step) const;   // Zelle im Raster (lokal)
    juce::Rectangle<int> laneLabelBounds (int pad) const;
    // F8: Schritte (1/16) je Takt und je hell markierter Zählzeit – nach der Taktart des Takes (4/4: 16 und 4)
    int stepsPerBar() const noexcept { return juce::jmax (1, juce::roundToInt (shown.beatsPerBar() * 4.0)); }
    int stepsPerCount() const noexcept;

private:
    bool keysDim = false;
    double viewBeats() const noexcept { return shown.lengthBeats > 0.0 ? shown.lengthBeats : 4.0; }
    void updateStatus();

    DigAudioProcessor& processor;
    juce::TextButton recButton, quantButton, clearButton;
    ExportGrip wavGrip, midiGrip;
    dig::Take shown;
    int shownVersion = -1;
    bool shownRecording = false;
    int heldPad = -1;
    juce::String status, exportError;
    juce::Rectangle<int> toolbar, statusArea, ruler, grid;
};
