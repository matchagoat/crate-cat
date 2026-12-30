#include "TempoAnalyzer.h"

#include <JuceHeader.h>   // juce::dsp::FFT

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace dig
{
    namespace
    {
        constexpr double kMinBpm = 60.0;
        constexpr double kMaxBpm = 180.0;
        constexpr double kPriorCentreBpm = 120.0;   // bevorzugte Mitte (Soul/Funk/Hip-Hop/Disco liegen drumherum)
        constexpr double kPriorOctaves = 1.0;       // Breite der Bevorzugung in Oktaven
        constexpr double kTightness = 100.0;        // Beat-Tracking: wie streng der Beat-Abstand gilt
        constexpr double kLowBandHz = 160.0;

        float monoAt (const AudioData& a, int64_t i) noexcept
        {
            const float l = a.left[(size_t) i];
            return a.isStereo() ? 0.5f * (l + a.right[(size_t) i]) : l;
        }

        // Lokalen Mittelwert abziehen (nur echte "Einsätze" bleiben), negative Werte verwerfen, auf 0…1 bringen.
        void sharpenAndNormalise (std::vector<float>& v, int radius)
        {
            const size_t n = v.size();
            if (n == 0)
                return;

            std::vector<double> prefix (n + 1, 0.0);
            for (size_t i = 0; i < n; ++i)
                prefix[i + 1] = prefix[i] + v[i];

            std::vector<float> out (n);
            float peak = 0.0f;
            for (size_t i = 0; i < n; ++i)
            {
                const size_t a = i > (size_t) radius ? i - (size_t) radius : 0;
                const size_t b = std::min (n, i + (size_t) radius + 1);
                const double mean = (prefix[b] - prefix[a]) / (double) (b - a);
                out[i] = std::max (0.0f, v[i] - (float) mean);
                peak = std::max (peak, out[i]);
            }

            if (peak > 0.0f)
                for (auto& x : out)
                    x /= peak;
            v.swap (out);
        }

        struct PeriodEstimate
        {
            double period = 0.0;      // in Hüllkurven-Werten
            double confidence = 0.0;
        };

        double tempoPrior (double bpm)
        {
            const double octaves = std::log2 (bpm / kPriorCentreBpm) / kPriorOctaves;
            return std::exp (-0.5 * octaves * octaves);
        }

        PeriodEstimate estimatePeriod (const std::vector<float>& env, double rate)
        {
            PeriodEstimate est;
            const int n = (int) env.size();
            const int lagMin = std::max (2, (int) std::floor (rate * 60.0 / kMaxBpm));
            const int lagMax = (int) std::ceil (rate * 60.0 / kMinBpm);
            constexpr int kMultiples = 4;
            const int acMax = kMultiples * lagMax + 2;
            if (n < acMax * 2)
                return est;

            double mean = 0.0;
            for (auto v : env) mean += v;
            mean /= n;
            std::vector<double> x ((size_t) n);
            for (int i = 0; i < n; ++i)
                x[(size_t) i] = env[(size_t) i] - mean;

            std::vector<double> ac ((size_t) acMax + 1, 0.0);
            for (int lag = 0; lag <= acMax; ++lag)
            {
                double s = 0.0;
                for (int t = 0; t + lag < n; ++t)
                    s += x[(size_t) t] * x[(size_t) (t + lag)];
                ac[(size_t) lag] = s / (double) (n - lag);
            }
            if (ac[0] <= 1.0e-12)
                return est;

            // Wert der Autokorrelation "bei ungefähr lagPos": Maximum der Nachbarn, damit Bruchteil-Abstände
            // und leichtes Schwanken echter Musik nicht genau zwischen zwei Rasterpunkte fallen.
            const auto acNear = [&ac, acMax] (double lagPos)
            {
                const int lo = std::max (0, (int) std::floor (lagPos - 0.5));
                const int hi = std::min (acMax, (int) std::ceil (lagPos + 0.5));
                double m = ac[(size_t) lo];
                for (int i = lo + 1; i <= hi; ++i)
                    m = std::max (m, ac[(size_t) i]);
                return m;
            };

            // Kandidaten in Viertel-Rasterschritten (sonst würden Vielfache eines krummen Beat-Abstands danebenliegen)
            constexpr double kStep = 0.25;
            std::vector<double> lags, score;
            for (double lag = lagMin; lag <= lagMax; lag += kStep)
            {
                const double bpm = 60.0 * rate / lag;
                // Das echte Beat-Raster wiederholt sich auch nach 2, 3 und 4 Beats. Ein falscher Puls im
                // Verhältnis 3:2 oder 4:3 (typisch bei Synkopen) trifft nur jedes 2. bzw. 3. Vielfache.
                double sum = 0.0;
                for (int k = 1; k <= kMultiples; ++k)
                    sum += acNear (k * lag);
                // Unterteilung: Beim echten Tempo kommen auch die Achtel regelmäßig (halber Beat-Abstand).
                sum += acNear (0.5 * lag);
                lags.push_back (lag);
                score.push_back (tempoPrior (bpm) * sum);
            }
            const auto bestIt = std::max_element (score.begin(), score.end());
            if (bestIt == score.end() || *bestIt <= 0.0)
                return est;
            const size_t best = (size_t) (bestIt - score.begin());

            double offset = 0.0;
            if (best > 0 && best + 1 < score.size())
            {
                const double a = score[best - 1], b = score[best], c = score[best + 1];
                const double denom = a - 2.0 * b + c;
                if (denom < 0.0)
                    offset = std::clamp (0.5 * (a - c) / denom, -0.5, 0.5) * kStep;
            }

            est.period = lags[best] + offset;
            est.confidence = std::clamp (acNear (est.period) / ac[0], 0.0, 1.0);
            return est;
        }

        // Dynamische Programmierung (Ellis 2007): Beats sollen auf starken Einsätzen liegen UND
        // ungefähr den Abstand `period` haben. Liefert Indizes in der Hüllkurve.
        std::vector<int> trackBeats (const std::vector<float>& env, double period)
        {
            const int n = (int) env.size();
            std::vector<int> beats;
            if (n == 0 || period < 2.0)
                return beats;

            double mean = 0.0, sq = 0.0;
            for (auto v : env) { mean += v; sq += (double) v * v; }
            mean /= n;
            const double sd = std::sqrt (std::max (1.0e-12, sq / n - mean * mean));

            std::vector<double> cum ((size_t) n);
            std::vector<int> back ((size_t) n, -1);
            const int nearest = std::max (1, (int) std::round (period / 2.0));
            const int farthest = std::max (nearest + 1, (int) std::round (period * 2.0));

            // Strafe für jeden möglichen Abstand vorab berechnen (spart Millionen log-Aufrufe)
            std::vector<double> penalty ((size_t) farthest + 1, 0.0);
            for (int d = 1; d <= farthest; ++d)
            {
                const double ratio = std::log ((double) d / period);
                penalty[(size_t) d] = kTightness * ratio * ratio;
            }

            for (int t = 0; t < n; ++t)
            {
                const double local = env[(size_t) t] / sd;
                double bestScore = -std::numeric_limits<double>::infinity();
                int bestPrev = -1;
                for (int prev = std::max (0, t - farthest); prev <= t - nearest; ++prev)
                {
                    const double s = cum[(size_t) prev] - penalty[(size_t) (t - prev)];
                    if (s > bestScore)
                    {
                        bestScore = s;
                        bestPrev = prev;
                    }
                }
                cum[(size_t) t] = local + (bestPrev >= 0 ? bestScore : 0.0);
                back[(size_t) t] = bestPrev;
            }

            // Letzter Beat: bester Wert in der letzten Periode
            int last = n - 1;
            for (int t = std::max (0, n - (int) std::ceil (period)); t < n; ++t)
                if (cum[(size_t) t] > cum[(size_t) last])
                    last = t;

            for (int t = last; t >= 0; t = back[(size_t) t])
                beats.push_back (t);
            std::reverse (beats.begin(), beats.end());
            return beats;
        }

        // Zieht einen Beat auf den nächsten deutlichen Anschlag (Energiesprung) im Audio.
        int64_t refineToTransient (const AudioData& a, int64_t frame, int radius)
        {
            const int w = std::max (16, (int) std::round (a.sampleRate * 0.002));   // 2 ms
            const int step = std::max (1, w / 4);
            const int64_t lo = std::max<int64_t> (w, frame - radius);
            const int64_t hi = std::min<int64_t> (a.numFrames - w, frame + radius);
            if (hi <= lo)
                return frame;

            // Präfixsumme der Energie im Suchbereich
            const int64_t base = lo - w;
            const int64_t len = hi + w - base;
            std::vector<double> prefix ((size_t) len + 1, 0.0);
            for (int64_t i = 0; i < len; ++i)
            {
                const double s = monoAt (a, base + i);
                prefix[(size_t) i + 1] = prefix[(size_t) i] + s * s;
            }
            const auto energy = [&] (int64_t from, int64_t to) { return prefix[(size_t) (to - base)] - prefix[(size_t) (from - base)]; };

            int64_t best = frame;
            double bestRise = 0.0, bestBefore = 0.0, bestAfter = 0.0;
            for (int64_t x = lo; x <= hi; x += step)
            {
                const double before = energy (x - w, x);
                const double after = energy (x, x + w);
                if (after - before > bestRise)
                {
                    bestRise = after - before;
                    best = x;
                    bestBefore = before;
                    bestAfter = after;
                }
            }
            // Nur übernehmen, wenn es wirklich ein Anschlag ist (sonst bleibt der Beat, wo er war).
            return (bestRise > 0.0 && bestAfter > 2.0 * bestBefore) ? best : frame;
        }

        float maxAround (const std::vector<float>& v, int centre, int radius)
        {
            float m = 0.0f;
            for (int i = std::max (0, centre - radius); i <= std::min ((int) v.size() - 1, centre + radius); ++i)
                m = std::max (m, v[(size_t) i]);
            return m;
        }

        // Welche der 4 Beat-Phasen ist "die 1"? Zwei Hinweise, je auf ihren Durchschnitt bezogen:
        //   - Bass-Einsatz (Kick auf der 1)
        //   - Akkordwechsel (Harmonien wechseln meist am Taktanfang)
        int findDownbeat (const OnsetEnvelope& env, const std::vector<int>& beatIdx)
        {
            const size_t numBeats = beatIdx.size();
            if (numBeats < 8)
                return 0;

            std::vector<double> bass (numBeats, 0.0), change (numBeats, 0.0);
            for (size_t i = 0; i < numBeats; ++i)
                bass[i] = maxAround (env.low, beatIdx[i], 2) + 0.25 * maxAround (env.full, beatIdx[i], 2);

            // Tonklassen je Beat-Abschnitt mitteln, dann Unterschied zum vorigen Abschnitt
            const size_t numBlocks = env.chroma.size() / 12;
            std::vector<std::array<double, 12>> seg (numBeats);
            for (size_t i = 0; i < numBeats; ++i)
            {
                seg[i].fill (0.0);
                const size_t from = (size_t) beatIdx[i];
                const size_t to = std::min (numBlocks, i + 1 < numBeats ? (size_t) beatIdx[i + 1] : from + (from - (size_t) beatIdx[i - 1]));
                double norm = 0.0;
                for (size_t b = from; b < to; ++b)
                    for (size_t c = 0; c < 12; ++c)
                        seg[i][c] += env.chroma[b * 12 + c];
                for (auto v : seg[i]) norm += v * v;
                norm = std::sqrt (norm);
                if (norm > 0.0)
                    for (auto& v : seg[i]) v /= norm;
            }
            for (size_t i = 1; i < numBeats; ++i)
            {
                double dot = 0.0;
                for (size_t c = 0; c < 12; ++c)
                    dot += seg[i][c] * seg[i - 1][c];
                change[i] = 1.0 - dot;
            }

            const auto meanOf = [] (const std::vector<double>& v, size_t first, size_t step)
            {
                double s = 0.0; int count = 0;
                for (size_t i = first; i < v.size(); i += step) { s += v[i]; ++count; }
                return count > 0 ? s / count : 0.0;
            };
            const double bassAll = std::max (1.0e-9, meanOf (bass, 0, 1));
            const double changeAll = std::max (1.0e-9, meanOf (change, 1, 1));

            int bestPhase = 0;
            double bestScore = -1.0;
            for (int phase = 0; phase < 4; ++phase)
            {
                const auto p = (size_t) phase;
                const double score = meanOf (bass, p, 4) / bassAll + meanOf (change, p == 0 ? 4 : p, 4) / changeAll;
                if (score > bestScore)
                {
                    bestScore = score;
                    bestPhase = phase;
                }
            }
            return bestPhase;
        }
    }

    //==============================================================================
    std::vector<int64_t> TempoResult::barStarts() const
    {
        std::vector<int64_t> bars;
        for (size_t i = (size_t) std::max (0, downbeatIndex); i < beats.size(); i += 4)
            bars.push_back (beats[i]);
        return bars;
    }

    OnsetEnvelope computeOnsetEnvelope (const AudioData& audio)
    {
        OnsetEnvelope env;
        if (audio.numFrames <= 0 || audio.sampleRate <= 0.0 || audio.left.size() < (size_t) audio.numFrames)
            return env;

        const int order = audio.sampleRate <= 50000.0 ? 10 : 11;   // ~23 ms Fenster
        const int n = 1 << order;
        env.hop = n / 4;                                            // ~5,8 ms Raster
        env.rate = audio.sampleRate / env.hop;
        env.frameOffset = n / 2;
        if (audio.numFrames < n)
            return env;

        const int64_t numBlocks = (audio.numFrames - n) / env.hop + 1;
        juce::dsp::FFT fft (order);
        std::vector<float> window ((size_t) n), buffer ((size_t) n * 2);
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (6.283185307179586f * (float) i / (float) n);

        // Frequenzbänder wie das Gehör (4 pro Oktave ab 30 Hz): sonst zählen Hi-Hats, die hunderte FFT-Werte
        // belegen, viel mehr als Kick und Snare – und die Beats landen auf den Offbeats.
        const double binHz = audio.sampleRate / n;
        std::vector<int> bandStart;   // erster FFT-Wert je Band; letzter Eintrag = Ende
        for (double f = 30.0; f < audio.sampleRate * 0.5; f *= 1.189207115)   // 2^(1/4)
        {
            const int bin = std::max (1, (int) std::ceil (f / binHz));
            if (bandStart.empty() || bin > bandStart.back())
                bandStart.push_back (bin);
        }
        bandStart.push_back (n / 2 + 1);
        const int numBands = (int) bandStart.size() - 1;
        const int lowBins = std::max (1, (int) std::floor (kLowBandHz / binHz));

        // Tonklasse je FFT-Wert (100 Hz … 5 kHz), -1 = nicht verwendet
        std::vector<int> pitchClass ((size_t) n / 2 + 1, -1);
        for (int k = 1; k <= n / 2; ++k)
        {
            const double f = k * binHz;
            if (f >= 100.0 && f <= 5000.0)
                pitchClass[(size_t) k] = ((int) std::lround (12.0 * std::log2 (f / 440.0)) + 9 + 1200) % 12;
        }
        env.chroma.assign ((size_t) numBlocks * 12, 0.0f);

        std::vector<float> prevLog ((size_t) numBands, 0.0f), curLog ((size_t) numBands, 0.0f);
        const float magScale = 200.0f / (float) n;   // Vollaussteuerung ≈ 50 -> log1p ≈ 4
        env.full.assign ((size_t) numBlocks, 0.0f);
        env.low.assign ((size_t) numBlocks, 0.0f);

        for (int64_t b = 0; b < numBlocks; ++b)
        {
            const int64_t start = b * env.hop;
            for (int i = 0; i < n; ++i)
                buffer[(size_t) i] = monoAt (audio, start + i) * window[(size_t) i];
            std::fill (buffer.begin() + n, buffer.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (buffer.data(), true);

            float* chromaOut = env.chroma.data() + b * 12;
            for (int k = 1; k <= n / 2; ++k)
                if (pitchClass[(size_t) k] >= 0)
                    chromaOut[pitchClass[(size_t) k]] += std::log1p (magScale * buffer[(size_t) k]);

            float flux = 0.0f, lowFlux = 0.0f;
            for (int band = 0; band < numBands; ++band)
            {
                const int k0 = bandStart[(size_t) band], k1 = bandStart[(size_t) band + 1];
                float power = 0.0f;
                for (int k = k0; k < k1; ++k)
                    power += buffer[(size_t) k] * buffer[(size_t) k];
                curLog[(size_t) band] = std::log1p (magScale * std::sqrt (power / (float) (k1 - k0)));
                const float d = curLog[(size_t) band] - prevLog[(size_t) band];
                if (d > 0.0f)
                {
                    flux += d;
                    if (k1 - 1 <= lowBins)
                        lowFlux += d;
                }
            }
            if (b > 0)
            {
                env.full[(size_t) b] = flux;
                env.low[(size_t) b] = lowFlux;
            }
            std::swap (prevLog, curLog);
        }

        const int radius = std::max (1, (int) std::round (env.rate * 0.05));
        sharpenAndNormalise (env.full, radius);
        sharpenAndNormalise (env.low, radius);
        return env;
    }

    TempoResult analyzeTempo (const AudioData& audio, const std::function<bool()>& shouldCancel)
    {
        TempoResult result;
        const auto cancelled = [&] { return shouldCancel && shouldCancel(); };

        const auto env = computeOnsetEnvelope (audio);
        if (env.full.empty() || (double) env.full.size() < env.rate * 6.0 || cancelled())
            return result;   // unter 6 s: kein sinnvolles Tempo

        const auto est = estimatePeriod (env.full, env.rate);
        if (est.period <= 0.0 || cancelled())
            return result;

        const auto beatIdx = trackBeats (env.full, est.period);
        if (beatIdx.size() < 8 || cancelled())
            return result;

        // Beats ins Audio übertragen und auf Anschläge verfeinern (streng aufsteigend halten).
        const int radius = (env.hop * 3) / 2;
        result.beats.reserve (beatIdx.size());
        for (auto idx : beatIdx)
        {
            auto frame = std::clamp<int64_t> (env.toAudioFrame (idx), 0, audio.numFrames - 1);
            frame = refineToTransient (audio, frame, radius);
            if (! result.beats.empty())
                frame = std::max (frame, result.beats.back() + 1);
            result.beats.push_back (std::min (frame, audio.numFrames - 1));
        }
        result.downbeatIndex = findDownbeat (env, beatIdx);

        // Tempo = Steigung der Ausgleichsgeraden durch die Beat-Zeiten (genauer als die Rasterweite).
        const double count = (double) result.beats.size();
        double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
        for (size_t i = 0; i < result.beats.size(); ++i)
        {
            const double x = (double) i, y = (double) result.beats[i];
            sx += x; sy += y; sxx += x * x; sxy += x * y;
        }
        const double framesPerBeat = (count * sxy - sx * sy) / std::max (1.0e-9, count * sxx - sx * sx);
        if (framesPerBeat <= 0.0)
            return {};

        result.bpm = 60.0 * audio.sampleRate / framesPerBeat;
        result.confidence = est.confidence;
        return result;
    }
}
