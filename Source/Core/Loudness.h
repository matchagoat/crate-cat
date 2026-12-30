#pragma once

#include "Record.h"

#include <cmath>
#include <functional>

// Lautheit angleichen. Jede Platte wird beim Laden gemessen (ITU-R BS.1770: K-Filter, 400-ms-Blöcke,
// Schwellen −70 LUFS absolut und −10 LU relativ) und bekommt einen festen Faktor, der sie auf kTargetLufs bringt.
// Die Audiodaten selbst bleiben unverändert (gespeicherte Stems passen weiter); der Faktor wirkt am Ausgang.
namespace dig::loudness
{
    constexpr double kTargetLufs = -16.0;      // Ziel: genug Luft für die DAW, laute Masters werden leiser
    constexpr double kPeakCeiling = 0.891;     // −1 dBFS: Anheben nur so weit, dass die Spitzen darunter bleiben
    constexpr double kMaxBoostDb = 12.0;
    constexpr double kMaxCutDb = 12.0;
    constexpr double kSilentLufs = -70.0;      // nichts über der absoluten Schwelle = still

    struct Result
    {
        double lufs = kSilentLufs;   // integrierte Lautheit; kSilentLufs = still / zu kurz
        float peak = 0.0f;           // höchster Betrag (Sample-Spitze)
        bool valid() const noexcept { return lufs > kSilentLufs; }
    };

    // Mono zählt wie zwei gleiche Kanäle (DIG spielt Mono auf beiden Seiten). shouldCancel: Abbruch → ungültig.
    Result measure (const AudioData& audio, const std::function<bool()>& shouldCancel = {});

    // Faktor auf kTargetLufs: Leiser machen immer, Anheben höchstens bis kPeakCeiling (nie unter 1 deswegen),
    // beides auf ±12 dB begrenzt. Still / ungültig = 1.
    float gainFor (const Result& r) noexcept;

    inline double toDb (float gain) noexcept { return gain > 0.0f ? 20.0 * std::log10 ((double) gain) : -100.0; }
}
