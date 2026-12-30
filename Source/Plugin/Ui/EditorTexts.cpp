#include "Plugin/Ui/EditorTexts.h"
#include "Plugin/Theme.h"

using dig::theme::text;

namespace dig::ui
{
    // 97 BPM ganzzahlig, sonst eine Nachkommastelle (z. B. 92,4)
    juce::String formatBpm (double bpm)
    {
        const double rounded = std::round (bpm * 10.0) / 10.0;
        if (std::abs (rounded - std::round (rounded)) < 0.05)
            return juce::String ((int) std::round (rounded));
        return juce::String (rounded, 1).replaceCharacter ('.', ',');
    }

    // m:ss
    juce::String titleWithoutExtension (const juce::String& fileName)
    {
        const auto ext = fileName.fromLastOccurrenceOf (".", false, false);
        const bool real = fileName.containsChar ('.') && ext.isNotEmpty() && ext.length() <= 5
                          && ext.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
        const auto stem = fileName.upToLastOccurrenceOf (".", false, false);
        return real && stem.isNotEmpty() ? stem : fileName;
    }

    juce::String formatTime (double seconds)
    {
        const int total = juce::jmax (0, (int) std::floor (seconds + 0.5));
        return juce::String (total / 60) + ":" + juce::String (total % 60).paddedLeft ('0', 2);
    }

    // 44100 -> "44,1 kHz", 48000 -> "48 kHz"
    juce::String formatSampleRate (double sr)
    {
        auto s = juce::String (sr / 1000.0, 1);
        if (s.endsWith (".0"))
            s = s.dropLastCharacters (2);
        return s.replaceCharacter ('.', ',') + " kHz";
    }

    juce::String formatSampleRate (double fileRate, double recordRate)
    {
        if (! (fileRate > 0.0) || std::abs (fileRate - recordRate) < 0.5)
            return formatSampleRate (recordRate);
        return formatSampleRate (fileRate).dropLastCharacters (4) + dig::theme::text (" → ") + formatSampleRate (recordRate);
    }

    juce::String nextTooltip (bool ready)
    {
        using dig::theme::text;
        return ready ? text ("Next record is ready (LED) – comes instantly · key N")
                     : text ("Digs a record from Discogs + YouTube that fits the filters (bar at the top) – the old one keeps playing "
                             "until it's there. Then Crate Cat quietly fetches the next one ahead (LED lights up) · key N");
    }

    juce::String modeTitle (dig::PlayMode mode, bool gate)
    {
        return juce::String (mode == dig::PlayMode::loop ? "LOOP" : "TRIG") + text (" · GATE ") + (gate ? "on" : "off");
    }

    juce::String modeExplanation (dig::PlayMode mode, bool gate)
    {
        if (mode == dig::PlayMode::loop)
            return gate ? text ("Loops while you hold the pad. Let go to stop.")
                        : text ("Tap starts the loop and it keeps going. Tap again to stop.");
        return gate ? text ("Plays once. Let go to cut it off.")
                    : text ("Plays all the way through on every hit.");
    }
}
