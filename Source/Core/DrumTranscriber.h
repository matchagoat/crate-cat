#pragma once

#include "Record.h"

#include <cstdint>
#include <vector>

// MIDI-Griff, Stufe 1: Schläge im Chop erkennen und als Kick / Snare / Hi-Hat-Noten ausgeben.
//
//   1. Spektraler Fluss in drei Bändern (Kick 30–150 Hz, Snare 150–4000 Hz, Hi-Hat ab 6 kHz), im Log-Bereich
//      (also relativ: ein leiser Schlag in Stille zählt wie ein lauter) – das Signal wird vorher auf Spitze 1 gebracht.
//   2. Spitzen je Band (lokales Maximum, über einer Schwelle relativ zum stärksten Schlag des Bands).
//   3. Übersprechen aussortieren: Snare-Rauschen reicht bis in die Höhen (keine Hi-Hat, wenn die Höhen nicht klar
//      stärker springen als die Mitten), ein Kick-Klick in die Mitten (keine Snare, wenn die Tiefen klar dominieren).
//   4. Feinschliff: jeder Schlag wird auf den Anschlag im Audio gezogen (steilster Anstieg der 1-ms-Hüllkurve).
// Gleichzeitige Hi-Hat + Snare sind nicht zu trennen – dann gibt es nur die Snare.
namespace dig
{
    enum class DrumKind { kick = 0, snare = 1, hat = 2 };

    struct DrumHit
    {
        int64_t frame = 0;       // Anschlag in Frames der Datei
        DrumKind kind = DrumKind::kick;
        float strength = 0.0f;   // 0…1, relativ zum stärksten Schlag derselben Art im Bereich
    };

    // Erkennt Schläge im Bereich [from, to) der Datei (Mono-Mix der Kanäle). Zeitlich sortiert.
    std::vector<DrumHit> detectDrumHits (const AudioData& audio, int64_t from, int64_t to);

    // General-MIDI-Schlagzeug
    constexpr int kKickNote = 36, kSnareNote = 38, kHatNote = 42;

    struct DrumNote
    {
        double beat = 0.0;     // ab Chop-Anfang, in Vierteln
        double length = 0.25;  // in Vierteln
        int note = kKickNote;
        int velocity = 100;    // 1…127
    };

    // Frame der Datei -> Beat (Viertel) ab chopStart. beats: erkannte Beat-Positionen der Platte (Frames, aufsteigend);
    // dazwischen linear (folgt schwankendem Tempo). Ohne Beats: über bpm (≤ 0 -> 120).
    double frameToBeat (const std::vector<int64_t>& beats, double bpm, double sampleRate, int64_t chopStart, int64_t frame);

    // Schläge -> Noten im Loop [0, loopBeats): Länge 1/16 (kürzer, wenn derselbe Ton früher wiederkommt), Anschlagstärke
    // aus strength (40…127). Schläge knapp vor dem Anfang landen auf 0, Noten ab loopBeats fallen weg.
    std::vector<DrumNote> drumNotes (const std::vector<DrumHit>& hits, const std::vector<int64_t>& beats, double bpm,
                                     double sampleRate, int64_t chopStart, double loopBeats);
}
