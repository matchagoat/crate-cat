#include "Take.h"

#include "TiltEq.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace dig
{
    namespace
    {
        void sortHits (Take& take)
        {
            std::stable_sort (take.hits.begin(), take.hits.end(), [] (const TakeHit& a, const TakeHit& b)
            {
                return a.beat < b.beat || (! (b.beat < a.beat) && a.pad < b.pad);
            });
        }
    }

    Take buildTake (const std::vector<TakeEvent>& events, double nowBeat)
    {
        Take take;
        const auto first = std::find_if (events.begin(), events.end(), [] (const TakeEvent& e) { return e.on; });
        if (first == events.end())
            return take;
        const bool hostClock = first->hostClock;
        // DAW-Uhr: am Takt des frühesten Anschlags beginnen (passt aufs Projekt-Raster; bei DAW-Loop liegen spätere
        // Durchläufe sonst vor dem Anfang – so überlagern sie sich wie Overdub). Eigene Uhr: erster Anschlag.
        // Liegen die Anschläge weiter auseinander, als ein Take lang sein darf (Abspielkopf weit
        // zurückgesetzt statt DAW-Loop), gilt wieder der Takt des ersten Anschlags – sonst fiele der zuerst gespielte
        // Teil hinten weg; so bleibt er, und nur die Anschläge vor ihm rutschen auf den Anfang (wie vor C4).
        double minBeat = first->beat, maxBeat = first->beat;
        if (hostClock)
            for (auto it = first; it != events.end(); ++it)
                if (it->on && it->hostClock && it->pad >= 0 && it->pad < kNumPads)
                {
                    minBeat = std::min (minBeat, it->beat);
                    maxBeat = std::max (maxBeat, it->beat);
                }
        // E3: Taktart + Taktraster vom ersten Anschlag (ohne Host-Angabe 4/4 ab ppq 0 – genau wie vorher)
        if (validTimeSignature (first->sigNum, first->sigDen))
        {
            take.sigNum = first->sigNum;
            take.sigDen = first->sigDen;
        }
        const double barLen = take.beatsPerBar();
        const double barStart = first->barStart;
        // Toleranz in Vierteln (wie kOnBeat) – ein Downbeat zwischen zwei Samples kommt vom Host bis zu
        // ~2,4e-5 Viertel zu früh (z. B. 128 BPM @ 44,1 kHz) und gehört trotzdem zum neuen Takt.
        constexpr double kBarTolerance = 1.0e-4;
        const auto barOf = [&] (double beat)
        { return barStart + std::floor ((beat - barStart + kBarTolerance) / barLen) * barLen; };
        if (maxBeat - barOf (minBeat) >= barLen * take.maxBars())
            minBeat = first->beat;
        const double origin = hostClock ? barOf (minBeat) : first->beat;

        std::array<int, kNumPads> open;   // Index des offenen Anschlags je Pad
        open.fill (-1);
        double lastEnd = 0.0;
        const auto close = [&] (int pad, double beat)
        {
            auto& h = take.hits[(size_t) open[(size_t) pad]];
            const double held = beat - origin - h.beat;
            // Ende vor dem Anschlag: DAW-Loop sprang dazwischen zurück -> Länge unbekannt, ein Raster (1/16)
            h.length = held < 0.0 ? 0.25 : std::max (1.0e-3, held);
            lastEnd = std::max (lastEnd, h.beat + h.length);
            open[(size_t) pad] = -1;
        };
        for (auto it = first; it != events.end(); ++it)
        {
            const auto& e = *it;
            if (e.hostClock != hostClock || e.pad < 0 || e.pad >= kNumPads)
                continue;
            if (e.on)
            {
                if (open[(size_t) e.pad] >= 0)
                    close (e.pad, e.beat);   // erneut angeschlagen ohne Loslassen
                take.hits.push_back ({ e.pad, std::max (0.0, e.beat - origin), 0.25 });
                lastEnd = std::max (lastEnd, take.hits.back().beat);
                open[(size_t) e.pad] = (int) take.hits.size() - 1;
            }
            else if (open[(size_t) e.pad] >= 0)
            {
                close (e.pad, e.beat);
            }
        }
        for (int pad = 0; pad < kNumPads; ++pad)
            if (open[(size_t) pad] >= 0)
                close (pad, nowBeat);   // Stopp vor dem Anschlag (DAW-Loop) -> ein Raster, wie oben

        // ganze Takte, die alle Anschläge enthalten (ein Ausklang darf über das Ende hinaus – er wird abgeschnitten)
        double lastStart = 0.0;
        for (const auto& h : take.hits)
            lastStart = std::max (lastStart, h.beat);
        const int bars = std::clamp ((int) std::floor ((lastStart + kBarTolerance) / barLen) + 1, 1, take.maxBars());
        take.lengthBeats = barLen * bars;
        take.hits.erase (std::remove_if (take.hits.begin(), take.hits.end(),
                                         [&] (const TakeHit& h) { return h.beat >= take.lengthBeats; }), take.hits.end());
        for (auto& h : take.hits)
            h.length = std::min (h.length, take.lengthBeats - h.beat);
        sortHits (take);
        return take;
    }

    void quantizeTake (Take& take, double grid)
    {
        if (grid <= 0.0)
            return;
        for (auto& h : take.hits)
        {
            const double end = h.beat + h.length;
            h.beat = std::round (h.beat / grid) * grid;
            h.length = std::max (grid, std::round (end / grid) * grid - h.beat);
        }
        // auf das Ende gerutschte Anschläge fallen weg, gleiche (Pad + Zeit) zählen einmal
        take.hits.erase (std::remove_if (take.hits.begin(), take.hits.end(),
                                         [&] (const TakeHit& h) { return h.beat >= take.lengthBeats - 1.0e-9; }), take.hits.end());
        sortHits (take);
        take.hits.erase (std::unique (take.hits.begin(), take.hits.end(), [] (const TakeHit& a, const TakeHit& b)
                         {
                             return a.pad == b.pad && std::abs (a.beat - b.beat) < 1.0e-9;
                         }), take.hits.end());
        for (auto& h : take.hits)
            h.length = std::min (h.length, take.lengthBeats - h.beat);
    }

    bool toggleTakeStep (Take& take, int pad, int step, double grid)
    {
        if (pad < 0 || pad >= kNumPads || step < 0 || grid <= 0.0)
            return false;
        if (take.lengthBeats <= 0.0)
            take.lengthBeats = take.beatsPerBar();
        const double from = step * grid, to = from + grid;
        const auto it = std::find_if (take.hits.begin(), take.hits.end(), [&] (const TakeHit& h)
        {
            return h.pad == pad && h.beat >= from - 1.0e-9 && h.beat < to - 1.0e-9;
        });
        if (it != take.hits.end())
        {
            take.hits.erase (it);
            return false;
        }
        if (from >= take.lengthBeats - 1.0e-9)
            return false;
        take.hits.push_back ({ pad, from, std::min (grid, take.lengthBeats - from) });
        sortHits (take);
        return true;
    }

    AudioData renderTake (const Record& record, const ChopSet& chops, const StemSet* stems,
                          const ChopRenderSettings& s, PlayMode mode, bool gate, const Take& take, double bpm,
                          const RenderAbort& shouldAbort)
    {
        AudioData out;
        out.sampleRate = s.sampleRate;
        if (take.isEmpty() || s.sampleRate <= 0.0 || record.audio.numFrames <= 0)
            return out;
        const double samplesPerBeat = 60.0 / (bpm > 0.0 ? bpm : 120.0) * s.sampleRate;
        const auto total = (int64_t) std::llround (take.lengthBeats * samplesPerBeat);

        // Ereignisse in Ausgabe-Samples (bei gleicher Zeit zuerst „aus“, dann „an“)
        struct Ev { int64_t at; bool on; int pad; };
        std::vector<Ev> evs;
        for (const auto& h : take.hits)
        {
            evs.push_back ({ (int64_t) std::llround (h.beat * samplesPerBeat), true, h.pad });
            evs.push_back ({ (int64_t) std::llround ((h.beat + h.length) * samplesPerBeat), false, h.pad });
        }
        std::stable_sort (evs.begin(), evs.end(), [] (const Ev& a, const Ev& b) { return a.at < b.at || (a.at == b.at && ! a.on && b.on); });

        SamplePlayer player;
        player.prepare (s.sampleRate);
        player.setRecord (&record);
        player.setChops (chops);
        player.setStems (stems);
        player.setStemMix (s.audible);
        player.setMode (mode, gate);
        player.setVarispeed (s.varispeed);
        player.setTranspose (s.transpose);
        player.setTimeRatio (s.timeRatio);
        TiltEq tilt;
        tilt.setTilt (s.tilt);
        tilt.prepare (s.sampleRate);

        out.numFrames = total;
        out.left.assign ((size_t) total, 0.0f);
        out.right.assign ((size_t) total, 0.0f);
        float* channels[2] = { out.left.data(), out.right.data() };
        size_t next = 0;
        int64_t pos = 0;
        while (pos < total)
        {
            if (shouldAbort && shouldAbort())
                return AudioData { s.sampleRate, 0, {}, {} };
            while (next < evs.size() && evs[next].at <= pos)
            {
                if (evs[next].on)
                    player.padDown (evs[next].pad);
                else
                    player.padUp (evs[next].pad);
                ++next;
            }
            int64_t until = std::min<int64_t> (total, pos + 512);
            if (next < evs.size())
                until = std::min (until, std::max (pos + 1, evs[next].at));
            const int n = (int) (until - pos);
            player.render (channels, 2, (int) pos, n);
            tilt.process (channels, 2, (int) pos, n);
            for (int64_t i = pos; i < until; ++i)
            {
                out.left[(size_t) i] *= s.gain;
                out.right[(size_t) i] *= s.gain;
            }
            pos = until;
        }
        return out;
    }
}
