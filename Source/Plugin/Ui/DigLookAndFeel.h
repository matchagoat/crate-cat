#pragma once

#include <JuceHeader.h>

// Look & Feel der Designsprache F: Tasten mit LED darüber (Property „led“), Signal-Tasten (Property „signal“),
// Drehregler mit gedruckter Skala, Menüs und Tooltips in Graphit.
class DigLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    static constexpr int kLedSpace = 8;   // Platz über einer Taste für die LED (6 × 4)

    DigLookAndFeel();
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float position,
                           float startAngle, float endAngle, juce::Slider&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    void drawTooltip (juce::Graphics&, const juce::String& text, int width, int height) override;
    juce::Rectangle<int> getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos, juce::Rectangle<int> parentArea) override;

    // Tastenfläche ohne LED-Streifen
    static juce::Rectangle<float> keyArea (const juce::Button&);
};
