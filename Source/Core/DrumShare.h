#pragma once

#include "Record.h"

#include <cstdint>
#include <functional>
#include <vector>

// Wie viel vom Klang ist Schlagzeug? (für Pad 6 „Drum-Break“)
//
// Trennung nach Fitzgerald (2010): Im Spektrogramm sind gehaltene Töne waagerechte Linien (gleiche Frequenz über
// die Zeit), Schläge senkrechte Linien (alle Frequenzen auf einmal). Ein Median über die Zeit behält die Töne,
// ein Median über die Frequenzen die Schläge. Daraus ergibt sich je Abschnitt der Anteil „Schlag-Energie“.
namespace dig
{
    struct DrumShare
    {
        std::vector<float> share;    // je Abschnitt: Schlag-Energie / Gesamt-Energie, 0…1
        std::vector<float> energy;   // je Abschnitt: mittlere Schlag-Energie (zum Aussortieren leiser Stellen)
    };

    // boundaries: Abschnittsgrenzen in Frames (z. B. Taktanfänge), aufsteigend; Ergebnis hat boundaries.size() - 1 Werte.
    // Bei Abbruch (shouldCancel) oder ungültigen Daten: leere Vektoren.
    DrumShare measureDrumShare (const AudioData& audio, const std::vector<int64_t>& boundaries,
                                const std::function<bool()>& shouldCancel = {});
}
