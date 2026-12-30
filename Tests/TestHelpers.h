#pragma once

// Gemeinsame Helfer für die Tests: Platten im Speicher bauen, WAV-Dateien schreiben, Signal prüfen.

#include <JuceHeader.h>
#include "Core/Record.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <type_traits>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace testing
{
    inline juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }

    // Zeitgrenzen in Tests: Sanitizer-Läufe (TSan/ASan) sind um ein Vielfaches langsamer. DIG_TEST_TIMEOUT_SCALE=5
    // verlängert jede Grenze um diesen Faktor. Ohne (oder ungültige) Variable: Faktor 1.
    inline double timeoutScale()
    {
        const auto scale = juce::SystemStats::getEnvironmentVariable ("DIG_TEST_TIMEOUT_SCALE", {}).getDoubleValue();
        return scale > 1.0 ? scale : 1.0;
    }
    inline int scaledTimeoutMs (int ms)
    {
        return (int) juce::jmin (timeoutScale() * ms, (double) std::numeric_limits<int>::max());
    }

    // Test-Hooks (std::atomic<const std::function<…>*>, von Job-Threads ohne Sperre gelesen): setHook legt die
    // Funktion hier ab und veröffentlicht den Zeiger (release). Abgelegte Funktionen leben bis zum Programmende (klein),
    // damit ein Job, der den Zeiger gerade gelesen hat, nie eine zerstörte ruft. Trotzdem clearHook erst, wenn kein Job
    // mehr läuft (Warten / Objekt weg) – die Funktion fasst oft lokale Variablen des Tests an. Nur vom Test-Thread rufen.
    template <typename Fn>
    std::vector<std::unique_ptr<const Fn>>& hookFunctions()
    {
        static std::vector<std::unique_ptr<const Fn>> functions;
        return functions;
    }

    template <typename Fn>
    void setHook (std::atomic<const Fn*>& hook, std::type_identity_t<Fn> function)
    {
        auto& list = hookFunctions<Fn>();
        list.push_back (std::make_unique<const Fn> (std::move (function)));
        hook.store (list.back().get(), std::memory_order_release);
    }

    template <typename Fn>
    void clearHook (std::atomic<const Fn*>& hook)
    {
        hook.store (nullptr, std::memory_order_release);
    }

    template <typename Fn>
    class ScopedHook
    {
    public:
        ScopedHook (std::atomic<const Fn*>& h, std::type_identity_t<Fn> function) : hook (h) { setHook (hook, std::move (function)); }
        ~ScopedHook() { clearHook (hook); }
        ScopedHook (const ScopedHook&) = delete;
        ScopedHook& operator= (const ScopedHook&) = delete;

    private:
        std::atomic<const Fn*>& hook;
    };

    // Platte im Speicher: value(frame, channel) liefert den Wert.
    inline std::unique_ptr<dig::Record> makeRecord (double sampleRate, int64_t numFrames, bool stereo,
                                                    const std::function<float (int64_t, int)>& value)
    {
        auto r = std::make_unique<dig::Record>();
        r->audio.sampleRate = sampleRate;
        r->audio.numFrames = numFrames;
        r->audio.left.resize ((size_t) numFrames);
        if (stereo)
            r->audio.right.resize ((size_t) numFrames);
        for (int64_t i = 0; i < numFrames; ++i)
        {
            r->audio.left[(size_t) i] = value (i, 0);
            if (stereo)
                r->audio.right[(size_t) i] = value (i, 1);
        }
        r->chops = dig::makeEqualChops (numFrames);
        return r;
    }

    // Jeder Chop hat einen eigenen Gleichwert: Chop i -> (i+1)/10 (links), −(i+1)/10 (rechts).
    // So sieht man am Ausgang sofort, welcher Chop spielt.
    inline float chopLevel (int pad) { return 0.1f * (float) (pad + 1); }

    inline std::unique_ptr<dig::Record> makeLevelRecord (double sampleRate, int64_t framesPerChop)
    {
        return makeRecord (sampleRate, framesPerChop * dig::kNumPads, true, [framesPerChop] (int64_t i, int ch)
        {
            const float v = chopLevel ((int) (i / framesPerChop));
            return ch == 0 ? v : -v;
        });
    }

    // Sinus (für Klick-Tests): jeder Sprung > natürliche Steigung ist ein Klick.
    inline std::unique_ptr<dig::Record> makeSineRecord (double sampleRate, int64_t numFrames, double hz, float amp)
    {
        return makeRecord (sampleRate, numFrames, false, [=] (int64_t i, int)
        {
            return amp * (float) std::sin (6.283185307179586 * hz * (double) i / sampleRate);
        });
    }

    struct Rendered
    {
        std::vector<float> left, right;

        float peak() const
        {
            float p = 0.0f;
            for (auto s : left) p = std::max (p, std::abs (s));
            for (auto s : right) p = std::max (p, std::abs (s));
            return p;
        }

        float maxStep() const
        {
            float m = 0.0f;
            for (size_t i = 1; i < left.size(); ++i) m = std::max (m, std::abs (left[i] - left[i - 1]));
            for (size_t i = 1; i < right.size(); ++i) m = std::max (m, std::abs (right[i] - right[i - 1]));
            return m;
        }

        int audibleSamples (float threshold = 1.0e-6f) const
        {
            int n = 0;
            for (auto s : left)
                if (std::abs (s) > threshold) ++n;
            return n;
        }

        void append (const Rendered& other)
        {
            left.insert (left.end(), other.left.begin(), other.left.end());
            right.insert (right.end(), other.right.begin(), other.right.end());
        }
    };

    // Synthetisches Drum-Pattern mit bekannten Beats (4/4):
    //   Kick auf 1 (laut) und 3 (leiser), Snare auf 2 und 4, Hi-Hats auf allen Achteln, leiser Basston darunter.
    // bpmAt(t) erlaubt schwankendes Tempo. Liefert auch die wahren Beat- und Taktpositionen.
    struct DrumTrack
    {
        std::unique_ptr<dig::Record> record;
        std::vector<int64_t> beats;     // wahre Beats in Frames
        std::vector<int64_t> bars;      // wahre Taktanfänge (jeder 4. Beat ab Beat 0)
    };

    inline DrumTrack makeDrumTrack (double sr, double seconds, const std::function<double (double)>& bpmAt,
                                    double startDelay = 0.5)
    {
        DrumTrack track;
        const auto n = (int64_t) (seconds * sr);
        auto rec = std::make_unique<dig::Record>();
        rec->audio.sampleRate = sr;
        rec->audio.numFrames = n;
        rec->audio.left.assign ((size_t) n, 0.0f);
        rec->audio.right.assign ((size_t) n, 0.0f);

        uint32_t noiseState = 12345u;
        const auto noise = [&noiseState]
        {
            noiseState = noiseState * 1664525u + 1013904223u;
            return (float) ((double) (noiseState >> 8) / 8388608.0 - 1.0);
        };

        const auto addHit = [&] (double t, double dur, const std::function<float (double)>& shape)
        {
            const auto s0 = (int64_t) std::llround (t * sr);
            const auto len = (int64_t) (dur * sr);
            for (int64_t i = 0; i < len && s0 + i < n; ++i)
            {
                const float v = shape ((double) i / sr);
                rec->audio.left[(size_t) (s0 + i)] += v;
                rec->audio.right[(size_t) (s0 + i)] += v;
            }
        };

        const auto kick = [] (float amp) { return [amp] (double tau)
        {
            const double phase = 6.283185307179586 * (50.0 * tau + 70.0 * (1.0 - std::exp (-tau * 30.0)) / 30.0);
            return amp * (float) (std::exp (-tau * 12.0) * std::sin (phase));
        }; };
        const auto snare = [&] (double tau) { return (float) (std::exp (-tau * 25.0) * (0.35 * noise() + 0.25 * std::sin (6.283185307179586 * 180.0 * tau))); };
        float prevNoise = 0.0f;
        const auto hat = [&] (double tau) { const float x = noise(); const float hp = x - prevNoise; prevNoise = x; return (float) (std::exp (-tau * 60.0) * 0.08 * hp); };

        int k = 0;
        for (double t = startDelay; t < seconds - 0.3; ++k)
        {
            const double interval = 60.0 / bpmAt (t);
            const auto frame = (int64_t) std::llround (t * sr);
            track.beats.push_back (frame);
            if (k % 4 == 0)
                track.bars.push_back (frame);

            switch (k % 4)
            {
                case 0: addHit (t, 0.4, kick (0.9f)); break;
                case 2: addHit (t, 0.4, kick (0.45f)); break;
                default: addHit (t, 0.25, snare); break;
            }
            addHit (t, 0.06, hat);
            addHit (t + interval / 2.0, 0.06, hat);
            t += interval;
        }

        for (int64_t i = (int64_t) (startDelay * sr); i < n; ++i)
        {
            const float bass = 0.06f * (float) std::sin (6.283185307179586 * 110.0 * (double) i / sr);
            rec->audio.left[(size_t) i] += bass;
            rec->audio.right[(size_t) i] += bass;
        }

        rec->chops = dig::makeEqualChops (n);
        track.record = std::move (rec);
        return track;
    }

    // Akkordfolge in bekannter Tonart (für die Tonart-Erkennung): je Akkord 2 s, Akkord in Lage 4 + Grundton im Bass,
    // obertonreicher Klang (6 Teiltöne), optional verstimmt (wie eine zu schnell laufende Platte).
    // tonic: 0 = C … 11 = B. Dur: I–IV–V–I–vi–ii–V–I, Moll: i–iv–V–i–VI–iv–V–i (harmonisches Moll, Leitton im V).
    inline std::unique_ptr<dig::Record> makeChordTrack (double sr, double seconds, int tonic, bool minor,
                                                        double detuneCents = 0.0, float level = 0.12f)
    {
        auto rec = std::make_unique<dig::Record>();
        const auto n = (int64_t) (seconds * sr);
        rec->audio.sampleRate = sr;
        rec->audio.numFrames = n;
        rec->audio.left.assign ((size_t) n, 0.0f);
        rec->audio.right.assign ((size_t) n, 0.0f);

        // Akkorde als Halbtonstufen über dem Grundton (Grundton, Terz, Quinte)
        const std::vector<std::array<int, 3>> major { { 0, 4, 7 }, { 5, 9, 12 }, { 7, 11, 14 }, { 0, 4, 7 },
                                                      { 9, 12, 16 }, { 2, 5, 9 }, { 7, 11, 14 }, { 0, 4, 7 } };
        const std::vector<std::array<int, 3>> minorChords { { 0, 3, 7 }, { 5, 8, 12 }, { 7, 11, 14 }, { 0, 3, 7 },
                                                            { 8, 12, 15 }, { 5, 8, 12 }, { 7, 11, 14 }, { 0, 3, 7 } };
        const auto& chords = minor ? minorChords : major;
        const double chordSeconds = 2.0;
        const int base = 60 + ((tonic + 6) % 12) - 6;   // Grundton in Lage 4 (F#3 … F4)
        const double tuning = std::pow (2.0, detuneCents / 1200.0);

        const auto addNote = [&] (int midi, double start, double dur, float amp)
        {
            const double hz = 440.0 * std::pow (2.0, (midi - 69) / 12.0) * tuning;
            const auto s0 = (int64_t) (start * sr);
            const auto len = std::min ((int64_t) (dur * sr), n - s0);
            for (int64_t i = 0; i < len; ++i)
            {
                const double t = (double) i / sr;
                const double env = std::min (1.0, t * 100.0) * std::exp (-t * 0.8) * std::min (1.0, (dur - t) * 50.0);
                double v = 0.0;
                for (int h = 1; h <= 6; ++h)
                    if (hz * h < sr * 0.45)
                        v += std::sin (6.283185307179586 * hz * h * t) / h;
                const float x = amp * (float) (env * v);
                rec->audio.left[(size_t) (s0 + i)] += x;
                rec->audio.right[(size_t) (s0 + i)] += x;
            }
        };

        int k = 0;
        for (double t = 0.0; t + chordSeconds <= seconds; t += chordSeconds, ++k)
        {
            const auto& chord = chords[(size_t) k % chords.size()];
            for (int step : chord)
                addNote (base + step, t, chordSeconds, level);
            addNote (base - 24 + (chord[0] % 12), t, chordSeconds, level * 1.5f);   // Bass
        }

        rec->chops = dig::makeEqualChops (n);
        return rec;
    }

    // Anteil der wahren Positionen, zu denen es eine erkannte Position innerhalb von toleranceFrames gibt.
    inline double matchRatio (const std::vector<int64_t>& truth, const std::vector<int64_t>& found, int64_t toleranceFrames,
                              size_t skipEdges = 2)
    {
        if (truth.size() <= 2 * skipEdges)
            return 0.0;
        int hits = 0, total = 0;
        for (size_t i = skipEdges; i + skipEdges < truth.size(); ++i)
        {
            ++total;
            const auto it = std::lower_bound (found.begin(), found.end(), truth[i]);
            int64_t best = INT64_MAX;
            if (it != found.end()) best = std::min<int64_t> (best, std::llabs (*it - truth[i]));
            if (it != found.begin()) best = std::min<int64_t> (best, std::llabs (*(it - 1) - truth[i]));
            if (best <= toleranceFrames) ++hits;
        }
        return total > 0 ? (double) hits / total : 0.0;
    }

    // Temporärer Ordner, wird am Ende gelöscht.
    struct TempDir
    {
        juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("DigTests-" + juce::Uuid().toString());
        TempDir() { dir.createDirectory(); }
        ~TempDir() { dir.deleteRecursively(); }
        juce::File file (const juce::String& name) const { return dir.getChildFile (name); }
    };

    // Schreibt eine WAV-Datei (24 bit). value(frame, channel).
    inline bool writeWav (const juce::File& file, double sampleRate, int numFrames, int numChannels,
                          const std::function<float (int, int)>& value)
    {
        file.deleteFile();
        juce::AudioBuffer<float> buffer (numChannels, numFrames);
        for (int ch = 0; ch < numChannels; ++ch)
            for (int i = 0; i < numFrames; ++i)
                buffer.setSample (ch, i, value (i, ch));

        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        if (! static_cast<juce::FileOutputStream*> (stream.get())->openedOk())
            return false;

        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                       .withSampleRate (sampleRate)
                                                       .withNumChannels (numChannels)
                                                       .withBitsPerSample (24));
        return writer != nullptr && writer->writeFromAudioSampleBuffer (buffer, 0, numFrames);
    }

    // WAV, in der jeder der 7 gleich langen Abschnitte einen eigenen Gleichwert hat (wie makeLevelRecord).
    inline bool writeLevelWav (const juce::File& file, double sampleRate, int framesPerChop, float scale = 1.0f)
    {
        return writeWav (file, sampleRate, framesPerChop * dig::kNumPads, 2, [=] (int i, int ch)
        {
            const float v = scale * chopLevel (i / framesPerChop);
            return ch == 0 ? v : -v;
        });
    }
}
