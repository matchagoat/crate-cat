#include "Plugin/Ui/TempoControls.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"

using dig::theme::text;
using namespace dig::ui;

void KeyField::setState (const juce::String& newKeyText, bool isLocked)
{
    if (newKeyText != keyText || isLocked != locked)
    {
        keyText = newKeyText;
        locked = isLocked;
        repaint();
    }
}

void KeyField::paintButton (juce::Graphics& g, bool, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    // LED oben = Key-Lock an; darunter kleines Display mit der hörbaren Tonart
    drawLed (g, { getWidth() / 2 - 3, 0, 6, 4 }, locked);
    auto r = getLocalBounds().withTrimmedTop (DigLookAndFeel::kLedSpace);
    auto in = drawScreen (g, r, down ? 5 : 4);
    drawPixelText (g, dig::theme::text ("▾"), in.removeFromRight (10), 1, pixDim, juce::Justification::centredLeft);
    drawPixelText (g, keyText, in.withTrimmedLeft (4), 2, amber, juce::Justification::centred);
}

void BpmField::setValueText (const juce::String& newText)
{
    if (newText != valueText)
    {
        valueText = newText;
        repaint();
    }
}

void BpmField::setEditable (bool shouldBeEditable)
{
    editable = shouldBeEditable;
    setMouseCursor (editable ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

void BpmField::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    drawPixelText (g, valueText, getLocalBounds(), 4, editable || valueText != text ("–") ? amber : pixDim);
}

void BpmField::mouseDown (const juce::MouseEvent&)
{
    appliedSteps = 0;
}

void BpmField::mouseDrag (const juce::MouseEvent& e)
{
    if (! editable || onDragSteps == nullptr)
        return;
    const int steps = -e.getDistanceFromDragStartY() / 4;   // nach oben = schneller
    if (steps != appliedSteps)
    {
        onDragSteps (steps - appliedSteps);
        appliedSteps = steps;
    }
}

void BpmField::mouseDoubleClick (const juce::MouseEvent&)
{
    if (editable && onReset != nullptr)
        onReset();
}
