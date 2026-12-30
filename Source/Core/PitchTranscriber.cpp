#include "PitchTranscriber.h"

#include "KeyAnalyzer.h"

#include <JuceHeader.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace dig
{
    namespace
    {
        // Beat-Index (mit Nachkommastelle) eines Frames, wie frameToBeat: linear zwischen den Beats, außen mit dem Randabstand
        double beatIndexOf (const std::vector<int64_t>& beats, int64_t f)
        {
            auto it = std::upper_bound (beats.begin(), beats.end(), f);
            size_t i = it == beats.begin() ? 0 : (size_t) (it - beats.begin()) - 1;
            i = std::min (i, beats.size() - 2);
            const double span = (double) (beats[i + 1] - beats[i]);
            return (double) i + (double) (f - beats[i]) / std::max (1.0, span);
        }

        // Mono-Mix eines Bereichs (außerhalb der Datei: 0)
        std::vector<float> monoRange (const AudioData& audio, int64_t from, int64_t to)
        {
            std::vector<float> mono ((size_t) std::max<int64_t> (0, to - from), 0.0f);
            const bool stereo = audio.isStereo();
            for (int64_t i = std::max<int64_t> (0, from); i < std::min (to, audio.numFrames); ++i)
            {
                const auto s = (size_t) i;
                mono[(size_t) (i - from)] = stereo ? 0.5f * (audio.left[s] + audio.right[s]) : audio.left[s];
            }
            return mono;
        }

        float rmsOf (const std::vector<float>& x, int64_t a, int64_t b)
        {
            a = std::clamp<int64_t> (a, 0, (int64_t) x.size());
            b = std::clamp<int64_t> (b, a, (int64_t) x.size());
            if (b <= a)
                return 0.0f;
            double sum = 0.0;
            for (int64_t i = a; i < b; ++i)
                sum += (double) x[(size_t) i] * x[(size_t) i];
            return (float) std::sqrt (sum / (double) (b - a));
        }

        // YIN (de Cheveigné & Kawahara 2002): Grundfrequenz um die Mitte `centre`; < 0 = kein klarer Ton
        double yinFrequency (const std::vector<float>& x, int64_t centre, double sr, double fMin, double fMax)
        {
            const int w = std::max (32, (int) std::lround (0.04 * sr));      // Integrationsfenster 40 ms
            const int tauMin = std::max (2, (int) std::floor (sr / fMax));
            const int tauMax = (int) std::ceil (sr / fMin);
            const int64_t start = centre - (w + tauMax) / 2;
            if (start < 0 || start + w + tauMax + 1 >= (int64_t) x.size())
                return -1.0;
            const float* s = x.data() + start;
            std::vector<double> d ((size_t) tauMax + 2, 0.0);
            for (int tau = 1; tau <= tauMax + 1; ++tau)
            {
                double sum = 0.0;
                for (int j = 0; j < w; ++j)
                {
                    const double diff = (double) s[j] - (double) s[j + tau];
                    sum += diff * diff;
                }
                d[(size_t) tau] = sum;
            }
            // kumulativ normiert
            std::vector<double> cmnd ((size_t) tauMax + 2, 1.0);
            double running = 0.0;
            for (int tau = 1; tau <= tauMax + 1; ++tau)
            {
                running += d[(size_t) tau];
                cmnd[(size_t) tau] = running > 0.0 ? d[(size_t) tau] * tau / running : 1.0;
            }
            constexpr double kThreshold = 0.2, kVoiced = 0.35;
            int best = -1;
            for (int tau = tauMin; tau <= tauMax; ++tau)
                if (cmnd[(size_t) tau] < kThreshold)
                {
                    while (tau + 1 <= tauMax && cmnd[(size_t) tau + 1] < cmnd[(size_t) tau])
                        ++tau;
                    best = tau;
                    break;
                }
            if (best < 0)
            {
                best = tauMin;
                for (int tau = tauMin + 1; tau <= tauMax; ++tau)
                    if (cmnd[(size_t) tau] < cmnd[(size_t) best])
                        best = tau;
                if (cmnd[(size_t) best] > kVoiced)
                    return -1.0;
            }
            // Parabel durch die Nachbarn
            double t = (double) best;
            const double a = cmnd[(size_t) best - 1], b = cmnd[(size_t) best], c = cmnd[(size_t) best + 1];
            const double den = a - 2.0 * b + c;
            if (den > 1.0e-12)
                t += std::clamp (0.5 * (a - c) / den, -0.5, 0.5);
            return sr / t;
        }
    }

    double beatToFrame (const std::vector<int64_t>& beats, double bpm, double sampleRate, int64_t chopStart, double beat)
    {
        if (beats.size() < 2 || sampleRate <= 0.0)
        {
            const double b = bpm > 0.0 ? bpm : 120.0;
            return (double) chopStart + beat * 60.0 / b * std::max (1.0, sampleRate);
        }
        const double target = beatIndexOf (beats, chopStart) + beat;
        const auto i = (size_t) std::clamp ((int64_t) std::floor (target), (int64_t) 0, (int64_t) beats.size() - 2);
        return (double) beats[i] + (target - (double) i) * (double) (beats[i + 1] - beats[i]);
    }

    std::vector<PitchedNote> transcribeBass (const AudioData& audio, int64_t chopStart, double loopBeats,
                                             const std::vector<int64_t>& beats, double bpm, double tuningCents)
    {
        std::vector<PitchedNote> notes;
        const double sr = audio.sampleRate;
        const int steps = (int) std::floor (loopBeats * 4.0 + 1.0e-6);
        if (sr <= 0.0 || steps <= 0 || audio.numFrames <= 0)
            return notes;
        const auto frameAt = [&] (double b) { return beatToFrame (beats, bpm, sr, chopStart, b); };
        const int64_t margin = (int64_t) (0.1 * sr);
        const int64_t a0 = (int64_t) std::floor (frameAt (0.0)) - margin;
        const int64_t a1 = (int64_t) std::ceil (frameAt (loopBeats)) + margin;
        auto mono = monoRange (audio, a0, a1);
        float peak = 0.0f;
        for (auto v : mono)
            peak = std::max (peak, std::abs (v));
        if (peak < 1.0e-4f)
            return notes;   // Stille

        // Tiefpass + herunterrechnen auf ~11 kHz (zweimal gleitender Mittelwert über D Werte, dann jeder D-te)
        const int factor = std::max (1, (int) std::floor (sr / 11025.0));
        const double dsr = sr / factor;
        std::vector<float> low;
        {
            std::vector<float> tmp (mono.size(), 0.0f);
            for (int pass = 0; pass < 2; ++pass)
            {
                double acc = 0.0;
                for (size_t i = 0; i < mono.size(); ++i)
                {
                    acc += mono[i];
                    if (i >= (size_t) factor)
                        acc -= mono[i - (size_t) factor];
                    tmp[i] = (float) (acc / factor) / peak;
                }
                std::swap (mono, tmp);
                if (pass == 0)
                    peak = 1.0f;   // erst beim ersten Durchgang normieren
            }
            low.reserve (mono.size() / (size_t) factor + 1);
            for (size_t i = 0; i < mono.size(); i += (size_t) factor)
                low.push_back (mono[i]);
        }
        const auto toLow = [&] (double frame) { return (int64_t) std::lround ((frame - (double) a0) / factor); };

        // Je 1/16: Tonhöhe (Median aus 3 Messungen), Pegel, Anschlag
        struct Step { int note = -1; float rms = 0.0f; bool attack = false; };
        std::vector<Step> grid ((size_t) steps);
        float maxRms = 0.0f;
        for (int i = 0; i < steps; ++i)
        {
            const int64_t f0 = toLow (frameAt (i * 0.25)), f1 = toLow (frameAt ((i + 1) * 0.25));
            const int64_t len = std::max<int64_t> (1, f1 - f0);
            auto& st = grid[(size_t) i];
            st.rms = rmsOf (low, f0, f1);
            maxRms = std::max (maxRms, st.rms);
            const float head = rmsOf (low, f0, f0 + len * 3 / 10);
            const float tail = rmsOf (low, f0 - len * 3 / 10, f0);
            st.attack = head > 1.5f * tail;
            std::vector<double> pitches;
            for (int k = 1; k <= 3; ++k)
            {
                const int64_t c = f0 + len * k / 4;
                if (rmsOf (low, c - len / 8, c + len / 8) < 0.01f)
                    continue;
                const double f = yinFrequency (low, c, dsr, 30.0, 350.0);
                if (f > 0.0)
                    pitches.push_back (69.0 + 12.0 * std::log2 (f / 440.0) - tuningCents / 100.0);
            }
            if (pitches.size() >= 2)
            {
                std::sort (pitches.begin(), pitches.end());
                const double m = pitches.size() == 3 ? pitches[1] : 0.5 * (pitches[0] + pitches[1]);
                if (pitches.size() == 3 || std::abs (pitches[0] - pitches[1]) < 0.6)
                {
                    const int n = (int) std::lround (m);
                    if (n >= 24 && n <= 67)
                        st.note = n;
                }
            }
        }
        // Leises zählt nicht (Übersprechen, Ausklang)
        for (auto& st : grid)
            if (st.rms < 0.1f * maxRms)
                st.note = -1;

        // Schritte -> Noten: gleicher Ton (auch Oktav-Sprung der Messung) ohne neuen Anschlag = dieselbe Note
        int start = -1;
        float loudest = 0.0f;
        const auto close = [&] (int endStep)
        {
            if (start < 0)
                return;
            PitchedNote n;
            n.beat = start * 0.25;
            n.length = (endStep - start) * 0.25;
            n.note = grid[(size_t) start].note;
            n.velocity = std::clamp ((int) std::lround (40.0 + 87.0 * std::sqrt (loudest / std::max (1.0e-9f, maxRms))), 1, 127);
            notes.push_back (n);
            start = -1;
        };
        for (int i = 0; i < steps; ++i)
        {
            const auto& st = grid[(size_t) i];
            if (st.note < 0)
            {
                close (i);
                continue;
            }
            const bool same = start >= 0 && (st.note == grid[(size_t) start].note
                                             || std::abs (st.note - grid[(size_t) start].note) == 12);
            if (same && ! st.attack)
            {
                loudest = std::max (loudest, st.rms);
                continue;
            }
            close (i);
            start = i;
            loudest = st.rms;
        }
        close (steps);
        return notes;
    }

    std::vector<ChordSegment> detectChords (const AudioData& audio, int64_t chopStart, double loopBeats,
                                            const std::vector<int64_t>& beats, double bpm, double tuningCents)
    {
        std::vector<ChordSegment> chords;
        const double sr = audio.sampleRate;
        const int numBeats = (int) std::floor (loopBeats + 1.0e-6);
        if (sr <= 0.0 || numBeats <= 0 || audio.numFrames <= 0)
            return chords;
        const auto frameAt = [&] (double b) { return beatToFrame (beats, bpm, sr, chopStart, b); };

        // FFT ~190 ms (feine Auflösung für tiefe Töne), je Viertel 3 Fenster
        int order = 10;
        while ((1 << order) < (int) (0.18 * sr) && order < 15)
            ++order;
        const int n = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> window ((size_t) n), buffer ((size_t) n * 2);
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = 0.5f - 0.5f * (float) std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1));

        // Bin -> (Tonklasse, Gewicht): nur Bins nah an einem Halbton zählen
        struct BinMap { int pc = -1; float weight = 0.0f; };
        std::vector<BinMap> binMap ((size_t) n / 2);
        for (int k = 1; k < n / 2; ++k)
        {
            const double f = k * sr / n;
            if (f < 65.0 || f > 2100.0)
                continue;
            const double m = 69.0 + 12.0 * std::log2 (f / 440.0) - tuningCents / 100.0;
            const double dist = std::abs (m - std::round (m));
            const float w = (float) std::max (0.0, 1.0 - dist * 2.5);
            if (w > 0.0f)
                binMap[(size_t) k] = { (((int) std::lround (m)) % 12 + 12) % 12, w };
        }

        std::vector<std::array<double, 12>> chroma ((size_t) numBeats);
        std::vector<double> energy ((size_t) numBeats, 0.0);
        for (int j = 0; j < numBeats; ++j)
        {
            const double f0 = frameAt (j), f1 = frameAt (j + 1);
            auto& c = chroma[(size_t) j];
            c.fill (0.0);
            for (int k = 1; k <= 3; ++k)
            {
                const auto centre = (int64_t) std::lround (f0 + (f1 - f0) * k / 4.0);
                const auto seg = monoRange (audio, centre - n / 2, centre + n / 2);
                std::fill (buffer.begin(), buffer.end(), 0.0f);
                for (int i = 0; i < n; ++i)
                    buffer[(size_t) i] = seg[(size_t) i] * window[(size_t) i];
                fft.performFrequencyOnlyForwardTransform (buffer.data(), true);
                for (int b = 1; b < n / 2; ++b)
                {
                    const double mag = buffer[(size_t) b];
                    energy[(size_t) j] += mag * mag;
                    const auto& bm = binMap[(size_t) b];
                    if (bm.pc >= 0)
                        c[(size_t) bm.pc] += mag * bm.weight;
                }
            }
        }
        const double maxEnergy = *std::max_element (energy.begin(), energy.end());
        if (maxEnergy <= 1.0e-12)
            return chords;

        // Bewertung je Viertel: Kosinus zum Dreiklang; Zustand 24 = kein Akkord
        constexpr int kStates = 25, kNone = 24;
        constexpr double kNoneScore = 0.62;   // darunter passt kein Dreiklang (flaches Rauschen ≈ 0,5)
        constexpr double kChangeCost = 0.25;
        std::vector<std::array<double, kStates>> score ((size_t) numBeats);
        for (int j = 0; j < numBeats; ++j)
        {
            auto& s = score[(size_t) j];
            const auto& c = chroma[(size_t) j];
            double norm = 0.0;
            for (double v : c)
                norm += v * v;
            norm = std::sqrt (norm);
            const bool quiet = energy[(size_t) j] < 0.01 * maxEnergy || norm <= 0.0;
            for (int st = 0; st < 24; ++st)
            {
                const int root = st % 12;
                const int third = st < 12 ? 4 : 3;
                s[(size_t) st] = quiet ? 0.0
                                       : (c[(size_t) root] + c[(size_t) ((root + third) % 12)] + c[(size_t) ((root + 7) % 12)])
                                             / (norm * std::sqrt (3.0));
            }
            s[kNone] = quiet ? 1.0 : kNoneScore;
        }
        // Viterbi
        std::vector<std::array<double, kStates>> total ((size_t) numBeats);
        std::vector<std::array<int, kStates>> from ((size_t) numBeats);
        total[0] = score[0];
        for (int j = 1; j < numBeats; ++j)
        {
            int bestPrev = 0;
            for (int p = 1; p < kStates; ++p)
                if (total[(size_t) j - 1][(size_t) p] > total[(size_t) j - 1][(size_t) bestPrev])
                    bestPrev = p;
            for (int st = 0; st < kStates; ++st)
            {
                const double stay = total[(size_t) j - 1][(size_t) st];
                const double change = total[(size_t) j - 1][(size_t) bestPrev] - kChangeCost;
                const bool keep = stay >= change;
                total[(size_t) j][(size_t) st] = (keep ? stay : change) + score[(size_t) j][(size_t) st];
                from[(size_t) j][(size_t) st] = keep ? st : bestPrev;
            }
        }
        std::vector<int> path ((size_t) numBeats);
        {
            int st = 0;
            for (int p = 1; p < kStates; ++p)
                if (total[(size_t) numBeats - 1][(size_t) p] > total[(size_t) numBeats - 1][(size_t) st])
                    st = p;
            for (int j = numBeats - 1; j >= 0; --j)
            {
                path[(size_t) j] = st;
                st = from[(size_t) j][(size_t) st];
            }
        }
        for (int j = 0; j < numBeats;)
        {
            int k = j;
            while (k < numBeats && path[(size_t) k] == path[(size_t) j])
                ++k;
            if (path[(size_t) j] != kNone)
                chords.push_back ({ (double) j, (double) (k - j), path[(size_t) j] % 12, path[(size_t) j] >= 12 });
            j = k;
        }
        return chords;
    }

    std::vector<PitchedNote> chordNotes (const std::vector<ChordSegment>& chords)
    {
        std::vector<PitchedNote> notes;
        for (const auto& c : chords)
            for (const int interval : { 0, c.minor ? 3 : 4, 7 })
                notes.push_back ({ c.beat, c.length, 48 + c.root + interval, 80 });
        return notes;
    }

    std::string chordName (int root, bool minor)
    {
        return std::string (pitchClassName (((root % 12) + 12) % 12)) + (minor ? "m" : "");
    }
}
