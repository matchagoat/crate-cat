#pragma once

#include "Record.h"

#include <cstdint>
#include <string>
#include <vector>

// MIDI-Griff, Stufe 2: Bass-Linie und Akkorde eines Chops als Noten – eigene Signalverarbeitung, kein Modell.
//
// Beide arbeiten im Raster der Platte (Beats aus der Analyse, dazwischen linear), deshalb landen die Noten in jedem
// Projekt-Tempo richtig.
//   Bass:    je 1/16 die Tonhöhe (YIN auf dem tiefpass-gefilterten, heruntergerechneten Signal, Stimmung der Platte
//            herausgerechnet); gleiche Töne hintereinander werden eine Note, außer es gibt einen neuen Anschlag.
//   Akkorde: je Viertel ein Chroma (Energie je Tonklasse, 65–2100 Hz), verglichen mit 24 Dreiklängen (Dur/Moll) +
//            „kein Akkord“; die Folge wird geglättet (Viterbi: jeder Wechsel kostet), gleiche Viertel werden ein Akkord.
namespace dig
{
    struct PitchedNote
    {
        double beat = 0.0;     // ab Chop-Anfang, in Vierteln
        double length = 0.25;  // in Vierteln
        int note = 36;         // MIDI-Notennummer
        int velocity = 100;    // 1…127
    };

    struct ChordSegment
    {
        double beat = 0.0;     // ab Chop-Anfang, in Vierteln
        double length = 1.0;
        int root = 0;          // 0 = C … 11 = B
        bool minor = false;
    };

    // Beat (Viertel ab chopStart) -> Frame der Datei; Umkehrung von frameToBeat (DrumTranscriber.h).
    double beatToFrame (const std::vector<int64_t>& beats, double bpm, double sampleRate, int64_t chopStart, double beat);

    // Bass-Linie im Loop [0, loopBeats) des Chops ab chopStart. tuningCents: Stimmung der Platte (aus der Tonart-Analyse).
    std::vector<PitchedNote> transcribeBass (const AudioData& audio, int64_t chopStart, double loopBeats,
                                             const std::vector<int64_t>& beats, double bpm, double tuningCents);

    // Akkorde je Viertel im Loop [0, loopBeats); Lücken = kein Akkord erkannt.
    std::vector<ChordSegment> detectChords (const AudioData& audio, int64_t chopStart, double loopBeats,
                                            const std::vector<int64_t>& beats, double bpm, double tuningCents);

    // Akkorde -> Dreiklang-Noten (Grundton C3…B3, Terz, Quinte), Länge = Akkord-Länge.
    std::vector<PitchedNote> chordNotes (const std::vector<ChordSegment>& chords);

    std::string chordName (int root, bool minor);   // "C", "A#m"
}
