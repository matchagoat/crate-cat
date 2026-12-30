#include "Plugin/Ui/OverviewWaveform.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

juce::Rectangle<int> OverviewWaveform::waveArea() const
{
    // oben 12 px Fähnchen, darunter die Wellenform
    return getLocalBounds().withTrimmedTop (12);
}

int OverviewWaveform::markerX (int pad) const
{
    const auto area = waveArea();
    if (peaks == nullptr || peaks->getNumFrames() <= 0 || pad < 0 || pad >= dig::kNumPads)
        return -1;
    return area.getX() + (int) ((double) area.getWidth() * (double) starts[(size_t) pad] / (double) peaks->getNumFrames());
}

int OverviewWaveform::flagAt (juce::Point<int> p) const
{
    // Trefferfläche 16 × 16 um das sichtbare 9 × 11-Fähnchen
    if (peaks == nullptr || peaks->getNumFrames() <= 0 || p.y < 0 || p.y >= kFlagHit)
        return -1;
    // oben gezeichnete (höhere Nummer) zuerst – liegen zwei übereinander, greift man das sichtbare
    for (int pad = dig::kNumPads - 1; pad >= 0; --pad)
    {
        const int x = markerX (pad);
        if (p.x >= x - 3 && p.x < x - 3 + kFlagHit)
            return pad;
    }
    return -1;
}

int64_t OverviewWaveform::frameAt (int x) const
{
    const auto area = waveArea();
    if (peaks == nullptr || area.getWidth() <= 0)
        return 0;
    return (int64_t) std::llround ((double) (x - area.getX()) * (double) peaks->getNumFrames() / (double) area.getWidth());
}

void OverviewWaveform::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (flagAt (e.getPosition()) >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

void OverviewWaveform::mouseDown (const juce::MouseEvent& e)
{
    dragPad = flagAt (e.getPosition());
    if (dragPad >= 0)
    {
        dragGrabOffset = e.x - markerX (dragPad);
        dragWanted = starts[(size_t) dragPad];
        dragPreview.reset();
        return;
    }
    if (auto* parent = getParentComponent())
        parent->mouseDown (e.getEventRelativeTo (parent));
}

void OverviewWaveform::mouseDrag (const juce::MouseEvent& e)
{
    if (dragPad < 0)
        return;
    dragWanted = frameAt (e.x - dragGrabOffset);
    dragPreview = previewMove ? previewMove (dragPad, dragWanted) : std::nullopt;
    repaint();
}

void OverviewWaveform::mouseUp (const juce::MouseEvent& e)
{
    if (dragPad < 0)
        return;
    const int pad = dragPad;
    const bool dragged = e.mouseWasDraggedSinceMouseDown();
    dragPad = -1;
    dragPreview.reset();
    repaint();
    if (dragged && move)
        move (pad, dragWanted);
}

void OverviewWaveform::setRecordView (const RecordStatus& s)
{
    const bool ready = s.state == RecordStatus::State::ready && s.peaks != nullptr;
    peaks = ready ? s.peaks : nullptr;
    starts = s.chopStartFrame;
    ends = s.chopEndFrame;
    lengthSeconds = ready ? s.lengthSeconds : 0.0;
    repaint();
}

void OverviewWaveform::setPlayState (int newActivePad, float newProgress)
{
    const bool moved = std::abs (newProgress - progress) * (float) getWidth() / (float) dig::kNumPads >= 0.5f;
    if (newActivePad != activePad || (newActivePad >= 0 && moved))
    {
        activePad = newActivePad;
        progress = newProgress;
        repaint();
    }
}

void OverviewWaveform::setDigging (bool busy, const juce::String& step, int frame)
{
    const bool visibleChange = busy != digging || step != digStep || (busy && frame / 3 != digFrame / 3);
    digging = busy;
    digStep = step;
    digFrame = frame;
    if (visibleChange && (peaks == nullptr || peaks->getNumFrames() <= 0))
        repaint();
}

// Bild + Text im leeren Display: Katze, Kiste 80 × 64 px, Text rechts daneben
static constexpr int kCrateBoxW = 456, kCrateBoxH = 64, kCrateX = 46, kCrateTextX = 148;

void OverviewWaveform::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    const auto area = waveArea();
    if (peaks == nullptr || peaks->getNumFrames() <= 0)
    {
        if (digging)
        {
            // NEXT RECORD gräbt: Platten fahren aus der Kiste, die Katze schaut zu, daneben der Schritt
            const auto box = getLocalBounds().withSizeKeepingCentre (kCrateBoxW, kCrateBoxH);
            drawPixelCat (g, box.getX(), box.getY() + 10, 2, digFrame / 3);
            drawPixelCrate (g, box.getX() + kCrateX, box.getY(), 2, digFrame / 3);
            auto t = box.withTrimmedLeft (kCrateTextX).withSizeKeepingCentre (kCrateBoxW - kCrateTextX, 44);
            drawPixelText (g, text ("DIGGING") + juce::String::repeatedString (".", 1 + (digFrame / 9) % 3), t.removeFromTop (22), 2, amber);
            drawPixelText (g, digStep, t, 1, pixDim);
            return;
        }
        // leer: die Kiste wartet, eine Platte schaut heraus
        const auto box = getLocalBounds().withSizeKeepingCentre (kCrateBoxW, kCrateBoxH);
        drawPixelCat (g, box.getX(), box.getY() + 10, 2);
        drawPixelCrate (g, box.getX() + kCrateX, box.getY(), 2);
        auto t = box.withTrimmedLeft (kCrateTextX).withSizeKeepingCentre (kCrateBoxW - kCrateTextX, 44);
        drawPixelText (g, text ("DROP A RECORD HERE"), t.removeFromTop (22), 2, amber);
        drawPixelText (g, text ("OR NEXT RECORD · LOAD …"), t, 1, pixDim);
        return;
    }

    const double total = (double) peaks->getNumFrames();
    const auto xFor = [&] (int64_t frame) { return area.getX() + (int) ((double) area.getWidth() * (double) frame / total); };

    // Bereich des spielenden Pads leuchtet schwach
    if (activePad >= 0)
    {
        const auto idx = (size_t) activePad;
        g.setColour (padLight (activePad).withAlpha (0.2f));
        g.fillRect (juce::Rectangle<int>::leftTopRightBottom (xFor (starts[idx]), area.getY(), xFor (ends[idx]), area.getBottom()));
    }

    drawWaveBars (g, area, *peaks, 0, peaks->getNumFrames(), pixWave);

    // Fähnchen 1–7 an den Chop-Anfängen (das spielende leuchtet in seiner Farbe)
    for (int i = 0; i < dig::kNumPads; ++i)
    {
        const auto idx = (size_t) i;
        const int x = xFor (starts[idx]);
        const bool on = i == activePad;
        g.setColour (on ? padLight (i) : pixGrid.brighter (0.5f));
        g.fillRect (x, area.getY(), 1, area.getHeight());
        const juce::Rectangle<int> flag (x, 0, 9, 11);
        g.setColour (on ? padLight (i) : pixGrid);
        g.fillRect (flag);
        drawPixelText (g, juce::String (i + 1), flag.reduced (2, 2), 1, on ? screen : print2, juce::Justification::centred);
    }

    // gezogenes Fähnchen – neue Stelle als Rahmen in der Pad-Farbe
    if (dragPad >= 0 && dragPreview.has_value())
    {
        const auto& c = *dragPreview;
        const int x0 = xFor (c.start), x1 = juce::jmax (x0 + 1, xFor (c.end()));
        g.setColour (padLight (dragPad).withAlpha (0.18f));
        g.fillRect (juce::Rectangle<int>::leftTopRightBottom (x0, area.getY(), x1, area.getBottom()));
        g.setColour (padLight (dragPad));
        g.fillRect (x0, area.getY(), 2, area.getHeight());
        const juce::Rectangle<int> flag (x0, 0, 9, 11);
        g.fillRect (flag);
        drawPixelText (g, juce::String (dragPad + 1), flag.reduced (2, 2), 1, screen, juce::Justification::centred);
    }

    // Abspielposition
    if (activePad >= 0)
    {
        const auto idx = (size_t) activePad;
        const auto frame = starts[idx] + (int64_t) ((double) (ends[idx] - starts[idx]) * (double) progress);
        g.setColour (amber);
        g.fillRect (xFor (frame), area.getY(), 2, area.getHeight());
    }
}
