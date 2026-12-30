#include "Plugin/Ui/ExportGrip.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"

using dig::theme::text;
using namespace dig::ui;

ExportGrip::ExportGrip (const juce::String& labelText) : label (labelText)
{
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    setRepaintsOnMouseActivity (true);   // Maus darüber = heller
}

void ExportGrip::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    auto r = getLocalBounds().reduced (0, kHitInset);
    // Lasche zum Ziehen: Griffpunkte + Name; gedrückt = Signalfarbe
    g.setColour (pressed ? signalColour : (isMouseOver() ? keyHover : key));
    g.fillRoundedRectangle (r.toFloat(), 3.0f);
    const auto ink = pressed ? signalText : keyText;
    g.setColour (pressed ? signalText : print2);
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 2; ++col)
            g.fillRect (r.getX() + 6 + col * 4, r.getCentreY() - 5 + row * 4, 2, 2);
    printLabel (g, label, r.withTrimmedLeft (16).withTrimmedRight (4), 9.5f, ink, juce::Justification::centred);
}

void ExportGrip::mouseDown (const juce::MouseEvent&)
{
    pressed = true;
    dragging = false;
    repaint();
}

void ExportGrip::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 4 || onExport == nullptr)
        return;
    dragging = true;
    lastFile = onExport();
    if (lastFile == juce::File())
        return;
    if (onDragFile != nullptr)
        onDragFile (lastFile);
    else
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ lastFile.getFullPathName() }, false, this);
}

void ExportGrip::mouseUp (const juce::MouseEvent&)
{
    pressed = false;
    dragging = false;
    repaint();
}
