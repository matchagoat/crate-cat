#pragma once

#include <algorithm>
#include <array>
#include <cmath>

// Tilt-EQ („dark ↔ bright“): kippt den ganzen Klang um einen Drehpunkt bei 800 Hz.
//   tilt = -1: Tiefen +6 dB, Höhen -6 dB (dunkel) · tilt = 0: exakt neutral · tilt = +1: umgekehrt (hell)
// Aufbau: ein Filter 1. Ordnung mit Nullstelle und Polstelle symmetrisch um den Drehpunkt
//   H(s) = G · (s + w0/G) / (s + w0·G),  G = Höhen-Verstärkung  ->  Tiefen 1/G, bei 800 Hz genau 0 dB,
// digital per bilinearer Transformation (Drehpunkt vorverzerrt, damit er exakt bei 800 Hz bleibt).
// Echtzeit-sicher: keine Allokation; der Tilt-Wert gleitet über ~20 ms (kein Knacksen bei Sprüngen / Automation).
// In der Mitte wird das Signal unverändert durchgereicht (bitgenau).
namespace dig
{
    class TiltEq
    {
    public:
        static constexpr int kMaxChannels = 2;
        static constexpr double kPivotHz = 800.0;
        static constexpr double kMaxDb = 6.0;

        void prepare (double sampleRate) noexcept
        {
            sr = sampleRate > 0.0 ? sampleRate : 44100.0;
            k = (float) std::tan (3.141592653589793 * kPivotHz / sr);
            rampSamples = std::max (1, (int) (0.02 * sr));
            current = target;
            rampStep = 0.0f;
            rampLeft = 0;
            updateCoefficients();
            reset();
        }

        void reset() noexcept
        {
            x1.fill (0.0f);
            y1.fill (0.0f);
        }

        // -1 … +1 (wird begrenzt)
        void setTilt (float newTilt) noexcept
        {
            newTilt = std::clamp (newTilt, -1.0f, 1.0f);
            if (std::abs (newTilt - target) > 0.0f)
            {
                target = newTilt;
                rampStep = (target - current) / (float) rampSamples;
                rampLeft = rampSamples;
            }
        }

        float getTilt() const noexcept { return target; }

        void process (float* const* channels, int numChannels, int startSample, int numSamples) noexcept
        {
            numChannels = std::min (numChannels, kMaxChannels);
            int i = 0;
            while (i < numSamples)
            {
                // Während des Gleitens alle 16 Samples neue Koeffizienten
                int chunk = numSamples - i;
                if (rampLeft > 0)
                {
                    chunk = std::min ({ chunk, 16, rampLeft });
                    rampLeft -= chunk;
                    current = rampLeft == 0 ? target : current + rampStep * (float) chunk;
                    updateCoefficients();
                }
                const bool neutral = rampLeft == 0 && ! (std::abs (current) > 0.0f);

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    float* data = channels[ch] + startSample + i;
                    float& px = x1[(size_t) ch];
                    float& py = y1[(size_t) ch];
                    if (neutral)
                    {
                        if (chunk > 0)
                            px = py = data[chunk - 1];   // Zustand mitführen, damit das Einschalten sauber ist
                        continue;
                    }
                    for (int n = 0; n < chunk; ++n)
                    {
                        const float x = data[n];
                        const float y = b0 * x + b1 * px - a1 * py;
                        px = x;
                        py = y;
                        data[n] = y;
                    }
                }
                i += chunk;
            }
        }

        // Theoretischer Betragsgang beim aktuellen Ziel-Tilt (für Tests und eine spätere Anzeige), in dB.
        double responseDb (double hz) const noexcept
        {
            const auto c = coefficientsFor (target);
            const double w = 2.0 * 3.141592653589793 * hz / sr;
            const double cr = std::cos (w), si = std::sin (w);
            const double numRe = c[0] + c[1] * cr, numIm = -c[1] * si;
            const double denRe = 1.0 + c[2] * cr, denIm = -c[2] * si;
            return 10.0 * std::log10 ((numRe * numRe + numIm * numIm) / (denRe * denRe + denIm * denIm));
        }

    private:
        // { b0, b1, a1 } für y = b0·x + b1·x[n-1] - a1·y[n-1]
        std::array<float, 3> coefficientsFor (float tilt) const noexcept
        {
            const float g = std::pow (10.0f, (float) kMaxDb * tilt / 20.0f);   // Höhen-Verstärkung
            const float norm = 1.0f / (1.0f + k * g);
            return { (g + k) * norm, (k - g) * norm, (k * g - 1.0f) * norm };
        }

        void updateCoefficients() noexcept
        {
            const auto c = coefficientsFor (current);
            b0 = c[0];
            b1 = c[1];
            a1 = c[2];
        }

        double sr = 44100.0;
        float k = 0.057f;
        int rampSamples = 882;
        float target = 0.0f, current = 0.0f, rampStep = 0.0f;
        int rampLeft = 0;
        float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f;
        std::array<float, kMaxChannels> x1 {}, y1 {};
    };
}
