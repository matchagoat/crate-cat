#pragma once

#include <JuceHeader.h>

// Hinweis „Samples nicht geklärt“: liegt über dem ganzen Fenster (dahinter nichts klickbar), „Verstanden“ schließt.
class SamplesHint final : public juce::Component
{
public:
    SamplesHint();
    std::function<void()> onDismiss;
    juce::TextButton& getOkButton() noexcept { return okButton; }
    static juce::String titleText();
    static juce::String bodyText();
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::Rectangle<int> card() const;
    juce::TextButton okButton;
};
