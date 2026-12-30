#include "Plugin/Ui/PadButton.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

PadButton::PadButton (DigAudioProcessor& p, int padIndex)
    : processor (p), index (padIndex)
{
    setTitle ("Pad " + juce::String (index + 1));
    setRepaintsOnMouseActivity (false);
    {
        // Board 04: „Spielen den jeweiligen Chop; 5 Loops, 1 Drum-Break, 1 Wild Card“
        const auto role = index < 5 ? text ("Loop") : (index == 5 ? text ("Drum-Break") : text ("Wild card – anywhere"));
        setTooltip ("Pad " + juce::String (index + 1) + text (" · ") + role + text (" · key ")
                    + juce::String::charToString ((juce::juce_wchar) dig::kPadKeys[index]).toUpperCase() + text (" · ")
                    + dig::kPadNoteNames[index]
                    + text (" – click plays the chop · number key ") + juce::String (index + 1)
                    + text (" selects it without playing"));
    }

    dice.setTooltip (juce::String::fromUTF8 ("Another chop: a different spot for this pad (again = back)"));
    dice.onClick = [this] { processor.rollPadChop (index); };
    dice.setEnabled (false);
    addAndMakeVisible (dice);

    wavGrip.setTooltip (juce::String::fromUTF8 ("WAV: drag onto an audio track in your DAW – the chop as it sounds right now "
                                                "(stems, pitch, tempo, tilt), as a seamless loop"));
    wavGrip.onExport = [this]
    {
        juce::String error;
        auto file = processor.exportPadWav (index, error);
        if (file == juce::File())
            wavGrip.setTooltip (juce::String::fromUTF8 ("Export failed: ") + error);
        return file;
    };
    addChildComponent (wavGrip);   // sichtbar mit Platte (setDiceState)

    const auto midiTip = juce::String::fromUTF8 ("MIDI: drag into your DAW – the chop as notes, one track per part: drums "
                                                 "(kick C1, snare D1, hi-hat F#1), bass, chords. Only what you can hear right now; "
                                                 "fits any tempo. Notes only: put an instrument on the track to hear them (drums: Drum Rack, bass/chords: "
                                                 "any synth) – or use WAV for the sound itself");
    midiGrip.setTooltip (midiTip);
    midiGrip.onExport = [this, midiTip]
    {
        juce::String error;
        bool fromStems = false;
        auto file = processor.exportPadMidi (index, error, &fromStems);
        if (file == juce::File())
        {
            midiGrip.setTooltip (juce::String::fromUTF8 ("MIDI failed: ") + error);
            return file;
        }
        // „… - Drums + Chords (2)“ -> „Drums + Chords“
        const auto parts = file.getFileNameWithoutExtension().fromLastOccurrenceOf (" - ", false, false)
                               .upToLastOccurrenceOf (" (", false, false);
        midiGrip.setTooltip (midiTip + juce::String::fromUTF8 (" · last: ") + parts
                             + (fromStems ? juce::String::fromUTF8 (" (from the stems)")
                                          : juce::String::fromUTF8 (" (from the mix – stems not ready yet, bass needs stems)")));
        return file;
    };
    addChildComponent (midiGrip);
}

void PadButton::resized()
{
    // Würfel oben rechts; Griffe WAV / MIDI unten rechts.
    // Trefferflächen ≥ 24 px hoch, sichtbar bleiben Würfel 22 × 22 und Griffe 20 px hoch.
    constexpr int diceInset = 2, gripInset = ExportGrip::kHitInset;
    dice.setHitInset (diceInset);
    dice.setBounds (getWidth() - 10 - 22 - diceInset, 9 - diceInset, 22 + 2 * diceInset, 22 + 2 * diceInset);
    midiGrip.setBounds (getWidth() - 10 - 46, getHeight() - 10 - 20 - gripInset, 46, 20 + 2 * gripInset);
    wavGrip.setBounds (midiGrip.getX() - 4 - 42, midiGrip.getY(), 42, 20 + 2 * gripInset);
}

void PadButton::setDiceState (bool hasRecord, bool alternative)
{
    dice.setEnabled (hasRecord);
    dice.setVisible (hasRecord);
    wavGrip.setVisible (hasRecord);
    midiGrip.setVisible (hasRecord);
    dice.setFilled (alternative, juce::Colour (dig::kPadColours[index]));
}

void PadButton::setHasVocals (bool hasVocals)
{
    if (hasVocals != vocals)
    {
        vocals = hasVocals;
        repaint();
    }
}

juce::String PadButton::getTag() const
{
    if (dig::isLoopPad (index))
        return vocals ? "vox" : "";
    return index == 5 ? "drums" : "wild";
}

juce::StringArray PadButton::getHeadLabels() const
{
    juce::StringArray labels { juce::String::charToString (static_cast<juce::juce_wchar> (dig::kPadKeys[index])).toUpperCase() };
    if (getTag().isNotEmpty())
        labels.add (getTag());
    return labels;
}

void PadButton::setKeysDim (bool shouldBeDim)
{
    if (keysDim == shouldBeDim)
        return;
    keysDim = shouldBeDim;
    repaint();
}

juce::String PadButton::getTooltip()
{
    const auto tip = juce::SettableTooltipClient::getTooltip();
    return keysDim ? tip + juce::String::fromUTF8 (" · click Crate Cat to play the pads with the keyboard") : tip;
}

void PadButton::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const auto bounds = getLocalBounds();
    const auto light = padLight (index);

    // Gummi-Pad: Unterkante + Fläche; spielt es, leuchtet der Rand in der Pad-Farbe (Licht nur, wo Klang ist)
    const auto face = bounds.toFloat().reduced (2.0f);
    if (lit)
    {
        g.setColour (light.withAlpha (0.22f));
        g.fillRoundedRectangle (bounds.toFloat(), 10.0f);
    }
    g.setColour (rubberShadow);
    g.fillRoundedRectangle (face.translated (0.0f, 1.0f), 8.0f);
    g.setColour (rubberLo);
    g.fillRoundedRectangle (face, 8.0f);
    g.setColour (rubber);
    g.fillRoundedRectangle (face.withTrimmedBottom (3.0f), 8.0f);
    if (lit)
    {
        g.setColour (light);
        g.drawRoundedRectangle (face.reduced (0.5f), 8.0f, 2.0f);
    }
    if (selected)
    {
        // gewählt: Rahmen außen um das Pad (der Leuchtrand „klingt“ liegt innen, beide bleiben sichtbar)
        g.setColour (selectRing);
        g.drawRoundedRectangle (bounds.toFloat().reduced (1.0f), 9.0f, 2.0f);
    }

    auto r = bounds.reduced (10, 8);
    // große gedruckte Ziffer (Zahlen sind Helden)
    auto head = r.removeFromTop (48);
    g.setColour (print);
    g.setFont (digits (54.0f));
    const int numW = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), juce::String (index + 1));
    g.drawText (juce::String (index + 1), head.getX() - 1, head.getY() - 2, numW + 4, 54, juce::Justification::topLeft, false);
    // daneben: Taste, rechts davon die Rolle (U2e: Notenname nur noch im Tooltip – Platz für die Welle)
    auto info = head.withTrimmedLeft (numW + 10).withTrimmedRight (dice.isVisible() ? 30 : 0);
    const juce::Rectangle<int> keyBox (info.getX(), info.getY() + 4, 18, 18);
    const auto labels = getHeadLabels();
    g.setColour (keysDim ? printFaint : print2);
    g.drawRoundedRectangle (keyBox.toFloat().reduced (0.5f), 3.0f, 1.0f);
    printLabel (g, labels[0], keyBox, 10.0f, keysDim ? printFaint : print, juce::Justification::centred);
    if (labels.size() > 1)
        printLabel (g, labels[1], info.withLeft (keyBox.getRight() + 6).withY (keyBox.getY()).withHeight (18), 9.5f,
                    lit ? light : print2);

    // Mitte: schmale Wellenform des Chops (leise grau, gespielter Teil leuchtet) + Taktraster
    auto waveArea = r.removeFromTop (30).reduced (0, 3);
    if (peaks != nullptr && chopEnd > chopStart)
    {
        const int playX = lit ? waveArea.getX() + juce::roundToInt ((float) waveArea.getWidth() * progress) : -1;
        drawWaveBars (g, waveArea, *peaks, chopStart, chopEnd, print2.withAlpha (0.45f), light, playX);
        const auto xFor = [&] (int64_t frame)
        {
            return waveArea.getX() + (int) ((double) (frame - chopStart) / (double) (chopEnd - chopStart) * waveArea.getWidth());
        };
        if (beats != nullptr)
        {
            g.setColour (print2.withAlpha (0.5f));
            for (auto it = std::upper_bound (beats->begin(), beats->end(), chopStart); it != beats->end() && *it < chopEnd; ++it)
                g.fillRect (xFor (*it), waveArea.getBottom() + 1, 1, 2);
        }
        if (bars != nullptr)
        {
            g.setColour (print2.withAlpha (0.6f));
            for (auto it = std::upper_bound (bars->begin(), bars->end(), chopStart); it != bars->end() && *it < chopEnd; ++it)
                g.fillRect (xFor (*it), waveArea.getY() - 2, 1, waveArea.getHeight() + 5);
        }
    }

    // (U2e: keine LED-Kette mehr – die Welle zeigt den Fortschritt schon in der Pad-Farbe)

    // unten: Länge · Stelle (rechts davon die Griffe WAV / MIDI)
    auto bottom = bounds.reduced (10, 10).removeFromBottom (20);
    if (wavGrip.isVisible())
        bottom.setRight (wavGrip.getX() - 6);
    printLabel (g, chopText, bottom, 9.5f, print2);
}

PadButton::~PadButton()
{
    releaseHeld();
}

void PadButton::mouseDown (const juce::MouseEvent&)
{
    processor.keyboardState.noteOn (1, dig::noteForPad (index), 1.0f);
    held = true;
}

void PadButton::mouseUp (const juce::MouseEvent&)
{
    releaseHeld();
}

void PadButton::releaseHeld()
{
    if (std::exchange (held, false))
        processor.keyboardState.noteOff (1, dig::noteForPad (index), 0.0f);
}

void PadButton::setPlayState (bool shouldBeLit, float newProgress)
{
    // Fortschritt nur in sichtbaren Schritten neu zeichnen (spart CPU).
    const bool progressChanged = std::abs (newProgress - progress) * (float) getWidth() >= 1.0f;
    if (lit != shouldBeLit || (shouldBeLit && progressChanged))
    {
        lit = shouldBeLit;
        progress = newProgress;
        repaint();
    }
}

void PadButton::setSelected (bool shouldBeSelected)
{
    if (selected != shouldBeSelected)
    {
        selected = shouldBeSelected;
        repaint();
    }
}

int PadButton::countBeatTicks() const
{
    if (beats == nullptr)
        return 0;
    return (int) std::count_if (beats->begin(), beats->end(), [this] (int64_t b) { return b > chopStart && b < chopEnd; });
}

void PadButton::setRecordView (std::shared_ptr<const dig::PeakMap> newPeaks, int64_t startFrame, int64_t endFrame,
                               const juce::String& newChopText,
                               std::shared_ptr<const std::vector<int64_t>> newBeats,
                               std::shared_ptr<const std::vector<int64_t>> newBars)
{
    peaks = std::move (newPeaks);
    beats = std::move (newBeats);
    bars = std::move (newBars);
    chopStart = startFrame;
    chopEnd = endFrame;
    chopText = newChopText;
    repaint();
}
