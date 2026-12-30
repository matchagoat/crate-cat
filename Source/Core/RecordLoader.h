#pragma once

#include <JuceHeader.h>
#include "Record.h"

#include <functional>
#include <memory>

// Dekodiert eine Audio-Datei vollständig in den Speicher und legt die Chops an.
// Läuft im Hintergrund-Thread (dauert bei langen MP3s etwas) – nie im Audio-Thread aufrufen.
namespace dig
{
    struct LoadLimits
    {
        double minSeconds = 0.1;
        double maxSeconds = 20.0 * 60.0;   // 20 min ≈ 420 MB als Float-Stereo bei 44,1 kHz
    };

    // Gibt nullptr zurück und füllt errorMessage (Deutsch, für die Oberfläche), wenn etwas nicht klappt.
    // shouldCancel wird zwischen den Lese-Blöcken gefragt (z. B. Plugin wird geschlossen / neue Datei gewählt).
    std::unique_ptr<Record> loadRecord (const juce::File& file,
                                        juce::AudioFormatManager& formats,
                                        juce::String& errorMessage,
                                        const LoadLimits& limits = {},
                                        const std::function<bool()>& shouldCancel = {});

    // Kann Crate Cat die Datei öffnen, und hat sie Audio? (Prüfung des Platten-Holers; eine halb geschriebene FLAC
    // meldet oft 0 Samples)
    bool canOpenAudio (const juce::File& file, juce::AudioFormatManager& formats);
}
