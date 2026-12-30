#include "StemSpectrum.h"

#include <cmath>

namespace dig
{
    namespace
    {
        // „reflect“ wie PyTorch: Rand wird gespiegelt, ohne den Randwert zu wiederholen (x[-1] = x[1])
        inline int reflectIndex (int i, int n) noexcept
        {
            while (i < 0 || i >= n)
                i = i < 0 ? -i : 2 * (n - 1) - i;
            return i;
        }
    }

    StemSpectrum::StemSpectrum()
        : window ((size_t) kNfft), padded ((size_t) kPadded), centred ((size_t) kCentred), buffer ((size_t) kNfft * 2),
          ola ((size_t) kOlaLength), envelope ((size_t) kOlaLength, 0.0f)
    {
        // Hann, „periodisch“ (PyTorch-Standard)
        for (int n = 0; n < kNfft; ++n)
            window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * n / kNfft));

        // Fensterquadrat-Summe aller 340 Frames (iSTFT teilt dadurch)
        for (int t = 0; t < kAllFrames; ++t)
            for (int n = 0; n < kNfft; ++n)
                envelope[(size_t) (t * kHop + n)] += window[(size_t) n] * window[(size_t) n];

        // Skalierung der inversen FFT der jeweiligen Plattform bestimmen: nur DC = 1 muss überall 1 ergeben
        std::fill (buffer.begin(), buffer.end(), 0.0f);
        buffer[0] = 1.0f;
        fft.performRealOnlyInverseTransform (buffer.data());
        inverseScale = std::abs (buffer[0]) > 0.0f ? 1.0f / buffer[0] : 1.0f;
    }

    void StemSpectrum::forward (const float* x, float* re, float* im)
    {
        // 1) Demucs-Polster: links 1536, rechts 1536 + Auffüllen auf volle Frames (beides gespiegelt)
        for (int i = 0; i < kPadded; ++i)
            padded[(size_t) i] = x[reflectIndex (i - kPad, kSegment)];
        // 2) center = True: nochmal je 2048 gespiegelt
        for (int i = 0; i < kCentred; ++i)
            centred[(size_t) i] = padded[(size_t) reflectIndex (i - kNfft / 2, kPadded)];

        // 3) Frames 2 … 337 (Demucs verwirft die ersten zwei und die letzten zwei)
        const float scale = 1.0f / std::sqrt ((float) kNfft);   // normalized = True
        for (int t = 0; t < kFrames; ++t)
        {
            const float* frame = centred.data() + (size_t) (t + 2) * kHop;
            for (int n = 0; n < kNfft; ++n)
                buffer[(size_t) n] = frame[n] * window[(size_t) n];
            std::fill (buffer.begin() + kNfft, buffer.end(), 0.0f);
            fft.performRealOnlyForwardTransform (buffer.data(), true);
            for (int k = 0; k < kBins; ++k)
            {
                re[(size_t) k * kFrames + (size_t) t] = buffer[(size_t) (2 * k)] * scale;
                im[(size_t) k * kFrames + (size_t) t] = buffer[(size_t) (2 * k + 1)] * scale;
            }
        }
    }

    void StemSpectrum::inverse (const float* re, const float* im, float* out)
    {
        std::fill (ola.begin(), ola.end(), 0.0f);
        const float scale = inverseScale / std::sqrt ((float) kNfft);   // normalized = True
        for (int t = 0; t < kFrames; ++t)
        {
            for (int k = 0; k < kBins; ++k)
            {
                buffer[(size_t) (2 * k)] = re[(size_t) k * kFrames + (size_t) t];
                buffer[(size_t) (2 * k + 1)] = im[(size_t) k * kFrames + (size_t) t];
            }
            // Nyquist = 0 (Demucs hängt ein leeres Bin an); DC/Nyquist ohne Imaginärteil (reelles Signal)
            buffer[1] = 0.0f;
            buffer[(size_t) (2 * kBins)] = 0.0f;
            buffer[(size_t) (2 * kBins + 1)] = 0.0f;
            std::fill (buffer.begin() + 2 * kBins + 2, buffer.end(), 0.0f);
            fft.performRealOnlyInverseTransform (buffer.data());

            const size_t start = (size_t) (t + 2) * kHop;   // je zwei leere Frames vorn/hinten (Demucs)
            for (int n = 0; n < kNfft; ++n)
                ola[start + (size_t) n] += buffer[(size_t) n] * scale * window[(size_t) n];
        }

        // center = True schneidet 2048 vorn ab, Demucs danach nochmal 1536
        const size_t offset = (size_t) (kNfft / 2 + kPad);
        for (int n = 0; n < kSegment; ++n)
        {
            const float e = envelope[offset + (size_t) n];
            out[n] = e > 1.0e-11f ? ola[offset + (size_t) n] / e : 0.0f;
        }
    }
}
