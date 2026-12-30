#pragma once

#include <JuceHeader.h>
#include "Plugin/Ui/DigLookAndFeel.h"
#include "Core/PeakMap.h"

// Gemeinsame Zeichen-Hilfen der Komponenten (Pixelwelt + gedruckte Beschriftung, Tasten-Stil)
namespace dig::ui
{
    inline constexpr int kLed = DigLookAndFeel::kLedSpace;

    // Taste: LED darüber (an = Schaltzustand), optional Signalfarbe
    void styleButton (juce::TextButton& b, bool withLed = false, bool signalKey = false);

    // Wellenform als senkrechte Pixel-Balken (symmetrisch, Pixelwelt im Display).
    // Balken links von playedUntilX bekommen playedColour.
    void drawWaveBars (juce::Graphics& g, juce::Rectangle<int> area, const dig::PeakMap& peaks,
                       int64_t startFrame, int64_t endFrame, juce::Colour colour,
                       juce::Colour playedColour = {}, int playedUntilX = -1);

    // Pixelbilder (Pixelwelt aus A)
    void drawPixelDie (juce::Graphics& g, int x, int y, int scale, juce::Colour c);
    void drawPixelShovel (juce::Graphics& g, int x, int y, int scale, juce::Colour c);
    inline constexpr int kDigSteps = 12;   // Bewegungsschritte je Platte in drawPixelCrate
    void drawPixelCrate (juce::Graphics& g, int x, int y, int scale, int step = -1);
    // Katze neben der Kiste (20 × 26 Kunst-Pixel): sitzt still; beim Graben (step ≥ 0) wedelt der Schwanz, ab und zu blinzelt sie
    void drawPixelCat (juce::Graphics& g, int x, int y, int scale, int step = -1);
    void drawPixelGear (juce::Graphics& g, int x, int y, int scale, juce::Colour c);

    // Kleine Schrift-Hilfen für Gedrucktes
    void printLabel (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r, float size, juce::Colour c,
                     juce::Justification just = juce::Justification::centredLeft);
}
