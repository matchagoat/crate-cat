#pragma once

#include <JuceHeader.h>
#include "Core/SamplePlayer.h"

// Texte des Hauptfensters (Zahlenformate, Tooltip von NEXT RECORD, Spielmodus im Display)
namespace dig::ui
{
    // 97 BPM ganzzahlig, sonst eine Nachkommastelle (z. B. 92,4)
    juce::String formatBpm (double bpm);
    // m:ss
    juce::String formatTime (double seconds);
    // 44100 -> "44,1 kHz", 48000 -> "48 kHz"
    juce::String formatSampleRate (double sr);
    // umgerechnete Platte als „96 → 48 kHz“, sonst wie formatSampleRate (recordRate)
    juce::String formatSampleRate (double fileRate, double recordRate);
    // Dateiname ohne Endung – nur eine echte Endung (≤ 5 Zeichen, alphanumerisch); „Mr. Scruff“ bleibt
    juce::String titleWithoutExtension (const juce::String& fileName);
    juce::String nextTooltip (bool ready);
    juce::String modeTitle (dig::PlayMode mode, bool gate);
    juce::String modeExplanation (dig::PlayMode mode, bool gate);
}
