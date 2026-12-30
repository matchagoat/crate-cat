#include "Plugin/Ui/SamplesHint.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"

using dig::theme::text;
using namespace dig::ui;

// Hinweis „Samples nicht geklärt“
SamplesHint::SamplesHint()
{
    okButton.setButtonText ("Got it");
    okButton.setTooltip (text ("Close the note – you can read it again any time under ⚙"));
    styleButton (okButton, false, true);
    okButton.onClick = [this] { if (onDismiss != nullptr) onDismiss(); };
    addAndMakeVisible (okButton);
}

juce::String SamplesHint::titleText()
{
    return dig::theme::text ("Samples not cleared");
}

juce::String SamplesHint::bodyText()
{
    return dig::theme::text ("Crate Cat cuts pieces out of other people's recordings. The rights belong to the artists, "
                             "writers and labels – Crate Cat does not clear them.\n\n"
                             "For trying things out, practising and sketching: go ahead. To put anything out (release, stream, sale) "
                             "you need permission for every sample (sample clearance) – or replace it, e.g. with the "
                             "MIDI export and your own sounds.\n\n"
                             "You can read this note again any time under the gear at the top right.");
}

juce::Rectangle<int> SamplesHint::card() const
{
    return getLocalBounds().withSizeKeepingCentre (juce::jmin (520, getWidth() - 40), juce::jmin (268, getHeight() - 40));
}

void SamplesHint::resized()
{
    const auto c = card();
    okButton.setBounds (c.getCentreX() - 70, c.getBottom() - 20 - 30, 140, 30);
}

void SamplesHint::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    g.fillAll (juce::Colours::black.withAlpha (0.6f));
    const auto c = card();
    g.setColour (body);
    g.fillRoundedRectangle (c.toFloat(), 12.0f);
    g.setColour (bodyHi);
    g.drawRoundedRectangle (c.toFloat().reduced (0.5f), 12.0f, 1.0f);
    auto r = c.reduced (24, 22);
    auto head = r.removeFromTop (30);
    drawLed (g, head.removeFromLeft (8).withSizeKeepingCentre (8, 5), true, signalColour);
    head.removeFromLeft (12);
    g.setColour (print);
    g.setFont (font (22.0f, true));
    g.drawText (titleText(), head, juce::Justification::centredLeft);
    r.removeFromTop (12);
    r.removeFromBottom (58);
    g.setColour (print2);
    g.setFont (font (14.5f));
    g.drawFittedText (bodyText(), r, juce::Justification::topLeft, 12, 0.9f);
}
