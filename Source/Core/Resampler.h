#pragma once

#include <cstdint>
#include <vector>

// Hochwertige Abtastraten-Wandlung: Platten über 48 kHz werden beim Laden einmal auf 48 kHz umgerechnet.
// Kaiser-gefensterter Sinc als Polyphasen-Tabelle für das exakte Verhältnis der (ganzzahligen) Raten – z. B. 96 → 48 kHz
// 1:2, 88,2 → 48 kHz 80:147. Durchlass bis 20 kHz (bzw. 41,7 % der kleineren Rate), Sperrbereich ab deren Nyquist-Grenze
// mit ≈ 90 dB Dämpfung: nichts oberhalb faltet hörbar zurück. Allokiert nur im Konstruktor; nie im Audio-Thread anlegen.
namespace dig
{
    class RateConverter
    {
    public:
        // Raten in Hz (werden auf ganze Hz gerundet). Ungültige oder gleiche Raten -> isIdentity().
        RateConverter (double fromRate, double toRate);

        bool isIdentity() const noexcept { return identity; }
        double fromRate() const noexcept { return from; }
        double toRate() const noexcept { return to; }
        int numTaps() const noexcept { return 2 * half; }
        size_t tableSize() const noexcept { return table.size(); }

        // Länge des Ergebnisses: round (n · to / from) – dieselbe Formel wie FrameMap::toRecord (Record.h)
        int64_t outputLength (int64_t inputLength) const noexcept;
        // Welche Eingangs-Samples braucht Ausgabe-Sample i? (vor dem Begrenzen auf die Datei)
        int64_t firstInput (int64_t outIndex) const noexcept;
        int64_t lastInput (int64_t outIndex) const noexcept;
        // Bis zu welchem Ausgabe-Index (exklusiv) reichen die Eingangs-Samples [0, availableInputEnd)?
        int64_t outputsCoveredBy (int64_t availableInputEnd) const noexcept;

        // Ausgabe-Samples [outFrom, outTo) nach out[0 …] rechnen. window enthält die Eingangs-Samples
        // [windowStart, windowStart + windowLength) eines Signals der Länge inputLength (außerhalb davon = Stille) und muss
        // alle benötigten Samples innerhalb [0, inputLength) enthalten.
        void process (const float* window, int64_t windowStart, int64_t windowLength, int64_t inputLength,
                      float* out, int64_t outFrom, int64_t outTo) const noexcept;

        // Ganzes Signal umrechnen (allokiert)
        std::vector<float> process (const std::vector<float>& input) const;

    private:
        double from = 0.0, to = 0.0;
        bool identity = true;
        int64_t up = 1, down = 1;   // Ausgabe-Index i liegt bei Eingangs-Zeit i · down / up
        int half = 0;               // Stützstellen je Seite
        // höchstens so viele Phasen in der Tabelle, darüber linear zwischen Phasen interpoliert
        static constexpr int64_t kMaxPhases = 1024;
        int64_t phases = 1;         // Phasen in der Tabelle
        bool exactPhases = true;    // phases == up (jede Phase exakt), sonst kMaxPhases + 1 Zeilen
        std::vector<float> table;   // Phasen × 2·half Gewichte
    };

    // Höchste Samplerate, mit der Crate Cat Platten im Speicher hält
    constexpr double kMaxRecordSampleRate = 48000.0;
}
