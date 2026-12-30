#pragma once

#include <JuceHeader.h>

// Die BPM-Zahl (SYNC): nach oben/unten ziehen = schneller/langsamer (1 BPM je 4 Pixel), Doppelklick = Original-Tempo.
class BpmField final : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void (int steps)> onDragSteps;   // +1 = 1 BPM schneller
    std::function<void()> onReset;

    void setValueText (const juce::String& newText);
    const juce::String& getValueText() const noexcept { return valueText; }
    void setEditable (bool shouldBeEditable);
    bool isEditable() const noexcept { return editable; }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    juce::String valueText;
    bool editable = false;
    int appliedSteps = 0;
};

// Das Feld „key ≈A#“ (Schritt 3.5): zeigt die gerade hörbare Tonart, LED grün = Key-Lock an.
// Klick öffnet das Menü (Key-Lock aus / Tonart halten / Ziel-Tonart).
class KeyField final : public juce::Button
{
public:
    KeyField() : juce::Button ("key") {}
    void setState (const juce::String& newKeyText, bool isLocked);
    const juce::String& getKeyText() const noexcept { return keyText; }
    bool isLocked() const noexcept { return locked; }

protected:
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String keyText;
    bool locked = false;
};
