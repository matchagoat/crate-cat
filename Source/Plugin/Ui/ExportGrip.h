#pragma once

#include <JuceHeader.h>

// Export-Griff an der Pad-Karte: „WAV“ packen und in die DAW ziehen. Beim Losziehen wird der Chop
// so gerendert, wie er gerade klingt (onExport liefert die Datei), dann startet ein Datei-Drag ins Betriebssystem.
class ExportGrip final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit ExportGrip (const juce::String& label);
    std::function<juce::File()> onExport;      // rendert + speichert; leere Datei = nichts zu ziehen
    std::function<void (const juce::File&)> onDragFile;   // Tests: statt echtem Drag (sonst DragAndDropContainer)
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    const juce::File& getLastFile() const noexcept { return lastFile; }
    // Trefferfläche größer als die sichtbare Lasche (oben/unten je inset px Rand, Optik gleich)
    static constexpr int kHitInset = 2;

private:
    juce::String label;
    bool pressed = false, dragging = false;
    juce::File lastFile;
};
