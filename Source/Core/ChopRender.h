#pragma once

#include "Record.h"
#include "StemSeparator.h"

#include <array>
#include <functional>

// Export: Ein Pad offline rendern – genau so, wie es gerade klingt (Stems, Pitch/TAPE, Tempo, Tilt).
// Dafür spielt ein eigener SamplePlayer den Chop als LOOP zweimal hintereinander; behalten wird der zweite Durchlauf.
// Er enthält am Anfang die Überblendung vom Ende des ersten – so loopt die Datei in der DAW nahtlos, und der
// Time-Stretcher ist schon eingeschwungen. Länge = eine Loop-Länge in Ausgabe-Samples (= Chop-Länge / Abspieltempo).
namespace dig
{
    struct ChopRenderSettings
    {
        double sampleRate = 44100.0;   // Samplerate der DAW (die Datei passt dann ohne Umrechnung ins Projekt)
        double varispeed = 1.0;        // TAPE
        double transpose = 0.0;        // Halbtöne (ohne TAPE / Key-Lock)
        double timeRatio = 1.0;        // SYNC
        float tilt = 0.0f;             // −1 dark … +1 bright
        float gain = 1.0f;             // Lautheit der Platte (OUTPUT zählt nicht – das ist die Abhörlautstärke)
        std::array<float, kNumStems> audible { 1.0f, 1.0f, 1.0f, 1.0f };   // nach Solo-Regel

       #if defined (__clang__)
        #pragma clang diagnostic push
        #pragma clang diagnostic ignored "-Wfloat-equal"   // exakter Vergleich ist hier gewollt
       #endif
        bool operator== (const ChopRenderSettings&) const = default;   // gleicher Vorab-Export?
       #if defined (__clang__)
        #pragma clang diagnostic pop
       #endif
    };

    // Abbruch-Abfrage, einmal je Block (512 Samples); true -> sofort Schluss, Ergebnis leer
    using RenderAbort = std::function<bool()>;

    // Stereo-Ergebnis (left/right); leer (numFrames 0), wenn das Pad keinen Chop hat. Allokiert – nie im Audio-Thread.
    AudioData renderChopLoop (const Record& record, const ChopSet& chops, int pad, const StemSet* stems,
                              const ChopRenderSettings& settings, const RenderAbort& shouldAbort = {});

    // Länge der Loop in Ausgabe-Samples (0 ohne Chop)
    int64_t chopLoopSamples (const Record& record, const ChopRegion& chop, const ChopRenderSettings& settings) noexcept;
}
