#pragma once

#include <cmath>

// SYNC (Schritt 3.4): Platte auf ein Ziel-Tempo bringen und Pads auf den Beat legen.
namespace dig
{
    // Tempo-Faktor, mit dem eine Platte (recordBpm) läuft, damit sie targetBpm hat: 1 = unverändert, 1,25 = 25 % schneller.
    // foldOctaves (Host-Tempo): halbes oder doppeltes Tempo der Platte zählt mit, damit nie extrem gestreckt wird
    // (z. B. Platte 70 BPM in 140-BPM-Projekt -> 1, nicht 2). Ergebnis liegt dann in [1/√2, √2].
    // Ohne gültige Tempi -> 1 (nichts strecken). Begrenzt auf 0,25…4.
    inline double syncRatio (double targetBpm, double recordBpm, bool foldOctaves) noexcept
    {
        if (! (targetBpm > 0.0) || ! (recordBpm > 0.0) || ! std::isfinite (targetBpm) || ! std::isfinite (recordBpm))
            return 1.0;

        double r = targetBpm / recordBpm;
        if (foldOctaves)
        {
            const double root2 = std::sqrt (2.0);
            while (r > root2)        r *= 0.5;
            while (r < 1.0 / root2)  r *= 2.0;
        }
        return r < 0.25 ? 0.25 : (r > 4.0 ? 4.0 : r);
    }

    // Projekt-Beats je Platten-Beat: so viele Beats des Ziel-Tempos dauert ein Beat der Platte, wenn sie mit
    // timeRatio läuft. Ohne Faltung 1; Platte 70 BPM im 140-BPM-Projekt (gefaltet, timeRatio 1) -> 2; 140 in 70 -> 0,5.
    // MIDI-Export und Name des Pad-WAVs rechnen damit vom Raster der Platte ins Projekt-Raster um. TAPE zählt bewusst
    // nicht („TAPE + SYNC“: TAPE nimmt die Platte aus dem Takt, die Noten bleiben im Projekt-Raster).
    // Ungültige Werte -> 1.
    inline double projectBeatsPerRecordBeat (double targetBpm, double recordBpm, double timeRatio) noexcept
    {
        const double recordPlays = recordBpm * timeRatio;
        if (! (targetBpm > 0.0) || ! (recordPlays > 0.0) || ! std::isfinite (targetBpm) || ! std::isfinite (recordPlays))
            return 1.0;
        const double k = targetBpm / recordPlays;
        return std::abs (k - std::round (k)) < 1.0e-6 ? std::round (k) : k;   // 0,9999999 aus Rundung -> 1
    }

    // Samples bis zum nächsten Rasterpunkt (Rasterweite gridBeats in Vierteln, z. B. 0.25 = 1/16) ab der Position ppq.
    // Liegt ppq (fast) genau auf einem Rasterpunkt -> 0. Ohne gültiges Tempo oder Raster ≤ 0 -> 0 (sofort).
    inline double samplesToNextGrid (double ppq, double gridBeats, double bpm, double sampleRate) noexcept
    {
        if (! (bpm > 0.0) || ! (sampleRate > 0.0) || ! (gridBeats > 0.0) || ! std::isfinite (ppq) || ! std::isfinite (gridBeats))
            return 0.0;

        constexpr double kOnBeat = 1.0e-4;   // in Vierteln: ≈ 2 Samples bei 120 BPM / 48 kHz
        const double into = ppq - std::floor (ppq / gridBeats) * gridBeats;
        if (into < kOnBeat || into > gridBeats - kOnBeat)
            return 0.0;
        return (gridBeats - into) * 60.0 / bpm * sampleRate;
    }

    // Samples bis zum nächsten Beat (Viertel) ab der Position ppq. Liegt ppq (fast) genau auf einem Beat -> 0.
    // Ohne gültiges Tempo -> 0 (sofort).
    inline double samplesToNextBeat (double ppq, double bpm, double sampleRate) noexcept
    {
        return samplesToNextGrid (ppq, 1.0, bpm, sampleRate);
    }

    // Tap-Quantisierung (Antippen im Fenster bei laufendem Transport): Raster wählbar, Standard 1/16 (
    // 1/4 fühlte sich in Ableton träge an – wer knapp nach dem Beat tippt, wartete fast einen ganzen Beat).
    enum class TapQuantize { quarter = 0, eighth = 1, sixteenth = 2, off = 3 };

    // Rasterweite in Vierteln; aus -> 0 (sofort spielen).
    inline double tapQuantizeBeats (TapQuantize q) noexcept
    {
        switch (q)
        {
            case TapQuantize::eighth:    return 0.5;
            case TapQuantize::sixteenth: return 0.25;
            case TapQuantize::off:       return 0.0;
            case TapQuantize::quarter:   break;
        }
        return 1.0;
    }

    // Für den Plugin-Zustand: ungültige/fehlende Werte -> 1/4.
    inline TapQuantize tapQuantizeFromInt (int v) noexcept
    {
        return v >= 0 && v <= 3 ? static_cast<TapQuantize> (v) : TapQuantize::sixteenth;
    }

    // Wartezeit für ein Antippen im Fenster: wie samplesToNextGrid, aber wer knapp NACH einem Rasterpunkt tippt
    // (bis 1/3 Raster, höchstens 60 ms), spielt sofort – gemeint war der Rasterpunkt, nicht der nächste.
    inline double tapWaitSamples (double ppq, double gridBeats, double bpm, double sampleRate) noexcept
    {
        const double wait = samplesToNextGrid (ppq, gridBeats, bpm, sampleRate);
        if (wait <= 0.0)
            return 0.0;
        const double gridSamples = gridBeats * 60.0 / bpm * sampleRate;
        const double late = gridSamples - wait;
        return late <= std::min (gridSamples / 3.0, 0.060 * sampleRate) ? 0.0 : wait;
    }
}
