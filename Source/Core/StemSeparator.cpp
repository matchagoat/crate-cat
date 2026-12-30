#include "StemSeparator.h"
#include "StemSpectrum.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace dig
{
    const char* stemName (int stem) noexcept
    {
        switch (stem)
        {
            case kStemVox:   return "VOX";
            case kStemDrums: return "DRUMS";
            case kStemBass:  return "BASS";
            case kStemMusic: return "MUSIC";
            default:         return "";
        }
    }

    //==============================================================================
    void StemAudio::allocate (double rate, int64_t frames, bool stereo)
    {
        sampleRate = rate;
        numFrames = std::max<int64_t> (0, frames);
        const auto blocks = (size_t) numScaleBlocks (numFrames);
        left.assign ((size_t) numFrames, 0);
        leftScale.assign (blocks, 0.0f);
        right.assign (stereo ? (size_t) numFrames : 0, 0);
        rightScale.assign (stereo ? blocks : 0, 0.0f);
    }

    void StemAudio::setBlock (int channel, int64_t block, const float* values, int64_t count) noexcept
    {
        auto& data = channel == 1 && isStereo() ? right : left;
        auto& scales = channel == 1 && isStereo() ? rightScale : leftScale;
        const int64_t from = block << kScaleShift;
        count = std::min (count, numFrames - from);
        if (block < 0 || (size_t) block >= scales.size() || count <= 0)
            return;
        float peak = 0.0f;
        for (int64_t i = 0; i < count; ++i)
            peak = std::max (peak, std::abs (values[i]));
        const float scale = peak > 0.0f && std::isfinite (peak) ? peak / 32767.0f : 0.0f;
        const float inv = scale > 0.0f ? 1.0f / scale : 0.0f;
        int16_t* dst = data.data() + from;
        for (int64_t i = 0; i < count; ++i)
        {
            const float q = values[i] * inv;
            dst[i] = (int16_t) (q >= 32767.0f ? 32767 : (q <= -32767.0f ? -32767 : (int) std::lrint (q)));
        }
        scales[(size_t) block] = scale;
    }

    AudioData StemAudio::toFloat (int64_t from, int64_t to) const
    {
        AudioData out;
        out.sampleRate = sampleRate;
        to = to < 0 ? numFrames : std::min (to, numFrames);
        from = std::clamp<int64_t> (from, 0, to);
        out.numFrames = to - from;
        out.left.resize ((size_t) out.numFrames);
        if (isStereo())
            out.right.resize ((size_t) out.numFrames);
        for (int64_t i = from; i < to; ++i)
        {
            out.left[(size_t) (i - from)] = sample (0, i);
            if (isStereo())
                out.right[(size_t) (i - from)] = sample (1, i);
        }
        return out;
    }

    StemAudio StemAudio::fromFloat (const AudioData& audio)
    {
        StemAudio out;
        const auto frames = std::min<int64_t> (audio.numFrames, (int64_t) audio.left.size());
        out.allocate (audio.sampleRate, frames, audio.isStereo() && (int64_t) audio.right.size() >= frames);
        for (int c = 0; c < (out.isStereo() ? 2 : 1); ++c)
        {
            const auto& src = c == 0 ? audio.left : audio.right;
            for (int64_t b = 0; b < numScaleBlocks (frames); ++b)
                out.setBlock (c, b, src.data() + (b << kScaleShift), std::min (kScaleBlock, frames - (b << kScaleShift)));
        }
        return out;
    }

    //==============================================================================
    void StemSet::initBlocks (int64_t framesPerBlock)
    {
        const int64_t frames = stems[0].numFrames;
        blockFrames = std::max<int64_t> (1, framesPerBlock);
        numBlocks = frames > 0 ? (int) ((frames + blockFrames - 1) / blockFrames) : 0;
        blockReady = std::make_unique<std::atomic<uint8_t>[]> ((size_t) std::max (1, numBlocks));
        for (int b = 0; b < numBlocks; ++b)
            blockReady[(size_t) b].store (0, std::memory_order_relaxed);
        readyBlocks.store (0);
    }

    void StemSet::markBlockReady (int block) noexcept
    {
        if (block < 0 || block >= numBlocks)
            return;
        if (blockReady[(size_t) block].exchange (1, std::memory_order_acq_rel) == 0)
            readyBlocks.fetch_add (1, std::memory_order_acq_rel);
    }

    bool StemSet::isRangeReady (int64_t fromFrame, int64_t toFrame) const noexcept
    {
        if (numBlocks == 0)
            return true;
        const int64_t frames = stems[0].numFrames;
        fromFrame = std::clamp<int64_t> (fromFrame, 0, frames);
        toFrame = std::clamp<int64_t> (toFrame, 0, frames);
        if (toFrame <= fromFrame)
            return true;
        const int first = (int) (fromFrame / blockFrames);
        const int last = (int) std::min<int64_t> (numBlocks - 1, (toFrame - 1) / blockFrames);
        for (int b = first; b <= last; ++b)
            if (blockReady[(size_t) b].load (std::memory_order_acquire) == 0)
                return false;
        return true;
    }

    bool StemSet::isComplete() const noexcept
    {
        return numBlocks == 0 || readyBlocks.load (std::memory_order_acquire) >= numBlocks;
    }

    double StemSet::readyFraction() const noexcept
    {
        return numBlocks == 0 ? 1.0 : (double) readyBlocks.load (std::memory_order_acquire) / (double) numBlocks;
    }

    bool stemsReadyForChops (const StemSet& set, const ChopSet& chops, double sampleRate) noexcept
    {
        if (set.isComplete())
            return true;
        const auto margin = (int64_t) std::ceil (kStemChopMarginSeconds * sampleRate);
        for (const auto& c : chops)
            if (c.length > 0 && ! set.isRangeReady (c.start - margin, c.end() + margin))
                return false;
        return true;
    }

    int chopHasVocals (const StemSet& set, const ChopRegion& chop) noexcept
    {
        const int64_t frames = set.stems[0].numFrames;
        const int64_t from = std::clamp<int64_t> (chop.start, 0, frames);
        const int64_t to = std::clamp<int64_t> (chop.end(), 0, frames);
        if (to <= from)
            return 0;
        if (! set.isRangeReady (from, to))
            return -1;
        std::array<double, kNumStems> power {};
        for (int st = 0; st < kNumStems; ++st)
        {
            const auto& a = set.stems[(size_t) st];
            if ((int64_t) a.left.size() < to || (a.isStereo() && (int64_t) a.right.size() < to))
                return 0;
            double sum = 0.0;
            for (int64_t i = from; i < to; ++i)
            {
                const double l = a.sample (0, i);
                const double r = a.sample (1, i);
                sum += 0.5 * (l * l + r * r);
            }
            power[(size_t) st] = sum / (double) (to - from);
        }
        const double total = power[0] + power[1] + power[2] + power[3];
        if (total <= 1.0e-12 || power[kStemVox] < kVoxTagShare * total)
            return 0;
        if (set.mixPower > 0.0 && power[kStemVox] < set.mixPower * std::pow (10.0, kVoxTagLevelDb / 10.0))
            return 0;
        return 1;
    }

    double mixPowerOf (const AudioData& audio) noexcept
    {
        const auto n = std::min<int64_t> (audio.numFrames, (int64_t) audio.left.size());
        if (n <= 0)
            return 0.0;
        const bool stereo = audio.isStereo() && (int64_t) audio.right.size() >= n;
        double sum = 0.0, sumSq = 0.0;
        for (int64_t i = 0; i < n; ++i)
        {
            const double l = audio.left[(size_t) i];
            const double m = stereo ? 0.5 * (l + (double) audio.right[(size_t) i]) : l;
            sum += m;
            sumSq += m * m;
        }
        const double mean = sum / (double) n;
        return std::max (0.0, sumSq / (double) n - mean * mean);
    }

    double stemShare (const StemSet& set, int stem) noexcept
    {
        if (stem < 0 || stem >= kNumStems)
            return 0.0;
        std::array<double, kNumStems> power {};
        for (int st = 0; st < kNumStems; ++st)
        {
            const auto& a = set.stems[(size_t) st];
            double sum = 0.0;
            for (int c = 0; c < (a.isStereo() ? 2 : 1); ++c)
                for (int64_t i = 0; i < a.numFrames; ++i)
                {
                    const double v = a.sample (c, i);
                    sum += v * v;
                }
            power[(size_t) st] = sum / (double) std::max<size_t> (1, a.left.size() + a.right.size());
        }
        const double total = power[0] + power[1] + power[2] + power[3];
        return total > 1.0e-12 ? power[(size_t) stem] / total : 0.0;
    }

    //==============================================================================
    namespace
    {
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kTaps = 32.0;   // Stützstellen je Seite (bei voller Bandbreite)

        double cutoffFor (double fromRate, double toRate) noexcept { return 0.97 * std::min (1.0, toRate / fromRate); }
    }

    double resampleReach (double fromRate, double toRate) noexcept
    {
        if (fromRate <= 0.0 || toRate <= 0.0 || std::abs (fromRate - toRate) < 1.0e-9)
            return 0.0;
        return kTaps / cutoffFor (fromRate, toRate) + 1.0;
    }

    void resampleRange (const float* input, int64_t inputLength, double fromRate, double toRate,
                        float* out, int64_t outFrom, int64_t outTo)
    {
        resampleRangeWindow (input, 0, inputLength, inputLength, fromRate, toRate, out, outFrom, outTo);
    }

    void resampleRangeWindow (const float* window, int64_t windowStart, int64_t windowLength, int64_t inputLength,
                              double fromRate, double toRate, float* out, int64_t outFrom, int64_t outTo)
    {
        if (outTo <= outFrom)
            return;
        if (window == nullptr || inputLength <= 0 || fromRate <= 0.0 || toRate <= 0.0)
        {
            std::fill (out, out + (outTo - outFrom), 0.0f);
            return;
        }
        // Gelesen wird nur innerhalb des Fensters (der Aufrufer legt es so, dass alles Nötige drin ist)
        const int64_t validFrom = std::max<int64_t> (0, windowStart);
        const int64_t validTo = std::min (inputLength, windowStart + windowLength);
        if (std::abs (fromRate - toRate) < 1.0e-9)
        {
            for (int64_t i = outFrom; i < outTo; ++i)
                out[i - outFrom] = i >= validFrom && i < validTo ? window[i - windowStart] : 0.0f;
            return;
        }

        const double step = fromRate / toRate;                       // Eingangs-Samples pro Ausgangs-Sample
        const double cutoff = cutoffFor (fromRate, toRate);
        const double halfWidth = kTaps / cutoff;                     // in Eingangs-Samples
        for (int64_t i = outFrom; i < outTo; ++i)
        {
            const double t = (double) i * step;
            const auto first = std::max<int64_t> (validFrom, (int64_t) std::ceil (t - halfWidth));
            const auto last = std::min<int64_t> (validTo - 1, (int64_t) std::floor (t + halfWidth));
            double sum = 0.0;
            for (int64_t k = first; k <= last; ++k)
            {
                const double d = t - (double) k;
                const double u = d / halfWidth;                      // −1 … 1
                const double w = 0.42 + 0.5 * std::cos (kPi * u) + 0.08 * std::cos (2.0 * kPi * u);   // Blackman
                const double x = kPi * cutoff * d;
                const double sinc = std::abs (x) < 1.0e-12 ? 1.0 : std::sin (x) / x;
                sum += window[k - windowStart] * cutoff * sinc * w;
            }
            out[i - outFrom] = (float) sum;
        }
    }

    std::vector<float> resample (const std::vector<float>& input, double fromRate, double toRate, int64_t outputLength)
    {
        std::vector<float> out ((size_t) std::max<int64_t> (0, outputLength), 0.0f);
        if (! input.empty() && ! out.empty())
            resampleRange (input.data(), (int64_t) input.size(), fromRate, toRate, out.data(), 0, (int64_t) out.size());
        return out;
    }

    //==============================================================================
    std::shared_ptr<StemSet> separateStems (const AudioData& audio, StemModel& model, const StemCallbacks& callbacks,
                                            std::string& error)
    {
        // Auf jedem Weg hinaus (auch Abbruch/Fehler): Rechen-Zwischenspeicher des Netzes zurück ans System
        struct ScratchRelease { StemModel& m; ~ScratchRelease() { m.releaseScratch(); } } scratchRelease { model };

        error.clear();
        const auto cancelled = [&callbacks] { return callbacks.shouldCancel != nullptr && callbacks.shouldCancel(); };
        const auto report = [&callbacks] (double f) { if (callbacks.progress != nullptr) callbacks.progress (f); };
        if (audio.numFrames <= 0 || audio.left.empty() || audio.sampleRate <= 0.0)
        {
            error = "empty record";
            return nullptr;
        }

        const auto started = std::chrono::steady_clock::now();
        constexpr double kModelRate = 44100.0;
        constexpr int L = StemSpectrum::kSegment;
        constexpr int F = StemSpectrum::kBins;
        constexpr int T = StemSpectrum::kFrames;
        constexpr size_t kPlane = (size_t) F * T;
        const double rate = audio.sampleRate;
        const double ratio = rate / kModelRate;   // Frames der Platte je Frame bei 44,1 kHz
        const bool stereo = audio.isStereo();
        const bool sameRate = std::abs (rate - kModelRate) < 1.0e-9;

        // 1) Stereo bei 44,1 kHz
        const auto n = sameRate ? audio.numFrames : (int64_t) std::llround ((double) audio.numFrames / ratio);
        const auto& rightIn = stereo ? audio.right : audio.left;
        std::array<std::vector<float>, 2> x { resample (audio.left, rate, kModelRate, n), resample (rightIn, rate, kModelRate, n) };
        if (cancelled())
            return nullptr;

        // 2) Normieren wie Demucs: Mittelwert/Streuung des Mono-Mixes
        double sum = 0.0, sumSq = 0.0;
        for (int64_t i = 0; i < n; ++i)
        {
            const double m = 0.5 * ((double) x[0][(size_t) i] + (double) x[1][(size_t) i]);
            sum += m;
            sumSq += m * m;
        }
        const double mean = sum / (double) n;
        const double stdDev = std::sqrt (std::max (0.0, sumSq / (double) n - mean * mean));
        const double scale = stdDev > 1.0e-8 ? 1.0 / stdDev : 1.0;   // Stille: nicht durch 0 teilen
        for (auto& ch : x)
            for (auto& v : ch)
                v = (float) ((v - mean) * scale);

        // 3) Abschnitte à 7,8 s, 25 % Überlappung, Dreiecks-Gewichte.
        //    Block k (bei 44,1 kHz) = [k·stride, (k+1)·stride) wird nur von den Abschnitten k−1 und k berührt.
        const int stride = (int) (0.75 * L);
        int numSegments = 1;
        while ((int64_t) (numSegments - 1) * stride + L < n)
            ++numSegments;
        const auto blockStart44 = [&] (int k) { return (int64_t) k * stride; };
        const auto blockEnd44 = [&] (int k) { return k == numSegments - 1 ? n : (int64_t) (k + 1) * stride; };

        std::vector<float> weight ((size_t) L);
        for (int i = 0; i < L; ++i)
            weight[(size_t) i] = (float) (i < L / 2 ? i + 1 : L - i) / (float) (L / 2);

        // 4) Ergebnis anlegen (Reihenfolge des Netzes: drums, bass, other, vocals -> DRUMS, BASS, MUSIC, VOX).
        //    16 bit je Sample mit Skala je Block.
        constexpr int kTarget[4] = { kStemDrums, kStemBass, kStemMusic, kStemVox };
        auto result = std::make_shared<StemSet>();
        for (auto& stem : result->stems)
            stem.allocate (rate, audio.numFrames, stereo);
        // Fertig-Meldung in Blöcken à 32768 Frames (≈ 0,7 s; feiner als die Abschnitte: Chop-Stellen sind früher nutzbar).
        // Gleich den Skalen-Blöcken der 16-bit-Stems: ein Block wird am Stück geschrieben, mit seiner eigenen Spitze.
        const auto outBlock = StemAudio::kScaleBlock;
        result->initBlocks (outBlock);
        result->recordId = callbacks.recordId;
        result->mixPower = mixPowerOf (audio);

        // Summen bei 44,1 kHz je Block k (8 Spuren: Quelle × Kanal) – nur für Blöcke, an denen gerade gerechnet wird
        // bzw. deren Ergebnis noch gebraucht wird (kein voller float-Satz neben den 16-bit-Stems)
        std::vector<std::vector<float>> chunks ((size_t) numSegments);
        const auto chunkLength = [&] (int k) { return blockEnd44 (k) - blockStart44 (k); };
        const auto chunkTrack = [&] (int k, int track) -> float*
        {
            auto& c = chunks[(size_t) k];
            if (c.empty())
                c.assign ((size_t) (8 * chunkLength (k)), 0.0f);
            return c.data() + (size_t) track * (size_t) chunkLength (k);
        };
        // Dreiecks-Gewichte, die an Stelle g (bei 44,1 kHz) zusammenkommen – aus den Abschnitten k−1 und k
        const auto weightAt = [&] (int k, int64_t g)
        {
            float total = 0.0f;
            for (int s = std::max (0, k - 1); s <= k; ++s)
            {
                const int64_t start = (int64_t) s * stride;
                if (g >= start && g < start + std::min<int64_t> (L, n - start))
                    total += weight[(size_t) (g - start)];
            }
            return total;
        };
        if (callbacks.started != nullptr)
            callbacks.started (result);

        std::vector<uint8_t> segDone ((size_t) numSegments, 0), final44 ((size_t) numSegments, 0),
            outDone ((size_t) result->getNumBlocks(), 0);
        const double reach = sameRate ? 0.0 : resampleReach (kModelRate, rate);
        const auto block44Of = [&] (double t44)
        {
            return (int) std::clamp<int64_t> ((int64_t) std::floor (t44 / stride), 0, numSegments - 1);
        };

        // Welche Blöcke bei 44,1 kHz braucht der Bereich [from, to) der Platte (inkl. Rand für die Umrechnung)?
        // Gerechnet über die ganzen Ausgabe-Blöcke, denn fertig gemeldet wird blockweise.
        const auto sourceBlocks = [&] (int64_t from, int64_t to)
        {
            from = (std::clamp<int64_t> (from, 0, audio.numFrames - 1) / outBlock) * outBlock;
            to = std::min<int64_t> (audio.numFrames, (std::clamp<int64_t> (to, from + 1, audio.numFrames) + outBlock - 1) / outBlock * outBlock);
            return std::pair<int, int> (block44Of ((double) from / ratio - reach), block44Of ((double) (to - 1) / ratio + reach));
        };
        // Wie viele noch nicht geschriebene Ausgabe-Blöcke brauchen Block k? (0 + endgültig = Speicher frei)
        std::vector<int> neededBy ((size_t) numSegments, 0);
        for (int b = 0; b < result->getNumBlocks(); ++b)
        {
            const int64_t from = (int64_t) b * outBlock;
            const auto [kA, kB] = sourceBlocks (from, std::min<int64_t> (audio.numFrames, from + outBlock));
            for (int k = kA; k <= kB; ++k)
                ++neededBy[(size_t) k];
        }
        // Spur track bei 44,1 kHz, Stellen [from, to) zusammenhängend nach dst (über Blockgrenzen hinweg)
        const auto gather = [&] (int track, int64_t from, int64_t to, float* dst)
        {
            for (int64_t g = from; g < to;)
            {
                const int k = block44Of ((double) g);
                const int64_t end = std::min (to, blockEnd44 (k));
                const float* src = chunks[(size_t) k].data() + (size_t) track * (size_t) chunkLength (k) + (g - blockStart44 (k));
                std::copy (src, src + (end - g), dst + (g - from));
                g = end;
            }
        };

        // Nächster Abschnitt: zuerst die unter den Chops (Pad 1 … 7, mit Rand), dann der Reihe nach
        const auto marginFrames = (int64_t) std::ceil (kStemChopMarginSeconds * rate);
        const auto pickNext = [&]() -> int
        {
            if (callbacks.priority != nullptr)
            {
                const auto chops = callbacks.priority();
                for (const auto& c : chops)
                {
                    if (c.length <= 0)
                        continue;
                    const auto [kA, kB] = sourceBlocks (c.start - marginFrames, c.end() + marginFrames);
                    for (int s = std::max (0, kA - 1); s <= kB; ++s)   // Block k braucht die Abschnitte k−1 und k
                        if (segDone[(size_t) s] == 0)
                            return s;
                }
            }
            for (int s = 0; s < numSegments; ++s)
                if (segDone[(size_t) s] == 0)
                    return s;
            return 0;
        };

        std::vector<float> mix ((size_t) 2 * L), mag (4 * kPlane), specOut (16 * kPlane), timeOut ((size_t) 8 * L), wave ((size_t) L);
        std::vector<float> tmp, mono, window;
        StemSpectrum spectrum;

        for (int done = 0; done < numSegments; ++done)
        {
            if (cancelled())
                return nullptr;
            const int s = pickNext();
            const int64_t start = (int64_t) s * stride;
            const int valid = (int) std::min<int64_t> (L, n - start);
            for (int c = 0; c < 2; ++c)
            {
                float* dst = mix.data() + (size_t) c * L;
                std::copy_n (x[(size_t) c].data() + start, valid, dst);
                std::fill (dst + valid, dst + L, 0.0f);
                spectrum.forward (dst, mag.data() + (size_t) (2 * c) * kPlane, mag.data() + (size_t) (2 * c + 1) * kPlane);
            }
            if (! model.run (mix.data(), mag.data(), specOut.data(), timeOut.data(), error))
                return nullptr;

            // Abschnitt s liegt in Block s und (mit dem letzten Viertel) in Block s + 1
            const int inFirst = (int) std::min<int64_t> (valid, blockEnd44 (s) - start);
            for (int src = 0; src < 4; ++src)
                for (int c = 0; c < 2; ++c)
                {
                    const float* re = specOut.data() + (size_t) (src * 4 + 2 * c) * kPlane;
                    const float* im = specOut.data() + (size_t) (src * 4 + 2 * c + 1) * kPlane;
                    spectrum.inverse (re, im, wave.data());
                    const float* timePart = timeOut.data() + (size_t) (src * 2 + c) * L;
                    const int track = src * 2 + c;
                    float* first = chunkTrack (s, track);
                    float* second = inFirst < valid ? chunkTrack (s + 1, track) : nullptr;
                    for (int i = 0; i < valid; ++i)
                    {
                        // Erst runden, dann addieren (kein FMA): so ist das Ergebnis unabhängig von der Reihenfolge
                        // der Abschnitte bitgleich
                        const float contribution = (wave[(size_t) i] + timePart[i]) * weight[(size_t) i];
                        if (i < inFirst)
                            first[i] += contribution;
                        else
                            second[i - inFirst] += contribution;
                    }
                }
            segDone[(size_t) s] = 1;

            // Blöcke bei 44,1 kHz, die jetzt alle Beiträge haben: endgültig machen (Gewichte, Normierung zurück)
            for (int k = s; k <= std::min (s + 1, numSegments - 1); ++k)
            {
                if (final44[(size_t) k] != 0 || segDone[(size_t) k] == 0 || (k > 0 && segDone[(size_t) k - 1] == 0))
                    continue;
                const int64_t k0 = blockStart44 (k), len = chunkLength (k);
                for (int track = 0; track < 8; ++track)
                {
                    float* a = chunkTrack (k, track);
                    for (int64_t i = 0; i < len; ++i)
                        a[i] = (float) ((double) a[i] / std::max (1.0e-9f, weightAt (k, k0 + i)) * stdDev + mean);
                }
                final44[(size_t) k] = 1;
            }

            // Blöcke der Platte, deren Quelle (inkl. Rand für die Umrechnung) endgültig ist: in 16 bit schreiben + freigeben
            bool any = false;
            for (int b = 0; b < result->getNumBlocks(); ++b)
            {
                if (outDone[(size_t) b] != 0)
                    continue;
                const int64_t from = (int64_t) b * outBlock;
                const int64_t to = std::min<int64_t> (audio.numFrames, from + outBlock);
                const auto [kA, kB] = sourceBlocks (from, to);
                bool ready = true;
                for (int k = kA; k <= kB && ready; ++k)
                    ready = final44[(size_t) k] != 0;
                if (! ready)
                    continue;
                const auto count = (size_t) (to - from);
                tmp.resize (count);
                mono.resize (count);
                // Eingangsbereich bei 44,1 kHz, den die Umrechnung für [from, to) liest
                const int64_t lo = sameRate ? from : std::clamp<int64_t> ((int64_t) std::floor ((double) from / ratio - reach) - 1, 0, n);
                const int64_t hi = sameRate ? to : std::clamp<int64_t> ((int64_t) std::ceil ((double) (to - 1) / ratio + reach) + 2, lo, n);
                window.resize ((size_t) (hi - lo));
                for (int src = 0; src < 4; ++src)
                {
                    auto& stem = result->stems[(size_t) kTarget[src]];
                    for (int c = 0; c < 2; ++c)
                    {
                        if (sameRate)
                            gather (src * 2 + c, from, to, tmp.data());
                        else
                        {
                            gather (src * 2 + c, lo, hi, window.data());
                            resampleRangeWindow (window.data(), lo, hi - lo, n, kModelRate, rate, tmp.data(), from, to);
                        }
                        if (stereo)
                            stem.setBlock (c, b, tmp.data(), (int64_t) count);
                        else if (c == 0)
                            for (size_t i = 0; i < count; ++i)
                                mono[i] = 0.5f * tmp[i];   // Mono: Mittel beider Kanäle
                        else
                        {
                            for (size_t i = 0; i < count; ++i)
                                mono[i] += 0.5f * tmp[i];
                            stem.setBlock (0, b, mono.data(), (int64_t) count);
                        }
                    }
                }
                outDone[(size_t) b] = 1;
                result->markBlockReady (b);
                any = true;
                for (int k = kA; k <= kB; ++k)
                    if (--neededBy[(size_t) k] <= 0 && final44[(size_t) k] != 0)
                        std::vector<float>().swap (chunks[(size_t) k]);   // braucht niemand mehr
            }
            if (any && callbacks.blockReady != nullptr)
                callbacks.blockReady();
            report ((double) (done + 1) / (double) numSegments * 0.99);
        }

        result->secondsTaken = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();
        if (! result->isComplete())
        {
            error = "Stem separation incomplete";
            return nullptr;
        }
        report (1.0);
        return result;
    }
}
