#include "Plugin/Ui/StemMixer.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Drawing.h"
#include "Core/Installer.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

void StemChannel::setView (const View& v)
{
    if (v == view)
        return;
    view = v;
    repaint();
}

float StemChannel::meterFraction (float level) noexcept
{
    if (! (level > 0.0f))
        return 0.0f;
    const float db = 20.0f * std::log10 (level);
    return juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f);
}

juce::Rectangle<int> StemChannel::getSoloArea() const noexcept
{
    return getLocalBounds().removeFromTop (DigLookAndFeel::kLedSpace + 28).removeFromRight (28);
}

juce::Rectangle<int> StemChannel::getOnArea() const noexcept
{
    auto top = getLocalBounds().removeFromTop (DigLookAndFeel::kLedSpace + 28);
    top.removeFromRight (34);
    return top;
}

void StemChannel::mouseDown (const juce::MouseEvent& e)
{
    if (getSoloArea().contains (e.getPosition()))
    {
        if (onSolo != nullptr)
            onSolo();
    }
    else if (getOnArea().contains (e.getPosition()))
    {
        if (onToggle != nullptr)
            onToggle();
    }
}

void StemLockButton::setLocked (bool shouldBeLocked)
{
    if (shouldBeLocked != locked)
    {
        locked = shouldBeLocked;
        repaint();
    }
    setTooltip (locked ? dig::theme::text ("LOCK on: mute/solo stay when you load a new record")
                       : dig::theme::text ("LOCK off: every new record starts with all stems on"));
}

void StemLockButton::mouseDown (const juce::MouseEvent&)
{
    if (onClick != nullptr)
        onClick();
}

void StemLockButton::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    drawLed (g, { getWidth() / 2 - 3, 0, 6, 4 }, locked);
    const auto face = drawKeyBody (g, getLocalBounds().removeFromTop (DigLookAndFeel::kLedSpace + 28)
                                          .withTrimmedTop (DigLookAndFeel::kLedSpace).toFloat(), false);
    printLabel (g, "LOCK", face.toNearestInt(), 11.0f, keyText, juce::Justification::centred);
    printLabel (g, "keeps mutes", getLocalBounds().withTrimmedTop (DigLookAndFeel::kLedSpace + 34).removeFromTop (12), 9.5f,
                print2, juce::Justification::centred);
}

void StemChannel::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const float dim = view.ready ? 1.0f : 0.5f;   // noch nicht getrennt: Tasten wirken erst später

    // an/aus: LED leuchtet, solange der Stem hörbar ist; stumm = Name durchgestrichen
    const auto onArea = getOnArea();
    drawLed (g, { onArea.getCentreX() - 3, 0, 6, 4 }, view.audible && view.ready);
    const auto face = drawKeyBody (g, onArea.withTrimmedTop (DigLookAndFeel::kLedSpace).toFloat(), false, key, dim).toNearestInt();
    const juce::String name (dig::stemName (stem));
    g.setFont (label (11.0f));
    const int nameW = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name.toUpperCase());
    printLabel (g, name, face, 11.0f, keyText.withMultipliedAlpha (view.audible ? dim : 0.45f), juce::Justification::centred);
    if (! view.audible)
    {
        g.setColour (keyText.withMultipliedAlpha (0.7f * dim));
        g.fillRect (face.getCentreX() - nameW / 2 - 2, face.getCentreY(), nameW + 4, 2);
    }

    // Solo
    const auto soloArea = getSoloArea();
    drawLed (g, { soloArea.getCentreX() - 3, 0, 6, 4 }, view.solo);
    const auto soloFace = drawKeyBody (g, soloArea.withTrimmedTop (DigLookAndFeel::kLedSpace).toFloat(), false,
                                       view.solo ? signalColour : key, dim).toNearestInt();
    printLabel (g, "S", soloFace, 11.0f, view.solo ? signalText : keyText.withMultipliedAlpha (dim), juce::Justification::centred);

    // Pegel als LED-Kette: grün, dann Bernstein, oben Signal
    const auto meter = getLocalBounds().withTrimmedTop (DigLookAndFeel::kLedSpace + 36).removeFromTop (5);
    const float f = meterFraction (view.level) * (view.audible ? 1.0f : 0.5f);
    drawLedBar (g, meter, 12, f, [] (int i) { return i < 8 ? ledGreen : (i < 10 ? ledAmber : signalColour); });

    if (view.empty)
        // „Bei Platten ohne Gesang bleibt der Kanal leer und zeigt einen Hinweis“
        printLabel (g, text ("empty – no vocals"), getLocalBounds().withTrimmedTop (DigLookAndFeel::kLedSpace + 46).removeFromTop (12),
                    9.5f, print2);
}

//==============================================================================
void StemBadge::setStatus (const StemStatus& s)
{
    using State = StemStatus::State;
    const int newPercent = s.state == State::running ? juce::jlimit (0, 100, (int) std::floor (s.progress * 100.0)) : -1;
    juce::String newText;
    juce::String tip;
    switch (s.state)
    {
        case State::none:        break;
        case State::running:     newText = juce::String (newPercent) + " %";
                                 tip = s.padsReady ? dig::theme::text ("All 7 pads separated – the mixer works everywhere. The rest of the record is still running.")
                                                   : dig::theme::text ("Crate Cat separates the pad spots first (the selected one first), then the rest. Done: ")
                                                         + juce::String (s.padsDone) + dig::theme::text (" of 7 pads");
                                #if JUCE_MAC
                                 tip += s.accelerated ? dig::theme::text (" · running on the Apple chip (Core ML)")
                                                      : dig::theme::text (" · running on the CPU (preparing Core ML)");
                                #else
                                 tip += dig::theme::text (" · running on the CPU");
                                #endif
                                 if (const auto note = dig::install::stemSpeedNote(); note.isNotEmpty())
                                     tip += "\n" + note;
                                 break;
        case State::ready:       if (s.fromCache)
                                 {
                                     newText = "done " + dig::theme::text ("·") + " cached";
                                     tip = dig::theme::text ("This record was separated before – the stems come from the cache");
                                 }
                                 else
                                 {
                                     newText = "done " + dig::theme::text ("·") + " " + juce::String (juce::roundToInt (s.seconds)) + " s";
                                     tip = dig::theme::text ("VOX, DRUMS, BASS and MUSIC are separated (took ")
                                           + juce::String (s.seconds, 1) + " s)";
                                 }
                                 break;
        case State::unavailable: newText = dig::theme::text ("not installed");
                                 tip = s.message;
                                 break;
        case State::error:       newText = "error";
                                 tip = s.message;
                                 break;
    }
    setVisible (s.state != State::none);
    setTooltip (tip);
    if (s.state != state || newPercent != percent || newText != shownText || s.padsReady != padsReady)
    {
        state = s.state;
        padsReady = s.padsReady;
        percent = newPercent;
        shownText = newText;
        repaint();
    }
}

void StemBadge::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    using State = StemStatus::State;
    // liegt im Display (Statuszeile rechts): kein eigener Rahmen
    auto in = getLocalBounds();
    // Pixel-LED: grün = getrennt
    const auto dot = in.removeFromLeft (5).withSizeKeepingCentre (5, 5);
    g.setColour (isLedOn() ? ledGreen : pixDim);
    const float phys = physicalScale (g);
    fillPixel (g, phys, dot.getX(), dot.getY(), dot.getWidth(), dot.getHeight());
    in.removeFromLeft (6);
    drawPixelText (g, "STEMS", in.removeFromLeft (34), 1, pixDim);
    in.removeFromLeft (6);

    if (state == State::running)
    {
        // Pixel-Balken + Prozent
        const auto value = in.removeFromRight (30);
        auto bar = in.withSizeKeepingCentre (in.getWidth() - 6, 5);
        const int cells = bar.getWidth() / 4;
        const int lit = juce::roundToInt ((float) cells * (float) percent / 100.0f);
        for (int i = 0; i < cells; ++i)
        {
            g.setColour (i < lit ? amber : pixGrid);
            fillPixel (g, phys, bar.getX() + i * 4, bar.getY(), 3, bar.getHeight());
        }
        drawPixelText (g, shownText, value, 1, amber, juce::Justification::centredRight);
        return;
    }
    drawPixelText (g, shownText, in, 1, state == State::error ? pixError : (state == State::ready ? amber : pixDim));
}
