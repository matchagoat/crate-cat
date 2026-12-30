#include "KeyAnalyzer.h"

#include <JuceHeader.h>   // juce::dsp::FFT

#include <algorithm>
#include <cmath>
#include <vector>

namespace dig
{
    namespace
    {
        constexpr double kMinHz = 62.0;     // ~H1/C2: darunter ist die Frequenzauflösung zu grob
        constexpr double kMaxHz = 2100.0;   // ~C7: darüber vor allem Obertöne und Becken
        constexpr double kBassHz = 260.0;
        constexpr int kMaxPeaksPerFrame = 60;
        constexpr double kTwoPi = 6.283185307179586;

        // Tonart-Profile: wie typisch jede Stufe (Grundton = Index 0) in Dur bzw. Moll ist.
        struct Profile { std::array<double, 12> major, minor; };
        const Profile kProfiles[] = {
            // Temperley (Kostka-Payne)
            { { 5.0, 2.0, 3.5, 2.0, 4.5, 4.0, 2.0, 4.5, 2.0, 3.5, 1.5, 4.0 },
              { 5.0, 2.0, 3.5, 4.5, 2.0, 4.0, 2.0, 4.5, 3.5, 2.0, 1.5, 4.0 } },
            // Krumhansl-Kessler
            { { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 },
              { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 } },
            // Albrecht-Shanahan
            { { 0.238, 0.006, 0.111, 0.006, 0.137, 0.094, 0.016, 0.214, 0.009, 0.080, 0.008, 0.081 },
              { 0.220, 0.006, 0.104, 0.123, 0.019, 0.103, 0.012, 0.214, 0.062, 0.022, 0.061, 0.052 } },
            // angelehnt an Faraldo (EDM-Profile)
            { { 0.165, 0.047, 0.083, 0.067, 0.100, 0.093, 0.053, 0.132, 0.052, 0.074, 0.069, 0.065 },
              { 0.172, 0.040, 0.076, 0.121, 0.053, 0.090, 0.047, 0.149, 0.073, 0.056, 0.061, 0.051 } },
        };

        float monoAt (const AudioData& a, int64_t i) noexcept
        {
            const float l = a.left[(size_t) i];
            return a.isStereo() ? 0.5f * (l + a.right[(size_t) i]) : l;
        }

        double correlate (const std::array<double, 12>& chroma, const std::array<double, 12>& profile, int tonic)
        {
            double meanC = 0.0, meanP = 0.0;
            for (int i = 0; i < 12; ++i) { meanC += chroma[(size_t) i]; meanP += profile[(size_t) i]; }
            meanC /= 12.0; meanP /= 12.0;

            double num = 0.0, varC = 0.0, varP = 0.0;
            for (int pc = 0; pc < 12; ++pc)
            {
                const double c = chroma[(size_t) pc] - meanC;
                const double p = profile[(size_t) ((pc - tonic + 12) % 12)] - meanP;
                num += c * p; varC += c * c; varP += p * p;
            }
            return (varC > 0.0 && varP > 0.0) ? num / std::sqrt (varC * varP) : 0.0;
        }

        struct Peak { float midi; float weight; int frame; };
    }

    const char* pitchClassName (int pitchClass) noexcept
    {
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return names[((pitchClass % 12) + 12) % 12];
    }

    std::string KeyResult::name() const
    {
        if (! isValid())
            return {};
        return std::string (pitchClassName (tonic)) + (minor ? "m" : "");
    }

    KeyResult analyzeKey (const AudioData& audio, const std::function<bool()>& shouldCancel, const KeyOptions& options)
    {
        KeyResult result;
        const auto cancelled = [&] { return shouldCancel && shouldCancel(); };
        if (audio.numFrames <= 0 || audio.sampleRate <= 0.0 || audio.left.size() < (size_t) audio.numFrames)
            return result;

        // ~2,7 Hz Auflösung: reicht, um tiefe Basstöne (Halbton bei 65 Hz ≈ 3,9 Hz) zu trennen
        const int order = audio.sampleRate <= 50000.0 ? 14 : 15;
        const int n = 1 << order;
        const int hop = n / 2;
        if (audio.numFrames < n)
            return result;

        const double binHz = audio.sampleRate / n;
        const int k0 = std::max (2, (int) std::floor (kMinHz / binHz));
        const int k1 = std::min (n / 2 - 2, (int) std::ceil (kMaxHz / binHz));
        const int64_t numFrames = (audio.numFrames - n) / hop + 1;

        juce::dsp::FFT fft (order);
        std::vector<float> window ((size_t) n), buffer ((size_t) n * 2);
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos ((float) kTwoPi * (float) i / (float) n);

        std::vector<double> prefix ((size_t) n / 2 + 2, 0.0);
        std::vector<Peak> peaks, framePeaks;
        peaks.reserve ((size_t) numFrames * 24);
        std::vector<float> frameEnergy ((size_t) numFrames, 0.0f);

        // 1. Spitzen im Spektrum sammeln
        for (int64_t f = 0; f < numFrames; ++f)
        {
            if ((f & 63) == 0 && cancelled())
                return {};

            const int64_t start = f * hop;
            for (int i = 0; i < n; ++i)
                buffer[(size_t) i] = monoAt (audio, start + i) * window[(size_t) i];
            std::fill (buffer.begin() + n, buffer.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (buffer.data(), true);

            for (int k = 0; k <= n / 2; ++k)
                prefix[(size_t) k + 1] = prefix[(size_t) k] + buffer[(size_t) k];

            framePeaks.clear();
            for (int k = k0; k <= k1; ++k)
            {
                const float m = buffer[(size_t) k];
                if (m <= buffer[(size_t) k - 1] || m < buffer[(size_t) k + 1] || m <= 1.0e-6f * (float) n)
                    continue;

                // Spitze muss deutlich über ihrer Umgebung (± ~1,5 Halbtöne) liegen – Rauschen fällt raus
                const int radius = std::max (3, k / 12);
                const int a = std::max (0, k - radius), b = std::min (n / 2, k + radius);
                const double localMean = (prefix[(size_t) b + 1] - prefix[(size_t) a]) / (double) (b - a + 1);
                if (m < 2.5 * localMean)
                    continue;

                // genaue Frequenz per Parabel durch die logarithmischen Nachbarwerte
                const double la = std::log (buffer[(size_t) k - 1] + 1.0e-12), lb = std::log (m), lc = std::log (buffer[(size_t) k + 1] + 1.0e-12);
                const double denom = la - 2.0 * lb + lc;
                const double delta = std::abs (denom) > 1.0e-12 ? juce::jlimit (-0.5, 0.5, 0.5 * (la - lc) / denom) : 0.0;
                const double hz = (k + delta) * binHz;
                const float midi = (float) (69.0 + 12.0 * std::log2 (hz / 440.0));
                float weight = std::log1p (m / (float) localMean) * std::sqrt (m);
                if (hz < kBassHz)
                    weight *= (float) options.bassBoost;
                framePeaks.push_back ({ midi, weight, (int) f });
            }

            if ((int) framePeaks.size() > kMaxPeaksPerFrame)
            {
                std::nth_element (framePeaks.begin(), framePeaks.begin() + kMaxPeaksPerFrame, framePeaks.end(),
                                  [] (const Peak& x, const Peak& y) { return x.weight > y.weight; });
                framePeaks.resize (kMaxPeaksPerFrame);
            }
            for (const auto& p : framePeaks)
                frameEnergy[(size_t) f] += p.weight;
            peaks.insert (peaks.end(), framePeaks.begin(), framePeaks.end());
        }

        if (peaks.empty())
            return result;

        // 2. Stimmung: Kreis-Mittelwert der Abweichungen vom nächsten Halbton
        double sx = 0.0, sy = 0.0;
        for (const auto& p : peaks)
        {
            const double dev = p.midi - std::round (p.midi);
            sx += p.weight * std::cos (kTwoPi * dev);
            sy += p.weight * std::sin (kTwoPi * dev);
        }
        const double tuning = std::atan2 (sy, sx) / kTwoPi;   // in Halbtönen, −0,5…0,5
        result.tuningCents = tuning * 100.0;

        // 3. Chroma je Fenster, dann über die Platte mitteln
        std::vector<std::array<double, 12>> frameChroma ((size_t) numFrames);
        for (auto& c : frameChroma)
            c.fill (0.0);
        for (const auto& p : peaks)
        {
            const double shifted = p.midi - tuning;
            const double nearest = std::round (shifted);
            const double dev = shifted - nearest;
            const double fit = std::cos (juce::MathConstants<double>::pi * dev);   // halb zwischen zwei Tönen = 0
            const int pc = (((int) nearest % 12) + 12) % 12;
            frameChroma[(size_t) p.frame][(size_t) pc] += p.weight * fit * fit;
        }

        std::array<double, 12> chroma {};
        const float maxEnergy = *std::max_element (frameEnergy.begin(), frameEnergy.end());
        for (size_t f = 0; f < frameChroma.size(); ++f)
        {
            if (frameEnergy[f] < 0.05f * maxEnergy)
                continue;   // (fast) stille Stellen nicht mitzählen
            const double peak = *std::max_element (frameChroma[f].begin(), frameChroma[f].end());
            if (peak <= 0.0)
                continue;
            const double scale = options.normaliseFrames ? 1.0 / peak : 1.0;
            for (int pc = 0; pc < 12; ++pc)
                chroma[(size_t) pc] += frameChroma[f][(size_t) pc] * scale;
        }

        const double chromaMax = *std::max_element (chroma.begin(), chroma.end());
        if (chromaMax <= 0.0)
            return result;
        for (int pc = 0; pc < 12; ++pc)
            result.chroma[(size_t) pc] = (float) (chroma[(size_t) pc] / chromaMax);

        // 4. Bestes der 24 Profile
        const auto& profile = kProfiles[juce::jlimit (0, 3, options.profile)];
        double best = -2.0;
        for (int tonic = 0; tonic < 12; ++tonic)
        {
            for (int mode = 0; mode < 2; ++mode)
            {
                const double r = correlate (chroma, mode == 0 ? profile.major : profile.minor, tonic);
                if (r > best)
                {
                    best = r;
                    result.tonic = tonic;
                    result.minor = mode == 1;
                }
            }
        }
        result.confidence = juce::jlimit (0.0, 1.0, best);
        if (result.confidence < options.minConfidence)
            result.tonic = -1;
        return result;
    }
}
