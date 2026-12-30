#include "DrumTranscriber.h"

#include <JuceHeader.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace dig
{
    namespace
    {
        constexpr int kBands = 3;
        constexpr double kBandLo[kBands] = { 30.0, 150.0, 6000.0 };
        constexpr double kBandHi[kBands] = { 150.0, 4000.0, 16000.0 };
        // relativ zum stärksten Sprung des Bands (Kick streng: Snare-Körper und Ausklang reichen bis in die Tiefen)
        constexpr float kRelThreshold[kBands] = { 0.5f, 0.3f, 0.3f };
        constexpr float kAbsThreshold = 0.4f;      // Log-Sprung (≈ 3,5 dB): darunter ist es kein Schlag
        constexpr double kMinGapSeconds = 0.06;    // zwei Schläge derselben Art mindestens 60 ms auseinander
        constexpr double kSameHitSeconds = 0.025;
        constexpr float kSnareKeep = 0.7f;         // Snare nur ab 70 % der stärksten Snare im Chop  // Schläge verschiedener Bänder innerhalb 25 ms = derselbe Moment

        float monoAt (const AudioData& a, int64_t i) noexcept
        {
            if (i < 0 || i >= a.numFrames)
                return 0.0f;
            const float l = a.left[(size_t) i];
            return a.isStereo() ? 0.5f * (l + a.right[(size_t) i]) : l;
        }

        // Anschlag in der Nähe von guess: steilster Anstieg der Hüllkurve (1-ms-Fenster) in [guess − 20 ms, guess + 10 ms]
        int64_t refineOnset (const std::vector<float>& mono, int64_t offset, int64_t guess, double sr)
        {
            const int win = std::max (8, (int) (0.001 * sr));
            const int64_t lo = std::max<int64_t> (offset + win, guess - (int64_t) (0.020 * sr));
            const int64_t hi = std::min<int64_t> (offset + (int64_t) mono.size() - win, guess + (int64_t) (0.010 * sr));
            if (hi <= lo)
                return guess;
            const auto energy = [&] (int64_t at)   // Fenster [at, at + win)
            {
                double e = 0.0;
                for (int i = 0; i < win; ++i)
                {
                    const float v = mono[(size_t) (at - offset + i)];
                    e += (double) v * v;
                }
                return std::log (1.0e-9 + e / win);
            };
            int64_t best = guess;
            double bestRise = -1.0e9;
            for (int64_t at = lo; at <= hi; at += std::max (1, win / 4))
            {
                const double rise = energy (at) - energy (at - win);
                if (rise > bestRise)
                {
                    bestRise = rise;
                    best = at;
                }
            }
            return best;
        }
    }

    std::vector<DrumHit> detectDrumHits (const AudioData& audio, int64_t from, int64_t to)
    {
        std::vector<DrumHit> hits;
        const double sr = audio.sampleRate;
        from = std::max<int64_t> (0, from);
        to = std::min (audio.numFrames, to);
        if (sr <= 0.0 || to <= from || audio.left.size() < (size_t) audio.numFrames)
            return hits;

        const int order = sr <= 50000.0 ? 10 : 11;   // ~23 ms Fenster
        const int n = 1 << order;
        const int hop = n / 8;                       // ~2,9 ms Raster
        // etwas vor dem Chop anfangen: ein Schlag genau auf dem Anfang braucht den Zustand davor
        const int64_t a0 = std::max<int64_t> (0, from - n);
        const int64_t a1 = std::min (audio.numFrames, to + n / 2);
        std::vector<float> mono ((size_t) (a1 - a0));
        float peak = 0.0f;
        for (int64_t i = a0; i < a1; ++i)
        {
            mono[(size_t) (i - a0)] = monoAt (audio, i);
            peak = std::max (peak, std::abs (mono[(size_t) (i - a0)]));
        }
        if (peak < 1.0e-4f)
            return hits;   // Stille
        for (auto& v : mono)
            v /= peak;
        // Für den Feinschliff der Hi-Hats: Hochpass (erste Differenz, zweimal) – sonst gewinnt der Anstieg von Kick/Bass
        std::vector<float> highs (mono.size(), 0.0f);
        for (size_t i = 2; i < mono.size(); ++i)
            highs[i] = mono[i] - 2.0f * mono[i - 1] + mono[i - 2];

        const int64_t numBlocks = ((int64_t) mono.size() - n) / hop + 1;
        if (numBlocks < 3)
            return hits;

        juce::dsp::FFT fft (order);
        std::vector<float> window ((size_t) n), buffer ((size_t) n * 2);
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (6.283185307179586f * (float) i / (float) n);
        const double binHz = sr / n;
        std::array<int, kBands> k0 {}, k1 {};
        for (int b = 0; b < kBands; ++b)
        {
            k0[(size_t) b] = std::max (1, (int) std::ceil (kBandLo[b] / binHz));
            k1[(size_t) b] = std::min (n / 2, (int) std::floor (std::min (kBandHi[b], 0.45 * sr) / binHz));
        }

        // Log-Pegel je Band und Block; Fluss = Anstieg gegenüber 2 Blöcken davor (~6 ms)
        const float magScale = 4.0f / (float) n;   // Vollaussteuerung (Sinus) ≈ 1
        std::array<std::vector<float>, kBands> level, flux;
        for (auto& l : level)
            l.assign ((size_t) numBlocks, 0.0f);
        for (int64_t blk = 0; blk < numBlocks; ++blk)
        {
            const int64_t start = blk * hop;
            for (int i = 0; i < n; ++i)
                buffer[(size_t) i] = mono[(size_t) (start + i)] * window[(size_t) i];
            std::fill (buffer.begin() + n, buffer.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (buffer.data(), true);
            for (int b = 0; b < kBands; ++b)
            {
                double power = 0.0;
                for (int k = k0[(size_t) b]; k <= k1[(size_t) b]; ++k)
                    power += (double) buffer[(size_t) k] * buffer[(size_t) k];
                const int count = std::max (1, k1[(size_t) b] - k0[(size_t) b] + 1);
                // dB-artig (natürlicher Log): leise Hi-Hats springen genauso wie laute Kicks; Boden −80 dB
                level[(size_t) b][(size_t) blk] = (float) std::log (1.0e-4 + magScale * std::sqrt (power / count));
            }
        }
        for (int b = 0; b < kBands; ++b)
        {
            flux[(size_t) b].assign ((size_t) numBlocks, 0.0f);
            for (int64_t blk = 2; blk < numBlocks; ++blk)
                flux[(size_t) b][(size_t) blk] = std::max (0.0f, level[(size_t) b][(size_t) blk] - level[(size_t) b][(size_t) blk - 2]);
        }
        // Block -> Frame der Datei: Mitte des Fensters (dort „sieht“ die FFT den Einsatz zuerst)
        const auto frameOf = [&] (int64_t blk) { return a0 + blk * hop + n / 2; };

        // Spitzen je Band
        struct Peak { int64_t block; float value; };
        std::array<std::vector<Peak>, kBands> peaks;
        const int radius = std::max (1, (int) (kMinGapSeconds * sr / hop / 2));
        for (int b = 0; b < kBands; ++b)
        {
            const auto& f = flux[(size_t) b];
            const float maxFlux = *std::max_element (f.begin(), f.end());
            const float thr = std::max (kAbsThreshold, kRelThreshold[b] * maxFlux);
            for (int64_t blk = 2; blk < numBlocks; ++blk)
            {
                const float v = f[(size_t) blk];
                if (v < thr)
                    continue;
                bool isMax = true;
                for (int64_t j = std::max<int64_t> (0, blk - radius); j <= std::min (numBlocks - 1, blk + radius) && isMax; ++j)
                    isMax = j == blk || f[(size_t) j] < v || (j > blk && ! (f[(size_t) j] > v));   // Gleichstand: der erste zählt
                if (isMax)
                    peaks[(size_t) b].push_back ({ blk, v });
            }
        }

        // Wert eines Bands um einen Block herum (größter Fluss im Fenster ± 25 ms)
        const int near = std::max (1, (int) (kSameHitSeconds * sr / hop));
        const auto fluxNear = [&] (int b, int64_t blk)
        {
            float m = 0.0f;
            for (int64_t j = std::max<int64_t> (0, blk - near); j <= std::min (numBlocks - 1, blk + near); ++j)
                m = std::max (m, flux[(size_t) b][(size_t) j]);
            return m;
        };

        // Entscheiden, Reihenfolge Kick -> Snare -> Hi-Hat (Snare braucht die Kicks, Hi-Hat die Snares).
        // Nur Spitzen im Chop zählen – auch für „stärkster Schlag“ (der nächste Downbeat dahinter nicht).
        const int64_t edge = (int64_t) (0.02 * sr);
        const auto inChop = [&] (int64_t blk) { const auto f = frameOf (blk); return f >= from - edge && f < to - edge; };
        const auto nearAny = [&] (const std::vector<int64_t>& blocks, int64_t blk)
        {
            return std::any_of (blocks.begin(), blocks.end(), [&] (int64_t x) { return std::abs (x - blk) <= near; });
        };
        std::vector<int64_t> kickBlocks, snareBlocks;
        for (int b = 0; b < kBands; ++b)
        {
            const auto kind = (DrumKind) b;
            std::vector<Peak> accepted;
            for (const auto& p : peaks[(size_t) b])
            {
                if (! inChop (p.block))
                    continue;
                const float low = fluxNear (0, p.block), mid = fluxNear (1, p.block), high = fluxNear (2, p.block);
                if (kind == DrumKind::snare)
                {
                    if (high < 0.5f * mid)
                        continue;   // Ausklang/Ton ohne Rauschen – keine Snare
                    if (nearAny (kickBlocks, p.block) && low > 0.45f * mid)
                        continue;   // Kick + Hi-Hat (die Mitten kommen vom Hat-Rauschen und Kick-Klick)
                }
                if (kind == DrumKind::hat && nearAny (snareBlocks, p.block))
                    continue;       // das Rauschen der Snare
                accepted.push_back (p);
            }
            float strongest = 0.0f;
            for (const auto& p : accepted)
                strongest = std::max (strongest, p.value);
            // Snare: deutlich unter der stärksten = eher Becken/Hat-Öffnung mit Mitten (echte Songs, gemessen) – weglassen
            if (kind == DrumKind::snare)
                accepted.erase (std::remove_if (accepted.begin(), accepted.end(),
                                                [&] (const Peak& p) { return p.value < kSnareKeep * strongest; }), accepted.end());
            for (const auto& p : accepted)
            {
                if (kind == DrumKind::kick)
                    kickBlocks.push_back (p.block);
                else if (kind == DrumKind::snare)
                    snareBlocks.push_back (p.block);
                const int64_t frame = refineOnset (kind == DrumKind::hat ? highs : mono, a0, frameOf (p.block), sr);
                hits.push_back ({ frame, kind, strongest > 0.0f ? p.value / strongest : 0.0f });
            }
        }
        std::sort (hits.begin(), hits.end(), [] (const DrumHit& x, const DrumHit& y)
        {
            return x.frame != y.frame ? x.frame < y.frame : (int) x.kind < (int) y.kind;
        });
        return hits;
    }

    double frameToBeat (const std::vector<int64_t>& beats, double bpm, double sampleRate, int64_t chopStart, int64_t frame)
    {
        const auto byTempo = [&] (int64_t f)
        {
            const double b = bpm > 0.0 ? bpm : 120.0;
            return (double) f / sampleRate * b / 60.0;
        };
        if (beats.size() < 2 || sampleRate <= 0.0)
            return sampleRate > 0.0 ? byTempo (frame) - byTempo (chopStart) : 0.0;

        // Beat-Index (mit Nachkommastelle) eines Frames: linear zwischen den Beats, außerhalb mit dem Randabstand
        const auto beatIndex = [&] (int64_t f)
        {
            auto it = std::upper_bound (beats.begin(), beats.end(), f);
            size_t i = it == beats.begin() ? 0 : (size_t) (it - beats.begin()) - 1;
            i = std::min (i, beats.size() - 2);
            const double span = (double) (beats[i + 1] - beats[i]);
            return (double) i + (double) (f - beats[i]) / std::max (1.0, span);
        };
        return beatIndex (frame) - beatIndex (chopStart);
    }

    std::vector<DrumNote> drumNotes (const std::vector<DrumHit>& hits, const std::vector<int64_t>& beats, double bpm,
                                     double sampleRate, int64_t chopStart, double loopBeats)
    {
        std::vector<DrumNote> notes;
        constexpr int kNotes[3] = { kKickNote, kSnareNote, kHatNote };
        for (const auto& h : hits)
        {
            DrumNote note;
            note.beat = std::max (0.0, frameToBeat (beats, bpm, sampleRate, chopStart, h.frame));
            if (note.beat >= loopBeats - 1.0e-6)
                continue;
            note.note = kNotes[(int) h.kind];
            note.velocity = std::clamp ((int) std::lround (40.0 + 87.0 * std::sqrt (std::clamp ((double) h.strength, 0.0, 1.0))), 1, 127);
            notes.push_back (note);
        }
        // Länge: 1/16, aber nie über den nächsten gleichen Ton oder das Loop-Ende hinaus
        for (size_t i = 0; i < notes.size(); ++i)
        {
            double next = loopBeats;
            for (size_t j = i + 1; j < notes.size(); ++j)
                if (notes[j].note == notes[i].note)
                {
                    next = notes[j].beat;
                    break;
                }
            notes[i].length = std::max (0.01, std::min (0.25, 0.9 * (next - notes[i].beat)));
        }
        return notes;
    }
}
