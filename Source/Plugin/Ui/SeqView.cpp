#include "Plugin/Ui/SeqView.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/DigLookAndFeel.h"
#include "Plugin/Ui/Drawing.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

// SEQ-Seite
namespace
{
    constexpr int kSeqToolbarH = DigLookAndFeel::kLedSpace + 28, kSeqRulerH = 14, kSeqLaneLabelW = 56;
}

SeqView::SeqView (DigAudioProcessor& p) : processor (p), wavGrip ("Take WAV"), midiGrip ("Take MIDI")
{
    setTooltip (text ("Grid: click = set or delete a hit on 1/16 · click a track head = play the pad"));
    using namespace dig::theme;
    styleButton (recButton, true, true);   // LED leuchtet während der Aufnahme
    styleButton (quantButton);
    styleButton (clearButton);
    for (auto* b : { &recButton, &quantButton, &clearButton })
        addAndMakeVisible (*b);
    recButton.setButtonText (text ("● REC"));
    recButton.setClickingTogglesState (false);
    recButton.setTooltip (text ("Record: press REC, play the pads (keys, mouse or MIDI), REC again = done. "
                                "If the DAW is playing, the take starts on the bar and sits on the project grid."));
    recButton.onClick = [this] { processor.setSeqRecording (! processor.isSeqRecording()); refresh(); };
    quantButton.setButtonText ("1/16");
    quantButton.setTooltip (text ("Quantize: snap all hits to the 1/16 grid"));
    quantButton.onClick = [this] { processor.quantizeTake(); refresh(); };
    clearButton.setButtonText ("CLEAR");
    clearButton.setTooltip (text ("Delete the take"));
    clearButton.onClick = [this] { processor.clearTake(); refresh(); };

    wavGrip.setTooltip (text ("Drag the take into your DAW as WAV – as it sounds (mode, stems, pitch, tempo)"));
    midiGrip.setTooltip (text ("Drag the take into your DAW as MIDI: the pad notes (C3 … F#3) – played on the Crate Cat track "
                               "it sounds as recorded. On an empty MIDI track you hear nothing – drop it on the track that has Crate Cat"));
    wavGrip.onExport = [this]
    {
        auto file = processor.exportTakeWav (exportError);
        updateStatus();
        return file;
    };
    midiGrip.onExport = [this]
    {
        auto file = processor.exportTakeMidi (exportError);
        updateStatus();
        return file;
    };
    addAndMakeVisible (wavGrip);
    addAndMakeVisible (midiGrip);
}

void SeqView::resized()
{
    auto r = getLocalBounds();
    toolbar = r.removeFromTop (kSeqToolbarH);
    auto t = toolbar;
    const auto body = [] (juce::Rectangle<int> b) { return b.withTrimmedTop (DigLookAndFeel::kLedSpace); };
    recButton.setBounds (t.removeFromLeft (74));
    t.removeFromLeft (6);
    quantButton.setBounds (body (t.removeFromLeft (56)));
    t.removeFromLeft (6);
    clearButton.setBounds (body (t.removeFromLeft (66)));
    midiGrip.setBounds (body (t.removeFromRight (100)).withSizeKeepingCentre (100, 22));
    t.removeFromRight (6);
    wavGrip.setBounds (body (t.removeFromRight (96)).withSizeKeepingCentre (96, 22));
    t.removeFromRight (12);
    t.removeFromLeft (12);
    statusArea = body (t);
    r.removeFromTop (8);
    ruler = r.removeFromTop (kSeqRulerH).withTrimmedLeft (kSeqLaneLabelW);
    grid = r.withTrimmedLeft (kSeqLaneLabelW);
}

juce::Rectangle<int> SeqView::laneLabelBounds (int pad) const
{
    const int laneH = grid.getHeight() / dig::kNumPads;
    return { grid.getX() - kSeqLaneLabelW, grid.getY() + pad * laneH, kSeqLaneLabelW - 4, laneH };
}

juce::Rectangle<int> SeqView::stepBounds (int pad, int step) const
{
    const int steps = juce::jmax (1, juce::roundToInt (viewBeats() * 4.0));
    const int laneH = grid.getHeight() / dig::kNumPads;
    const int x0 = grid.getX() + juce::roundToInt ((double) grid.getWidth() * step / steps);
    const int x1 = grid.getX() + juce::roundToInt ((double) grid.getWidth() * (step + 1) / steps);
    return { x0, grid.getY() + pad * laneH, x1 - x0, laneH };
}

int SeqView::stepsPerCount() const noexcept
{
    if (! dig::validTimeSignature (shown.sigNum, shown.sigDen))
        return 4;
    // zusammengesetzte Taktart (6/8, 9/8, 12/8): punktierte Viertel = 3 Achtel = 6 Sechzehntel; sonst die Notenlänge des Nenners
    if (shown.sigDen == 8 && shown.sigNum % 3 == 0 && shown.sigNum >= 6)
        return 6;
    return juce::jmax (1, 16 / shown.sigDen);
}

void SeqView::refresh()
{
    const bool recording = processor.isSeqRecording();
    const int version = processor.getTakeVersion();
    if (recording)
    {
        // Vorschau: was bisher aufgenommen ist (nur neu zeichnen, wenn sich etwas ändert)
        auto preview = processor.getRecordingPreview();
        const bool changed = preview.hits.size() != shown.hits.size() || std::abs (preview.lengthBeats - shown.lengthBeats) > 1.0e-9
                             || ! shownRecording;
        shown = std::move (preview);
        if (changed)
        {
            shownRecording = true;
            exportError.clear();
            recButton.setToggleState (true, juce::dontSendNotification);
            updateStatus();
            repaint();
        }
        return;
    }
    if (version == shownVersion && ! shownRecording)
        return;
    shownVersion = version;
    if (shownRecording)
    {
        shownRecording = false;
        recButton.setToggleState (false, juce::dontSendNotification);
    }
    shown = processor.getTake();
    exportError.clear();
    updateStatus();
    repaint();
}

void SeqView::updateStatus()
{
    using namespace dig::theme;
    const bool hasTake = ! shown.isEmpty();
    quantButton.setEnabled (hasTake && ! shownRecording);
    clearButton.setEnabled (hasTake && ! shownRecording);
    if (shownRecording)
        status = text ("Recording · play the pads (keys, mouse, MIDI) · REC again = done");
    else if (exportError.isNotEmpty())
        status = exportError;
    else if (! hasTake)
        status = text ("No take yet · press REC and play – or click into the grid");
    else
        status = text ("Take · ") + juce::String (shown.bars()) + (shown.bars() == 1 ? text (" bar · ") : text (" bars · "))
                 + juce::String ((int) shown.hits.size()) + (shown.hits.size() == 1 ? text (" hit") : text (" hits")) + text (" · click = set/delete");
    repaint (statusArea);
}

void SeqView::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    // Status im kleinen Display
    {
        const auto in = drawScreen (g, statusArea, 4);
        const auto colour = shownRecording ? signalColour : (exportError.isNotEmpty() ? pixError : amber);
        drawPixelText (g, status, in.reduced (8, 0), 1, colour);
    }

    const int steps = juce::jmax (1, juce::roundToInt (viewBeats() * 4.0));
    const int barSteps = stepsPerBar(), countSteps = stepsPerCount();
    const int bars = juce::jmax (1, steps / barSteps);

    // Lineal: Taktnummern (gedruckt), Takte nach der Taktart des Takes (F8)
    for (int bar = 0; bar < bars; ++bar)
    {
        const auto first = stepBounds (0, bar * barSteps);
        printLabel (g, juce::String (bar + 1), { first.getX() + 2, ruler.getY(), 30, ruler.getHeight() }, 9.5f, print2);
    }

    // Spur-Köpfe: kleines Gummi-Pad mit Licht-Streifen und Ziffer (Klick = Pad spielen)
    for (int pad = 0; pad < dig::kNumPads; ++pad)
    {
        const auto label = laneLabelBounds (pad).reduced (0, 2);
        const auto light = padLight (pad);
        g.setColour (heldPad == pad ? rubberLo : rubber);
        g.fillRoundedRectangle (label.toFloat(), 4.0f);
        g.setColour (light);
        g.fillRect (label.getX() + 6, label.getCentreY() - 5, 3, 10);
        g.setColour (print);
        g.setFont (digits (17.0f));
        g.drawText (juce::String (pad + 1), label.withTrimmedLeft (12).withTrimmedRight (14), juce::Justification::centred, false);
        printLabel (g, juce::String::charToString (dig::kPadKeys[pad]), label.withTrimmedRight (6), 9.5f, keysDim ? printFaint : print2,
                    juce::Justification::centredRight);
    }

    // Schritt-Tasten: aus = Graphit, Zählzeit-Anfang etwas heller (Viertel; 6/8: je 3 Achtel)
    const bool tiny = grid.getWidth() / steps < 6;
    for (int pad = 0; pad < dig::kNumPads; ++pad)
        for (int step = 0; step < steps; ++step)
        {
            const auto cell = stepBounds (pad, step).reduced (tiny ? 0 : 1, 2).toFloat();
            g.setColour ((step % barSteps) % countSteps == 0 ? keyHi : key);
            g.fillRoundedRectangle (cell, tiny ? 0.0f : 2.0f);
        }
    // Taktgrenzen
    g.setColour (print2);
    for (int step = barSteps; step < steps; step += barSteps)
    {
        const int x = stepBounds (0, step).getX();
        g.fillRect (x - 1, ruler.getY(), 1, grid.getBottom() - ruler.getY());
    }

    // Anschläge: Anfang leuchtet voll, gehaltene Länge schwächer
    const double pxPerBeat = (double) grid.getWidth() / viewBeats();
    const int laneH = grid.getHeight() / dig::kNumPads;
    for (const auto& h : shown.hits)
    {
        if (h.pad < 0 || h.pad >= dig::kNumPads)
            continue;
        const auto light = padLight (h.pad);
        const int x0 = grid.getX() + juce::roundToInt (h.beat * pxPerBeat);
        const int x1 = grid.getX() + juce::roundToInt ((h.beat + h.length) * pxPerBeat);
        const auto r = juce::Rectangle<int> (x0, grid.getY() + h.pad * laneH, juce::jmax (3, x1 - x0), laneH).reduced (1, 2).toFloat();
        g.setColour (light.withAlpha (0.25f));
        g.fillRoundedRectangle (r.expanded (1.5f), 3.0f);
        g.setColour (light.withAlpha (0.55f));
        g.fillRoundedRectangle (r, 2.0f);
        const float headW = juce::jmin (r.getWidth(), (float) (pxPerBeat * 0.25) - 2.0f);
        g.setColour (light);
        g.fillRoundedRectangle (r.withWidth (juce::jmax (3.0f, headW)), 2.0f);
    }
}

void SeqView::mouseDown (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    for (int pad = 0; pad < dig::kNumPads; ++pad)
        if (laneLabelBounds (pad).contains (pos))
        {
            heldPad = pad;
            processor.keyboardState.noteOn (1, dig::noteForPad (pad), 1.0f);
            repaint();
            return;
        }
    if (! grid.contains (pos) || processor.isSeqRecording())
        return;
    const int laneH = grid.getHeight() / dig::kNumPads;
    const int pad = juce::jlimit (0, dig::kNumPads - 1, (pos.y - grid.getY()) / juce::jmax (1, laneH));
    const int steps = juce::jmax (1, juce::roundToInt (viewBeats() * 4.0));
    const int step = juce::jlimit (0, steps - 1, (int) ((double) (pos.x - grid.getX()) * steps / grid.getWidth()));
    processor.toggleTakeStep (pad, step);
    refresh();
}

void SeqView::mouseUp (const juce::MouseEvent&)
{
    releaseHeldPad();
}

void SeqView::setKeysDim (bool shouldBeDim)
{
    if (keysDim == shouldBeDim)
        return;
    keysDim = shouldBeDim;
    repaint();
}

void SeqView::releaseHeldPad()
{
    if (heldPad >= 0)
    {
        processor.keyboardState.noteOff (1, dig::noteForPad (heldPad), 0.0f);
        heldPad = -1;
        repaint();
    }
}
