#include "DrumShare.h"

#include <JuceHeader.h>   // juce::dsp::FFT

#include <algorithm>
#include <array>
#include <cmath>

namespace dig
{
    namespace
    {
        constexpr int kTimeKernel = 9;      // Median über 9 Fenster à ~23 ms (~0,2 s): gehaltene Töne
        constexpr int kFreqKernel = 17;     // Median über 17 Frequenzwerte (~0,7 kHz): Schläge
        constexpr int kScratch = kFreqKernel > kTimeKernel ? kFreqKernel : kTimeKernel;
        constexpr double kMaxHz = 10000.0;  // darüber nur noch Becken-Rauschen, für die Trennung nicht nötig
        constexpr double kTonalMinHz = 150.0;   // "anderes" erst ab hier zählen: darunter klingt der Kick-Körper wie ein Ton

        float monoAt (const AudioData& a, int64_t i) noexcept
        {
            const float l = a.left[(size_t) i];
            return a.isStereo() ? 0.5f * (l + a.right[(size_t) i]) : l;
        }

        float median (std::array<float, kScratch>& v, int count) noexcept
        {
            std::nth_element (v.begin(), v.begin() + count / 2, v.begin() + count);
            return v[(size_t) count / 2];
        }
    }

    DrumShare measureDrumShare (const AudioData& audio, const std::vector<int64_t>& boundaries,
                                const std::function<bool()>& shouldCancel)
    {
        DrumShare result;
        const auto cancelled = [&] { return shouldCancel && shouldCancel(); };
        if (boundaries.size() < 2 || audio.numFrames <= 0 || audio.sampleRate <= 0.0
            || audio.left.size() < (size_t) audio.numFrames)
            return result;

        const int order = audio.sampleRate <= 50000.0 ? 10 : 11;   // ~23 ms
        const int n = 1 << order;
        const int hop = n;   // ohne Überlappung: halbe Rechenzeit, für Takt-Mittelwerte genau genug
        if (audio.numFrames < n + kTimeKernel * hop)
            return result;

        const int numBins = std::min (n / 2, (int) std::ceil (kMaxHz * n / audio.sampleRate));
        const int tonalMinBin = (int) std::ceil (kTonalMinHz * n / audio.sampleRate);
        const int64_t numFrames = (audio.numFrames - n) / hop + 1;
        const size_t numSections = boundaries.size() - 1;
        std::vector<double> percussive (numSections, 0.0), harmonic (numSections, 0.0);
        std::vector<int> frameCount (numSections, 0);

        juce::dsp::FFT fft (order);
        std::vector<float> window ((size_t) n), buffer ((size_t) n * 2);
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (6.283185307179586f * (float) i / (float) n);

        // Ringpuffer der letzten kTimeKernel Spektren (nur bis 10 kHz)
        std::vector<float> ring ((size_t) kTimeKernel * (size_t) numBins, 0.0f);
        std::array<float, kScratch> scratch {};
        constexpr int halfTime = kTimeKernel / 2;
        constexpr int halfFreq = kFreqKernel / 2;
        size_t section = 0;

        for (int64_t t = 0; t < numFrames; ++t)
        {
            if ((t & 255) == 0 && cancelled())
                return {};

            const int64_t start = t * hop;
            for (int i = 0; i < n; ++i)
                buffer[(size_t) i] = monoAt (audio, start + i) * window[(size_t) i];
            std::fill (buffer.begin() + n, buffer.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (buffer.data(), true);
            std::copy (buffer.begin(), buffer.begin() + numBins, ring.begin() + (ptrdiff_t) ((t % kTimeKernel) * numBins));

            // Das mittlere Fenster des Rings auswerten (erste/letzte ~0,1 s der Datei fallen weg)
            const int64_t c = t - halfTime;
            if (t < kTimeKernel - 1)
                continue;
            const float* frame = ring.data() + (size_t) (c % kTimeKernel) * (size_t) numBins;

            double ep = 0.0, eh = 0.0;
            for (int k = 0; k < numBins; ++k)
            {
                for (int j = 0; j < kTimeKernel; ++j)
                    scratch[(size_t) j] = ring[(size_t) j * (size_t) numBins + (size_t) k];
                const float h = median (scratch, kTimeKernel);

                const int k0 = std::max (0, k - halfFreq), k1 = std::min (numBins - 1, k + halfFreq);
                const int count = k1 - k0 + 1;
                std::copy (frame + k0, frame + k1 + 1, scratch.begin());
                const float p = median (scratch, count);

                const float x = frame[k];
                const float h2 = h * h, p2 = p * p;
                const float sum = h2 + p2;
                if (sum <= 1.0e-20f)
                    continue;
                const float mp = p2 / sum;   // weiche Maske: Anteil "Schlag" an diesem Wert
                // Beträge statt Energie: sonst bestimmt allein der lauteste Bereich (Kick, Bass) das Ergebnis
                ep += (double) (mp * x);
                if (k >= tonalMinBin)
                    eh += (double) ((1.0f - mp) * x);
            }

            const int64_t centre = c * hop + n / 2;
            while (section < numSections && centre >= boundaries[section + 1])
                ++section;
            if (section >= numSections)
                break;
            if (centre < boundaries[section])
                continue;
            percussive[section] += ep;
            harmonic[section] += eh;
            ++frameCount[section];
        }

        result.share.assign (numSections, 0.0f);
        result.energy.assign (numSections, 0.0f);
        for (size_t s = 0; s < numSections; ++s)
        {
            const double total = percussive[s] + harmonic[s];
            if (total > 1.0e-12)
                result.share[s] = (float) (percussive[s] / total);
            if (frameCount[s] > 0)
                result.energy[s] = (float) (percussive[s] / frameCount[s]);
        }
        return result;
    }
}
