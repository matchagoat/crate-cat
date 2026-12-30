#pragma once

#include <JuceHeader.h>
#include "Core/StemSeparator.h"

#include <array>

namespace dig::ui
{
    // Alle Flächen an einer Stelle berechnen (paint und resized nutzen dieselben Maße).
    // Gehäuse mit 5 nummerierten Modulen: 01 Anzeige · 02 Tempo · 03 Pads/Sequenzer · 04 Mischpult · 05 Ton.
    // Tasten-Rechtecke sind die Tastenkörper; Tasten mit LED bekommen in resized() kLed Pixel darüber.
    struct Layout
    {
        juce::Rectangle<int> top, logo, filterBar, stemBadge, padsPage, seqPage, crateButton, settingsButton, buildBox;
        juce::Rectangle<int> display, screen, titleRow, metaRow, overview, statusRow, historyBack, historyForward;
        juce::Rectangle<int> tempo, bpmScreen, bpmMinus, bpmPlus, bpmField, bpmUnit, tempoStatus;
        juce::Rectangle<int> loopButton, trigButton, gateButton, pickButton, keepButton, nextButton, loadButton;
        juce::Rectangle<int> padsModule, modeStrip, padArea, hintCell, lengthScreen, halfButton, doubleButton, selectedPadText;
        juce::Rectangle<int> mixer, stemLock, outputSlider, outputScale, outputLabel;
        std::array<juce::Rectangle<int>, dig::kNumStems> stemChannels;
        juce::Rectangle<int> ton, pitchSlider, pitchScale, pitchLabel, tapeButton, pitchHint;
        juce::Rectangle<int> tiltSlider, tiltScale, tiltLabel, syncButton, keyField, keyLabel;
    };

    Layout computeLayout (juce::Rectangle<int> bounds);
}
