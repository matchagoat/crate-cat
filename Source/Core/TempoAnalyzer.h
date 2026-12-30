#pragma once

#include "Record.h"

#include <cstdint>
#include <functional>
#include <vector>

// Tempo- und Beat-Erkennung (eigene Implementierung, läuft beim Laden im Hintergrund):
//   1. Onset-Hüllkurve: spektraler Fluss (wie stark der Klang von Block zu Block "neu einsetzt"),
//      zusätzlich nur im Bassbereich (für die Taktanfänge).
//   2. Tempo: Autokorrelation der Hüllkurve, gewichtet zu musikalisch üblichen Tempi (60–180 BPM).
//   3. Beats: dynamische Programmierung (Ellis 2007) – folgt auch leicht schwankendem Tempo echter Drummer.
//   4. Feinschliff: jeder Beat wird auf den nächsten Transienten (Anschlag) im Audio gezogen.
//   5. Taktanfang ("die 1"): der Beat-Phase mit dem meisten Bass-Einsatz, 4/4 angenommen.
namespace dig
{
    struct OnsetEnvelope
    {
        double rate = 0.0;          // Hüllkurven-Werte pro Sekunde
        int hop = 0;                // Audio-Frames pro Hüllkurven-Wert
        int frameOffset = 0;        // Audio-Frame von Wert 0 (Fenstermitte)
        std::vector<float> full;    // ganzes Spektrum, 0…1
        std::vector<float> low;     // nur Bass (< 160 Hz), 0…1
        std::vector<float> chroma;  // 12 Tonklassen je Wert (C, C#, …, H), für Akkordwechsel

        int64_t toAudioFrame (double index) const noexcept { return frameOffset + (int64_t) (index * hop + 0.5); }
    };

    struct TempoResult
    {
        double bpm = 0.0;                 // 0 = kein Tempo erkannt
        double confidence = 0.0;          // 0…1 (Stärke der Periodizität)
        std::vector<int64_t> beats;       // Beat-Positionen in Frames der Datei
        int downbeatIndex = 0;            // Index in beats des ersten Taktanfangs

        bool isValid() const noexcept { return bpm > 0.0 && beats.size() >= 8; }

        // Taktanfänge (jeder 4. Beat ab downbeatIndex), in Frames.
        std::vector<int64_t> barStarts() const;
    };

    OnsetEnvelope computeOnsetEnvelope (const AudioData& audio);

    // shouldCancel wird zwischendurch gefragt; bei Abbruch kommt ein leeres Ergebnis zurück.
    TempoResult analyzeTempo (const AudioData& audio, const std::function<bool()>& shouldCancel = {});
}
