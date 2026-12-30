// Hauptfenster: Gehäuse, Module, Display-Inhalt und Kopfzeile zeichnen
#include "PluginEditor.h"
#include "Theme.h"
#include "Ui/Drawing.h"
#include "Ui/EditorLayout.h"
#include "Ui/EditorTexts.h"
#include "Core/BuildInfo.h"

#include <algorithm>

using dig::theme::text;
using namespace dig::ui;

void DigAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (dig::theme::body);   // (Fenster und Inhalt haben dasselbe Seitenverhältnis – nur Rundungsreste)
}

void DigAudioProcessorEditor::paintContent (juce::Graphics& g)
{
    using namespace dig::theme;
    const auto l = computeLayout (content.getLocalBounds());

    // Gehäuse: Graphit, oben etwas heller
    g.setGradientFill (juce::ColourGradient (body.brighter (0.05f), 0.0f, 0.0f, body.darker (0.12f), 0.0f, (float) getHeight(), false));
    g.fillAll();
    g.setColour (bodyHi);
    g.fillRect (0, 0, content.getWidth(), 1);

    // --- Kopfleiste ------------------------------------------------------------------------------
    g.setColour (print);
    // Schriftzug in zwei Zeilen, so breit wie der Platz links neben der Filterleiste
    {
        auto logo = l.logo.withTrimmedTop (2);
        g.setFont (digits (23.0f));
        const auto top = logo.removeFromTop (logo.getHeight() / 2);
        g.drawText ("CRATE", top, juce::Justification::centredLeft, false);
        g.setColour (signalColour);
        g.drawText ("CAT", logo, juce::Justification::centredLeft, false);
    }
    // Build-Nummer klein rechts; Version, Build-Zeit und Host im Tooltip des Logos
    printLabel (g, getBuildText(), l.buildBox, 11.0f, print2, juce::Justification::centredRight);

    // --- 01 Anzeige ------------------------------------------------------------------------------
    drawModule (g, l.display, text ("01 Display"));
    drawScreen (g, l.screen);
    {
        auto titleRow = l.titleRow, metaRow = l.metaRow;
        if (isCoverShown())
        {
            // Cover als Pixelbild links neben Titel + Infozeile: 0 = unbeleuchtetes Pixel, 1 … 4 = Leuchtschrift
            const int cell = juce::jmax (1, (metaRow.getBottom() - titleRow.getY()) / dig::kCoverCells);
            const int x0 = titleRow.getX(), y0 = titleRow.getY();
            for (int cy = 0; cy < dig::kCoverCells; ++cy)
                for (int cx = 0; cx < dig::kCoverCells; ++cx)
                {
                    const int level = shownInfo->cover[(size_t) (cy * dig::kCoverCells + cx)];
                    g.setColour (level == 0 ? pixGrid : amber.withAlpha ((float) level / (float) (dig::kCoverLevels - 1)));
                    g.fillRect (x0 + cx * cell, y0 + cy * cell, cell, cell);
                }
            const int used = dig::kCoverCells * cell + 10;
            titleRow.removeFromLeft (used);
            metaRow.removeFromLeft (used);
        }
        if (historyText.isNotEmpty())
        {
            // Stelle im Verlauf rechts in der Infozeile
            const int w = drawPixelText (g, historyText, metaRow, 1, pixDim, juce::Justification::centredRight);
            metaRow.removeFromRight (w + 12);
        }
        if (discogsCredit.isVisible())
            metaRow.setRight (discogsCredit.getX() - 8);   // „Data provided by Discogs“ steht direkt daneben (eigener Knopf)
        if (redigButton.isVisible())
            metaRow.setRight (juce::jmin (metaRow.getRight(), redigButton.getX() - 8));   // RE-DIG ebenso (eigener Knopf)
        drawPixelText (g, titleLine, titleRow, 2, amber);
        drawPixelText (g, infoLine, metaRow, 1, infoIsError ? pixError : pixDim);
    }
    {
        auto status = l.statusRow;
        if (stemBadge.isVisible())
            status.setRight (stemBadge.getX() - 16);   // rechts: Stem-Fortschritt (eigene Komponente)
        const auto digText = getDigStatusText();
        const bool canTap = shownState == RecordStatus::State::ready;   // ohne Platte gibt es nichts zu tippen
        if (shownDig.isBusy() && overview.isDigging())
        {
            if (canTap)
                drawPixelText (g, text ("TAP A PAD"), status, 1, pixDim);   // Schritt steht schon neben der Schaufel
        }
        else if (shownDig.isBusy())
        {
            // gräbt: Schaufel-Zeile, darunter läuft die alte Platte weiter
            const int w = drawPixelText (g, text ("DIGGING ▸"), status, 1, amber);
            status.removeFromLeft (w + 8);
            drawPixelText (g, digText, status, 1, amber);
        }
        else if (digText.isNotEmpty())
        {
            const int w = drawPixelText (g, shownDig.redownload ? text ("RE-DIG ×") : text ("NEXT RECORD ×"), status, 1, pixError);
            status.removeFromLeft (w + 8);
            drawPixelText (g, digText, status, 1, pixError);
        }
        else if (statusShowsMode())
        {
            // Erklärung des Modus steht im Tooltip der Statuszeile (kein 7-px-Satz)
            drawPixelText (g, getSelectedPadText() + text (" · ") + modeTitle (shownMode, shownGate), status, 1, amber);
        }
        else if (canTap)
            drawPixelText (g, text ("TAP A PAD"), status, 1, pixDim);
    }

    // --- 02 Tempo --------------------------------------------------------------------------------
    drawModule (g, l.tempo, text ("02 Tempo"));
    drawScreen (g, l.bpmScreen, 5);
    drawPixelText (g, "BPM", l.bpmUnit, 1, pixDim, juce::Justification::bottomRight);
    {
        auto status = l.tempoStatus;
        if (tempoSynced)
        {
            g.setColour (playing ? ledGreen : pixDim);
            g.fillRect (status.removeFromLeft (5).withSizeKeepingCentre (5, 5));
            status.removeFromLeft (5);
        }
        drawPixelText (g, tempoStatus, status, 1, tempoSynced ? amber : pixDim);
    }

    // --- 03 Pads / Sequenzer ---------------------------------------------------------------------
    drawModule (g, l.padsModule, seqPage ? text ("03 Sequencer") : text ("03 Pads"));
    if (! seqPage)
    {
        // 8. Feld (U2e): Inspektor des gewählten Pads – ■ PAD 3 / Länge groß / Stelle · Rolle; ½ / 2× darunter
        drawScreen (g, l.lengthScreen, 5);
        const auto lines = getInspectorLines();
        const bool hasPad = padSelectionShown && shownSelectedPad >= 0 && shownSelectedPad < dig::kNumPads;
        auto head = l.selectedPadText;
        if (hasPad)
        {
            g.setColour (inspectorPadSounds() ? padLight (shownSelectedPad) : pixDim);
            g.fillRect (head.removeFromLeft (8).withSizeKeepingCentre (8, 8));
            head.removeFromLeft (6);
        }
        drawPixelText (g, lines[0], head, 2, hasPad ? amber : pixDim);
        auto in = l.selectedPadText.withHeight (l.lengthScreen.getBottom() - l.selectedPadText.getY());
        in.removeFromTop (l.selectedPadText.getHeight() + 10);
        drawPixelText (g, lines[1], in.removeFromTop (21), 3, hasPad ? amber : pixDim);
        in.removeFromTop (8);
        drawPixelText (g, lines[2], in.removeFromTop (7), 1, pixDim);
    }

    // --- 04 Mischpult · 05 Ton -------------------------------------------------------------------
    drawModule (g, l.mixer, text ("04 Mixer"));
    drawModule (g, l.ton, text ("05 Tone"));
    printLabel (g, text ("−24"), l.outputScale, 9.5f, print2);
    printLabel (g, "+6", l.outputScale, 9.5f, print2, juce::Justification::centredRight);
    printLabel (g, "Out " + getOutputText(), l.outputLabel, 9.5f, print, juce::Justification::centred);
    printLabel (g, text ("−12"), l.pitchScale, 9.5f, print2);
    printLabel (g, "+12", l.pitchScale, 9.5f, print2, juce::Justification::centredRight);
    printLabel (g, "Pitch " + getPitchText(), l.pitchLabel, 9.5f, print, juce::Justification::centred);
    printLabel (g, "dark", l.tiltScale, 9.5f, print2);
    printLabel (g, "bright", l.tiltScale, 9.5f, print2, juce::Justification::centredRight);
    printLabel (g, "Tilt", l.tiltLabel, 9.5f, print, juce::Justification::centred);
    printLabel (g, "Key", l.keyLabel, 9.5f, print, juce::Justification::centred);
    g.setColour (print2);
    g.setFont (label (9.5f));
    g.drawFittedText (getPitchHint().toUpperCase(), l.pitchHint, juce::Justification::centredTop, 3, 0.8f);
}

void DigAudioProcessorEditor::paintContentOver (juce::Graphics& g)
{
    if (! dragOver)
        return;

    using namespace dig::theme;
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.fillAll();
    g.setColour (signalColour);
    g.drawRoundedRectangle (content.getLocalBounds().toFloat().reduced (3.0f), 10.0f, 4.0f);

    const auto box = content.getLocalBounds().withSizeKeepingCentre (400, 96);
    g.setColour (body);
    g.fillRoundedRectangle (box.toFloat(), 10.0f);
    auto in = drawScreen (g, box.reduced (12)).reduced (16, 0);
    drawPixelShovel (g, in.getX(), in.getCentreY() - 22, 4, amber);
    drawPixelText (g, text ("LET GO TO LOAD"), in.withTrimmedLeft (64), 2, amber);
}
