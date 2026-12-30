// Signalsmith Stretch zuerst einbinden: es zieht (für die schnelle FFT) Accelerate mit alten Mac-Headern,
// deren Namen (Point, Component) sich sonst mit JUCE beißen („reference to 'Point' is ambiguous“).
#include <signalsmith-stretch.h>

#include <JuceHeader.h>
#include "TestHelpers.h"

#include "Core/SamplePlayer.h"
#include "Core/TempoSync.h"
#include "Core/KeyLock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#if defined (_WIN32)
 #include <malloc.h>   // _aligned_malloc/_aligned_free
#endif
#include <vector>

using testing::u8;
using testing::scaledTimeoutMs;
using testing::Rendered;

//==============================================================================
// Speicher-Zähler: zählt Allokationen nur, solange countAllocations auf diesem Thread an ist.
// (Damit prüfen wir die Regel „Audio-Thread allokiert nie“ für den Stretcher.)
namespace
{
    thread_local bool countAllocations = false;
    std::atomic<int> allocationCount { 0 };
    std::vector<float>* volatile probeSink = nullptr;
    void* volatile alignedSink = nullptr;
}

// Alle Varianten (auch nothrow, [] und ausgerichtet) sind ersetzt und zählen – sonst holt z. B. std::stable_sort
// seinen Puffer per nothrow-new aus der Laufzeit (ASan) und gibt ihn über das ersetzte delete frei (alloc-dealloc-mismatch).
// Paare: nicht ausgerichtet malloc/free; ausgerichtet (align_val_t, über-ausgerichtete Typen) posix_memalign/free bzw.
// unter Windows _aligned_malloc/_aligned_free. Der Standard verlangt, dass ausgerichtetes new nur mit ausgerichtetem delete
// freigegeben wird – daher bleibt jede Familie in sich geschlossen.
namespace
{
    // 99. Perzentil (statt Maximum) – robust gegen eine einzelne Unterbrechung
    double percentile99 (std::vector<double> v)
    {
        if (v.empty())
            return 0.0;
        std::sort (v.begin(), v.end());
        return v[std::min (v.size() - 1, (size_t) ((double) v.size() * 0.99))];
    }

    void countIfEnabled() noexcept
    {
        if (countAllocations)
            allocationCount.fetch_add (1);
    }

    void* countedAlloc (std::size_t size) noexcept
    {
        countIfEnabled();
        return std::malloc (size == 0 ? 1 : size);
    }

    void* countedAlignedAlloc (std::size_t size, std::align_val_t al) noexcept
    {
        countIfEnabled();
        auto alignment = static_cast<std::size_t> (al);
        if (alignment < sizeof (void*))
            alignment = sizeof (void*);
        if (size == 0)
            size = 1;
       #if defined (_WIN32)
        return _aligned_malloc (size, alignment);
       #else
        void* p = nullptr;
        return posix_memalign (&p, alignment, size) == 0 ? p : nullptr;
       #endif
    }

    void alignedFree (void* p) noexcept
    {
       #if defined (_WIN32)
        _aligned_free (p);
       #else
        std::free (p);
       #endif
    }
}

// GCC kennt das Ersetzen nicht und meldet free() auf new-Speicher als „mismatched“ (Fehlalarm) – nur dort stummschalten.
// clang meldet die sized-delete-Varianten ohne -fsized-deallocation als „missing prototype“.
#if defined (__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Wmissing-prototypes"
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new (std::size_t size)
{
    if (void* p = countedAlloc (size))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size)
{
    if (void* p = countedAlloc (size))
        return p;
    throw std::bad_alloc();
}
void* operator new (std::size_t size, const std::nothrow_t&) noexcept { return countedAlloc (size); }
void* operator new[] (std::size_t size, const std::nothrow_t&) noexcept { return countedAlloc (size); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }
void operator delete (void* p, const std::nothrow_t&) noexcept { std::free (p); }
void operator delete[] (void* p, const std::nothrow_t&) noexcept { std::free (p); }

void* operator new (std::size_t size, std::align_val_t al)
{
    if (void* p = countedAlignedAlloc (size, al))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size, std::align_val_t al)
{
    if (void* p = countedAlignedAlloc (size, al))
        return p;
    throw std::bad_alloc();
}
void* operator new (std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept { return countedAlignedAlloc (size, al); }
void* operator new[] (std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept { return countedAlignedAlloc (size, al); }
void operator delete (void* p, std::align_val_t) noexcept { alignedFree (p); }
void operator delete[] (void* p, std::align_val_t) noexcept { alignedFree (p); }
void operator delete (void* p, std::size_t, std::align_val_t) noexcept { alignedFree (p); }
void operator delete[] (void* p, std::size_t, std::align_val_t) noexcept { alignedFree (p); }
void operator delete (void* p, std::align_val_t, const std::nothrow_t&) noexcept { alignedFree (p); }
void operator delete[] (void* p, std::align_val_t, const std::nothrow_t&) noexcept { alignedFree (p); }

#if defined (__clang__)
 #pragma clang diagnostic pop
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#endif

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kChopFrames = 24000;   // 0,5 s pro Chop

    Rendered render (dig::SamplePlayer& player, int numSamples, int blockSize = 512)
    {
        Rendered r;
        r.left.assign ((size_t) numSamples, 0.0f);
        r.right.assign ((size_t) numSamples, 0.0f);
        float* channels[] = { r.left.data(), r.right.data() };
        for (int pos = 0; pos < numSamples; pos += blockSize)
            player.render (channels, 2, pos, std::min (blockSize, numSamples - pos));
        return r;
    }

    // Grundfrequenz: erster bis letzter Aufwärts-Nulldurchgang (interpoliert) / Anzahl Perioden
    double measureHz (const std::vector<float>& x, int from, int to)
    {
        double first = -1.0, last = -1.0;
        int c = 0;
        for (int i = std::max (1, from); i < to; ++i)
        {
            const float a = x[(size_t) i - 1], b = x[(size_t) i];
            if (a < 0.0f && b >= 0.0f)
            {
                const double at = (i - 1) + (double) (-a / (b - a));
                if (first < 0.0) first = at;
                last = at;
                ++c;
            }
        }
        return c >= 2 ? (c - 1) * kSr / (last - first) : 0.0;
    }

    int firstAbove (const std::vector<float>& x, float threshold)
    {
        for (size_t i = 0; i < x.size(); ++i)
            if (std::abs (x[i]) > threshold)
                return (int) i;
        return -1;
    }
}

//==============================================================================
// Vorbereitung 3.3: die heruntergeladene Bibliothek baut und arbeitet auf diesem Rechner
class StretchLibraryTests final : public juce::UnitTest
{
public:
    StretchLibraryTests() : juce::UnitTest ("StretchLibrary", "DIG") {}

    // Grundfrequenz über Nulldurchgänge (reicht für einen reinen Sinus)
    static double zeroCrossingHz (const std::vector<float>& x, int from, int to)
    {
        int crossings = 0;
        for (int i = from + 1; i < to; ++i)
            if (x[(size_t) i - 1] < 0.0f && x[(size_t) i] >= 0.0f)
                ++crossings;
        return crossings * kSr / (double) (to - from);
    }

    void runTest() override
    {
        beginTest (u8 ("Signalsmith Stretch: 440 Hz um +12 st -> 880 Hz, Länge bleibt gleich"));
        {
            signalsmith::stretch::SignalsmithStretch<float> stretch;
            stretch.presetDefault (1, (float) kSr);
            stretch.setTransposeSemitones (12.0f);

            const int n = (int) kSr * 2;
            std::vector<float> in ((size_t) n), out ((size_t) n, 0.0f);
            for (int i = 0; i < n; ++i)
                in[(size_t) i] = 0.4f * (float) std::sin (6.283185307179586 * 440.0 * i / kSr);
            for (int pos = 0; pos < n; pos += 512)
            {
                const int len = std::min (512, n - pos);
                float* inPtr[] = { in.data() + pos };
                float* outPtr[] = { out.data() + pos };
                stretch.process (inPtr, len, outPtr, len);   // gleich viele Samples rein wie raus = Tempo bleibt
            }
            const double hz = zeroCrossingHz (out, n / 2, n);
            logMessage (u8 ("    erkannt: ") + juce::String (hz, 1) + " Hz, Latenz " + juce::String (stretch.inputLatency() + stretch.outputLatency())
                        + " Samples");
            expectWithinAbsoluteError (hz, 880.0, 10.0);
        }
    }
};

//==============================================================================
// Schritt 3.3: Pitch ohne TAPE im SamplePlayer (Tonhöhe ändert sich, Tempo nicht)
class TransposeTests final : public juce::UnitTest
{
public:
    TransposeTests() : juce::UnitTest ("Transpose", "DIG") {}

    void runTest() override
    {
        // 220-Hz-Sinus, mono, 7 Chops à 0,5 s
        const auto sine = testing::makeSineRecord (kSr, (int64_t) kChopFrames * dig::kNumPads, 220.0, 0.5f);

        auto makePlayer = [&] (dig::PlayMode mode, bool gate, const dig::Record* rec, double semis)
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (rec);
            p.setMode (mode, gate);
            p.setTranspose (semis);
            return p;
        };

        beginTest (u8 ("+12 / +7 / −5 / −12 st: Tonhöhe stimmt, Länge (Tempo) bleibt gleich"));
        for (const double semis : { 12.0, 7.0, -5.0, -12.0 })
        {
            auto p = makePlayer (dig::PlayMode::trig, false, sine.get(), semis);
            expect (p.isTransposing());
            p.padDown (3);
            const auto r = render (p, kChopFrames * 2);
            const int len = r.audibleSamples (1.0e-4f);
            expectWithinAbsoluteError ((double) len, (double) kChopFrames, kChopFrames * 0.01,
                                       u8 ("Länge bei ") + juce::String (semis) + " st");
            const double hz = measureHz (r.left, kChopFrames / 5, kChopFrames * 4 / 5);
            const double want = 220.0 * std::pow (2.0, semis / 12.0);
            logMessage ("    " + juce::String (semis) + " st: " + juce::String (hz, 2) + " Hz (soll " + juce::String (want, 2)
                        + u8 ("), Länge ") + juce::String (len) + " / " + juce::String (kChopFrames));
            expectWithinAbsoluteError (hz, want, want * 0.005, juce::String (semis) + " st: " + juce::String (hz, 2) + " Hz");
        }

        beginTest (u8 ("Pad klingt sofort (keine ~120 ms Verzögerung des Stretchers)"));
        {
            auto plain = makePlayer (dig::PlayMode::loop, true, sine.get(), 0.0);
            auto shifted = makePlayer (dig::PlayMode::loop, true, sine.get(), 5.0);
            plain.padDown (2);
            shifted.padDown (2);
            const auto a = render (plain, 4800), b = render (shifted, 4800);
            const int startPlain = firstAbove (a.left, 0.1f), startShifted = firstAbove (b.left, 0.1f);
            logMessage (u8 ("    hörbar ab Sample ") + juce::String (startShifted) + u8 (" (ohne Transpose: ") + juce::String (startPlain) + ")");
            expect (startShifted >= 0 && startShifted < (int) (0.006 * kSr), u8 ("innerhalb 6 ms: ") + juce::String (startShifted));
            float early = 0.0f;
            for (int i = 0; i < 480; ++i)
                early = std::max (early, std::abs (b.left[(size_t) i]));
            expect (early > 0.3f, u8 ("in den ersten 10 ms schon laut: ") + juce::String (early));
        }

        beginTest (u8 ("Keine Klicks: Start, Loop-Punkte, Pad-Wechsel, Regler ziehen, Transpose an/aus beim Spielen"));
        {
            // 220 Hz · 2^(7/12) ≈ 330 Hz: natürliche Stufe ≈ 0,5 · 2π · 330 / 48000 ≈ 0,022
            auto p = makePlayer (dig::PlayMode::loop, true, sine.get(), 7.0);
            Rendered all;
            p.padDown (1);                       all.append (render (p, kChopFrames * 2 + 3000));   // Start + Loop-Punkte
            p.padDown (4);                       all.append (render (p, 6000));                     // Pad-Wechsel
            for (int step = 0; step < 20; ++step)                                                   // Regler 7 -> 2 st
            {
                p.setTranspose (7.0 - step * 0.25);
                all.append (render (p, 512));
            }
            p.setTranspose (0.0);                all.append (render (p, 6000));                     // Stretcher raus
            p.setTranspose (-3.0);               all.append (render (p, 6000));                     // Stretcher rein
            p.padUp (4);                         all.append (render (p, 3000));                     // Stopp
            expect (all.peak() > 0.3f);
            logMessage (u8 ("    größte Stufe ") + juce::String (all.maxStep(), 4) + u8 (" (natürlich ≈ 0,022)"));
            expect (all.maxStep() < 0.04f, u8 ("größte Stufe ") + juce::String (all.maxStep(), 4));
            expect (p.isSilent());
        }

        beginTest (u8 ("Transpose an/aus während ein Pad spielt: Stelle im Chop bleibt"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, sine.get(), 0.0);
            p.padDown (0);
            render (p, kChopFrames / 2);
            const float before = p.progress();
            p.setTranspose (4.0);
            render (p, 480);
            expectEquals (p.activePad(), 0);
            expectWithinAbsoluteError (p.progress(), before + 480.0f / kChopFrames, 0.002f);
        }

        beginTest (u8 ("Ohne prepare / Transpose 0 / Grenzen / Datei mit 24 kHz / Mono-Ausgang"));
        {
            dig::SamplePlayer raw;
            raw.setRecord (sine.get());
            raw.setTranspose (5.0);           // ohne Stretcher: spielt einfach ohne Transpose
            raw.padDown (0);
            expect (render (raw, 2000).peak() > 0.3f);

            dig::SamplePlayer p;
            p.setTranspose (99.0);
            expectEquals (p.getTranspose(), 24.0);
            p.setTranspose (-99.0);
            expectEquals (p.getTranspose(), -24.0);
            p.setTranspose (0.0);
            expect (! p.isTransposing());

            const auto half = testing::makeSineRecord (24000.0, (int64_t) (kChopFrames / 2) * dig::kNumPads, 220.0, 0.5f);
            auto q = makePlayer (dig::PlayMode::trig, false, half.get(), 12.0);
            q.padDown (2);
            const auto r = render (q, kChopFrames * 2);
            expectWithinAbsoluteError ((double) r.audibleSamples (1.0e-4f), (double) kChopFrames, kChopFrames * 0.01);
            expectWithinAbsoluteError (measureHz (r.left, kChopFrames / 5, kChopFrames * 4 / 5), 440.0, 2.2);

            auto m = makePlayer (dig::PlayMode::loop, true, sine.get(), 3.0);
            m.padDown (0);
            std::vector<float> mono (4096, 0.0f);
            float* ch[] = { mono.data() };
            m.render (ch, 1, 0, 4096);
            float peak = 0.0f;
            for (auto v : mono) peak = std::max (peak, std::abs (v));
            expect (peak > 0.3f);
        }

        beginTest (u8 ("Anschlag mit Transpose – kein Kaltstart-Zuschlag, Block-Zeit (99. Perzentil) begrenzt"));
        {
            // Block 64 (wie das Messprogramm /tmp/h4/bench). Anschlag-Blöcke eines frischen Players (jeder Stretcher-Platz
            // zum ersten Mal belegt) gegen spätere Anschläge (alle Plätze schon benutzt). Gemessen: beide gleich
            // teuer (~0,85 ms outputSeek + ~0,33 ms erstes Stück) – die Spitze ist der Start selbst, kein Kaltstart; ein
            // Vorwärmen beim prepare brächte nichts. Der Test hält fest, dass es so bleibt.
            constexpr int kBlock = 64;
            std::vector<float> l ((size_t) kBlock), r ((size_t) kBlock);
            float* ch[] = { l.data(), r.data() };
            std::vector<double> cold, warm;
            for (int trial = 0; trial < 5; ++trial)
            {
                auto p = makePlayer (dig::PlayMode::loop, true, sine.get(), 3.0);
                for (int round = 0; round < 3; ++round)
                    for (int pad = 0; pad < dig::kNumPads; ++pad)
                    {
                        const auto t0 = std::chrono::steady_clock::now();
                        p.padDown (pad);
                        p.render (ch, 2, 0, kBlock);
                        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
                        (round == 0 ? cold : warm).push_back (ms);
                        for (int b = 0; b < 40; ++b)
                            p.render (ch, 2, 0, kBlock);
                    }
            }
            const auto median = [] (std::vector<double> v)
            {
                std::sort (v.begin(), v.end());
                return v[v.size() / 2];
            };
            const double worst = std::max (*std::max_element (cold.begin(), cold.end()), *std::max_element (warm.begin(), warm.end()));
            // geprüft wird das 99. Perzentil – eine einzelne Unterbrechung auf dem CI-Rechner zählt nicht
            auto all = cold;
            all.insert (all.end(), warm.begin(), warm.end());
            const double p99 = percentile99 (all);
            logMessage (u8 ("    Anschlag-Block (64): Median kalt ") + juce::String (median (cold), 3) + u8 (" ms, warm ")
                        + juce::String (median (warm), 3) + u8 (" ms, 99. Perzentil ") + juce::String (p99, 3)
                        + u8 (" ms, schlimmster ") + juce::String (worst, 3) + " ms");
            expect (median (cold) < median (warm) * 1.5 + 0.1 * testing::timeoutScale(), u8 ("kein Kaltstart-Zuschlag"));
            expect (p99 < scaledTimeoutMs (5), u8 ("Anschlag-Block (99. Perzentil) unter 5 ms"));
        }

        beginTest (u8 ("Audio-Thread: keine Speicher-Anforderung, schnell genug (auch beim Pad-Anschlag)"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, sine.get(), 5.0);
            std::vector<float> l (512), r (512);
            float* ch[] = { l.data(), r.data() };

            // Gegenprobe: der Zähler bemerkt eine Allokation wirklich
            allocationCount = 0;
            countAllocations = true;
            auto* probe = new std::vector<float> (100);
            probeSink = probe;   // entkommt dem Optimierer (sonst darf er new/delete weglassen)
            countAllocations = false;
            delete probeSink;
            expect (allocationCount.load() >= 1, u8 ("Zähler funktioniert"));

            // … auch über ausgerichtetes new (über-ausgerichtete Typen)
            struct alignas (64) Wide { float v[16]; };
            allocationCount = 0;
            countAllocations = true;
            auto* wide = new Wide();
            alignedSink = wide;
            countAllocations = false;
            expect ((reinterpret_cast<std::uintptr_t> (alignedSink) % 64) == 0, u8 ("ausgerichtet"));
            delete static_cast<Wide*> (alignedSink);
            expect (allocationCount.load() >= 1, u8 ("Zähler zählt ausgerichtetes new"));

            allocationCount = 0;
            double worstMs = 0.0, totalMs = 0.0;
            std::vector<double> blockMs;
            blockMs.reserve (2000);
            const int blocks = (int) (10.0 * kSr / 512);   // 10 s
            for (int b = 0; b < blocks; ++b)
            {
                countAllocations = true;
                const auto t0 = std::chrono::steady_clock::now();
                if (b % 40 == 0) p.padDown ((b / 40) % dig::kNumPads);   // alle ~0,4 s ein neues Pad
                if (b % 25 == 0) p.setTranspose (b % 50 == 0 ? 5.0 : -3.0);
                if (b % 30 == 0) p.setTimeRatio (b % 60 == 0 ? 1.3 : 0.8);   // SYNC-Tempo ändert sich (Automation)
                if (b % 90 == 0) p.setTimeRatio (4.0);                       // Grenze: größte Eingabe je Stück
                p.render (ch, 2, 0, 512);
                const auto t1 = std::chrono::steady_clock::now();
                countAllocations = false;
                const double ms = std::chrono::duration<double, std::milli> (t1 - t0).count();
                worstMs = std::max (worstMs, ms);
                blockMs.push_back (ms);
                totalMs += ms;
            }
            logMessage (u8 ("    10 s Audio in ") + juce::String (totalMs, 1) + u8 (" ms, schlimmster Block ")
                        + juce::String (worstMs, 2) + u8 (" ms (Block = 10,7 ms)"));
            expectEquals (allocationCount.load(), 0, u8 ("Allokationen im Audio-Thread"));
            expect (totalMs < scaledTimeoutMs (1000), u8 ("10 s in unter 1 s"));
            expect (percentile99 (blockMs) < scaledTimeoutMs (5), u8 ("Block (99. Perzentil) unter 5 ms"));
        }
    }
};

//==============================================================================
// Schritt 3.4: SYNC – Tempo-Faktor ohne Tonhöhe, Beat-Raster
class TempoSyncTests final : public juce::UnitTest
{
public:
    TempoSyncTests() : juce::UnitTest ("TempoSync", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("syncRatio: Host-Tempo mit halb/doppelt, manuelles Tempo ohne, ungültig = 1"));
        {
            expectWithinAbsoluteError (dig::syncRatio (140.0, 70.0, true), 1.0, 1.0e-12);      // doppelt -> gleich
            expectWithinAbsoluteError (dig::syncRatio (70.0, 140.0, true), 1.0, 1.0e-12);
            expectWithinAbsoluteError (dig::syncRatio (120.0, 97.0, true), 120.0 / 97.0, 1.0e-12);
            expectWithinAbsoluteError (dig::syncRatio (128.0, 85.0, true), 128.0 / 170.0, 1.0e-12);  // Platte als 170 zählen
            expectWithinAbsoluteError (dig::syncRatio (90.0, 140.0, true), 90.0 / 70.0, 1.0e-12);
            for (double host = 40.0; host <= 240.0; host += 3.7)
                for (double rec = 60.0; rec <= 180.0; rec += 5.3)
                {
                    const double r = dig::syncRatio (host, rec, true);
                    expect (r >= 1.0 / std::sqrt (2.0) - 1.0e-9 && r <= std::sqrt (2.0) + 1.0e-9);
                }
            expectWithinAbsoluteError (dig::syncRatio (150.0, 97.0, false), 150.0 / 97.0, 1.0e-12);  // manuell: wie eingestellt
            expectEquals (dig::syncRatio (240.0, 40.0, false), 4.0);
            expectEquals (dig::syncRatio (120.0, 0.0, true), 1.0);
            expectEquals (dig::syncRatio (0.0, 120.0, true), 1.0);
            expectEquals (dig::syncRatio (std::nan (""), 120.0, true), 1.0);
        }

        beginTest (u8 ("projectBeatsPerRecordBeat: gefaltetes SYNC 2 bzw. ½, sonst 1, ungültig = 1"));
        {
            const auto k = [] (double target, double rec, bool fold)
            {
                return dig::projectBeatsPerRecordBeat (target, rec, dig::syncRatio (target, rec, fold));
            };
            expectEquals (k (140.0, 70.0, true), 2.0, u8 ("70-BPM-Platte im 140-BPM-Projekt"));
            expectEquals (k (70.0, 140.0, true), 0.5);
            expectEquals (k (90.0, 95.0, true), 1.0, u8 ("ohne Faltung genau 1"));
            expectEquals (k (128.0, 85.0, true), 2.0, u8 ("Platte als 170 gezählt: läuft mit 64"));
            expectEquals (k (150.0, 97.0, false), 1.0, u8 ("manuelles Tempo"));
            expectEquals (k (95.0, 95.0, false), 1.0, u8 ("ohne SYNC"));
            expectWithinAbsoluteError (dig::projectBeatsPerRecordBeat (240.0, 40.0, 4.0), 1.5, 1.0e-12, u8 ("Grenze 4×"));
            expectEquals (dig::projectBeatsPerRecordBeat (0.0, 70.0, 1.0), 1.0);
            expectEquals (dig::projectBeatsPerRecordBeat (140.0, 0.0, 1.0), 1.0);
            expectEquals (dig::projectBeatsPerRecordBeat (std::nan (""), 70.0, 1.0), 1.0);
            expectEquals (dig::projectBeatsPerRecordBeat (140.0, 70.0, std::numeric_limits<double>::infinity()), 1.0);
        }

        beginTest (u8 ("samplesToNextBeat: auf dem Beat 0, sonst bis zum nächsten Viertel"));
        {
            expectEquals (dig::samplesToNextBeat (4.0, 120.0, kSr), 0.0);
            expectEquals (dig::samplesToNextBeat (4.00005, 120.0, kSr), 0.0);   // knapp danach zählt als „drauf“
            expectEquals (dig::samplesToNextBeat (3.99995, 120.0, kSr), 0.0);
            expectWithinAbsoluteError (dig::samplesToNextBeat (0.5, 120.0, kSr), 12000.0, 1.0e-6);
            expectWithinAbsoluteError (dig::samplesToNextBeat (2.75, 90.0, kSr), 0.25 * 60.0 / 90.0 * kSr, 1.0e-6);
            expectWithinAbsoluteError (dig::samplesToNextBeat (-0.25, 120.0, kSr), 6000.0, 1.0e-6);   // Vorzähler
            // beliebiges Raster (in Vierteln), 0 = aus
            expectWithinAbsoluteError (dig::samplesToNextGrid (0.6, 0.25, 120.0, kSr), 0.15 * 24000.0, 1.0e-6);
            expectWithinAbsoluteError (dig::samplesToNextGrid (0.6, 0.5, 120.0, kSr), 0.4 * 24000.0, 1.0e-6);
            expectEquals (dig::samplesToNextGrid (0.75, 0.25, 120.0, kSr), 0.0);
            expectEquals (dig::samplesToNextGrid (0.6, 0.0, 120.0, kSr), 0.0);
            expectWithinAbsoluteError (dig::samplesToNextGrid (-0.1, 0.25, 120.0, kSr), 0.1 * 24000.0, 1.0e-6);
            expect (dig::tapQuantizeFromInt (7) == dig::TapQuantize::sixteenth);
            // knapp nach dem Rasterpunkt -> sofort; später -> bis zum nächsten (120 BPM: Viertel = 24000 Samples)
            expectEquals (dig::tapWaitSamples (1.05, 1.0, 120.0, kSr), 0.0);                       // 25 ms zu spät
            expectEquals (dig::tapWaitSamples (1.12, 1.0, 120.0, kSr), 0.0);                       // 60 ms zu spät
            expectWithinAbsoluteError (dig::tapWaitSamples (1.2, 1.0, 120.0, kSr), 0.8 * 24000.0, 1.0e-6);  // 100 ms
            expectWithinAbsoluteError (dig::tapWaitSamples (0.9, 1.0, 120.0, kSr), 0.1 * 24000.0, 1.0e-6);  // zu früh: warten
            expectEquals (dig::tapWaitSamples (0.3, 0.25, 120.0, kSr), 0.0);                       // 1/16: 25 ms < 1/3 Raster
            expectWithinAbsoluteError (dig::tapWaitSamples (0.35, 0.25, 120.0, kSr), 0.15 * 24000.0, 1.0e-6);
            expectEquals (dig::tapQuantizeBeats (dig::TapQuantize::sixteenth), 0.25);
            expectEquals (dig::tapQuantizeBeats (dig::TapQuantize::off), 0.0);
            expectEquals (dig::samplesToNextBeat (0.5, 0.0, kSr), 0.0);
        }

        const auto sine = testing::makeSineRecord (kSr, (int64_t) kChopFrames * dig::kNumPads, 220.0, 0.5f);
        auto makePlayer = [&] (dig::PlayMode mode, bool gate, double ratio)
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (sine.get());
            p.setMode (mode, gate);
            p.setTimeRatio (ratio);
            return p;
        };

        beginTest (u8 ("Tempo-Faktor 1,25 / 0,8 / 1,5 / 0,7: Länge ändert sich, Tonhöhe bleibt"));
        for (const double ratio : { 1.25, 0.8, 1.5, 0.7 })
        {
            auto p = makePlayer (dig::PlayMode::trig, false, ratio);
            expect (p.needsStretch());
            p.padDown (2);
            const auto r = render (p, kChopFrames * 3);
            const int len = r.audibleSamples (1.0e-4f);
            const double want = kChopFrames / ratio;
            const double hz = measureHz (r.left, len / 5, len * 4 / 5);
            logMessage ("    Faktor " + juce::String (ratio) + u8 (": Länge ") + juce::String (len) + " (soll " + juce::String (want, 0)
                        + u8 ("), Tonhöhe ") + juce::String (hz, 2) + " Hz");
            expectWithinAbsoluteError ((double) len, want, want * 0.01);
            expectWithinAbsoluteError (hz, 220.0, 220.0 * 0.005);
        }

        beginTest (u8 ("Tempo-Faktor + Transpose + TAPE kombiniert"));
        {
            auto p = makePlayer (dig::PlayMode::trig, false, 1.2);
            p.setTranspose (5.0);
            p.padDown (1);
            auto r = render (p, kChopFrames * 3);
            int len = r.audibleSamples (1.0e-4f);
            expectWithinAbsoluteError ((double) len, kChopFrames / 1.2, kChopFrames / 1.2 * 0.01);
            expectWithinAbsoluteError (measureHz (r.left, len / 5, len * 4 / 5), 220.0 * std::pow (2.0, 5.0 / 12.0), 2.0);

            auto q = makePlayer (dig::PlayMode::trig, false, 1.2);
            q.setVarispeed (1.5);   // TAPE: zusätzlich schneller + höher
            q.padDown (1);
            r = render (q, kChopFrames * 3);
            len = r.audibleSamples (1.0e-4f);
            expectWithinAbsoluteError ((double) len, kChopFrames / 1.8, kChopFrames / 1.8 * 0.01);
            expectWithinAbsoluteError (measureHz (r.left, len / 5, len * 4 / 5), 330.0, 2.0);
        }

        beginTest (u8 ("Tempo ändern während ein Loop spielt (DAW-Tempo-Automation): keine Klicks, Loop läuft weiter"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, 1.0);
            Rendered all;
            p.padDown (4);
            all.append (render (p, 6000));
            for (int step = 0; step < 60; ++step)   // 1 -> 1,4 -> 0,8 -> 1 (gleitend, wie Tempo-Automation)
            {
                const double t = step / 60.0;
                p.setTimeRatio (1.0 + 0.4 * std::sin (t * 6.283185307179586));
                all.append (render (p, 1024));
                expectEquals (p.activePad(), 4);
            }
            p.setTimeRatio (1.0);
            all.append (render (p, kChopFrames * 2));   // Stretcher raus + Loop-Punkte
            expect (all.peak() > 0.3f);
            logMessage (u8 ("    größte Stufe ") + juce::String (all.maxStep(), 4) + u8 (" (natürlich ≈ 0,0144)"));
            expect (all.maxStep() < 0.03f, u8 ("größte Stufe ") + juce::String (all.maxStep(), 4));
        }

        beginTest (u8 ("Mit Tempo-Faktor klingt das Pad trotzdem sofort; Grenzen"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, 1.33);
            p.padDown (0);
            const auto r = render (p, 4800);
            const int start = firstAbove (r.left, 0.1f);
            expect (start >= 0 && start < (int) (0.006 * kSr), u8 ("hörbar ab ") + juce::String (start));

            dig::SamplePlayer q;
            q.setTimeRatio (10.0);
            expectEquals (q.getTimeRatio(), 4.0);
            q.setTimeRatio (0.01);
            expectEquals (q.getTimeRatio(), 0.25);
            q.setTimeRatio (std::nan (""));
            expectEquals (q.getTimeRatio(), 1.0);
            expect (! q.needsStretch());
        }
    }
};

//==============================================================================
// Schritt 3.5: Key-Lock + Ziel-Tonart
class KeyLockTests final : public juce::UnitTest
{
public:
    KeyLockTests() : juce::UnitTest ("KeyLock", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Kürzester Weg zur Ziel-Tonart: −6 … +5 Halbtöne"));
        expectEquals (dig::keyShiftSemitones (9, 0), 3);     // A -> C: +3
        expectEquals (dig::keyShiftSemitones (0, 9), -3);    // C -> A: −3
        expectEquals (dig::keyShiftSemitones (10, 10), 0);
        expectEquals (dig::keyShiftSemitones (0, 5), 5);     // C -> F: +5
        expectEquals (dig::keyShiftSemitones (0, 6), -6);    // Tritonus nach unten
        expectEquals (dig::keyShiftSemitones (0, 7), -5);    // C -> G: −5
        expectEquals (dig::keyShiftSemitones (11, 0), 1);    // B -> C über die Oktave
        for (int from = 0; from < 12; ++from)
            for (int to = 0; to < 12; ++to)
            {
                const int d = dig::keyShiftSemitones (from, to);
                expect (d >= -6 && d <= 5);
                expectEquals (((from + d) % 12 + 12) % 12, to);
            }

        beginTest (u8 ("Parameter-Werte: aus / halten / Ziel C … B"));
        expect (! dig::isKeyLocked (dig::kKeyLockOff));
        expect (dig::isKeyLocked (dig::kKeyLockHold));
        expect (dig::isKeyLocked (13));
        expect (! dig::isKeyLocked (14) && ! dig::isKeyLocked (-1));
        expectEquals (dig::keyLockTarget (dig::kKeyLockHold), -1);
        expectEquals (dig::keyLockTarget (2), 0);
        expectEquals (dig::keyLockTarget (13), 11);
        expectEquals (dig::keyLockTarget (99), -1);

        beginTest (u8 ("Ohne Key-Lock: alles wie bisher (TAPE = Varispeed, sonst Transpose)"));
        {
            auto p = dig::planPitch (5.0, false, dig::kKeyLockOff, 9, 20.0);
            expectEquals (p.varispeed, 1.0);
            expectEquals (p.transpose, 5.0);
            expectEquals (p.keyShift, 5.0);
            p = dig::planPitch (12.0, true, dig::kKeyLockOff, 9, 20.0);
            expectWithinAbsoluteError (p.varispeed, 2.0, 1.0e-12);
            expectEquals (p.transpose, 0.0);
            expectEquals (p.keyShift, 12.0);
            p = dig::planPitch (0.0, false, dig::kKeyLockOff, -1, 0.0);
            expectEquals (p.varispeed, 1.0);
            expectEquals (p.transpose, 0.0);
        }

        beginTest (u8 ("Key-Lock halten: TAPE ändert nur das Tempo, Regler ohne TAPE wirkungslos"));
        {
            auto p = dig::planPitch (12.0, true, dig::kKeyLockHold, 9, 30.0);
            expectWithinAbsoluteError (p.varispeed, 2.0, 1.0e-12);
            expectEquals (p.transpose, -12.0);
            expectEquals (p.keyShift, 0.0);
            p = dig::planPitch (-7.0, true, dig::kKeyLockHold, -1, 0.0);   // auch ohne erkannte Tonart
            expectEquals (p.transpose, 7.0);
            p = dig::planPitch (5.0, false, dig::kKeyLockHold, 9, 30.0);
            expectEquals (p.varispeed, 1.0);
            expectEquals (p.transpose, 0.0, u8 ("halten ohne TAPE = Original, ohne Stretcher"));
            expectEquals (p.keyShift, 0.0);
        }

        beginTest (u8 ("Ziel-Tonart: kürzester Weg + Stimmung auf 440 Hz; ohne erkannte Tonart = halten"));
        {
            auto p = dig::planPitch (0.0, false, dig::kKeyLockFirstTarget + 0, 9, 0.0);   // A -> C
            expectEquals (p.transpose, 3.0);
            expectEquals (p.keyShift, 3.0);
            p = dig::planPitch (0.0, false, dig::kKeyLockFirstTarget + 9, 9, 25.0);       // A (25 ct zu hoch) -> A
            expectWithinAbsoluteError (p.transpose, -0.25, 1.0e-12);
            p = dig::planPitch (7.0, true, dig::kKeyLockFirstTarget + 2, 0, -10.0);      // C (10 ct zu tief) -> D, TAPE +7
            expectWithinAbsoluteError (p.keyShift, 2.1, 1.0e-12);
            expectWithinAbsoluteError (p.transpose, 2.1 - 7.0, 1.0e-12);
            expectWithinAbsoluteError (p.varispeed, std::pow (2.0, 7.0 / 12.0), 1.0e-12);
            p = dig::planPitch (0.0, false, dig::kKeyLockFirstTarget + 4, -1, 0.0);      // Tonart unbekannt
            expectEquals (p.transpose, 0.0);
            p = dig::planPitch (std::nan (""), true, dig::kKeyLockFirstTarget, 9, std::nan (""));
            expect (std::isfinite (p.varispeed) && std::isfinite (p.transpose));
            // Extremfall: TAPE −12, Ziel −6, Stimmung +50 ct -> passt in den Transpose-Bereich ±24
            p = dig::planPitch (-12.0, true, dig::kKeyLockFirstTarget + 3, 9, 50.0);
            expect (std::abs (p.transpose) <= 24.0);
        }

        beginTest (u8 ("Hörbare Tonart"));
        expectEquals (dig::soundingTonic (9, 3.0), 0);
        expectEquals (dig::soundingTonic (9, -0.25), 9);
        expectEquals (dig::soundingTonic (0, -1.0), 11);
        expectEquals (dig::soundingTonic (0, 12.0), 0);
        expectEquals (dig::soundingTonic (-1, 3.0), -1);

        // Am echten SamplePlayer: 220-Hz-Sinus (= A)
        const auto sine = testing::makeSineRecord (kSr, (int64_t) kChopFrames * dig::kNumPads, 220.0, 0.5f);
        auto playWith = [&] (const dig::PitchPlan& plan, double timeRatio = 1.0)
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (sine.get());
            p.setMode (dig::PlayMode::trig, false);
            p.setVarispeed (plan.varispeed);
            p.setTranspose (plan.transpose);
            p.setTimeRatio (timeRatio);
            p.padDown (2);
            return render (p, kChopFrames * 3);
        };

        beginTest (u8 ("Klang: TAPE +12 st mit Key-Lock -> doppelt so schnell, Tonhöhe bleibt 220 Hz"));
        {
            const auto r = playWith (dig::planPitch (12.0, true, dig::kKeyLockHold, 9, 0.0));
            const int len = r.audibleSamples (1.0e-4f);
            const double hz = measureHz (r.left, len / 5, len * 4 / 5);
            logMessage (u8 ("    Länge ") + juce::String (len) + " (soll " + juce::String (kChopFrames / 2) + u8 ("), Tonhöhe ")
                        + juce::String (hz, 2) + " Hz");
            expectWithinAbsoluteError ((double) len, kChopFrames / 2.0, kChopFrames / 2.0 * 0.01);
            expectWithinAbsoluteError (hz, 220.0, 220.0 * 0.005);
        }

        beginTest (u8 ("Klang: TAPE −7 st mit Key-Lock + SYNC-Faktor 1,2 -> Tonhöhe bleibt"));
        {
            const auto r = playWith (dig::planPitch (-7.0, true, dig::kKeyLockHold, 9, 0.0), 1.2);
            const int len = r.audibleSamples (1.0e-4f);
            const double want = kChopFrames / (1.2 * std::pow (2.0, -7.0 / 12.0));
            const double hz = measureHz (r.left, len / 5, len * 4 / 5);
            expectWithinAbsoluteError ((double) len, want, want * 0.01);
            expectWithinAbsoluteError (hz, 220.0, 220.0 * 0.005);
        }

        beginTest (u8 ("Klang: Ziel-Tonart C für eine A-Platte -> 261,63 Hz, gleiche Länge"));
        {
            const auto r = playWith (dig::planPitch (0.0, false, dig::kKeyLockFirstTarget + 0, 9, 0.0));
            const int len = r.audibleSamples (1.0e-4f);
            const double hz = measureHz (r.left, len / 5, len * 4 / 5);
            const double want = 220.0 * std::pow (2.0, 3.0 / 12.0);
            logMessage (u8 ("    Tonhöhe ") + juce::String (hz, 2) + " Hz (soll " + juce::String (want, 2) + ")");
            expectWithinAbsoluteError ((double) len, (double) kChopFrames, kChopFrames * 0.01);
            expectWithinAbsoluteError (hz, want, want * 0.005);
        }

        beginTest (u8 ("Klang: verstimmte Platte (+40 ct) mit Ziel = eigene Tonart -> genau 440-Stimmung"));
        {
            // Sinus 40 ct über 220 Hz, Analyse sagt „A, +40 ct“ -> Crate Cat zieht 0,4 st herunter
            const double detuned = 220.0 * std::pow (2.0, 0.4 / 12.0);
            const auto sharp = testing::makeSineRecord (kSr, (int64_t) kChopFrames * dig::kNumPads, detuned, 0.5f);
            const auto plan = dig::planPitch (0.0, false, dig::kKeyLockFirstTarget + 9, 9, 40.0);
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (sharp.get());
            p.setMode (dig::PlayMode::trig, false);
            p.setTranspose (plan.transpose);
            p.padDown (1);
            const auto r = render (p, kChopFrames * 3);
            const int len = r.audibleSamples (1.0e-4f);
            const double hz = measureHz (r.left, len / 5, len * 4 / 5);
            logMessage (u8 ("    vorher ") + juce::String (detuned, 2) + u8 (" Hz, nachher ") + juce::String (hz, 2) + " Hz");
            expectWithinAbsoluteError (hz, 220.0, 220.0 * 0.002);
        }
    }
};

//==============================================================================
// Stem-Mischung im SamplePlayer
class StemMixTests final : public juce::UnitTest
{
public:
    StemMixTests() : juce::UnitTest ("StemMix", "DIG") {}

    // Platte = Gleichwert 0,7; Stems = 0,1 / 0,2 / 0,3 / 0,4 (VOX, DRUMS, BASS, MUSIC) – Summe 1,0 ≠ Original,
    // so sieht man am Ausgang, was gerade spielt.
    static constexpr float kOriginal = 0.7f;
    static float stemValue (int st) { return 0.1f * (float) (st + 1); }

    static std::unique_ptr<dig::StemSet> makeStems (const dig::Record& rec, uint64_t id, bool sine = false)
    {
        auto set = std::make_unique<dig::StemSet>();
        set->recordId = id;
        for (int st = 0; st < dig::kNumStems; ++st)
        {
            auto a = rec.audio;
            for (size_t i = 0; i < a.left.size(); ++i)
                a.left[i] = sine ? stemValue (st) * (float) std::sin (6.283185307179586 * 220.0 * (double) i / kSr) : stemValue (st);
            a.right = a.left;
            set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
        }
        return set;
    }

    static float settled (dig::SamplePlayer& p, int samples = 4096)
    {
        const auto r = render (p, samples);
        return r.left.back();
    }

    void runTest() override
    {
        const auto sec = (int64_t) kSr * 7;
        auto rec = testing::makeRecord (kSr, sec, true, [] (int64_t, int) { return kOriginal; });
        rec->id = 42;
        const auto stems = makeStems (*rec, 42);

        beginTest (u8 ("Alle Stems an = Original (bitgleich); stumm/Solo = Summe der hörbaren Stems"));
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (rec.get());
            p.setMode (dig::PlayMode::loop, true);
            p.setStems (stems.get());
            expect (p.hasStems());
            p.padDown (0);
            expectWithinAbsoluteError (settled (p), kOriginal, 1.0e-7f);
            expect (! p.isPlayingStems());

            p.setStemMix ({ 1.0f, 0.0f, 1.0f, 1.0f });   // DRUMS stumm
            expect (p.isPlayingStems());
            const auto r = render (p, 4096);
            // weich: kein Sprung größer als die Überblend-Schrittweite (+ Rundung)
            const float step = (float) (1.0 / (dig::SamplePlayer::kStemFadeSeconds * kSr));
            float worst = 0.0f;
            for (size_t i = 1; i < r.left.size(); ++i)
                worst = std::max (worst, std::abs (r.left[i] - r.left[i - 1]));
            expect (worst <= step * 1.01f, u8 ("größter Sprung ") + juce::String (worst, 6));
            const int fadeSamples = (int) (dig::SamplePlayer::kStemFadeSeconds * kSr);
            expectWithinAbsoluteError (r.left[(size_t) fadeSamples + 10], 0.1f + 0.3f + 0.4f, 1.0e-5f);

            p.setStemMix ({ 0.0f, 0.0f, 1.0f, 0.0f });   // nur BASS (Solo-Ergebnis)
            expectWithinAbsoluteError (settled (p), 0.3f, 1.0e-5f);
            p.setStemMix ({ 0.0f, 0.0f, 0.0f, 0.0f });   // alles stumm
            expectWithinAbsoluteError (settled (p), 0.0f, 1.0e-6f);

            const auto peaks = p.takeStemPeaks();
            for (int st = 0; st < dig::kNumStems; ++st)
                expectWithinAbsoluteError (peaks[(size_t) st], stemValue (st), 1.0e-5f);   // Pegel vor Stumm/Solo
            const auto again = p.takeStemPeaks();
            expect (juce::exactlyEqual (again[0], 0.0f), u8 ("Pegel wird beim Abholen zurückgesetzt"));

            p.setStemMix ({ 1.0f, 1.0f, 1.0f, 1.0f });   // zurück zum Original
            expectWithinAbsoluteError (settled (p), kOriginal, 1.0e-7f);
            expect (! p.isPlayingStems());
        }

        beginTest (u8 ("Stems je Pad, sobald seine Stelle (mit Rand) getrennt ist; offene Stelle = Original, fertige = sofort Stems"));
        {
            auto partial = makeStems (*rec, 42);
            partial->initBlocks ((int64_t) kSr);   // Blöcke à 1 s, noch keiner fertig
            dig::ChopSet chops {};
            for (int i = 0; i < dig::kNumPads; ++i)
                chops[(size_t) i] = { (int64_t) (kSr * 1.0), (int64_t) (kSr * 0.5), 1 };   // alle bei 1,0 … 1,5 s
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (rec.get());
            p.setChops (chops);
            p.setMode (dig::PlayMode::loop, true);
            p.setStems (partial.get());
            expect (p.hasStems() && ! p.isMainVoiceOnStems());
            p.setStemMix ({ 1.0f, 0.0f, 1.0f, 1.0f });   // DRUMS stumm
            p.padDown (0);
            expectWithinAbsoluteError (settled (p), kOriginal, 1.0e-7f);
            expect (! p.isMainVoiceOnStems(), u8 ("nichts fertig -> Original"));

            partial->markBlockReady (1);                  // 1 … 2 s fertig, Rand davor (0,5 … 1 s) fehlt noch
            expectWithinAbsoluteError (settled (p), kOriginal, 1.0e-7f);
            expect (! p.isMainVoiceOnStems(), u8 ("Rand fehlt noch"));

            partial->markBlockReady (0);                  // jetzt alles mit Rand: weich auf die Stems
            const auto r = render (p, 4096);
            expect (p.isMainVoiceOnStems() && p.isPlayingStems());
            expect (std::abs (r.left[1] - kOriginal) < 0.01f, u8 ("kein Sprung"));
            expectWithinAbsoluteError (r.left.back(), 0.8f, 1.0e-5f);

            // Pad 2 liegt auf derselben fertigen Stelle: beginnt sofort mit den Stems (kein Überblenden am Anschlag)
            p.padDown (1);
            const auto fresh = render (p, 600);
            expect (p.isMainVoiceOnStems());
            expectWithinAbsoluteError (fresh.left[400], 0.8f, 1.0e-5f);   // Anschlag (2 ms) vorbei, Überblenden (20 ms) wäre es nicht

            chops[1] = { (int64_t) (kSr * 5.0), (int64_t) (kSr * 0.5), 1 };   // PICK: das spielende Pad auf eine offene Stelle
            p.setChops (chops);
            const auto back = render (p, 4096);
            expect (! p.isMainVoiceOnStems(), u8 ("neue Stelle noch nicht getrennt"));
            expectWithinAbsoluteError (back.left.back(), kOriginal, 1.0e-6f);
            for (int b = 4; b < 6; ++b)
                partial->markBlockReady (b);
            const auto later = render (p, 4096);
            expect (std::abs (later.left[1] - kOriginal) < 0.01f, u8 ("wird weich fertig"));
            expectWithinAbsoluteError (later.left.back(), 0.8f, 1.0e-5f);
            expect (p.isMainVoiceOnStems());
            expect (! partial->isComplete() && std::abs (partial->readyFraction() - 4.0 / 7.0) < 1.0e-9);
        }

        beginTest (u8 ("Stems kommen später: weich einblenden; passen sie nicht zur Platte, bleibt das Original"));
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (rec.get());
            p.setStemMix ({ 1.0f, 0.0f, 1.0f, 1.0f });   // DRUMS schon stumm, Stems noch nicht da
            p.padDown (1);
            expectWithinAbsoluteError (settled (p), kOriginal, 1.0e-7f);
            expect (! p.isPlayingStems(), u8 ("ohne Stems: Original"));

            const auto wrongId = makeStems (*rec, 7);
            p.setStems (wrongId.get());
            expect (! p.hasStems(), u8 ("andere Platte -> ignoriert"));
            auto shortRec = testing::makeRecord (kSr, sec / 2, true, [] (int64_t, int) { return 0.0f; });
            shortRec->id = 42;
            const auto wrongLength = makeStems (*shortRec, 42);
            p.setStems (wrongLength.get());
            expect (! p.hasStems(), u8 ("andere Länge -> ignoriert"));

            p.setStems (stems.get());
            const auto r = render (p, 4096);
            expect (std::abs (r.left[1] - kOriginal) < 0.01f, u8 ("kein Sprung beim Eintreffen"));
            expectWithinAbsoluteError (r.left.back(), 0.8f, 1.0e-5f);

            p.setStems (nullptr);   // Stems weg (neue Platte unterwegs): sofort zurück aufs Original
            expect (! p.isPlayingStems());
            expectWithinAbsoluteError (render (p, 64).left[0], kOriginal, 1.0e-6f);

            p.setStems (stems.get());
            p.allOff();
            render (p, 4096);
            p.setRecord (rec.get());   // neue Platte: Stems gelten nicht mehr
            expect (! p.hasStems());
        }

        beginTest (u8 ("Mit Time-Stretch (Transpose + SYNC) und 44,1-kHz-Platte: Stems klingen genauso"));
        {
            auto sineRec = testing::makeRecord (44100.0, 44100 * 7, true, [] (int64_t i, int)
            {
                return kOriginal * (float) std::sin (6.283185307179586 * 220.0 * (double) i / kSr);
            });
            sineRec->id = 5;
            const auto sineStems = makeStems (*sineRec, 5, true);
            const auto rms = [] (const std::vector<float>& x, size_t from)
            {
                double e = 0.0;
                for (size_t i = from; i < x.size(); ++i)
                    e += (double) x[i] * x[i];
                return std::sqrt (e / (double) (x.size() - from));
            };
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (sineRec.get());
            p.setStems (sineStems.get());
            p.setTranspose (3.0);
            p.setTimeRatio (1.2);
            p.padDown (0);
            const double original = rms (render (p, 24000).left, 8000);
            p.setStemMix ({ 1.0f, 0.0f, 1.0f, 1.0f });
            render (p, 4096);
            const double mixed = rms (render (p, 16000).left, 0);
            logMessage (u8 ("    Pegel Original ") + juce::String (original, 3) + u8 (", ohne DRUMS ") + juce::String (mixed, 3)
                        + u8 (" (erwartet × 0,8/0,7 = ") + juce::String (original * 0.8 / 0.7, 3) + ")");
            expectWithinAbsoluteError (mixed / original, 0.8 / 0.7, 0.05);
        }

        beginTest (u8 ("Audio-Thread: keine Speicher-Anforderung beim Mischen, Umschalten und Eintreffen der Stems"));
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (rec.get());
            std::vector<float> l (512), r (512);
            float* ch[] = { l.data(), r.data() };
            allocationCount = 0;
            for (int b = 0; b < 400; ++b)
            {
                countAllocations = true;
                if (b % 40 == 0) p.padDown ((b / 40) % dig::kNumPads);
                if (b == 30) p.setStems (stems.get());
                if (b % 25 == 0) p.setStemMix ({ (b / 25) % 2 == 0 ? 1.0f : 0.0f, 1.0f, (b / 25) % 3 == 0 ? 0.0f : 1.0f, 1.0f });
                if (b % 50 == 0) p.setTranspose (b % 100 == 0 ? 4.0 : 0.0);
                if (b == 300) p.setStems (nullptr);
                p.render (ch, 2, 0, 512);
                p.takeStemPeaks();
                countAllocations = false;
            }
            expectEquals (allocationCount.load(), 0, u8 ("Allokationen im Audio-Thread"));
        }
    }
};

static StretchLibraryTests stretchLibraryTests;
static StemMixTests stemMixTests;
static TransposeTests transposeTests;
static TempoSyncTests tempoSyncTests;
static KeyLockTests keyLockTests;
