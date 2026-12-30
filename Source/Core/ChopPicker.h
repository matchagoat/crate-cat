#pragma once

#include "Record.h"
#include "TempoAnalyzer.h"

#include <cstdint>
#include <functional>
#include <vector>

// Wählt und verändert die 7 Chops (Pads 1–5 Loops, Pad 6 Drum-Break, Pad 7 Wild Card).
//
// Mit Tempo liegen alle Chops auf Taktgrenzen (1, 2, 4 … Takte). Ohne Tempo arbeiten dieselben
// Funktionen mit Sekunden statt Takten (bars = 0).
//
// Erste Auswahl beim Laden (pickBarChops):
//   Pad 1  : 4 Takte ab dem ersten hörbaren Takt („Loop ab Plattenanfang“)
//   Pad 6  : 1 Takt Drum-Break – der Takt mit dem größten Schlagzeug-Anteil (viel Drums, wenig anderes)
//   Pad 7  : Wild Card – 1, 2 oder 4 Takte an einer zufälligen Stelle der ganzen Platte
//   Pad 2–5: je 1, 2 oder 4 Takte, über den Rest der Platte verteilt (von vorn nach hinten)
// Stille Takte (Intro, Pausen) werden gemieden, Überlappungen möglichst auch. Gleicher seed = gleiche Chops.
// PICK und der Würfel an Pad 6 wählen unter den Takten mit dem meisten Schlagzeug.
namespace dig
{
    // Das Taktraster einer Platte – alles, was zum (Neu-)Würfeln nötig ist, ohne die Audiodaten.
    struct BarGrid
    {
        std::vector<int64_t> starts;   // Taktanfänge in Frames (numBars + 1 Einträge)
        std::vector<bool> usable;      // je Takt: hörbar (nicht still)
        std::vector<float> drumShare;  // je Takt: Anteil Schlagzeug 0…1 (leer = nicht gemessen)
        std::vector<float> drumEnergy; // je Takt: Schlag-Energie (leise Takte taugen nicht als Break)
        int64_t numFrames = 0;
        double sampleRate = 44100.0;

        bool hasBars() const noexcept { return starts.size() >= 3; }
        int numBars() const noexcept { return hasBars() ? (int) starts.size() - 1 : 0; }
    };

    constexpr int kDrumPad = 5;   // Pad 6
    constexpr int kWildPad = 6;   // Pad 7

    // shouldCancel: bei Abbruch fehlt nur die Schlagzeug-Messung (drumShare leer).
    BarGrid makeBarGrid (const AudioData& audio, const TempoResult& tempo, const std::function<bool()>& shouldCancel = {});

    // Startakte für einen Drum-Break von len Takten, bester zuerst (nur hörbare Takte mit genug Schlag-Energie).
    // Leer, wenn das Raster keine Schlagzeug-Messung hat.
    std::vector<int> drumBreakCandidates (const BarGrid& grid, int len);

    // Erste Auswahl (firstPadAtStart = Pad 1 ab Plattenanfang; PICK würfelt auch Pad 1 frei).
    ChopSet pickBarChops (const BarGrid& grid, uint32_t seed, bool firstPadAtStart = true);
    ChopSet pickBarChops (const AudioData& audio, const TempoResult& tempo, uint32_t seed);

    // „Another chop“: neue Stelle für ein Pad, gleiche Länge, möglichst nicht über anderen Pads
    // und nicht gleich `avoid` (z. B. dem ersten Chop dieses Pads).
    ChopRegion pickAnotherChop (const BarGrid& grid, const ChopSet& current, int pad, const ChopRegion& avoid, uint32_t seed);

    // ½ / 2x: Länge halbieren bzw. verdoppeln (Start bleibt; passt 2x nicht bis zum Ende, rückt der Start nach vorn).
    // Grenzen: 1…8 Takte bzw. 0,25 s … ganze Datei. false = geht nicht (Chop bleibt unverändert).
    bool halveChop (const BarGrid& grid, ChopRegion& chop);
    bool doubleChop (const BarGrid& grid, ChopRegion& chop);

    constexpr int kMaxChopBars = 8;

    // Chop von Hand verschieben. Der Start rastet auf den nächsten Beat (ohne Beats: frei), die Länge bleibt.
    // Landet der Start auf einem Taktanfang, gilt die Taktlänge an der neuen Stelle (Tempo kann schwanken).
    // Hinten wird nicht abgeschnitten: der Start bleibt so weit vorn, dass der Chop ganz in die Datei passt.
    ChopRegion moveChop (const BarGrid& grid, const std::vector<int64_t>& beats, const ChopRegion& chop, int64_t wantedStart);

    // Aus dem Inhalt abgeleiteter Startwert für den Zufall (stabil über Neustarts und Rechner hinweg).
    uint32_t contentSeed (const AudioData& audio);
}
