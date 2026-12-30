#include "Plugin/Ui/DigLookAndFeel.h"
#include "Plugin/Theme.h"

#include <algorithm>

using dig::theme::text;

DigLookAndFeel::DigLookAndFeel()
{
    using namespace dig::theme;
    setColour (juce::PopupMenu::backgroundColourId, key);
    setColour (juce::PopupMenu::textColourId, print);
    setColour (juce::PopupMenu::headerTextColourId, print2);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, signalColour);
    setColour (juce::PopupMenu::highlightedTextColourId, signalText);
    setColour (juce::TooltipWindow::backgroundColourId, key);
    setColour (juce::TooltipWindow::textColourId, print);
    setColour (juce::TooltipWindow::outlineColourId, hair);
    setColour (juce::TextButton::textColourOffId, keyText);
    setColour (juce::TextButton::textColourOnId, keyText);
}

juce::Rectangle<float> DigLookAndFeel::keyArea (const juce::Button& b)
{
    auto r = b.getLocalBounds().toFloat();
    if ((bool) b.getProperties()["led"])
        r.removeFromTop ((float) kLedSpace);
    return r;
}

void DigLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down)
{
    using namespace dig::theme;
    const bool enabled = b.isEnabled();
    if ((bool) b.getProperties()["led"])
        drawLed (g, { b.getWidth() / 2 - 3, 0, 6, 4 }, b.getToggleState() && enabled);
    // gesperrt: immer graue Taste (auch eine Signal-Taste ruft dann nicht), Körper × 0,6
    const bool sig = (bool) b.getProperties()["signalColour"] && enabled;
    drawKeyBody (g, keyArea (b), down, sig ? signalColour : key, enabled ? 1.0f : disabledBody, highlighted && enabled);
}

juce::Font DigLookAndFeel::getTextButtonFont (juce::TextButton&, int)
{
    return dig::theme::label (11.0f);
}

void DigLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, b);   // Pixel auf dem Gerätepixel-Raster
    auto r = keyArea (b).withTrimmedBottom (2.0f).translated (0.0f, down ? 1.5f : 0.0f).toNearestInt();
    const bool sig = (bool) b.getProperties()["signalColour"];
    const auto colour = ! b.isEnabled() ? disabledText : (sig ? signalText : keyText);
    const auto t = b.getButtonText();
    if (t == text ("◀"))
    {
        drawPixelIcon (g, { "...#", "..##", ".###", "####", ".###", "..##", "...#" },
                       r.getCentreX() - 4, r.getCentreY() - 7, 2, colour);
        return;
    }
    if (t == text ("★") || t == text ("☆"))
    {
        drawPixelText (g, t, r, 2, t == text ("★") ? amber : colour, juce::Justification::centred);
        return;
    }
    g.setColour (colour);
    // „dig“ im Filter-Sheet groß; NEXT RECORD (U2a) 12,5 px
    const auto& props = b.getProperties();
    g.setFont (label ((bool) props["bigText"] ? 20.0f : (props.contains ("textSize") ? (float) props["textSize"] : 11.0f)));
    g.drawFittedText (t.toUpperCase(), r.reduced (4, 0), juce::Justification::centred, 1, 0.7f);
}

void DigLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float position,
                                       float startAngle, float endAngle, juce::Slider& slider)
{
    using namespace dig::theme;
    const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat();
    const auto c = bounds.getCentre();
    const float outer = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f - 1.0f;
    const float radius = outer - 8.0f;
    const float alpha = slider.isEnabled() ? 1.0f : 0.4f;
    const auto at = [&] (float angle, float r) { return c + juce::Point<float> (std::sin (angle), -std::cos (angle)) * r; };

    // gedruckte Skala: 11 Striche, Anfang/Mitte/Ende länger
    g.setColour (print2.withMultipliedAlpha (alpha));
    for (int i = 0; i <= 10; ++i)
    {
        const float a = startAngle + (endAngle - startAngle) * (float) i / 10.0f;
        const float len = (i == 0 || i == 5 || i == 10) ? 5.0f : 3.0f;
        g.drawLine (juce::Line<float> (at (a, outer), at (a, outer - len)), 1.0f);
    }
    // Regler: Schatten + Graphit-Kappe
    g.setColour (keyShadow.withMultipliedAlpha (alpha));
    g.fillEllipse (c.x - radius, c.y - radius + 2.0f, radius * 2.0f, radius * 2.0f);
    g.setColour (key.withMultipliedAlpha (alpha));
    g.fillEllipse (c.x - radius, c.y - radius, radius * 2.0f, radius * 2.0f);
    g.setColour (juce::Colours::white.withAlpha (0.07f * alpha));
    g.drawEllipse (c.x - radius + 1.0f, c.y - radius + 1.0f, radius * 2.0f - 2.0f, radius * 2.0f - 2.0f, 1.0f);
    // Zeiger in Signalorange
    const float a = startAngle + (endAngle - startAngle) * position;
    g.setColour (signalColour.withMultipliedAlpha (alpha));
    g.drawLine (juce::Line<float> (at (a, radius * 0.35f), at (a, radius - 4.0f)), 3.0f);
}

juce::Font DigLookAndFeel::getPopupMenuFont()
{
    return dig::theme::font (15.0f);
}

juce::Rectangle<int> DigLookAndFeel::getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos,
                                                       juce::Rectangle<int> parentArea)
{
    juce::AttributedString s;
    s.append (tipText, dig::theme::font (13.0f), dig::theme::print);
    juce::TextLayout layout;
    layout.createLayoutWithBalancedLineLengths (s, 320.0f);
    const int w = (int) (layout.getWidth() + 18.0f), h = (int) (layout.getHeight() + 12.0f);
    return juce::Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12) : screenPos.x + 24,
                                 screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 6) : screenPos.y + 6, w, h)
        .constrainedWithin (parentArea);
}

void DigLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& tipText, int width, int height)
{
    using namespace dig::theme;
    const juce::Rectangle<int> r (width, height);
    g.setColour (key);
    g.fillRoundedRectangle (r.toFloat(), 4.0f);
    g.setColour (hair);
    g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 4.0f, 1.0f);
    juce::AttributedString s;
    s.append (tipText, font (13.0f), print);
    juce::TextLayout layout;
    layout.createLayoutWithBalancedLineLengths (s, 320.0f);
    layout.draw (g, r.toFloat().reduced (9.0f, 6.0f));
}
