#include <JuceHeader.h>
#include "TestHelpers.h"

#include "Core/OnnxStemModel.h"

#if JUCE_MAC
 #include <mach/mach.h>
#endif
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Plugin/Theme.h"
#include "Core/PadMap.h"
#include "Core/RecordLoader.h"
#include "Core/StemSeparator.h"
#include "Core/StemCache.h"
#include "Core/StemSpectrum.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

using testing::u8;

namespace
{
    // Umgebungsvariable setzen / löschen (leer = löschen) – Windows kennt setenv nicht
    void setEnv (const char* name, const juce::String& value)
    {
       #if JUCE_WINDOWS
        ::_putenv_s (name, value.toRawUTF8());
       #else
        if (value.isEmpty())
            ::unsetenv (name);
        else
            ::setenv (name, value.toRawUTF8(), 1);
       #endif
    }

    std::string testDataDir()
    {
        const char* home = std::getenv ("HOME");
        return std::string (home != nullptr ? home : "") + "/Library/Developer/DIG-Deps/testdata";
    }

    // Rohdaten (float32) aus den Python-Referenzen; leer, wenn die Datei fehlt oder zu kurz ist
    std::vector<float> loadF32 (const std::string& name, size_t count)
    {
        std::vector<float> v (count);
        std::ifstream f (testDataDir() + "/" + name, std::ios::binary);
        if (! f.read (reinterpret_cast<char*> (v.data()), (std::streamsize) (count * sizeof (float))))
            return {};
        return v;
    }

    // Fehlerenergie relativ zur Referenz in dB (−100 dB = praktisch gleich)
    double relativeErrorDb (const float* a, const float* ref, size_t n)
    {
        double e = 0.0, r = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            const double d = (double) a[i] - (double) ref[i];
            e += d * d;
            r += (double) ref[i] * ref[i];
        }
        return 10.0 * std::log10 (e / std::max (r, 1.0e-30) + 1.0e-30);
    }

    // Ersatz-Netz: verteilt den Eingang mit festen Anteilen auf die 4 Quellen (prüft Abschnitte, Gewichte, Normierung)
    struct FakeModel final : public dig::StemModel
    {
        int calls = 0;
        bool failAt3 = false;
        bool run (const float* mix, const float*, float* specOut, float* timeOut, std::string& error) override
        {
            ++calls;
            if (failAt3 && calls == 3)
            {
                error = "absichtlicher Fehler";
                return false;
            }
            constexpr size_t L = dig::StemSpectrum::kSegment;
            constexpr size_t plane = (size_t) dig::StemSpectrum::kBins * dig::StemSpectrum::kFrames;
            std::fill (specOut, specOut + 16 * plane, 0.0f);
            const float share[4] = { 0.1f, 0.2f, 0.3f, 0.4f };   // drums, bass, other, vocals
            for (size_t s = 0; s < 4; ++s)
                for (size_t c = 0; c < 2; ++c)
                    for (size_t i = 0; i < L; ++i)
                        timeOut[(s * 2 + c) * L + i] = share[s] * mix[c * L + i];
            return true;
        }
    };

    bool sameBits (double a, double b) noexcept { return std::memcmp (&a, &b, sizeof (double)) == 0; }

    double estimateHz (const std::vector<float>& x, double sr, size_t from, size_t to)
    {
        double first = -1.0, last = -1.0;
        int c = 0;
        for (size_t i = std::max<size_t> (1, from); i < to; ++i)
            if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            {
                const double at = (double) (i - 1) + (double) (-x[i - 1] / (x[i] - x[i - 1]));
                if (first < 0.0) first = at;
                last = at;
                ++c;
            }
        return c >= 2 ? (c - 1) * sr / (last - first) : 0.0;
    }
}

class StemTests final : public juce::UnitTest
{
public:
    StemTests() : juce::UnitTest ("Stems", "DIG") {}

    void runTest() override
    {
        constexpr int L = dig::StemSpectrum::kSegment;
        constexpr int F = dig::StemSpectrum::kBins;
        constexpr int T = dig::StemSpectrum::kFrames;
        constexpr size_t plane = (size_t) F * T;
        constexpr int kSignalFrames = 882000;   // 20 s bei 44,1 kHz

        beginTest (u8 ("Abtastraten-Wandlung: 48 → 44,1 kHz behält Tonhöhe und Pegel, hin und zurück fast verlustfrei"));
        {
            const int n = 48000 * 2;
            std::vector<float> sine ((size_t) n);
            for (int i = 0; i < n; ++i)
                sine[(size_t) i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0);
            const auto down = dig::resample (sine, 48000.0, 44100.0, 88200);
            expectEquals ((int) down.size(), 88200);
            expectWithinAbsoluteError (estimateHz (down, 44100.0, 4410, 80000), 1000.0, 0.5);
            float peak = 0.0f;
            for (size_t i = 4410; i < 80000; ++i) peak = std::max (peak, std::abs (down[i]));
            expectWithinAbsoluteError (peak, 0.5f, 0.005f);
            const auto back = dig::resample (down, 44100.0, 48000.0, n);
            const double err = relativeErrorDb (back.data() + 4800, sine.data() + 4800, (size_t) (n - 9600));
            logMessage (u8 ("    hin und zurück: ") + juce::String (err, 1) + " dB");
            expect (err < -60.0, juce::String (err, 1) + " dB");
            const auto same = dig::resample (sine, 48000.0, 48000.0, n);
            expect (same == sine, u8 ("gleiche Rate = unverändert"));
            expect (dig::resample ({}, 48000.0, 44100.0, 10).size() == 10);
        }

        beginTest (u8 ("vox-Tag gleich, ob frisch getrennt oder aus dem Cache (mixPower)"));
        {
            // 2 s leises Intro, dann laut (48 kHz: Netz rechnet umgerechnet, Cache-Bezug aus der Platte)
            dig::AudioData audio;
            audio.sampleRate = 48000.0;
            audio.numFrames = 48000 * 10;
            audio.left.resize ((size_t) audio.numFrames);
            for (size_t i = 0; i < audio.left.size(); ++i)
                audio.left[i] = (i < 96000 ? 0.02f : 0.5f) * (float) std::sin (0.03 * (double) i);
            audio.right = audio.left;
            FakeModel fake;
            std::string error;
            const auto fresh = dig::separateStems (audio, fake, {}, error);
            expect (fresh != nullptr && fresh->mixPower > 0.0, error);
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DigTests-CacheC5");
            dir.deleteRecursively();
            const dig::StemCache cache (dir, 1 << 30);
            if (fresh != nullptr)
            {
                expect (cache.store (1, *fresh));
                const auto back = cache.load (1, audio);
                expect (back != nullptr);
                if (back != nullptr)
                {
                    expectWithinAbsoluteError (back->mixPower / fresh->mixPower, 1.0, 0.01);
                    const dig::ChopRegion intro { 24000, 48000, 1 }, loud { 240000, 48000, 1 };
                    expectEquals (dig::chopHasVocals (*fresh, intro), 0, u8 ("leises Intro: kein vox"));
                    expectEquals (dig::chopHasVocals (*back, intro), 0, u8 ("aus dem Cache: auch kein vox"));
                    expectEquals (dig::chopHasVocals (*fresh, loud), 1);
                    expectEquals (dig::chopHasVocals (*back, loud), 1);
                }
            }
            dir.deleteRecursively();
        }

        const auto signal = loadF32 ("signal_2x882000.f32", (size_t) 2 * kSignalFrames);
        expect (! signal.empty(), u8 ("Referenzdaten fehlen – ./Tools/stem-deps.sh ausführen"));
        if (signal.empty())
            return;

        beginTest (u8 ("STFT wie Demucs (PyTorch): gleiches Spektrum für einen Abschnitt"));
        {
            const auto ref = loadF32 ("spec_4x2048x336.f32", 4 * plane);
            expect (! ref.empty());
            dig::StemSpectrum spectrum;
            std::vector<float> mag (4 * plane);
            for (int c = 0; c < 2; ++c)
                spectrum.forward (signal.data() + (size_t) c * kSignalFrames, mag.data() + (size_t) (2 * c) * plane,
                                  mag.data() + (size_t) (2 * c + 1) * plane);
            const double err = relativeErrorDb (mag.data(), ref.data(), mag.size());
            logMessage (u8 ("    Abweichung zu PyTorch: ") + juce::String (err, 1) + " dB");
            expect (err < -90.0, juce::String (err, 1) + " dB");
        }

        beginTest (u8 ("iSTFT wie Demucs (PyTorch) + Hin und zurück = unverändert"));
        {
            const auto in = loadF32 ("ispec_in_2x2048x336x2.f32", 2 * plane * 2);
            const auto ref = loadF32 ("ispec_out_2x343980.f32", (size_t) 2 * L);
            expect (! in.empty() && ! ref.empty());
            dig::StemSpectrum spectrum;
            std::vector<float> re (plane), im (plane), out ((size_t) L);
            double worst = -400.0;
            for (int c = 0; c < 2; ++c)
            {
                for (size_t i = 0; i < plane; ++i)
                {
                    re[i] = in[((size_t) c * plane + i) * 2];
                    im[i] = in[((size_t) c * plane + i) * 2 + 1];
                }
                spectrum.inverse (re.data(), im.data(), out.data());
                worst = std::max (worst, relativeErrorDb (out.data(), ref.data() + (size_t) c * L, (size_t) L));
            }
            logMessage (u8 ("    Abweichung zu PyTorch: ") + juce::String (worst, 1) + " dB");
            expect (worst < -90.0, juce::String (worst, 1) + " dB");

            spectrum.forward (signal.data(), re.data(), im.data());
            spectrum.inverse (re.data(), im.data(), out.data());
            // Demucs zählt am Rand leere Frames im Fenster-Nenner mit -> nur die Mitte ist exakt umkehrbar (wie in PyTorch)
            const double roundTrip = relativeErrorDb (out.data() + 4096, signal.data() + 4096, (size_t) (L - 8192));
            logMessage (u8 ("    hin und zurück: ") + juce::String (roundTrip, 1) + " dB");
            // PyTorch-Demucs selbst: −50,1 dB (das Nyquist-Bin fällt weg) – wir müssen nur genauso gut sein
            expect (roundTrip < -49.0, juce::String (roundTrip, 1) + " dB");
        }

        beginTest (u8 ("Abschnitte + Überlappung (Ersatz-Netz): Anteile stimmen überall, Summe = Original, 48 kHz Mono"));
        {
            // 25 s Mono bei 48 kHz -> 44,1 kHz -> 4 Abschnitte mit Überlappung -> zurück auf 48 kHz Mono
            dig::AudioData audio;
            audio.sampleRate = 48000.0;
            audio.numFrames = 48000 * 25;
            audio.left.resize ((size_t) audio.numFrames);
            for (size_t i = 0; i < audio.left.size(); ++i)
                audio.left[i] = 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * (double) i / 48000.0)
                                + 0.1f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * (double) i / 48000.0);
            FakeModel fake;
            std::vector<double> progress;
            std::string error;
            dig::StemCallbacks withProgress;
            withProgress.progress = [&] (double f) { progress.push_back (f); };
            const auto set = dig::separateStems (audio, fake, withProgress, error);
            expect (set != nullptr, error);
            if (set == nullptr)
                return;
            expectEquals (fake.calls, 4);   // 25 s: Abschnitte ab 0 / 5,85 / 11,7 / 17,55 s (je 7,8 s)
            for (int s = 0; s < dig::kNumStems; ++s)
            {
                const auto& st = set->stems[(size_t) s];
                expectEquals (st.sampleRate, 48000.0);
                expectEquals (st.numFrames, audio.numFrames);
                expect (! st.isStereo() && st.left.size() == audio.left.size());
            }
            const float share[dig::kNumStems] = { 0.4f, 0.1f, 0.2f, 0.3f };   // VOX, DRUMS, BASS, MUSIC
            const size_t from = 4800, to = audio.left.size() - 4800;
            for (int s = 0; s < dig::kNumStems; ++s)
            {
                std::vector<float> want (audio.left.size());
                for (size_t i = 0; i < want.size(); ++i) want[i] = share[s] * audio.left[i];
                const double err = relativeErrorDb (set->stems[(size_t) s].toFloat().left.data() + from, want.data() + from, to - from);
                expect (err < -60.0, juce::String (dig::stemName (s)) + ": " + juce::String (err, 1) + " dB");
            }
            std::vector<float> sum (audio.left.size(), 0.0f);
            for (const auto& st : set->stems)
                for (size_t i = 0; i < sum.size(); ++i) sum[i] += st.sample (0, (int64_t) i);
            const double sumErr = relativeErrorDb (sum.data() + from, audio.left.data() + from, to - from);
            logMessage (u8 ("    Summe der 4 Stems vs. Original: ") + juce::String (sumErr, 1) + " dB");
            expect (sumErr < -60.0);
            expect (! progress.empty() && juce::exactlyEqual (progress.back(), 1.0));
            for (size_t i = 1; i < progress.size(); ++i)
                expect (progress[i] >= progress[i - 1]);
            expectEquals (juce::String (dig::stemName (dig::kStemVox)), juce::String ("VOX"));
            expectEquals (juce::String (dig::stemName (dig::kStemMusic)), juce::String ("MUSIC"));
        }

        // Chops zuerst – für 44,1 kHz Stereo (direkt im Ergebnis gerechnet) und 48 kHz Mono (mit Umrechnung)
        for (const bool direct : { true, false })
        {
            beginTest (direct ? u8 ("Pads zuerst (44,1 kHz Stereo): Chop-Stellen nach wenigen Abschnitten, fertige Blöcke ändern sich nie, Ergebnis bitgleich")
                              : u8 ("Pads zuerst (48 kHz Mono): Chop-Stellen nach wenigen Abschnitten, fertige Blöcke ändern sich nie, Ergebnis bitgleich"));
            const double rate = direct ? 44100.0 : 48000.0;
            dig::AudioData audio;
            audio.sampleRate = rate;
            audio.numFrames = (int64_t) (rate * 60.0);
            audio.left.resize ((size_t) audio.numFrames);
            juce::Random rnd (7);
            for (size_t i = 0; i < audio.left.size(); ++i)
                audio.left[i] = 0.2f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * (double) i / rate)
                                + 0.05f * (rnd.nextFloat() - 0.5f);
            if (direct)
            {
                audio.right = audio.left;
                for (auto& v : audio.right)
                    v *= 0.5f;
            }
            const auto at = [rate] (double seconds) { return (int64_t) (seconds * rate); };

            std::string error;
            FakeModel plain;
            const auto reference = dig::separateStems (audio, plain, {}, error);
            expect (reference != nullptr && reference->isComplete(), error);
            if (reference == nullptr)
                continue;
            expectEquals (plain.calls, 10);   // 60 s = 10 Abschnitte

            dig::ChopSet first {};             // zuerst: zwei Stellen (Pad 1 bei 45 s, Pad 2 bei 10 s)
            first[0] = { at (45.0), at (2.0), 1 };
            first[1] = { at (10.0), at (1.0), 1 };
            dig::ChopSet later = first;        // nach 2 Abschnitten „PICK“: Pad 3 ganz hinten (55 s) kommt dazu
            later[2] = { at (55.0), at (1.5), 1 };

            FakeModel model;
            std::shared_ptr<const dig::StemSet> early;
            int callsWhenFirstReady = -1, callsWhenLaterReady = -1;
            bool completeAtStart = true, changedAfterReady = false;
            std::vector<double> blockSum;
            dig::StemCallbacks cb;
            cb.recordId = 99;
            cb.priority = [&] { return model.calls >= 2 ? later : first; };
            cb.started = [&] (std::shared_ptr<const dig::StemSet> set)
            {
                early = set;
                completeAtStart = set->isComplete();
                expect (set->recordId == 99 && set->mixPower > 0.0);
            };
            const auto sumOf = [] (const dig::StemSet& set, int b)
            {
                double sum = 0.0;
                const int64_t from = (int64_t) b * set.getBlockFrames();
                const int64_t to = std::min (set.stems[0].numFrames, from + set.getBlockFrames());
                for (const auto& st : set.stems)
                    for (int64_t i = from; i < to; ++i)
                        sum += (double) st.sample (0, i) * (double) (i - from + 1) + (st.isStereo() ? (double) st.sample (1, i) : 0.0);
                return sum;
            };
            cb.blockReady = [&]
            {
                if (callsWhenFirstReady < 0 && dig::stemsReadyForChops (*early, first, rate))
                    callsWhenFirstReady = model.calls;
                if (callsWhenLaterReady < 0 && dig::stemsReadyForChops (*early, later, rate))
                    callsWhenLaterReady = model.calls;
                blockSum.resize ((size_t) early->getNumBlocks(), std::nan (""));
                for (int b = 0; b < early->getNumBlocks(); ++b)
                {
                    if (! early->isRangeReady ((int64_t) b * early->getBlockFrames(), (int64_t) b * early->getBlockFrames() + 1))
                        continue;
                    const double now = sumOf (*early, b);
                    if (std::isnan (blockSum[(size_t) b]))
                        blockSum[(size_t) b] = now;
                    else if (! sameBits (now, blockSum[(size_t) b]))
                        changedAfterReady = true;
                }
            };
            const auto result = dig::separateStems (audio, model, cb, error);
            expect (result != nullptr && result == early, u8 ("dasselbe Ergebnis wie beim Start übergeben"));
            if (result == nullptr)
                continue;
            expect (! completeAtStart, u8 ("beim Start noch leer"));
            expectEquals (model.calls, 10);
            logMessage (u8 ("    Pads 1+2 fertig nach ") + juce::String (callsWhenFirstReady) + u8 (" Abschnitten, Pad 3 nach ")
                        + juce::String (callsWhenLaterReady) + " (von 10)");
            // Pad 1: Abschnitte 6–8, Pad 2: 0–2 (Ränder ragen in den Nachbarblock); Pad 3 danach nur noch 9 (8 ist schon da).
            // Der Reihe nach wären es 9 bzw. 10 Abschnitte.
            expect (callsWhenFirstReady > 0 && callsWhenFirstReady <= 6, juce::String (callsWhenFirstReady));
            expect (callsWhenLaterReady > 0 && callsWhenLaterReady <= 7, juce::String (callsWhenLaterReady));
            expect (! changedAfterReady, u8 ("ein fertiger Block wurde danach noch verändert"));

            bool identical = true;
            for (int st = 0; st < dig::kNumStems && identical; ++st)
            {
                const auto& a = result->stems[(size_t) st];
                const auto& b = reference->stems[(size_t) st];
                identical = a.left == b.left && a.right == b.right && a.leftScale == b.leftScale && a.rightScale == b.rightScale
                            && a.isStereo() == direct;
            }
            expect (identical, u8 ("Reihenfolge ändert das Ergebnis nicht (bitgleich)"));
            expect (result->isComplete() && juce::exactlyEqual (result->readyFraction(), 1.0));
            for (int b = 0; b < result->getNumBlocks(); ++b)
                expect (blockSum.size() == (size_t) result->getNumBlocks() && sameBits (blockSum[(size_t) b], sumOf (*result, b)),
                        u8 ("Block ") + juce::String (b) + u8 (" beim Fertigmelden schon endgültig"));
        }

        beginTest (u8 ("vox-Tag: Anteil + Pegel; noch nicht getrennt = offen"));
        {
            const auto makeSet = [] (float vox, float other, double mixPower)
            {
                auto set = std::make_shared<dig::StemSet>();
                for (int st = 0; st < dig::kNumStems; ++st)
                {
                    dig::AudioData a;
                    a.sampleRate = 44100.0;
                    a.numFrames = 44100 * 4;
                    a.left.assign ((size_t) a.numFrames, st == dig::kStemVox ? vox : other);
                    a.right = a.left;
                    set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
                }
                set->mixPower = mixPower;
                return set;
            };
            const dig::ChopRegion chop { 44100, 44100, 1 };
            expectEquals (dig::chopHasVocals (*makeSet (0.2f, 0.2f, 0.0), chop), 1);     // 25 %
            expectEquals (dig::chopHasVocals (*makeSet (0.1f, 0.2f, 0.0), chop), 0);     // 7,7 %
            expectEquals (dig::chopHasVocals (*makeSet (0.2f, 0.2f, 0.25), chop), 1);    // VOX −8 dB unter der Platte
            expectEquals (dig::chopHasVocals (*makeSet (0.2f, 0.2f, 2.0), chop), 0);     // VOX −17 dB: zu leise
            expectEquals (dig::chopHasVocals (*makeSet (0.0f, 0.0f, 0.0), chop), 0);     // Stille
            expectEquals (dig::chopHasVocals (*makeSet (0.2f, 0.2f, 0.0), { 44100 * 9, 100, 1 }), 0);   // außerhalb
            auto open = makeSet (0.2f, 0.2f, 0.0);
            open->initBlocks (44100);
            expectEquals (dig::chopHasVocals (*open, chop), -1);
            open->markBlockReady (1);
            expectEquals (dig::chopHasVocals (*open, chop), 1);
            expect (! open->isComplete() && open->isRangeReady (44100, 88200) && ! open->isRangeReady (44100, 88201));
        }

        beginTest (u8 ("Cache: speichern/laden (16 bit), passt nicht -> nichts, kaputt -> nichts, Grenze -> älteste weg; VOX-Anteil"));
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DigTests-CacheCore");
            dir.deleteRecursively();
            dig::AudioData audio;
            audio.sampleRate = 48000.0;
            audio.numFrames = 48000 * 3;
            audio.left.resize ((size_t) audio.numFrames);
            for (size_t i = 0; i < audio.left.size(); ++i)
                audio.left[i] = 0.5f * (float) std::sin (0.01 * (double) i);
            audio.right = audio.left;
            const auto makeSet = [&audio] (float voxGain)
            {
                auto set = std::make_shared<dig::StemSet>();
                for (int st = 0; st < dig::kNumStems; ++st)
                {
                    auto a = audio;
                    const float g = st == dig::kStemVox ? voxGain : 0.1f * (float) (st + 1);
                    for (auto& v : a.left) v *= g;
                    for (auto& v : a.right) v *= -g;
                    set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
                }
                return set;
            };
            const auto setPtr = makeSet (0.4f);
            const auto& set = *setPtr;
            const uint64_t key = dig::audioFingerprint (audio);
            expectEquals ((juce::int64) dig::audioFingerprint (audio), (juce::int64) key, u8 ("gleiche Platte, gleicher Schlüssel"));
            auto changed = audio;
            changed.left[1234] += 1.0e-3f;
            expect (dig::audioFingerprint (changed) != key, u8 ("ein Sample anders -> anderer Schlüssel"));

            const dig::StemCache cache (dir, 1 << 30);
            expect (cache.load (key, audio) == nullptr, u8 ("leer -> nichts"));
            expect (cache.store (key, set));
            const auto back = cache.load (key, audio);
            expect (back != nullptr && back->isComplete());
            if (back != nullptr)
                for (int st = 0; st < dig::kNumStems; ++st)
                {
                    const auto& a = back->stems[(size_t) st];
                    expect (a.isStereo() && a.numFrames == audio.numFrames && juce::exactlyEqual (a.sampleRate, 48000.0));
                    const auto& b = set.stems[(size_t) st];
                    expect (a.left == b.left && a.right == b.right && a.leftScale == b.leftScale && a.rightScale == b.rightScale,
                            u8 ("16 bit wie im Speicher: bitgleich zurück"));
                }
            auto shorter = audio;
            shorter.numFrames -= 1;
            shorter.left.pop_back();
            shorter.right.pop_back();
            expect (cache.load (key, shorter) == nullptr, u8 ("andere Länge -> nichts"));
            cache.fileFor (key).replaceWithText ("kaputt");
            expect (cache.load (key, audio) == nullptr, u8 ("kaputte Datei -> nichts"));

            // Grenze: Platz für 2 Dateien -> die zuletzt benutzten bleiben
            const auto oneFile = (int64_t) cache.fileFor (key).getSize();
            expect (cache.store (key, set));
            const auto size = cache.fileFor (key).getSize();
            const dig::StemCache small (dir, (int64_t) size * 2 + 100);
            juce::ignoreUnused (oneFile);
            expect (small.store (key + 1, set));
            juce::Thread::sleep (1100);   // Änderungszeit in Sekunden
            expect (small.load (key, audio) != nullptr);   // benutzt -> neuer als key+1
            juce::Thread::sleep (1100);
            expect (small.store (key + 2, set));
            expect (small.fileFor (key).existsAsFile() && small.fileFor (key + 2).existsAsFile(), u8 ("benutzte + neueste bleiben"));
            expect (! small.fileFor (key + 1).existsAsFile(), u8 ("älteste fliegt raus"));
            expect (small.totalBytes() <= (int64_t) size * 2 + 100);

            expectWithinAbsoluteError (dig::stemShare (set, dig::kStemVox), 0.16 / (0.16 + 0.04 + 0.09 + 0.16), 1.0e-6);
            expectWithinAbsoluteError (dig::stemShare (*makeSet (0.0f), dig::kStemVox), 0.0, 1.0e-12);
            dir.deleteRecursively();
        }

        beginTest (u8 ("Abbruch, Netz-Fehler, leere Platte, Stille, kurze Platte"));
        {
            dig::AudioData audio;
            audio.sampleRate = 44100.0;
            audio.numFrames = 44100 * 20;
            audio.left.assign ((size_t) audio.numFrames, 0.1f);
            audio.right = audio.left;
            std::string error;
            FakeModel fake;
            int asked = 0;
            dig::StemCallbacks cancelling;
            cancelling.shouldCancel = [&] { return ++asked > 3; };
            auto set = dig::separateStems (audio, fake, cancelling, error);
            expect (set == nullptr && error.empty(), u8 ("Abbruch -> leer, ohne Fehlertext"));

            FakeModel failing;
            failing.failAt3 = true;
            set = dig::separateStems (audio, failing, {}, error);
            expect (set == nullptr && error == "absichtlicher Fehler", error);

            dig::AudioData empty;
            set = dig::separateStems (empty, fake, {}, error);
            expect (set == nullptr && ! error.empty());

            dig::AudioData silent = audio;
            std::fill (silent.left.begin(), silent.left.end(), 0.0f);
            silent.right = silent.left;
            FakeModel quiet;
            set = dig::separateStems (silent, quiet, {}, error);
            expect (set != nullptr);
            if (set != nullptr)
                for (const auto& st : set->stems)
                    for (int64_t i = 0; i < st.numFrames; ++i)
                        if (const float v = st.sample (0, i); ! std::isfinite (v) || ! juce::exactlyEqual (v, 0.0f))
                        {
                            expect (false, u8 ("Stille bleibt Stille"));
                            break;
                        }

            dig::AudioData shortOne = audio;
            shortOne.numFrames = 1000;
            shortOne.left.resize (1000);
            shortOne.right.resize (1000);
            FakeModel once;
            set = dig::separateStems (shortOne, once, {}, error);
            expect (set != nullptr && once.calls == 1);
            if (set != nullptr)
                expectEquals ((int) set->stems[0].left.size(), 1000);
        }

        beginTest (u8 ("Echtes Netz (HTDemucs über ONNX Runtime): gleiche Stems wie das Original-Demucs, Tempo"));
        {
            expect (dig::OnnxStemModel::isInstalled(), u8 ("Stem-Engine fehlt – ./Tools/stem-deps.sh ausführen"));
            std::string error;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            auto model = dig::OnnxStemModel::shared (error);
            const auto loadMs = juce::Time::getMillisecondCounterHiRes() - t0;
            expect (model != nullptr, error);
            if (model == nullptr)
                return;
            expect (dig::OnnxStemModel::shared (error) == model, u8 ("nur ein Modell pro Prozess"));
            // eigener Speicher-Verwalter angemeldet (gibt große Blöcke sofort zurück); die Stems unten müssen trotzdem stimmen
            expect (model->returnsMemory() || std::getenv ("DIG_ORT_MALLOC") != nullptr, u8 ("ReturningAllocator angemeldet"));

            dig::AudioData audio;
            audio.sampleRate = 44100.0;
            audio.numFrames = kSignalFrames;
            audio.left.assign (signal.begin(), signal.begin() + kSignalFrames);
            audio.right.assign (signal.begin() + kSignalFrames, signal.end());
            const auto set = dig::separateStems (audio, *model, {}, error);
            expect (set != nullptr, error);
            if (set == nullptr)
                return;

            const auto ref = loadF32 ("stems_4x2x882000.f32", (size_t) 8 * kSignalFrames);
            expect (! ref.empty());
            const int fromModel[dig::kNumStems] = { 3, 0, 1, 2 };   // VOX <- vocals, DRUMS <- drums, …
            for (int s = 0; s < dig::kNumStems; ++s)
                for (int c = 0; c < 2; ++c)
                {
                    const auto asFloat = set->stems[(size_t) s].toFloat();
                    const auto& mine = c == 0 ? asFloat.left : asFloat.right;
                    const float* want = ref.data() + (size_t) (fromModel[s] * 2 + c) * kSignalFrames;
                    const double err = relativeErrorDb (mine.data(), want, (size_t) kSignalFrames);
                    if (c == 0)
                        logMessage ("    " + juce::String (dig::stemName (s)) + u8 (": Abweichung zum Original-Demucs ")
                                    + juce::String (err, 1) + " dB");
                    expect (err < -60.0, juce::String (dig::stemName (s)) + " " + juce::String (err, 1) + " dB");
                }
            logMessage (u8 ("    Modell laden ") + juce::String (loadMs / 1000.0, 1) + " s, 20 s Audio getrennt in "
                        + juce::String (set->secondsTaken, 1) + " s = " + juce::String (20.0 / set->secondsTaken, 1)
                        + u8 ("× Echtzeit") + (model->isAccelerated() ? " (Core ML)" : " (CPU)"));
            expect (loadMs < 3000.0, u8 ("Modell sofort da (CPU), Core ML kommt im Hintergrund"));

            // Core ML: übernimmt im Hintergrund (einmalig ~40 s Übersetzen, danach ~7 s) – gleiche Stems, schneller
            if (std::getenv ("DIG_STEMS_EP") == nullptr)
            {
                const auto w0 = juce::Time::getMillisecondCounterHiRes();
                expect (model->waitForAcceleration (180000), u8 ("Core ML übernimmt"));
                logMessage (u8 ("    Core ML bereit nach weiteren ")
                            + juce::String ((juce::Time::getMillisecondCounterHiRes() - w0) / 1000.0, 1) + " s");
                const auto fast = dig::separateStems (audio, *model, {}, error);
                expect (fast != nullptr, error);
                if (fast == nullptr)
                    return;
                for (int s = 0; s < dig::kNumStems; ++s)
                    for (int c = 0; c < 2; ++c)
                    {
                        const auto asFloat = fast->stems[(size_t) s].toFloat();
                        const auto& mine = c == 0 ? asFloat.left : asFloat.right;
                        const float* want = ref.data() + (size_t) (fromModel[s] * 2 + c) * kSignalFrames;
                        const double err = relativeErrorDb (mine.data(), want, (size_t) kSignalFrames);
                        if (c == 0)
                            logMessage ("    Core ML " + juce::String (dig::stemName (s)) + u8 (": Abweichung zum Original-Demucs ")
                                        + juce::String (err, 1) + " dB");
                        expect (err < -60.0, "Core ML " + juce::String (dig::stemName (s)) + " " + juce::String (err, 1) + " dB");
                    }
                logMessage (u8 ("    Core ML: 20 s Audio getrennt in ") + juce::String (fast->secondsTaken, 1) + " s = "
                            + juce::String (20.0 / fast->secondsTaken, 1) + u8 ("× Echtzeit"));
                expect (fast->secondsTaken < set->secondsTaken, u8 ("Core ML schneller als CPU"));
            }

            // Schlafen: nach der Pause Sitzung frei (Speicher sinkt), nächste Trennung weckt – gleiche Stems
            {
                const int sleeps0 = model->getSleepCount(), wakes0 = model->getWakeCount();
                const bool wasAccelerated = model->isAccelerated();
                const double mbAwake = footprintMb();
                dig::OnnxStemModel::sleepAfterSeconds = 1.0;
                for (int i = 0; i < 100 && ! model->isAsleep(); ++i)
                    juce::Thread::sleep (50);
                dig::OnnxStemModel::sleepAfterSeconds = 60.0;
                expect (model->isAsleep(), u8 ("schläft nach der Pause"));
                expectEquals (model->getSleepCount(), sleeps0 + 1);
                expect (! model->isAccelerated());
                const double mbAsleep = footprintMb();
                logMessage (u8 ("    Schlafen: Speicher ") + juce::String (mbAwake, 0) + u8 (" → ") + juce::String (mbAsleep, 0) + " MB");
                expect (mbAwake - mbAsleep > (wasAccelerated ? 800.0 : 100.0),
                        u8 ("gibt Speicher frei: ") + juce::String (mbAwake, 0) + u8 (" → ") + juce::String (mbAsleep, 0) + " MB");

                const auto woken = dig::separateStems (audio, *model, {}, error);
                expect (woken != nullptr, error);
                if (woken == nullptr)
                    return;
                expect (! model->isAsleep(), u8 ("wach nach der Trennung"));
                expectEquals (model->getWakeCount(), wakes0 + 1);
                for (int s = 0; s < dig::kNumStems; ++s)
                    for (int c = 0; c < 2; ++c)
                    {
                        const auto asFloat = woken->stems[(size_t) s].toFloat();
                        const auto& mine = c == 0 ? asFloat.left : asFloat.right;
                        const float* want = ref.data() + (size_t) (fromModel[s] * 2 + c) * kSignalFrames;
                        const double err = relativeErrorDb (mine.data(), want, (size_t) kSignalFrames);
                        expect (err < -60.0, u8 ("nach dem Aufwachen ") + juce::String (dig::stemName (s)) + " " + juce::String (err, 1) + " dB");
                    }
                logMessage (u8 ("    Aufgewacht: 20 s Audio getrennt in ") + juce::String (woken->secondsTaken, 1) + " s");
                if (wasAccelerated)
                {
                    const auto w0 = juce::Time::getMillisecondCounterHiRes();
                    expect (model->waitForAcceleration (120000), u8 ("Core ML übernimmt nach dem Aufwachen wieder"));
                    logMessage (u8 ("    Core ML nach dem Aufwachen bereit nach ")
                                + juce::String ((juce::Time::getMillisecondCounterHiRes() - w0) / 1000.0, 1) + " s");
                }
            }
        }
    }

    static double footprintMb()
    {
       #if JUCE_MAC
        task_vm_info_data_t info {};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        if (task_info (mach_task_self(), TASK_VM_INFO, (task_info_t) &info, &count) != KERN_SUCCESS)
            return -1.0;
        return (double) info.phys_footprint / (1024.0 * 1024.0);
       #else
        return -1.0;   // Speichermessung nur auf dem Mac
       #endif
    }
};

static StemTests stemTests;

// Echte Stem-Engine ohne Referenzdaten (Windows-CI, Linux mit DIG_LINUX_ORT_DIR): laden, trennen, schlafen, aufwachen.
// Ohne installierte Engine übersprungen; DIG_REQUIRE_STEMS=1 macht das Fehlen zum Fehler.
class StemEngineTests final : public juce::UnitTest
{
public:
    StemEngineTests() : juce::UnitTest ("Stem-Engine", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Echte Engine: Bass und Rauschen landen im richtigen Stem, Summe = Platte, Schlafen + Aufwachen"));
        if (! dig::OnnxStemModel::isInstalled())
        {
            expect (juce::SystemStats::getEnvironmentVariable ("DIG_REQUIRE_STEMS", {}).isEmpty(), u8 ("Stem-Engine fehlt"));
            logMessage (u8 ("    übersprungen: Stem-Engine nicht installiert"));
            return;
        }
        std::string error;
        auto model = dig::OnnxStemModel::shared (error);
        expect (model != nullptr, error);
        if (model == nullptr)
            return;
        expect (model->returnsMemory(), u8 ("eigener Speicher-Verwalter angemeldet"));

        // Basslinie (55/73 Hz mit Obertönen) + kurze Rausch-Schläge auf jeden halben Schlag
        dig::AudioData audio;
        audio.sampleRate = 44100.0;
        audio.numFrames = 44100 * 10;
        juce::Random random (7);
        double phase = 0.0;
        for (int64_t i = 0; i < audio.numFrames; ++i)
        {
            const double t = (double) i / 44100.0;
            phase += (std::fmod (t, 2.0) < 1.0 ? 55.0 : 73.4) / 44100.0;
            double bass = 0.0;
            for (int h = 1; h <= 4; ++h)
                bass += std::sin (juce::MathConstants<double>::twoPi * phase * h) / (h * h);
            const double hit = std::exp (-std::fmod (t, 0.25) * 60.0) * (random.nextDouble() * 2.0 - 1.0);
            const auto v = (float) (0.3 * bass * std::exp (-std::fmod (t, 0.5) * 3.0) + 0.4 * hit);
            audio.left.push_back (v);
            audio.right.push_back (v);
        }

        const auto first = dig::separateStems (audio, *model, {}, error);
        expect (first != nullptr, error);
        if (first == nullptr)
            return;
        check (audio, *first);
        logMessage (u8 ("    10 s getrennt in ") + juce::String (first->secondsTaken, 1) + " s, "
                    + juce::String (dig::OnnxStemModel::numThreads()) + " Threads");

        const int sleeps = model->getSleepCount(), wakes = model->getWakeCount();
        dig::OnnxStemModel::sleepAfterSeconds = 0.5;
        for (int i = 0; i < 200 && ! model->isAsleep(); ++i)
            juce::Thread::sleep (50);
        dig::OnnxStemModel::sleepAfterSeconds = 60.0;
        expect (model->isAsleep() && model->getSleepCount() == sleeps + 1, u8 ("schläft nach der Pause"));
        const auto woken = dig::separateStems (audio, *model, {}, error);
        expect (woken != nullptr, error);
        expectEquals (model->getWakeCount(), wakes + 1);
        if (woken != nullptr)
            check (audio, *woken);
    }

private:
    void check (const dig::AudioData& audio, const dig::StemSet& set)
    {
        double energy[dig::kNumStems] {}, low[dig::kNumStems] {}, mix = 0.0, rest = 0.0;
        std::vector<double> sum ((size_t) audio.numFrames);
        for (int s = 0; s < dig::kNumStems; ++s)
        {
            const auto stem = set.stems[(size_t) s].toFloat();
            double smooth = 0.0;
            for (size_t i = 0; i < sum.size(); ++i)
            {
                const double v = stem.left[i];
                sum[i] += v;
                energy[s] += v * v;
                smooth += 0.03 * (v - smooth);   // Tiefpass ~200 Hz
                low[s] += smooth * smooth;
            }
        }
        for (size_t i = 0; i < sum.size(); ++i)
        {
            mix += (double) audio.left[i] * audio.left[i];
            rest += (sum[i] - audio.left[i]) * (sum[i] - audio.left[i]);
        }
        const double restDb = 10.0 * std::log10 (rest / mix + 1.0e-12);
        juce::String line ("    Summe gegen Platte " + juce::String (restDb, 1) + " dB; Anteile");
        for (int s = 0; s < dig::kNumStems; ++s)
            line << " " << dig::stemName (s) << " " << juce::String (10.0 * std::log10 (energy[s] / mix + 1.0e-12), 1);
        logMessage (line);
        expect (std::isfinite (restDb) && restDb < -12.0, u8 ("Stems ergeben zusammen die Platte"));
        expect (low[dig::kStemBass] > 4.0 * low[dig::kStemDrums] && low[dig::kStemBass] > 4.0 * low[dig::kStemVox], u8 ("Tiefes liegt im BASS"));
        expect (energy[dig::kStemDrums] - low[dig::kStemDrums] > 4.0 * (energy[dig::kStemVox] - low[dig::kStemVox]), u8 ("Schläge liegen in DRUMS"));
    }
};

static StemEngineTests stemEngineTests;

// im Plugin: Trennung startet nach dem Laden im Hintergrund, Fortschritt, Abbruch, Anzeige
class StemPluginTests final : public juce::UnitTest
{
public:
    StemPluginTests() : juce::UnitTest ("Stems im Plugin", "DIG") {}

    // Wartet, bis die Trennung für die gezeigte Platte nicht mehr läuft
    // Test-Cache leeren, damit wirklich getrennt wird (nur der Test-Ordner, nie der echte des Nutzers)
    static void clearStemCache()
    {
        const auto dir = DigAudioProcessor::stemCacheDirectory;
        if (dir.getFileName() == "DigTests-StemCache")
            dir.deleteRecursively();
    }

    static StemStatus waitForStems (DigAudioProcessor& p, int timeoutMs)
    {
        const auto until = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (juce::Time::getMillisecondCounter() < until)
        {
            const auto st = p.getStemStatus();
            if (p.getRecordStatus().recordId == st.recordId && st.state != StemStatus::State::running)
                return st;
            juce::Thread::sleep (20);
        }
        return p.getStemStatus();
    }

    // Ein Block (44,1 kHz, 512) mit optionalem Pad-Anschlag
    static juce::AudioBuffer<float> block (DigAudioProcessor& p, int padNote = -1)
    {
        juce::AudioBuffer<float> b (2, 512);
        juce::MidiBuffer midi;
        if (padNote >= 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, padNote, (juce::uint8) 100), 0);
        p.processBlock (b, midi);
        return b;
    }

    static bool activate (DigAudioProcessor& p)
    {
        for (int i = 0; i < 100; ++i)
        {
            block (p);
            p.collectGarbage();
            if (p.isRecordInEngine())
                return true;
        }
        return false;
    }

    // Pad 1 anschlagen und den linken Ausgang mit expected (Frames ab Chop-Anfang) vergleichen (ohne die Einblendung)
    double playPad1AndCompare (DigAudioProcessor& p, const std::function<float (int64_t)>& expected, int blocks = 40)
    {
        const auto start = p.getRecordStatus().chopStartFrame[0];
        const float gain = p.getRecordStatus().loudnessGain;   // Platte ist am Ausgang angeglichen
        std::vector<float> got, want;
        for (int b = 0; b < blocks; ++b)
        {
            const auto out = block (p, b == 0 ? dig::noteForPad (0) : -1);
            for (int i = 0; i < out.getNumSamples(); ++i)
            {
                const int64_t n = (int64_t) b * 512 + i;
                if (n < 400)
                    continue;   // Einblendung
                got.push_back (out.getSample (0, i));
                want.push_back (gain * expected (start + n));
            }
        }
        block (p, -1);
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, dig::noteForPad (0)), 0);
        juce::AudioBuffer<float> b (2, 512);
        p.processBlock (b, off);
        for (int i = 0; i < 4; ++i)
            block (p);
        // Gegenprobe: Es muss wirklich etwas klingen (sonst wäre „gleich“ bedeutungslos)
        double energy = 0.0;
        for (float v : want)
            energy += (double) v * v;
        expect (! got.empty() && energy > 1.0e-3, u8 ("Pad klingt"));
        return relativeErrorDb (got.data(), want.data(), got.size());
    }

    static bool waitForProgress (DigAudioProcessor& p, double atLeast, int timeoutMs)
    {
        const auto until = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (juce::Time::getMillisecondCounter() < until)
        {
            const auto st = p.getStemStatus();
            if (st.state == StemStatus::State::running && st.progress >= atLeast)
                return true;
            juce::Thread::sleep (10);
        }
        return false;
    }

    void runTest() override
    {
        constexpr int kSignalFrames = 882000;
        beginTest (u8 ("Referenzdaten vorhanden"));
        const auto signal = loadF32 ("signal_2x882000.f32", (size_t) 2 * kSignalFrames);
        const auto ref = loadF32 ("stems_4x2x882000.f32", (size_t) 8 * kSignalFrames);
        expect (! signal.empty() && ! ref.empty(), u8 ("Referenzdaten fehlen – ./Tools/stem-deps.sh ausführen"));
        if (signal.empty() || ref.empty())
            return;

        testing::TempDir tmp;
        const auto song = tmp.file ("Referenz.wav");
        const auto shortSong = tmp.file ("Kurz.wav");
        // halbe Lautstärke: das Referenzsignal geht über 1,0 (WAV würde abschneiden). Demucs normiert den Pegel,
        // die Stems sind dann genau halb so laut wie die Referenz.
        expect (testing::writeWav (song, 44100.0, kSignalFrames, 2,
                                   [&] (int i, int ch) { return 0.5f * signal[(size_t) ch * kSignalFrames + (size_t) i]; }));
        expect (testing::writeWav (shortSong, 48000.0, 48000 * 9, 1, [&] (int i, int)
                                   { return 0.5f * signal[(size_t) i * 44100 / 48000]; }));

        beginTest (u8 ("Nach dem Laden: Trennung im Hintergrund, Fortschritt, gleiche Stems wie das Original-Demucs"));
        {
            clearStemCache();
            DigAudioProcessor p;
            p.setStemsEnabled (true);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;

            editor->refreshFromProcessor();
            expect (! editor->getStemBadge().isVisible(), u8 ("ohne Platte keine Stem-Anzeige"));

            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            expect (waitForProgress (p, 0.1, 20000), u8 ("Fortschritt läuft"));
            editor->refreshFromProcessor();
            expect (editor->getStemBadge().isVisible());
            expect (editor->getStemBadge().getText().endsWith (" %"), editor->getStemBadge().getText());
            expect (p.getStems() == nullptr || ! p.getStems()->isComplete(), u8 ("noch nicht fertig"));

            const auto st = waitForStems (p, 60000);
            expect (st.state == StemStatus::State::ready, st.message);
            expectWithinAbsoluteError (st.progress, 1.0, 1.0e-9);
            expect (st.seconds > 0.0);
            const auto stems = p.getStems();
            expect (stems != nullptr && stems->recordId == p.getRecordStatus().recordId);
            if (stems != nullptr)
            {
                const int fromModel[dig::kNumStems] = { 3, 0, 1, 2 };
                for (int s = 0; s < dig::kNumStems; ++s)
                {
                    const auto& stem = stems->stems[(size_t) s];
                    expectEquals ((int) stem.numFrames, kSignalFrames);
                    expect (stem.isStereo());
                    std::vector<float> want ((size_t) kSignalFrames);
                    for (size_t i = 0; i < want.size(); ++i)
                        want[i] = 0.5f * ref[(size_t) fromModel[s] * 2 * kSignalFrames + i];
                    const double err = relativeErrorDb (stem.toFloat().left.data(), want.data(), want.size());
                    logMessage ("    " + juce::String (dig::stemName (s)) + u8 (" über den Ladeweg: ") + juce::String (err, 1) + " dB");
                    // WAV (24 bit) statt float -> minimal schlechter als im Kern-Test
                    expect (err < -50.0, juce::String (dig::stemName (s)) + " " + juce::String (err, 1) + " dB");
                }
            }
            expect (st.padsReady, u8 ("fertig -> Pads auch"));
            editor->refreshFromProcessor();
            expect (editor->getStemBadge().getText().startsWith ("done"), editor->getStemBadge().getText());
            expect (editor->getStemBadge().isLedOn());
            juce::String tags;
            for (int pad = 0; pad < dig::kNumPads; ++pad)
            {
                const int v = p.getPadVocals (pad);
                expect (v == 0 || v == 1, u8 ("vox-Tag bekannt"));
                const auto tag = editor->getPad (pad).getTag();
                if (dig::isLoopPad (pad))
                    expect (tag == (v == 1 ? "vox" : ""), tag);
                tags << " " << (tag.isEmpty() ? "-" : tag);
            }
            expectEquals (editor->getPad (5).getTag(), juce::String ("drums"));
            expectEquals (editor->getPad (6).getTag(), juce::String ("wild"));
            logMessage (u8 ("    Tags:") + tags);
            expect (editor->getStemBadge().getTooltip().contains ("VOX"));

            // Echte Stems hören: VOX stumm -> Ausgang = DRUMS + BASS + MUSIC an derselben Stelle
            expect (activate (p));
            block (p);
            expect (p.areStemsInEngine(), u8 ("Stems im Audio-Thread"));
            expect (! p.isEnginePlayingStems(), u8 ("alle an -> Original"));
            p.setStemOn (dig::kStemVox, false);
            for (int i = 0; i < 4; ++i)
                block (p);
            expect (p.isEnginePlayingStems());
            if (stems != nullptr)
            {
                const auto& parts = stems->stems;
                const double err = playPad1AndCompare (p, [&] (int64_t k)
                {
                    return parts[dig::kStemDrums].sample (0, k) + parts[dig::kStemBass].sample (0, k)
                           + parts[dig::kStemMusic].sample (0, k);
                });
                logMessage (u8 ("    VOX stumm, Ausgang vs. DRUMS+BASS+MUSIC: ") + juce::String (err, 1) + " dB");
                expect (err < -80.0, juce::String (err, 1) + " dB");
            }
            base.reset();

            // Cache: dieselbe Platte nochmal -> nicht neu rechnen, sondern aus dem Cache (Test-Ordner)
            const dig::StemCache cache (DigAudioProcessor::stemCacheDirectory, DigAudioProcessor::stemCacheMaxBytes);
            for (int i = 0; i < 100 && cache.totalBytes() == 0; ++i)
                juce::Thread::sleep (50);   // wird nach „fertig“ im Hintergrund geschrieben
            expect (cache.totalBytes() > 0, u8 ("Stems im Cache gespeichert"));
            DigAudioProcessor again;
            again.setStemsEnabled (true);
            again.prepareToPlay (44100.0, 512);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            again.loadFile (song);
            expect (again.waitForLoadToFinish (20000));
            const auto cached = waitForStems (again, 20000);
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            logMessage (u8 ("    zweites Laden mit Cache: ") + juce::String (ms, 0) + " ms (statt neu trennen)");
            expect (cached.state == StemStatus::State::ready && cached.fromCache, u8 ("aus dem Cache"));
            expect (ms < 5000.0, juce::String (ms, 0) + " ms");
            expect (cached.voxShare >= 0.0 && cached.voxShare <= 1.0);
            const auto fromCache = again.getStems();
            expect (fromCache != nullptr && stems != nullptr && fromCache->isComplete());
            if (fromCache != nullptr && stems != nullptr)
                for (int k = 0; k < dig::kNumStems; ++k)
                {
                    // 16 bit wie im Speicher: bitgleich zurück
                    const auto& a = fromCache->stems[(size_t) k];
                    const auto& b = stems->stems[(size_t) k];
                    expect (a.left == b.left && a.right == b.right && a.leftScale == b.leftScale && a.rightScale == b.rightScale,
                            juce::String (dig::stemName (k)) + u8 (" aus dem Cache nicht bitgleich"));
                }
            std::unique_ptr<juce::AudioProcessorEditor> againEditor (again.createEditor());
            if (auto* e = dynamic_cast<DigAudioProcessorEditor*> (againEditor.get()))
            {
                e->refreshFromProcessor();
                expect (e->getStemBadge().getText().endsWith ("cached"), e->getStemBadge().getText());
            }
        }

        beginTest (u8 ("Mixer: Parameter, Solo-Regel, Speichern; neue Platte = alle an, geöffnetes Projekt behält sie"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            for (int st = 0; st < dig::kNumStems; ++st)
                expect (p.isStemOn (st) && ! p.isStemSolo (st) && p.isStemAudible (st));
            // in der DAW sichtbar: „VOX“, „VOX Solo“ …
            juce::StringArray names;
            for (auto* param : p.getParameters())
                names.add (param->getName (64));
            for (int st = 0; st < dig::kNumStems; ++st)
                expect (names.contains (dig::stemName (st)) && names.contains (juce::String (dig::stemName (st)) + " Solo"),
                        names.joinIntoString (", "));

            p.loadFile (shortSong);
            expect (p.waitForLoadToFinish (20000));
            p.setStemOn (dig::kStemDrums, false);
            expect (! p.isStemAudible (dig::kStemDrums) && p.isStemAudible (dig::kStemVox));
            p.setStemSolo (dig::kStemBass, true);
            expect (p.isStemAudible (dig::kStemBass) && ! p.isStemAudible (dig::kStemVox) && ! p.isStemAudible (dig::kStemMusic));
            p.setStemSolo (dig::kStemDrums, true);
            expect (p.isStemAudible (dig::kStemDrums), u8 ("Solo schlägt aus"));

            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.setStateInformation (state.getData(), (int) state.getSize());
            expect (q.waitForLoadToFinish (20000));
            expect (q.getRecordStatus().state == RecordStatus::State::ready);
            expect (! q.isStemOn (dig::kStemDrums) && q.isStemSolo (dig::kStemBass) && q.isStemSolo (dig::kStemDrums),
                    u8 ("Projekt öffnen behält Mixer"));

            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            for (int st = 0; st < dig::kNumStems; ++st)
                expect (p.isStemOn (st) && ! p.isStemSolo (st), u8 ("neue Platte: alle Stems an"));

            // LOCK („keeps mutes“): an = Stumm/Solo bleiben bei neuer Platte; im Projekt gespeichert; DAW-Name „LOCK“
            expect (names.contains ("LOCK"), names.joinIntoString (", "));
            expect (! p.isStemLock());
            p.setStemOn (dig::kStemVox, false);
            p.setStemSolo (dig::kStemMusic, true);
            p.setStemLock (true);
            p.loadFile (shortSong);
            expect (p.waitForLoadToFinish (20000));
            expect (! p.isStemOn (dig::kStemVox) && p.isStemSolo (dig::kStemMusic), u8 ("LOCK an: Mutes bleiben"));
            juce::MemoryBlock lockedState;
            p.getStateInformation (lockedState);
            DigAudioProcessor r;
            r.setStemsEnabled (false);
            r.setStateInformation (lockedState.getData(), (int) lockedState.getSize());
            expect (r.waitForLoadToFinish (20000));
            expect (r.isStemLock() && ! r.isStemOn (dig::kStemVox), u8 ("LOCK im Projekt gespeichert"));
            p.setStemLock (false);
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            for (int st = 0; st < dig::kNumStems; ++st)
                expect (p.isStemOn (st) && ! p.isStemSolo (st), u8 ("LOCK aus: wieder alle an"));
        }

        beginTest (u8 ("Mixer hörbar (Stems direkt übergeben): Original, Stumm, Solo, Pegel, Fenster"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            expect (activate (p));

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            juce::String loadError;
            const auto rec = dig::loadRecord (song, formats, loadError);
            expect (rec != nullptr, loadError);
            if (rec == nullptr || editor == nullptr)
                return;
            const auto& x = rec->audio.left;
            const float share[dig::kNumStems] = { 0.4f, 0.3f, 0.2f, 0.1f };
            auto set = std::make_shared<dig::StemSet>();
            set->recordId = p.getRecordStatus().recordId;
            set->secondsTaken = 12.0;
            for (int st = 0; st < dig::kNumStems; ++st)
            {
                auto a = rec->audio;
                for (auto& v : a.left) v *= share[st];
                for (auto& v : a.right) v *= share[st];
                set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
            }

            // vor den Stems: Knöpfe gedimmt, Hinweis
            editor->refreshFromProcessor();
            expect (! editor->getStemChannel (0).getView().ready);
            expect (editor->getStemChannel (0).getTooltip().contains (u8 ("once")));

            // VOX schon stumm, bevor die Stems da sind: es spielt das Original
            p.setStemOn (dig::kStemVox, false);
            double err = playPad1AndCompare (p, [&] (int64_t k) { return x[(size_t) k]; });
            expect (err < -100.0, u8 ("ohne Stems: Original ") + juce::String (err, 1) + " dB");

            // Stems liegen in 16 bit vor (Skala je Block): Rundungsrauschen hier rechnerisch −85,8 dB unter dem Signal
            constexpr double kStemErrorDb = -84.0;
            p.setStemsForTests (set);
            for (int i = 0; i < 4; ++i)
                block (p);
            expect (p.areStemsInEngine() && p.isEnginePlayingStems());
            err = playPad1AndCompare (p, [&] (int64_t k) { return 0.6f * x[(size_t) k]; });
            logMessage (u8 ("    VOX stumm: ") + juce::String (err, 1) + " dB");
            expect (err < kStemErrorDb, juce::String (err, 1) + " dB");

            p.setStemSolo (dig::kStemBass, true);
            block (p); block (p); block (p);
            err = playPad1AndCompare (p, [&] (int64_t k) { return 0.2f * x[(size_t) k]; });
            expect (err < kStemErrorDb, u8 ("Solo BASS: ") + juce::String (err, 1) + " dB");

            p.setStemSolo (dig::kStemBass, false);
            p.setStemOn (dig::kStemVox, true);
            for (int i = 0; i < 4; ++i)
                block (p);
            expect (! p.isEnginePlayingStems());
            err = playPad1AndCompare (p, [&] (int64_t k) { return x[(size_t) k]; });
            expect (err < -100.0, u8 ("alle an: Original ") + juce::String (err, 1) + " dB");

            // Pegel + Fenster
            for (int st = 0; st < dig::kNumStems; ++st)
                p.takeStemLevel (st);
            block (p, dig::noteForPad (0));
            for (int i = 0; i < 8; ++i)
                block (p);
            float vox = p.takeStemLevel (dig::kStemVox), music = p.takeStemLevel (dig::kStemMusic);
            expect (vox > 0.0f && vox > music * 3.0f, juce::String (vox) + " / " + juce::String (music));
            expectEquals (p.takeStemLevel (dig::kStemVox), 0.0f, u8 ("Abholen setzt zurück"));

            block (p, dig::noteForPad (0));
            block (p);
            editor->refreshFromProcessor();
            auto& voxChannel = editor->getStemChannel (dig::kStemVox);
            expect (voxChannel.getView().ready && voxChannel.getView().on && voxChannel.getView().level > 0.0f);
            expect (voxChannel.getTooltip().contains ("Solo") || voxChannel.getTooltip().contains ("S ="));
            expect (! voxChannel.getOnArea().isEmpty() && ! voxChannel.getSoloArea().isEmpty()
                    && ! voxChannel.getOnArea().intersects (voxChannel.getSoloArea()));
            expectEquals (dig::theme::text (dig::stemName (dig::kStemVox)), juce::String ("VOX"));

            voxChannel.onToggle();
            expect (! p.isStemOn (dig::kStemVox));
            expect (! editor->getStemChannel (dig::kStemVox).getView().audible);
            editor->getStemChannel (dig::kStemDrums).onSolo();
            expect (p.isStemSolo (dig::kStemDrums));
            expect (! editor->getStemChannel (dig::kStemBass).getView().audible, u8 ("Solo DRUMS dimmt BASS"));
            editor->getStemChannel (dig::kStemDrums).onSolo();
            voxChannel.onToggle();
            expect (p.isStemOn (dig::kStemVox) && ! p.isStemSolo (dig::kStemDrums));

            // Pegel-Skala
            expectWithinAbsoluteError (StemChannel::meterFraction (1.0f), 1.0f, 1.0e-6f);
            expectWithinAbsoluteError (StemChannel::meterFraction (0.0f), 0.0f, 1.0e-6f);
            expectWithinAbsoluteError (StemChannel::meterFraction (std::pow (10.0f, -24.0f / 20.0f)), 0.5f, 1.0e-4f);

            // Neue Platte: alte Stems gelten nicht mehr (ID), Original spielt
            p.loadFile (shortSong);
            expect (p.waitForLoadToFinish (20000));
            expect (activate (p));
            block (p);
            expect (! p.areStemsInEngine(), u8 ("Stems der alten Platte werden nicht benutzt"));
            base.reset();
        }

        beginTest (u8 ("Fenster: VOX leer -> Hinweis; LOCK-Knopf schaltet den Parameter"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            p.loadFile (shortSong);
            expect (p.waitForLoadToFinish (20000));
            if (editor == nullptr)
                return;
            const auto rs = p.getRecordStatus();
            const auto makeSet = [&rs] (float vox)
            {
                auto set = std::make_shared<dig::StemSet>();
                set->recordId = rs.recordId;
                for (int st = 0; st < dig::kNumStems; ++st)
                {
                    dig::AudioData a;
                    a.sampleRate = rs.sampleRate;
                    a.numFrames = (int64_t) std::llround (rs.lengthSeconds * rs.sampleRate);
                    a.left.assign ((size_t) a.numFrames, st == dig::kStemVox ? vox : 0.2f);
                    if (rs.stereo)
                        a.right = a.left;
                    set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
                }
                return set;
            };
            p.setStemsForTests (makeSet (0.0f));
            editor->refreshFromProcessor();
            expect (editor->getStemChannel (dig::kStemVox).getView().empty, u8 ("ohne Gesang: Hinweis"));
            expect (editor->getStemChannel (dig::kStemVox).getTooltip().contains ("vocals"));
            expect (! editor->getStemChannel (dig::kStemDrums).getView().empty);
            p.setStemsForTests (makeSet (0.2f));
            editor->refreshFromProcessor();
            expect (! editor->getStemChannel (dig::kStemVox).getView().empty, u8 ("mit Gesang: kein Hinweis"));

            expect (! p.isStemLock() && ! editor->getStemLockButton().isLocked());
            editor->getStemLockButton().onClick();
            expect (p.isStemLock() && editor->getStemLockButton().isLocked());
            expect (editor->getStemLockButton().getTooltip().contains ("stay"));
            editor->getStemLockButton().onClick();
            expect (! p.isStemLock());
            base.reset();
        }

        beginTest (u8 ("Neue Datei während der Trennung: alte bricht ab, neue wird getrennt (48 kHz Mono)"));
        {
            clearStemCache();
            DigAudioProcessor p;
            p.setStemsEnabled (true);
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            expect (waitForProgress (p, 0.05, 20000));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            p.loadFile (shortSong);
            expect (p.waitForLoadToFinish (20000));
            const auto switchMs = juce::Time::getMillisecondCounterHiRes() - t0;
            logMessage (u8 ("    Wechsel während der Trennung: ") + juce::String (juce::roundToInt (switchMs)) + " ms");
            expect (switchMs < 5000.0);
            const auto st = waitForStems (p, 60000);
            expect (st.state == StemStatus::State::ready);
            const auto stems = p.getStems();
            expect (stems != nullptr && stems->recordId == p.getRecordStatus().recordId);
            if (stems != nullptr)
            {
                expectEquals ((int) stems->stems[0].numFrames, 48000 * 9);
                expect (! stems->stems[0].isStereo());
                expectEquals (stems->stems[0].sampleRate, 48000.0);
            }
        }

        beginTest (u8 ("Datei scheitert während der Trennung: alte Platte wird trotzdem fertig getrennt"));
        {
            clearStemCache();
            DigAudioProcessor p;
            p.setStemsEnabled (true);
            p.loadFile (shortSong);
            expect (p.waitForLoadToFinish (20000));
            expect (waitForProgress (p, 0.01, 20000));
            const auto id = p.getRecordStatus().recordId;
            p.loadFile (tmp.file ("gibt es nicht.wav"));
            expect (p.waitForLoadToFinish (20000));
            expect (p.getRecordStatus().state == RecordStatus::State::ready && p.getRecordStatus().recordId == id);
            const auto st = waitForStems (p, 60000);
            expect (st.state == StemStatus::State::ready && st.recordId == id);
        }

        beginTest (u8 ("Plugin schließen während der Trennung: wartet nicht lange"));
        {
            clearStemCache();
            auto p = std::make_unique<DigAudioProcessor>();
            p->setStemsEnabled (true);
            p->loadFile (song);
            expect (p->waitForLoadToFinish (20000));
            expect (waitForProgress (*p, 0.05, 20000));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            p.reset();
            const auto closeMs = juce::Time::getMillisecondCounterHiRes() - t0;
            logMessage (u8 ("    Schließen während der Trennung: ") + juce::String (juce::roundToInt (closeMs)) + " ms");
            expect (closeMs < 3000.0, juce::String (closeMs) + " ms");
        }

        beginTest (u8 ("Ohne Stem-Engine: Meldung statt Absturz; Trennung aus = keine Anzeige"));
        {
            testing::TempDir empty;
            setEnv ("DIG_STEMS_DIR", empty.dir.getFullPathName());
            {
                DigAudioProcessor p;
                p.setStemsEnabled (true);
                std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
                auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
                p.loadFile (shortSong);
                expect (p.waitForLoadToFinish (20000));
                const auto st = waitForStems (p, 5000);
                expect (st.state == StemStatus::State::unavailable);
                expect (st.message.isNotEmpty());
                expect (p.getStems() == nullptr);
                if (editor != nullptr)
                {
                    editor->refreshFromProcessor();
                    expect (editor->getStemBadge().isVisible());
                    expectEquals (editor->getStemBadge().getText(), u8 ("not installed"));
                }
            }
            setEnv ("DIG_STEMS_DIR", {});

            DigAudioProcessor off;
            off.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (off.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            off.loadFile (shortSong);
            expect (off.waitForLoadToFinish (20000));
            expect (off.getStemStatus().state == StemStatus::State::none);
            if (editor != nullptr)
            {
                editor->refreshFromProcessor();
                expect (! editor->getStemBadge().isVisible());
            }
        }
    }
};

static StemPluginTests stemPluginTests;

//==============================================================================
// Stem-Cache ohne Stem-Engine (läuft auch unter Linux/Windows)
class StemCacheFileTests final : public juce::UnitTest
{
public:
    StemCacheFileTests() : juce::UnitTest ("StemCache", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Temp-Datei bleibt bei Fehler nicht liegen, alte Reste räumt trim() weg, frische bleiben"));
        {
            testing::TempDir tmp;
            const auto dir = tmp.file ("Stems");
            dig::AudioData audio;
            audio.sampleRate = 44100.0;
            audio.numFrames = 4410;
            audio.left.assign ((size_t) audio.numFrames, 0.25f);   // Mono
            auto set = std::make_shared<dig::StemSet>();
            for (auto& s : set->stems)
                s = dig::StemAudio::fromFloat (audio);
            const uint64_t key = dig::audioFingerprint (audio);
            const dig::StemCache cache (dir, 1 << 30);
            const auto temps = [&dir] { return dir.findChildFiles (juce::File::findFiles, false, "*tmp").size(); };

            // Ziel ist (warum auch immer) ein Ordner: Umbenennen scheitert -> nichts Halbes bleibt liegen
            expect (cache.fileFor (key).getChildFile ("x").create().wasOk());
            expect (! cache.store (key, *set));
            expectEquals (temps(), 0, u8 ("keine 130-MB-Leiche nach Fehler"));
            cache.fileFor (key).deleteRecursively();

            const auto stale = dir.getChildFile ("0000000000000001-alt.digstems-tmp"), legacy = dir.getChildFile ("0000000000000002.tmp");
            const auto fresh = dir.getChildFile ("0000000000000003-läuft noch.digstems-tmp");
            for (const auto& f : { stale, legacy, fresh })
                expect (f.replaceWithText ("halb"));
            const auto old = juce::Time::getCurrentTime() - juce::RelativeTime::days (2.0);
            expect (stale.setLastModificationTime (old) && legacy.setLastModificationTime (old));
            expect (cache.store (key, *set));
            expect (! stale.exists() && ! legacy.exists(), u8 ("Reste älter als 1 h: weg"));
            expect (fresh.exists(), u8 ("evtl. noch in Arbeit (andere Instanz): bleibt"));
            const auto back = cache.load (key, audio);
            expect (back != nullptr && back->isComplete() && ! back->stems[0].isStereo(), u8 ("Mono zurück"));
        }
    }
};

static StemCacheFileTests stemCacheFileTests;
