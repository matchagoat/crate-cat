#include "Loudness.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace dig::loudness
{
    namespace
    {
        // Biquad (Direct Form II transposed), Koeffizienten schon durch a0 geteilt
        struct Biquad
        {
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
            double z1 = 0, z2 = 0;
            double process (double x) noexcept
            {
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                return y;
            }
        };

        // K-Filter nach BS.1770 für beliebige Abtastraten (Formeln wie in libebur128)
        void makeKFilter (double fs, Biquad& shelf, Biquad& highpass) noexcept
        {
            constexpr double pi = 3.14159265358979323846;
            {
                const double f0 = 1681.974450955533, gainDb = 3.999843853973347, q = 0.7071752369554196;
                const double k = std::tan (pi * f0 / fs);
                const double vh = std::pow (10.0, gainDb / 20.0);
                const double vb = std::pow (vh, 0.4996667741545416);
                const double a0 = 1.0 + k / q + k * k;
                shelf.b0 = (vh + vb * k / q + k * k) / a0;
                shelf.b1 = 2.0 * (k * k - vh) / a0;
                shelf.b2 = (vh - vb * k / q + k * k) / a0;
                shelf.a1 = 2.0 * (k * k - 1.0) / a0;
                shelf.a2 = (1.0 - k / q + k * k) / a0;
            }
            {
                const double f0 = 38.13547087602444, q = 0.5003270373238773;
                const double k = std::tan (pi * f0 / fs);
                const double a0 = 1.0 + k / q + k * k;
                highpass.b0 = 1.0;
                highpass.b1 = -2.0;
                highpass.b2 = 1.0;
                highpass.a1 = 2.0 * (k * k - 1.0) / a0;
                highpass.a2 = (1.0 - k / q + k * k) / a0;
            }
        }

        double toLufs (double meanSquare) noexcept
        {
            return meanSquare > 0.0 ? -0.691 + 10.0 * std::log10 (meanSquare) : -1000.0;
        }
    }

    Result measure (const AudioData& audio, const std::function<bool()>& shouldCancel)
    {
        Result result;
        const double fs = audio.sampleRate;
        const int64_t n = audio.numFrames;
        if (! isUsableSampleRate (fs) || n <= 0 || (int64_t) audio.left.size() < n || (audio.isStereo() && (int64_t) audio.right.size() < n))
            return result;

        // Gefilterte Quadrate in 100-ms-Stücken summieren; ein 400-ms-Block = 4 Stücke (75 % Überlappung)
        const int64_t step = std::max<int64_t> (1, (int64_t) std::llround (fs * 0.1));
        std::vector<double> stepSums;
        stepSums.reserve ((size_t) (n / step + 1));

        Biquad shelfL, hpL, shelfR, hpR;
        makeKFilter (fs, shelfL, hpL);
        makeKFilter (fs, shelfR, hpR);
        const bool stereo = audio.isStereo();
        float peak = 0.0f;
        double sum = 0.0;
        int64_t inStep = 0;
        for (int64_t i = 0; i < n; ++i)
        {
            if ((i & 0xffff) == 0 && shouldCancel && shouldCancel())
                return {};
            const float l = audio.left[(size_t) i];
            peak = std::max (peak, std::abs (l));
            const double yl = hpL.process (shelfL.process ((double) l));
            if (stereo)
            {
                const float r = audio.right[(size_t) i];
                peak = std::max (peak, std::abs (r));
                const double yr = hpR.process (shelfR.process ((double) r));
                sum += yl * yl + yr * yr;
            }
            else
                sum += 2.0 * yl * yl;   // Mono auf beiden Seiten
            if (++inStep == step)
            {
                stepSums.push_back (sum);
                sum = 0.0;
                inStep = 0;
            }
        }
        result.peak = peak;

        // Blöcke: Mittel der Quadrate über 4 Stücke (Summe beider Kanäle mit Gewicht 1)
        std::vector<double> blocks;
        for (size_t s = 0; s + 4 <= stepSums.size(); ++s)
            blocks.push_back ((stepSums[s] + stepSums[s + 1] + stepSums[s + 2] + stepSums[s + 3]) / (double) (4 * step));
        if (blocks.empty())
            return result;   // kürzer als 400 ms

        const auto gatedMean = [&blocks] (double thresholdLufs)
        {
            double total = 0.0;
            int count = 0;
            for (const double z : blocks)
                if (toLufs (z) > thresholdLufs)
                {
                    total += z;
                    ++count;
                }
            return count > 0 ? total / count : 0.0;
        };
        const double absolute = gatedMean (kSilentLufs);
        if (absolute <= 0.0)
            return result;   // still
        const double relative = toLufs (absolute) - 10.0;
        const double gated = gatedMean (std::max (relative, kSilentLufs));
        result.lufs = std::max (toLufs (gated > 0.0 ? gated : absolute), kSilentLufs + 0.01);
        return result;
    }

    float gainFor (const Result& r) noexcept
    {
        if (! r.valid())
            return 1.0f;
        double db = std::clamp (kTargetLufs - r.lufs, -kMaxCutDb, kMaxBoostDb);
        if (db > 0.0 && r.peak > 0.0f)
        {
            // Anheben nur bis die Spitzen an −1 dBFS stoßen; wer schon drüber ist, bleibt bei 0 dB (nicht leiser)
            const double headroomDb = 20.0 * std::log10 (kPeakCeiling / (double) r.peak);
            db = std::max (0.0, std::min (db, headroomDb));
        }
        return (float) std::pow (10.0, db / 20.0);
    }
}
