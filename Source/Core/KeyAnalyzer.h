#pragma once

#include "Record.h"

#include <array>
#include <functional>
#include <string>

// Tonart-Erkennung (eigene Implementierung, läuft beim Laden im Hintergrund):
//   1. Spektrum in langen Fenstern (~370 ms, feine Frequenzauflösung), nur Spitzen (= Töne) zählen,
//      breites Rauschen von Drums fällt dadurch weitgehend heraus.
//   2. Stimmung: alte Platten laufen oft nicht genau auf 440 Hz (Bandmaschine, Plattenspieler) –
//      die mittlere Abweichung der Töne wird gemessen und herausgerechnet.
//   3. Chroma: Energie je Tonklasse (C, C#, …, B) über die ganze Platte.
//   4. Vergleich mit Tonart-Profilen (24 Tonarten, Dur + Moll) – die ähnlichste gewinnt.
namespace dig
{
    struct KeyResult
    {
        int tonic = -1;              // 0 = C … 11 = B; -1 = keine Tonart erkannt (z. B. nur Drums)
        bool minor = false;
        double confidence = 0.0;     // 0…1 (Ähnlichkeit zum besten Profil)
        double tuningCents = 0.0;    // Abweichung der Stimmung von 440 Hz, −50…+50
        std::array<float, 12> chroma {};   // gemittelte Tonklassen-Energie, Maximum = 1

        bool isValid() const noexcept { return tonic >= 0; }

        // "A#" (Dur) bzw. "A#m" (Moll); leer, wenn keine Tonart erkannt wurde.
        std::string name() const;
    };

    // Stellschrauben (Voreinstellung = am Benchmark abgestimmt). Nur für Tests/Benchmark gedacht.
    struct KeyOptions
    {
        int profile = 2;               // 0 = Temperley, 1 = Krumhansl, 2 = Albrecht-Shanahan, 3 = EDM
        bool normaliseFrames = false;  // true = jedes Fenster gleich gewichten (leise Stellen zählen mehr)
        double bassBoost = 3.0;        // Zusatzgewicht für Töne unter 260 Hz (der Bass trägt oft den Grundton)
        double minConfidence = 0.0;    // darunter: keine Tonart
    };

    const char* pitchClassName (int pitchClass) noexcept;   // 0 -> "C", 10 -> "A#"

    // shouldCancel wird zwischendurch gefragt; bei Abbruch kommt ein leeres Ergebnis zurück.
    KeyResult analyzeKey (const AudioData& audio, const std::function<bool()>& shouldCancel = {},
                          const KeyOptions& options = {});
}
