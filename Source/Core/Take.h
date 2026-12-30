#pragma once

#include "ChopRender.h"
#include "Record.h"
#include "SamplePlayer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// SEQ: das Pad-Spiel als Take. Zeiten in Vierteln (Beats) – so passt der Take in jedes Tempo.
namespace dig
{
    // Gültige Taktart? (Zähler 1…32, Nenner 1, 2, 4, 8, 16 oder 32)
    constexpr bool validTimeSignature (int num, int den) noexcept
    {
        return num >= 1 && num <= 32 && (den == 1 || den == 2 || den == 4 || den == 8 || den == 16 || den == 32);
    }

    constexpr int kMaxTakeBars = 32;
    constexpr double kMaxTakeBeats = 128.0;   // Obergrenze in Vierteln, egal welche Taktart

    struct TakeHit
    {
        int pad = 0;
        double beat = 0.0;     // Anschlag ab Take-Anfang
        double length = 0.25;  // gehalten (Viertel)
    };

    struct Take
    {
        double lengthBeats = 0.0;   // ganze Takte der Taktart; 0 = kein Take
        std::vector<TakeHit> hits;  // nach beat sortiert
        int sigNum = 4, sigDen = 4; // Taktart (E3: vom Host bei der Aufnahme, sonst 4/4)

        bool isEmpty() const noexcept { return hits.empty() || lengthBeats <= 0.0; }
        // abgesichert, falls ein späterer Weg (Bearbeiten, Import) eine ungültige Taktart setzt -> 4/4
        double beatsPerBar() const noexcept { return validTimeSignature (sigNum, sigDen) ? sigNum * 4.0 / sigDen : 4.0; }
        int bars() const noexcept { return (int) (lengthBeats / beatsPerBar() + 0.5); }
        // höchstens 32 Takte und höchstens 128 Viertel (16/4 -> 8 Takte, 32/1 -> 1 Takt)
        int maxBars() const noexcept
        {
            return std::clamp ((int) std::floor (kMaxTakeBeats / beatsPerBar() + 1.0e-9), 1, kMaxTakeBars);
        }
    };

    // Ein Ereignis der Aufnahme (vom Audio-Thread): Pad an/aus zur Beat-Zeit. hostClock: Zeit = Projekt-Position der DAW
    // (Take beginnt am Takt des frühesten Anschlags), sonst eigene Uhr seit REC (Take beginnt mit dem ersten Anschlag).
    struct TakeEvent
    {
        int pad = 0;
        bool on = true;
        double beat = 0.0;
        bool hostClock = false;
        // E3: Taktart und letzter Taktanfang (ppq) laut Host; ohne Angabe 4/4 ab ppq 0 (wie vor E3)
        int sigNum = 4, sigDen = 4;
        double barStart = 0.0;
    };

    // Aufnahme -> Take. nowBeat: Zeit beim Stoppen (für noch gehaltene Pads). Länge: ganze Takte (1…32, höchstens 128 Viertel) der Taktart des
    // ersten Anschlags, die alle Anschläge enthalten; DAW-Uhr: Anfang = Taktanfang laut Host (barStart + n Takte). Ereignisse einer anderen Uhr als die des ersten Anschlags fallen weg.
    Take buildTake (const std::vector<TakeEvent>& events, double nowBeat);

    // Auf ein Raster ziehen (Voreinstellung 1/16): Anschlag auf den nächsten Rasterpunkt, Länge mindestens ein Schritt.
    void quantizeTake (Take& take, double gridBeats = 0.25);

    // Raster-Klick: liegt im Schritt [step, step + grid) schon ein Anschlag dieses Pads -> löschen, sonst einen mit Länge
    // grid setzen. Ein leerer Take bekommt dabei 1 Takt. Ergebnis: true = gesetzt, false = gelöscht.
    bool toggleTakeStep (Take& take, int pad, int step, double gridBeats = 0.25);

    // Take offline spielen (wie die Pads klingen: Modus, Gate, Stems, Pitch, Tempo, Tilt), genau lengthBeats lang.
    // bpm: Tempo, in dem der Take klingen soll (Ziel-Tempo). Leer bei leerem Take/ungültiger Platte.
    AudioData renderTake (const Record& record, const ChopSet& chops, const StemSet* stems,
                          const ChopRenderSettings& settings, PlayMode mode, bool gate, const Take& take, double bpm,
                          const RenderAbort& shouldAbort = {});
}
