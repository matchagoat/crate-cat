#include "Resampler.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace dig
{
    namespace
    {
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kStopbandDb = 90.0;
        constexpr double kPassbandHz = 20000.0;

        double besselI0 (double x) noexcept
        {
            double sum = 1.0, term = 1.0;
            const double q = 0.25 * x * x;
            for (int k = 1; k < 64; ++k)
            {
                term *= q / ((double) k * (double) k);
                sum += term;
                if (term < sum * 1.0e-17)
                    break;
            }
            return sum;
        }
    }

    RateConverter::RateConverter (double fromRate, double toRate)
    {
        const auto f = (int64_t) std::llround (fromRate);
        const auto t = (int64_t) std::llround (toRate);
        from = (double) f;
        to = (double) t;
        identity = f <= 0 || t <= 0 || f == t;
        if (identity)
            return;
        const auto g = std::gcd (f, t);
        up = t / g;
        down = f / g;

        // Filter (in Hz): Durchlass bis 20 kHz bzw. 41,7 % der kleineren Rate, Sperrbereich ab deren Nyquist-Grenze
        const double lower = (double) std::min (f, t);
        const double stopHz = 0.5 * lower;
        const double passHz = std::min (kPassbandHz, 0.4167 * lower);
        const double cutoff = 0.5 * (passHz + stopHz) / from;          // normiert auf die Eingangsrate
        const double transition = (stopHz - passHz) / from;
        const double beta = 0.1102 * (kStopbandDb - 8.7);
        const int taps = (int) std::ceil ((kStopbandDb - 7.95) / (14.36 * transition));
        half = std::max (2, (taps + 1) / 2);
        // Beim Hochrechnen liegen die Stützstellen up-mal dichter: Gewichte so skalieren, dass jede Phase Summe 1 hat
        // krumme Raten (z. B. 48001 Hz) ergäben bis zu 48000 Phasen (≈ 50 MB, ~1 s Rechenzeit). Über
        // kMaxPhases wird die Tabelle in kMaxPhases gleichen Schritten (+ 1 für den Rand) angelegt und zwischen den Nachbar-
        // phasen linear interpoliert. Gesamtfehler ≈ −80…−90 dB (gemessen 96001 Hz: Rest −82 dB, glatte Raten −86 dB;
        // 4096 Phasen bringen nichts – der Rest kommt nicht von der Interpolation).
        const int m = 2 * half;
        exactPhases = up <= kMaxPhases;
        phases = exactPhases ? up : kMaxPhases;
        const int64_t rows = exactPhases ? phases : phases + 1;
        table.assign ((size_t) (rows * m), 0.0f);
        const double i0Beta = besselI0 (beta);
        std::vector<double> w ((size_t) m);
        for (int64_t p = 0; p < rows; ++p)
        {
            double sum = 0.0;
            for (int j = 0; j < m; ++j)
            {
                const double d = (double) p / (double) phases + (double) (half - 1 - j);   // Abstand Ausgabe-Zeit − Eingangs-Sample
                const double x = d / (double) half;
                const double window = std::abs (x) >= 1.0 ? 0.0 : besselI0 (beta * std::sqrt (1.0 - x * x)) / i0Beta;
                const double arg = 2.0 * cutoff * d;
                const double sinc = std::abs (arg) < 1.0e-12 ? 1.0 : std::sin (kPi * arg) / (kPi * arg);
                w[(size_t) j] = 2.0 * cutoff * sinc * window;
                sum += w[(size_t) j];
            }
            for (int j = 0; j < m; ++j)
                table[(size_t) (p * m + j)] = (float) (std::abs (sum) > 1.0e-12 ? w[(size_t) j] / sum : 0.0);
        }
    }

    int64_t RateConverter::outputLength (int64_t inputLength) const noexcept
    {
        if (inputLength <= 0)
            return 0;
        return identity ? inputLength : (int64_t) std::llround ((double) inputLength * to / from);
    }

    int64_t RateConverter::firstInput (int64_t outIndex) const noexcept
    {
        return identity ? outIndex : outIndex * down / up - half + 1;
    }

    int64_t RateConverter::lastInput (int64_t outIndex) const noexcept
    {
        return identity ? outIndex : outIndex * down / up + half;
    }

    int64_t RateConverter::outputsCoveredBy (int64_t availableInputEnd) const noexcept
    {
        if (identity)
            return std::max<int64_t> (0, availableInputEnd);
        // lastInput (i) ≤ end − 1  ⟺  floor (i · down / up) ≤ end − 1 − half  ⟺  i < (end − half) · up / down
        const int64_t x = availableInputEnd - half;
        if (x <= 0)
            return 0;
        return (x * up + down - 1) / down;
    }

    void RateConverter::process (const float* window, int64_t windowStart, int64_t windowLength, int64_t inputLength,
                                 float* out, int64_t outFrom, int64_t outTo) const noexcept
    {
        if (outTo <= outFrom)
            return;
        const int64_t validFrom = std::max<int64_t> (0, windowStart);
        const int64_t validTo = std::min (inputLength, windowStart + windowLength);
        const auto at = [&] (int64_t k) { return k >= validFrom && k < validTo ? window[k - windowStart] : 0.0f; };
        if (identity)
        {
            for (int64_t i = outFrom; i < outTo; ++i)
                out[i - outFrom] = at (i);
            return;
        }
        const int m = 2 * half;
        for (int64_t i = outFrom; i < outTo; ++i)
        {
            const int64_t pos = i * down;
            const int64_t base = pos / up;
            const int64_t k0 = base - half + 1;
            float result;
            if (! exactPhases)
            {
                // R1: Gewichte zwischen zwei Tabellen-Phasen interpolieren
                const double fq = (double) (pos % up) * (double) phases / (double) up;
                const auto q = std::min (phases - 1, (int64_t) fq);
                const auto t = (float) (fq - (double) q);
                const float* w0 = table.data() + (size_t) (q * m);
                const float* w1 = w0 + m;
                double s = 0.0;
                for (int j = 0; j < m; ++j)
                    s += (double) (w0[j] + t * (w1[j] - w0[j])) * (double) at (k0 + j);
                out[i - outFrom] = (float) s;
                continue;
            }
            const float* w = table.data() + (size_t) ((pos % up) * m);
            if (k0 >= validFrom && k0 + m <= validTo)
            {
                // Normalfall: alle Stützstellen im Fenster – 4 Teilsummen, damit der Compiler vektorisieren kann
                const float* x = window + (k0 - windowStart);
                float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
                int j = 0;
                for (; j + 4 <= m; j += 4)
                {
                    s0 += w[j] * x[j];
                    s1 += w[j + 1] * x[j + 1];
                    s2 += w[j + 2] * x[j + 2];
                    s3 += w[j + 3] * x[j + 3];
                }
                for (; j < m; ++j)
                    s0 += w[j] * x[j];
                result = (s0 + s1) + (s2 + s3);
            }
            else
            {
                double s = 0.0;   // Rand der Datei
                for (int j = 0; j < m; ++j)
                    s += (double) w[j] * (double) at (k0 + j);
                result = (float) s;
            }
            out[i - outFrom] = result;
        }
    }

    std::vector<float> RateConverter::process (const std::vector<float>& input) const
    {
        const auto n = (int64_t) input.size();
        std::vector<float> out ((size_t) outputLength (n));
        process (input.data(), 0, n, n, out.data(), 0, (int64_t) out.size());
        return out;
    }
}
