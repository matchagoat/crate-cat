#include "Plugin/Ui/Controls.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"

using dig::theme::text;
using namespace dig::ui;

void PixelLink::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    const auto lit = highlighted || down;
    if (shown.isEmpty())
    {
        if (lit)
        {
            g.setColour (amber.withAlpha (0.7f));
            g.fillRect (getLocalBounds().removeFromBottom (1));
        }
        return;
    }
    const auto in = getLocalBounds().reduced (3, 0);
    if (accent)
    {
        g.setColour (lit ? amber : amber.withAlpha (0.6f));
        g.drawRect (getLocalBounds(), 1);
        drawPixelText (g, shown, in, 1, amber, juce::Justification::centred);
        return;
    }
    const int w = drawPixelText (g, shown, in, 1, lit ? amber : pixDim, juce::Justification::centredLeft);
    if (lit)
    {
        g.setColour (amber.withAlpha (0.7f));
        g.fillRect (in.getX(), in.getCentreY() + pixelHeight (1) / 2 + 2, w, 1);
    }
}

void ScreenArrowButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    const auto colour = ! isEnabled() ? pixDim.withMultipliedAlpha (0.45f) : (highlighted || down ? amber.brighter (0.3f) : amber);
    // Dreieck 4 × 7 Pixel, 2-fach (wie die große Display-Schrift)
    const int scale = 2, w = 4 * scale, h = 7 * scale;
    const int x = (getWidth() - w) / 2, y = (getHeight() - h) / 2 + (down ? 1 : 0);
    if (forward)
        drawPixelIcon (g, { "#...", "##..", "###.", "####", "###.", "##..", "#..." }, x, y, scale, colour);
    else
        drawPixelIcon (g, { "...#", "..##", ".###", "####", ".###", "..##", "...#" }, x, y, scale, colour);
}

DiceButton::DiceButton (const juce::String& labelText)
    : juce::Button (labelText.isEmpty() ? juce::String ("Another chop") : labelText), label (labelText)
{
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
}

void DiceButton::setFilled (bool shouldBeFilled, juce::Colour fillColour)
{
    if (filled != shouldBeFilled || fill != fillColour)
    {
        filled = shouldBeFilled;
        fill = fillColour;
        repaint();
    }
}

void GearButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    const auto face = drawKeyBody (g, getLocalBounds().toFloat(), down, key, 1.0f, highlighted);
    drawPixelGear (g, juce::roundToInt (face.getCentreX()) - 8, juce::roundToInt (face.getCentreY()) - 8, 2, keyText);
}

void DiceButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    const bool enabled = isEnabled();
    const bool hover = highlighted && enabled;

    if (label.isEmpty())
    {
        // kleiner Würfel auf dem Pad: gefüllt (= andere Stelle) leuchtet in der Pad-Farbe
        const float alpha = enabled ? 1.0f : disabledBody;
        const auto r = getLocalBounds().reduced (hitInset);
        const auto face = filled ? (hover ? fill.brighter (0.08f) : fill) : (hover ? keyHover : key);
        g.setColour (face.withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (r.toFloat().reduced (down ? 1.5f : 0.5f), 3.0f);
        drawPixelDie (g, r.getCentreX() - 8, r.getCentreY() - 8, 2,
                      ! enabled ? disabledText : (filled ? signalText : (hover ? print : print2)));
        return;
    }

    // PICK: normale Taste mit Pixel-Würfel (U2c: nicht mehr orange – NEXT RECORD ist die einzige Signal-Taste;
    // gesperrt: Schrift disabledText)
    const auto face = drawKeyBody (g, getLocalBounds().toFloat(), down, key, enabled ? 1.0f : disabledBody, hover);
    const auto ink = enabled ? keyText : disabledText;
    auto content = face.toNearestInt();
    const int textW = juce::GlyphArrangement::getStringWidthInt (dig::theme::label (11.0f), label.toUpperCase());
    const int total = 16 + 6 + textW;
    const int x0 = content.getCentreX() - total / 2;
    drawPixelDie (g, x0, content.getCentreY() - 8, 2, ink);
    g.setColour (ink);
    g.setFont (dig::theme::label (11.0f));
    g.drawText (label.toUpperCase(), x0 + 22, content.getY(), textW + 2, content.getHeight(), juce::Justification::centredLeft);
}
