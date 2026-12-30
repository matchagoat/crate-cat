#include <JuceHeader.h>
#include "Core/PadMap.h"
#include "Core/Record.h"
#include "Core/RtHandover.h"
#include "Core/SamplePlayer.h"
#include "Core/RecordLoader.h"
#include "Core/Resampler.h"
#include "Core/PeakMap.h"
#include "Core/TiltEq.h"
#include "Core/PixelFont.h"
#include "Core/SharedRecords.h"
#include "TestHelpers.h"

#include <atomic>
#include <thread>

using testing::u8;
using testing::Rendered;

namespace
{
    constexpr double kSr = 48000.0;

    Rendered render (dig::SamplePlayer& player, int numSamples)
    {
        Rendered r;
        r.left.assign ((size_t) numSamples, 0.0f);
        r.right.assign ((size_t) numSamples, 0.0f);
        float* channels[] = { r.left.data(), r.right.data() };
        player.render (channels, 2, 0, numSamples);
        return r;
    }

    // Wert in der Mitte eines gerenderten Stücks (nach dem Einblenden)
    float settled (const Rendered& r) { return r.left[r.left.size() / 2]; }
}

//==============================================================================
class PadMapTests final : public juce::UnitTest
{
public:
    PadMapTests() : juce::UnitTest ("PadMap", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("MIDI-Noten 60–66 sind die Pads 1–7, alles andere nicht"));
        expectEquals (dig::padForNote (60), 0);
        expectEquals (dig::padForNote (66), 6);
        expectEquals (dig::padForNote (59), -1);
        expectEquals (dig::padForNote (67), -1);
        for (int pad = 0; pad < dig::kNumPads; ++pad)
            expectEquals (dig::padForNote (dig::noteForPad (pad)), pad);

        beginTest (u8 ("Tasten Q W E R / A S D wie das Raster (groß und klein)"));
        expectEquals (dig::padForKey ('q'), 0);
        expectEquals (dig::padForKey ('W'), 1);
        expectEquals (dig::padForKey ('e'), 2);
        expectEquals (dig::padForKey ('R'), 3);
        expectEquals (dig::padForKey ('a'), 4);
        expectEquals (dig::padForKey ('s'), 5);
        expectEquals (dig::padForKey ('D'), 6);
        for (const char c : { 'f', 't', 'g', '1', 'n', 'k', 'p', ',', '.' })
            expectEquals (dig::padForKey (c), -1, juce::String::charToString ((juce::juce_wchar) c));

        beginTest (u8 ("Pad-Rollen: 1–5 Loop, 6 Break, 7 Wild"));
        expect (dig::isLoopPad (0) && dig::isLoopPad (4));
        expect (! dig::isLoopPad (5) && ! dig::isLoopPad (6) && ! dig::isLoopPad (-1));
    }
};

//==============================================================================
class ChopTests final : public juce::UnitTest
{
public:
    ChopTests() : juce::UnitTest ("Chops", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("7 gleich lange, lückenlose Chops"));
        {
            const auto c = dig::makeEqualChops (7000);
            for (int i = 0; i < dig::kNumPads; ++i)
            {
                expectEquals ((int) c[(size_t) i].start, i * 1000);
                expectEquals ((int) c[(size_t) i].length, 1000);
            }
        }

        beginTest (u8 ("Rest einer ungeraden Teilung landet im letzten Chop"));
        {
            const auto c = dig::makeEqualChops (7003);
            expectEquals ((int) c[6].length, 1003);
            expectEquals ((int) c[6].end(), 7003);
            for (size_t i = 1; i < (size_t) dig::kNumPads; ++i)
                expect (c[i].start == c[i - 1].end(), u8 ("lückenlos"));
        }

        beginTest (u8 ("Leere oder winzige Dateien: keine negativen Längen"));
        {
            for (auto c : { dig::makeEqualChops (0), dig::makeEqualChops (5) })
                for (auto& chop : c)
                    expect (chop.length >= 0 && chop.start >= 0);
        }
    }
};

//==============================================================================
namespace
{
    struct Tracked
    {
        static inline std::atomic<int> alive { 0 };
        static inline std::atomic<int> peak { 0 };              // höchstens gleichzeitig lebendig (Speicher-Grenze)
        static inline std::atomic<std::thread::id> audioThread {};   // hier darf nie etwas freigegeben werden
        static inline std::atomic<bool> freedOnAudioThread { false };
        explicit Tracked (int v) : value (v)
        {
            const int now = ++alive;
            for (int p = peak.load(); now > p && ! peak.compare_exchange_weak (p, now);) {}
        }
        ~Tracked()
        {
            if (std::this_thread::get_id() == audioThread.load())
                freedOnAudioThread = true;
            --alive;
        }
        int value;
    };

    std::shared_ptr<const Tracked> makeTracked (int v) { return std::make_shared<const Tracked> (v); }
}

class RtHandoverTests final : public juce::UnitTest
{
public:
    RtHandoverTests() : juce::UnitTest ("RtHandover", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Übergabe: nur das Neueste wartet, Altes wird erst im Message-Thread freigegeben"));
        {
            {
                dig::RtHandover<Tracked> h;
                expect (h.current() == nullptr);
                expect (! h.hasPending());

                for (int i = 1; i <= 3; ++i)
                    h.post (makeTracked (i));   // verdrängte (nie abgeholte) gehen hier, im Lade-Thread
                expect (h.hasPending());
                expectEquals (Tracked::alive.load(), 1, u8 ("nur das neueste wartet"));
                expectEquals (h.acquireLatest()->value, 3);
                expect (! h.hasPending());

                h.post (makeTracked (4));
                expectEquals (h.acquireLatest()->value, 4);
                expectEquals (Tracked::alive.load(), 2, u8 ("3 liegt in der Rückgabe – der Audio-Thread gibt nie frei"));
                expectEquals (h.collectGarbage(), 1);
                expectEquals (Tracked::alive.load(), 1);
                expectEquals (h.current()->value, 4);
            }
            expectEquals (Tracked::alive.load(), 0, u8 ("Destruktor räumt alles auf"));
        }

        beginTest (u8 ("Host ruft processBlock nie auf: 20 Ladevorgänge, kein Fehler, Speicher = aktuell + neuestes"));
        {
            Tracked::peak = 0;
            {
                dig::RtHandover<Tracked> h;
                h.post (makeTracked (0));
                h.acquireLatest();                  // eine Platte spielt schon
                Tracked::peak = Tracked::alive.load();
                for (int i = 1; i <= 20; ++i)
                {
                    auto displaced = h.post (makeTracked (i));
                    expect (i == 1 ? displaced == nullptr : (displaced != nullptr && displaced->value == i - 1));
                    displaced.reset();
                    expect (Tracked::alive.load() <= 2);
                }
                expect (Tracked::peak.load() <= 3, u8 ("kurz beim Posten: aktuell + verdrängt + neu – nie mehr"));
                expectEquals (Tracked::alive.load(), 2);
                expectEquals (h.current()->value, 0);
                expectEquals (h.acquireLatest()->value, 20, u8 ("später kommt das Neueste an"));
            }
            expectEquals (Tracked::alive.load(), 0);
        }

        beginTest (u8 ("Referenzen anderswo (Export, Stem-Job) halten ein Objekt über collectGarbage hinaus"));
        {
            {
                dig::RtHandover<Tracked> h;
                auto mine = makeTracked (1);
                h.post (mine);
                h.acquireLatest();
                h.post (makeTracked (2));
                h.acquireLatest();
                expectEquals (h.collectGarbage(), 1);
                expectEquals (mine->value, 1, u8 ("lebt noch, solange jemand es hält"));
                expectEquals (Tracked::alive.load(), 2);
                mine.reset();
                expectEquals (Tracked::alive.load(), 1);
            }
            expectEquals (Tracked::alive.load(), 0);
        }

        beginTest (u8 ("nullptr posten = „nichts“ (z. B. keine Stems)"));
        {
            dig::RtHandover<Tracked> h;
            h.post (makeTracked (1));
            h.acquireLatest();
            h.post (nullptr);
            expect (h.hasPending());
            expect (h.acquireLatest() == nullptr);
            h.collectGarbage();
            expectEquals (Tracked::alive.load(), 0);
        }

        beginTest (u8 ("Knoten vorbereiten (allokiert), dann noexcept posten"));
        {
            {
                dig::RtHandover<Tracked> h;
                static_assert (noexcept (h.post (std::declval<dig::RtHandover<Tracked>::Prepared&&>())));
                auto prepared = h.prepare (makeTracked (7));
                expect (! h.hasPending(), u8 ("vorbereiten allein übergibt nichts"));
                expect (h.post (std::move (prepared)) == nullptr);
                expect (h.post (std::move (prepared)) == nullptr, u8 ("zweimal posten tut nichts"));
                expect (h.acquireLatest() != nullptr && h.current()->value == 7);
                {
                    auto unused = h.prepare (makeTracked (8));   // nicht gepostet: gibt sein Objekt selbst frei
                }
                expectEquals (Tracked::alive.load(), 1);
            }
            expectEquals (Tracked::alive.load(), 0);
        }

        beginTest (u8 ("Volle Rückgabe: Audio-Thread übernimmt erst nach dem Aufräumen weiter"));
        {
            {
                dig::RtHandover<Tracked, 2> h;
                for (int i = 1; i <= 3; ++i)
                {
                    h.post (makeTracked (i));
                    expectEquals (h.acquireLatest()->value, i);   // 1, 2 in der Rückgabe -> voll
                }
                h.post (makeTracked (4));
                expectEquals (h.acquireLatest()->value, 3, u8 ("Rückgabe voll -> 4 wartet"));
                expect (h.hasPending());
                h.collectGarbage();
                expectEquals (h.acquireLatest()->value, 4);
            }
            expectEquals (Tracked::alive.load(), 0);
        }

        beginTest (u8 ("Drei Threads gleichzeitig (Laden / Audio / Aufräumen): kein Leck, nie rückwärts, nie im Audio-Thread frei"));
        {
            constexpr int kItems = 3000;
            std::atomic<bool> producerDone { false };
            int lastSeen = 0;
            bool monotonic = true;
            Tracked::freedOnAudioThread = false;
            Tracked::audioThread = std::this_thread::get_id();   // dieser Thread = Audio-Thread
            {
                dig::RtHandover<Tracked, 8> h;

                std::thread producer ([&]
                {
                    for (int i = 1; i <= kItems; ++i)
                        h.post (makeTracked (i));
                    producerDone = true;
                });

                std::atomic<bool> audioDone { false };
                std::thread gc ([&]
                {
                    while (! audioDone.load())
                    {
                        h.collectGarbage();
                        std::this_thread::yield();
                    }
                });

                while (! producerDone.load() || h.hasPending())
                {
                    if (const auto* cur = h.acquireLatest())
                    {
                        if (cur->value < lastSeen) monotonic = false;
                        lastSeen = cur->value;
                    }
                }
                audioDone = true;

                producer.join();
                gc.join();
                Tracked::audioThread = std::thread::id();
                h.collectGarbage();
                expectEquals (h.current()->value, kItems, u8 ("das zuletzt Gepostete ist aktiv"));
                expectEquals (Tracked::alive.load(), 1);
            }
            expect (monotonic, u8 ("nie ein älteres Objekt nach einem neueren"));
            expect (! Tracked::freedOnAudioThread.load(), u8 ("der Audio-Thread hat nichts freigegeben"));
            expectEquals (Tracked::alive.load(), 0);
        }
    }
};

//==============================================================================
class SamplePlayerTests final : public juce::UnitTest
{
public:
    SamplePlayerTests() : juce::UnitTest ("SamplePlayer", "DIG") {}

    // 0,1 s pro Chop bei 48 kHz
    static constexpr int kChop = 4800;

    void runTest() override
    {
        const auto levels = testing::makeLevelRecord (kSr, kChop);

        auto makePlayer = [&] (dig::PlayMode mode, bool gate, const dig::Record* rec)
        {
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setRecord (rec);
            p.setMode (mode, gate);
            return p;
        };

        beginTest (u8 ("Ohne Platte: Stille, Pads werden ignoriert"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, nullptr);
            p.padDown (0);
            expectEquals (render (p, 512).peak(), 0.0f);
            expectEquals (p.activePad(), -1);
            expect (p.isSilent());
        }

        beginTest (u8 ("Jedes Pad spielt seinen eigenen Chop (links/rechts getrennt)"));
        for (int pad = 0; pad < dig::kNumPads; ++pad)
        {
            auto p = makePlayer (dig::PlayMode::loop, true, levels.get());
            p.padDown (pad);
            const auto r = render (p, 1000);
            expectWithinAbsoluteError (settled (r), testing::chopLevel (pad), 1.0e-5f);
            expectWithinAbsoluteError (r.right[500], -testing::chopLevel (pad), 1.0e-5f);
            expectEquals (p.activePad(), pad);
        }

        beginTest (u8 ("Ungültige Pads werden ignoriert"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, levels.get());
            p.padDown (-1);
            p.padDown (7);
            expectEquals (render (p, 512).peak(), 0.0f);
        }

        // ---- Modus-Matrix ---------------------------------------
        beginTest (u8 ("LOOP + GATE an: läuft, solange gehalten; Loslassen stoppt"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, levels.get());
            p.padDown (1);
            const auto held = render (p, kChop * 3);   // drei Durchläufe
            expectEquals (p.activePad(), 1, u8 ("läuft nach 3 Durchläufen noch"));
            expectWithinAbsoluteError (held.left[(size_t) (kChop * 2 + kChop / 2)], testing::chopLevel (1), 1.0e-5f);
            p.padUp (1);
            render (p, 480);                            // 10 ms
            expect (p.isSilent(), u8 ("nach dem Loslassen still"));
            expectEquals (p.activePad(), -1);
        }

        beginTest (u8 ("LOOP + GATE aus: Antippen startet, läuft weiter; nochmal tippen stoppt"));
        {
            auto p = makePlayer (dig::PlayMode::loop, false, levels.get());
            p.padDown (2);
            p.padUp (2);
            render (p, kChop * 3);
            expectEquals (p.activePad(), 2, u8 ("läuft nach dem Loslassen weiter"));
            p.padDown (2);
            p.padUp (2);
            render (p, 480);
            expect (p.isSilent(), u8 ("zweites Antippen stoppt"));
            p.padDown (2);
            render (p, 480);
            expectEquals (p.activePad(), 2, u8 ("drittes Antippen startet wieder"));
            p.padDown (4);
            render (p, 480);
            expectEquals (p.activePad(), 4, u8 ("anderes Pad übernimmt statt zu stoppen"));
        }

        beginTest (u8 ("TRIG + GATE an: spielt einmal, Loslassen bricht ab"));
        {
            auto p = makePlayer (dig::PlayMode::trig, true, levels.get());
            p.padDown (3);
            render (p, kChop / 2);
            expectEquals (p.activePad(), 3);
            p.padUp (3);
            render (p, 480);
            expect (p.isSilent(), u8 ("Loslassen bricht ab"));

            p.padDown (3);                               // gehalten: nur EIN Durchlauf
            const auto once = render (p, kChop * 2);
            expect (p.isSilent(), u8 ("hört am Chop-Ende auf, obwohl gehalten"));
            expectWithinAbsoluteError ((float) once.audibleSamples(), (float) kChop, 3.0f);
        }

        beginTest (u8 ("TRIG + GATE aus: spielt bei jedem Anschlag einmal komplett durch"));
        {
            auto p = makePlayer (dig::PlayMode::trig, false, levels.get());
            p.padDown (5);
            p.padUp (5);                                 // Loslassen stört nicht
            const auto once = render (p, kChop * 2);
            expectWithinAbsoluteError ((float) once.audibleSamples(), (float) kChop, 3.0f);
            expect (p.isSilent());

            p.padDown (5);                               // Neuanschlag in der Mitte startet von vorn
            render (p, kChop / 2);
            expectWithinAbsoluteError (p.progress(), 0.5f, 0.01f);
            p.padDown (5);
            render (p, 48);
            expect (p.progress() < 0.02f, u8 ("Neuanschlag beginnt wieder am Anfang"));
        }

        beginTest (u8 ("Monophon: neues Pad übernimmt, Loslassen des alten stört nicht"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, levels.get());
            p.padDown (0);
            render (p, 1000);
            p.padDown (6);
            const auto r = render (p, 1000);
            expectEquals (p.activePad(), 6);
            expectWithinAbsoluteError (settled (r), testing::chopLevel (6), 1.0e-5f);
            p.padUp (0);
            render (p, 1000);
            expectEquals (p.activePad(), 6, u8 ("Pad 7 läuft weiter"));
        }

        beginTest (u8 ("Wechsel LOOP -> TRIG während eine Schleife läuft: Durchlauf endet, dann Stopp"));
        {
            auto p = makePlayer (dig::PlayMode::loop, false, levels.get());
            p.padDown (1);
            render (p, kChop / 2);
            p.setMode (dig::PlayMode::trig, false);
            render (p, kChop);
            expect (p.isSilent());
        }

        // ---- Klickfreiheit ----------------------------------------------------------
        beginTest (u8 ("Keine Klicks: Start, Stopp, Pad-Wechsel, Loop-Punkt, Neuanschlag, TRIG-Ende"));
        {
            // 110-Hz-Sinus: natürliche größte Stufe ≈ 0,5 · 2π · 110 / 48000 ≈ 0,0072.
            // Ohne Blenden gäbe es an Chop-Grenzen Sprünge bis 1,0.
            const auto sine = testing::makeSineRecord (kSr, kChop * dig::kNumPads + 1234, 110.0, 0.5f);
            constexpr float kMaxStep = 0.03f;

            auto p = makePlayer (dig::PlayMode::loop, true, sine.get());
            Rendered all;
            p.padDown (2);                    all.append (render (p, kChop * 3 + 777));   // Start + 3 Loop-Punkte
            p.padDown (5);                    all.append (render (p, 1500));              // Pad-Wechsel
            p.padDown (5);                    all.append (render (p, 1500));              // Neuanschlag
            p.padUp (5);                      all.append (render (p, 1000));              // Stopp
            p.setMode (dig::PlayMode::trig, false);
            p.padDown (4);                    all.append (render (p, kChop + 500));       // TRIG bis zum Ende

            expect (all.peak() > 0.4f, u8 ("Signal ist da"));
            expect (all.maxStep() < kMaxStep,
                    u8 ("größte Stufe ") + juce::String (all.maxStep(), 4) + u8 (" < ") + juce::String (kMaxStep));
        }

        beginTest (u8 ("Chops ändern während ein Pad spielt (PICK/Würfel/½/2x): weicher Übergang"));
        {
            const auto sine = testing::makeSineRecord (kSr, kChop * dig::kNumPads + 1234, 110.0, 0.5f);
            auto p = makePlayer (dig::PlayMode::loop, true, sine.get());
            Rendered all;
            p.padDown (2);
            all.append (render (p, kChop / 2));
            const float before = p.progress();

            // Anderes Pad ändern: spielendes Pad läuft unbeirrt weiter
            auto changed = p.getChops();
            changed[4].start += 1000;
            p.setChops (changed);
            expectEquals (p.activePad(), 2);
            expectWithinAbsoluteError (p.progress(), before, 1.0e-6f);
            expect (p.getChops()[4].start == changed[4].start);

            // Spielendes Pad ändern: springt weich an den neuen Anfang
            changed[2].start = changed[6].start;
            changed[2].length = kChop / 2;
            p.setChops (changed);
            all.append (render (p, 300));
            expectEquals (p.activePad(), 2);
            expect (p.progress() < 0.2f, u8 ("neuer Chop beginnt vorn: ") + juce::String (p.progress()));
            all.append (render (p, kChop * 2));   // Loop-Punkte des kürzeren Chops

            expect (all.maxStep() < 0.03f, u8 ("größte Stufe ") + juce::String (all.maxStep(), 4));

            // Chop ungültig (Länge 0) -> Pad blendet aus statt zu knacksen
            changed[2].length = 0;
            p.setChops (changed);
            Rendered tail = render (p, 2000);
            expect (tail.maxStep() < 0.03f);
            expect (p.isSilent());
        }

        // ---- Samplerate ----------------------------------------------------------------
        beginTest (u8 ("Datei mit 24 kHz in 48-kHz-Projekt: richtige Länge"));
        {
            const auto half = testing::makeLevelRecord (24000.0, 2400);   // 0,1 s pro Chop
            auto p = makePlayer (dig::PlayMode::trig, false, half.get());
            p.padDown (0);
            const auto r = render (p, kChop * 2);
            expectWithinAbsoluteError ((float) r.audibleSamples(), (float) kChop, 4.0f, u8 ("0,1 s bleiben 0,1 s"));
        }

        // ---- TAPE (Varispeed) ---------------------------------------------------------
        beginTest (u8 ("TAPE: Faktor 2 = halbe Länge und doppelte Tonhöhe, 0,5 = doppelte Länge und halbe Tonhöhe"));
        {
            const auto sine = testing::makeSineRecord (kSr, kChop * dig::kNumPads + 1234, 110.0, 0.5f);
            const auto crossingsHz = [] (const Rendered& r, int from, int to)
            {
                // Periode = Abstand erster bis letzter Nulldurchgang (aufwärts, linear interpoliert) / Anzahl Perioden
                double first = -1.0, last = -1.0;
                int c = 0;
                for (int i = from + 1; i < to; ++i)
                {
                    const float a = r.left[(size_t) i - 1], b = r.left[(size_t) i];
                    if (a < 0.0f && b >= 0.0f)
                    {
                        const double at = (i - 1) + (double) (-a / (b - a));
                        if (first < 0.0) first = at;
                        last = at;
                        ++c;
                    }
                }
                return c >= 2 ? (c - 1) * kSr / (last - first) : 0.0;
            };
            for (const double factor : { 2.0, 0.5, 1.0 })
            {
                auto p = makePlayer (dig::PlayMode::trig, false, sine.get());
                p.setVarispeed (factor);
                expectWithinAbsoluteError (p.getVarispeed(), factor, 1.0e-12);
                p.padDown (2);
                const double chopLen = (double) p.getChops()[2].length;
                const auto r = render (p, kChop * 3);
                expectWithinAbsoluteError ((float) r.audibleSamples(), (float) (chopLen / factor), 6.0f,
                                           u8 ("Länge bei Faktor ") + juce::String (factor));
                const int len = (int) (chopLen / factor);
                expectWithinAbsoluteError (crossingsHz (r, len / 10, len - len / 10), 110.0 * factor, 110.0 * factor * 0.005,
                                           u8 ("Tonhöhe bei Faktor ") + juce::String (factor));
            }

            // Grenzen
            dig::SamplePlayer p;
            p.setVarispeed (10.0);
            expectEquals (p.getVarispeed(), 4.0);
            p.setVarispeed (0.0);
            expectEquals (p.getVarispeed(), 0.25);
            p.setVarispeed (-3.0);
            expectEquals (p.getVarispeed(), 0.25);
        }

        beginTest (u8 ("TAPE: Faktor bleibt beim Wechsel der Platte; Datei mit 24 kHz + Faktor 2 stimmt"));
        {
            const auto half = testing::makeLevelRecord (24000.0, 2400);   // 0,1 s pro Chop
            dig::SamplePlayer p;
            p.prepare (kSr);
            p.setVarispeed (2.0);
            p.setRecord (half.get());
            p.setMode (dig::PlayMode::trig, false);
            expectEquals (p.getVarispeed(), 2.0);
            p.padDown (0);
            const auto r = render (p, kChop * 2);
            expectWithinAbsoluteError ((float) r.audibleSamples(), (float) (kChop / 2), 4.0f, u8 ("0,1 s werden 0,05 s"));
        }

        beginTest (u8 ("TAPE: Drehen während eine Schleife läuft – kein Knacksen, Loop-Punkte stimmen"));
        {
            const auto sine = testing::makeSineRecord (kSr, kChop * dig::kNumPads + 1234, 110.0, 0.5f);
            auto p = makePlayer (dig::PlayMode::loop, true, sine.get());
            Rendered all;
            p.padDown (3);
            for (int step = 0; step <= 40; ++step)   // langsam von 0,5 bis 2 und zurück (wie Pitch-Regler ziehen)
            {
                const double t = step / 40.0;
                p.setVarispeed (std::pow (2.0, std::sin (t * 6.283185307179586) * 1.0));
                all.append (render (p, 600));
                expectEquals (p.activePad(), 3);
            }
            p.setVarispeed (4.0);   // harter Sprung auf das Maximum
            all.append (render (p, kChop * 2));
            expect (all.peak() > 0.4f);
            // Bei Faktor 4 hat der 110-Hz-Sinus 440 Hz: natürliche Stufe ≈ 0,5 · 2π · 440 / 48000 ≈ 0,029
            expect (all.maxStep() < 0.045f, u8 ("größte Stufe ") + juce::String (all.maxStep(), 4));
            expect (p.progress() >= 0.0f && p.progress() <= 1.0f);
        }

        beginTest (u8 ("Fortschritt läuft von 0 bis 1 durch den Chop"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, levels.get());
            expectEquals (p.progress(), 0.0f);
            p.padDown (0);
            render (p, kChop / 4);
            expectWithinAbsoluteError (p.progress(), 0.25f, 0.01f);
        }

        beginTest (u8 ("Mono-Ausgang bekommt die Mitte aus links und rechts"));
        {
            const auto rec = testing::makeRecord (kSr, kChop * 7, true, [] (int64_t, int ch) { return ch == 0 ? 0.4f : 0.2f; });
            auto p = makePlayer (dig::PlayMode::loop, true, rec.get());
            p.padDown (0);
            std::vector<float> mono (1000, 0.0f);
            float* ch[] = { mono.data() };
            p.render (ch, 1, 0, 1000);
            expectWithinAbsoluteError (mono[500], 0.3f, 1.0e-5f);
        }

        beginTest (u8 ("Render mit Startversatz schreibt nur in den Bereich"));
        {
            auto p = makePlayer (dig::PlayMode::loop, true, levels.get());
            p.padDown (1);
            std::vector<float> l (512, 0.0f), r (512, 0.0f);
            float* ch[] = { l.data(), r.data() };
            p.render (ch, 2, 256, 256);
            float before = 0.0f, after = 0.0f;
            for (size_t i = 0; i < 256; ++i) before = std::max (before, std::abs (l[i]));
            for (size_t i = 256; i < 512; ++i) after = std::max (after, std::abs (l[i]));
            expectEquals (before, 0.0f);
            expect (after > 0.0f);
        }

        beginTest (u8 ("allOff blendet weich aus"));
        {
            auto p = makePlayer (dig::PlayMode::loop, false, levels.get());
            p.padDown (6);
            render (p, 1000);
            p.allOff();
            const auto r = render (p, 480);
            expect (p.isSilent());
            expect (r.maxStep() < 0.01f);
        }
    }
};

//==============================================================================
class RecordLoaderTests final : public juce::UnitTest
{
public:
    RecordLoaderTests() : juce::UnitTest ("RecordLoader", "DIG") {}

    void runTest() override
    {
        testing::TempDir tmp;
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::String error;

        beginTest (u8 ("Stereo-WAV wird vollständig und genau gelesen"));
        {
            const auto file = tmp.file ("stereo.wav");
            expect (testing::writeWav (file, 44100.0, 44100, 2, [] (int i, int ch)
            {
                const float ramp = (float) (i % 1000) / 1000.0f - 0.5f;
                return ch == 0 ? ramp : -ramp;
            }));

            const auto rec = dig::loadRecord (file, formats, error);
            expect (rec != nullptr, error);
            if (rec != nullptr)
            {
                expectEquals ((int) rec->audio.numFrames, 44100);
                expectEquals (rec->audio.sampleRate, 44100.0);
                expect (rec->audio.isStereo());
                expectWithinAbsoluteError (rec->audio.left[250], -0.25f, 1.0e-4f);
                expectWithinAbsoluteError (rec->audio.right[250], 0.25f, 1.0e-4f);
                expectEquals ((int) rec->chops[6].end(), 44100, u8 ("Chops decken die ganze Datei ab"));
            }
        }

        beginTest (u8 ("Mono-WAV: nur ein Kanal"));
        {
            const auto file = tmp.file ("mono.wav");
            expect (testing::writeWav (file, 48000.0, 9600, 1, [] (int, int) { return 0.5f; }));
            const auto rec = dig::loadRecord (file, formats, error);
            expect (rec != nullptr && ! rec->audio.isStereo());
        }

        beginTest (u8 ("Fehlerfälle liefern verständliche Meldungen statt Absturz"));
        {
            expect (dig::loadRecord (tmp.file ("gibtsnicht.wav"), formats, error) == nullptr);
            expect (error.contains ("not found"), error);

            const auto fake = tmp.file ("kaputt.wav");
            fake.replaceWithText ("das ist kein Audio");
            expect (dig::loadRecord (fake, formats, error) == nullptr);
            expect (error.contains (u8 ("not supported")), error);

            const auto shortFile = tmp.file ("kurz.wav");
            testing::writeWav (shortFile, 48000.0, 2400, 1, [] (int, int) { return 0.1f; });   // 0,05 s
            expect (dig::loadRecord (shortFile, formats, error) == nullptr);
            expect (error.contains ("too short"), error);

            const auto longFile = tmp.file ("lang.wav");
            testing::writeWav (longFile, 48000.0, 48000, 1, [] (int, int) { return 0.1f; });   // 1 s
            dig::LoadLimits limits;
            limits.maxSeconds = 0.5;
            expect (dig::loadRecord (longFile, formats, error, limits) == nullptr);
            expect (error.contains ("too long"), error);

            expect (dig::loadRecord (longFile, formats, error, {}, [] { return true; }) == nullptr);
            expect (error.contains ("cancelled"), error);
        }

        beginTest (u8 ("über 48 kHz wird beim Laden auf 48 kHz umgerechnet – Sinus bleibt Sinus, kein Aliasing"));
        {
            constexpr double kTwoPi = 6.283185307179586;
            // Pegel (dB) einer Frequenz und Rest nach Abzug des besten Sinus dieser Frequenz, ohne die Ränder
            struct Fit { double gainDb = -999.0, residualDb = 0.0; };
            const auto fit = [&] (const std::vector<float>& x, double sr, double hz, double amplitude)
            {
                const size_t from = 4000, to = x.size() - 4000;
                double c = 0.0, s = 0.0;
                for (size_t i = from; i < to; ++i)
                {
                    c += x[i] * std::cos (kTwoPi * hz * (double) i / sr);
                    s += x[i] * std::sin (kTwoPi * hz * (double) i / sr);
                }
                const double n = (double) (to - from);
                c *= 2.0 / n;
                s *= 2.0 / n;
                double resid = 0.0;
                for (size_t i = from; i < to; ++i)
                {
                    const double d = x[i] - (c * std::cos (kTwoPi * hz * (double) i / sr) + s * std::sin (kTwoPi * hz * (double) i / sr));
                    resid += d * d;
                }
                const double amp = std::sqrt (c * c + s * s);
                return Fit { 20.0 * std::log10 (std::max (1.0e-12, amp / amplitude)),
                             10.0 * std::log10 (std::max (1.0e-30, resid / n) / (0.5 * amplitude * amplitude)) };
            };
            const auto rms = [] (const std::vector<float>& x)
            {
                double e = 0.0;
                for (size_t i = 4000; i < x.size() - 4000; ++i)
                    e += (double) x[i] * x[i];
                return std::sqrt (e / (double) (x.size() - 8000));
            };

            for (const double fileRate : { 96000.0, 88200.0, 192000.0 })
            {
                const int frames = (int) (fileRate * 3.0);
                const auto file = tmp.file ("hoch" + juce::String ((int) fileRate) + ".wav");
                // links: 1 kHz + 30 kHz (Ultraschall-Knistern einer Vinyl-Aufnahme), rechts: nur 30 kHz
                expect (testing::writeWav (file, fileRate, frames, 2, [fileRate] (int i, int ch)
                {
                    const double t = (double) i / fileRate;
                    const double ultra = 0.4 * std::sin (kTwoPi * 30000.0 * t);
                    return (float) (ch == 0 ? 0.4 * std::sin (kTwoPi * 1000.0 * t) + ultra : ultra);
                }));
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                const auto rec = dig::loadRecord (file, formats, error);
                const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
                expect (rec != nullptr, error);
                if (rec == nullptr)
                    continue;
                const auto& a = rec->audio;
                const auto label = juce::String (fileRate, 0) + " Hz: ";
                expectEquals (a.sampleRate, 48000.0, label + u8 ("im Speicher 48 kHz"));
                expectEquals ((juce::int64) a.numFrames, (juce::int64) std::llround (frames * 48000.0 / fileRate), label);
                expectEquals ((juce::int64) a.left.size(), (juce::int64) a.numFrames);
                expectEquals ((juce::int64) a.right.size(), (juce::int64) a.numFrames);
                expectEquals (rec->fileSampleRate, fileRate);
                expectEquals ((juce::int64) rec->fileNumFrames, (juce::int64) frames);
                expectEquals ((juce::int64) rec->chops[6].end(), (juce::int64) a.numFrames, u8 ("Chops decken die Platte ab"));
                const auto sine = fit (a.left, 48000.0, 1000.0, 0.4);
                const double ultraDb = 20.0 * std::log10 (std::max (1.0e-12, rms (a.right) / (0.4 / std::sqrt (2.0))));
                logMessage ("    " + label + juce::String (frames / fileRate, 0) + " s in " + juce::String (ms, 0) + " ms, 1 kHz "
                            + juce::String (sine.gainDb, 3) + " dB, Rest " + juce::String (sine.residualDb, 1) + " dB, 30 kHz -> "
                            + juce::String (ultraDb, 1) + " dB, " + juce::String (dig::RateConverter (fileRate, 48000.0).numTaps())
                            + " Stützstellen");
                expectWithinAbsoluteError (sine.gainDb, 0.0, 0.01, label + u8 ("1 kHz unverändert laut"));
                expect (sine.residualDb < -80.0, label + u8 ("Sinus bleibt Sinus (kein Aliasing, keine Verzerrung): ")
                                                 + juce::String (sine.residualDb, 1) + " dB");
                expect (ultraDb < -80.0, label + u8 ("30 kHz ist weg statt bei 18 kHz zu landen: ") + juce::String (ultraDb, 1) + " dB");
            }

            // krumme Rate (96001 Hz -> up = 48000) – Tabelle bleibt klein, Qualität wie bei glatten Raten
            {
                const double fileRate = 96001.0;
                const dig::RateConverter rc (fileRate, 48000.0);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                const dig::RateConverter timed (fileRate, 48000.0);
                const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
                expect (rc.tableSize() <= (size_t) (1025 * rc.numTaps()), u8 ("Tabelle begrenzt: ") + juce::String ((int) rc.tableSize()));
                expect (timed.tableSize() == rc.tableSize());
                std::vector<float> l ((size_t) fileRate * 2), r (l.size());
                for (size_t i = 0; i < l.size(); ++i)
                {
                    const double t = (double) i / fileRate;
                    r[i] = (float) (0.4 * std::sin (kTwoPi * 30000.0 * t));
                    l[i] = (float) (0.4 * std::sin (kTwoPi * 1000.0 * t)) + r[i];
                }
                const auto sine = fit (rc.process (l), 48000.0, 1000.0, 0.4);
                const double ultraDb = 20.0 * std::log10 (std::max (1.0e-12, rms (rc.process (r)) / (0.4 / std::sqrt (2.0))));
                logMessage ("    96001 Hz: Tabelle " + juce::String (ms, 0) + " ms, Rest " + juce::String (sine.residualDb, 1)
                            + " dB, 30 kHz -> " + juce::String (ultraDb, 1) + " dB");
                expectWithinAbsoluteError (sine.gainDb, 0.0, 0.01, u8 ("1 kHz unverändert laut"));
                // gemessen −82,4 dB – Grenze mit Abstand (weit unter der Hörschwelle)
                expect (sine.residualDb < -74.0, u8 ("Sinus bleibt Sinus: ") + juce::String (sine.residualDb, 1) + " dB");
                expect (ultraDb < -80.0, u8 ("30 kHz ist weg: ") + juce::String (ultraDb, 1) + " dB");
            }

            // Durchlass bis 20 kHz: 19 kHz bleibt (fast) gleich laut; 48 kHz und darunter bleiben unverändert
            const auto file = tmp.file ("19k.wav");
            expect (testing::writeWav (file, 96000.0, 96000 * 2, 1, [] (int i, int)
            {
                return (float) (0.5 * std::sin (kTwoPi * 19000.0 * i / 96000.0));
            }));
            if (const auto rec = dig::loadRecord (file, formats, error))
                expectWithinAbsoluteError (fit (rec->audio.left, 48000.0, 19000.0, 0.5).gainDb, 0.0, 0.05, u8 ("19 kHz"));
            else
                expect (false, error);
            const auto same = tmp.file ("48k.wav");
            expect (testing::writeWav (same, 48000.0, 4800, 1, [] (int i, int) { return (float) (i % 100) / 100.0f; }));
            if (const auto rec = dig::loadRecord (same, formats, error))
            {
                expectEquals (rec->audio.sampleRate, 48000.0);
                expectEquals ((int) rec->audio.numFrames, 4800);
                expectWithinAbsoluteError (rec->audio.left[37], 0.37f, 1.0e-6f, u8 ("48 kHz: nichts umgerechnet"));
                expect (rec->frameMap().isIdentity());
            }
        }

        beginTest (u8 ("FrameMap – Chops aus Frames der Datei hin und zurück stabil"));
        {
            dig::FrameMap m { 96000.0, 48000.0, 288001, 144001 };
            expectEquals ((juce::int64) m.toRecord (288001), (juce::int64) 144001, u8 ("Ende der Datei = Ende der Platte"));
            for (int64_t f : { (int64_t) 0, (int64_t) 1, (int64_t) 2, (int64_t) 77777, (int64_t) 144001 })
                expectEquals ((juce::int64) m.toRecord (m.toFile (f)), (juce::int64) f, u8 ("Platte -> Datei -> Platte"));
            dig::FrameMap odd { 88200.0, 48000.0, 882000, 480000 };
            for (int64_t f = 0; f < 480000; f += 9973)
                expectEquals ((juce::int64) odd.toRecord (odd.toFile (f)), (juce::int64) f);
            dig::ChopSet cs {};
            cs[0] = { 0, 176400, 2 };
            cs[1] = { 176400, 88200, 1 };
            cs[2] = { 881000, 5000, 1 };   // ragt nach dem Umrechnen nicht über das Ende
            const auto r = odd.toRecord (cs);
            expect (r[0].start == 0 && r[0].length == 96000 && r[0].bars == 2);
            expect (r[1].start == r[0].end() && r[1].length == 48000, u8 ("lückenlos"));
            expect (r[2].end() <= 480000);
            expect (odd.toFile (r)[0] == cs[0] && odd.toFile (r)[1] == cs[1]);
            const dig::FrameMap none { 44100.0, 44100.0, 1000, 1000 };
            expect (none.isIdentity() && none.toRecord (cs)[2] == cs[2]);
        }
    }
};

//==============================================================================
class PeakMapTests final : public juce::UnitTest
{
public:
    PeakMapTests() : juce::UnitTest ("PeakMap", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Sinus: jede Spalte reicht von −Amplitude bis +Amplitude"));
        {
            const auto rec = testing::makeSineRecord (48000.0, 48000, 440.0, 0.5f);
            const auto map = dig::PeakMap::build (rec->audio);
            expectWithinAbsoluteError (map.getOverallPeak(), 0.5f, 1.0e-3f);
            const auto cols = map.columns (0, 48000, 100);
            expectEquals ((int) cols.size(), 100);
            bool allFull = true;
            for (auto& c : cols)
                allFull = allFull && c.max > 0.49f && c.min < -0.49f;
            expect (allFull);
        }

        beginTest (u8 ("Stufe: leise Hälfte und laute Hälfte landen in den richtigen Spalten"));
        {
            const auto rec = testing::makeRecord (48000.0, 48000, false, [] (int64_t i, int) { return i < 24000 ? 0.0f : 0.8f; });
            const auto map = dig::PeakMap::build (rec->audio);
            const auto cols = map.columns (0, 48000, 10);
            // Auflösung = 1 Block (256 Frames ≈ 5 ms): die Spalte direkt an der Stufe darf schon „laut“ sein.
            for (size_t i = 0; i < 4; ++i) expectEquals (cols[i].max, 0.0f);
            for (size_t i = 5; i < 10; ++i) expectWithinAbsoluteError (cols[i].max, 0.8f, 1.0e-6f);

            // Ausschnitt nur aus der lauten Hälfte (wie eine Pad-Wellenform)
            for (auto& c : map.columns (30000, 40000, 50))
                expectWithinAbsoluteError (c.max, 0.8f, 1.0e-6f);
        }

        beginTest (u8 ("Stereo: Minimum und Maximum über beide Kanäle"));
        {
            const auto rec = testing::makeRecord (48000.0, 4800, true, [] (int64_t, int ch) { return ch == 0 ? 0.2f : -0.7f; });
            const auto map = dig::PeakMap::build (rec->audio);
            const auto cols = map.columns (0, 4800, 4);
            expectWithinAbsoluteError (cols[2].min, -0.7f, 1.0e-6f);
            expectWithinAbsoluteError (cols[2].max, 0.2f, 1.0e-6f);
        }

        beginTest (u8 ("Grenzfälle: Stille, außerhalb der Datei, starkes Hineinzoomen, leere Anfragen"));
        {
            const auto silent = testing::makeRecord (48000.0, 1000, false, [] (int64_t, int) { return 0.0f; });
            const auto map = dig::PeakMap::build (silent->audio);
            expectEquals (map.getOverallPeak(), 0.0f);

            const auto step = testing::makeRecord (48000.0, 1000, false, [] (int64_t, int) { return 0.5f; });
            const auto m2 = dig::PeakMap::build (step->audio);
            const auto outside = m2.columns (2000, 3000, 5);
            for (auto& c : outside) expectEquals (c.max, 0.0f, u8 ("hinter dem Ende = Stille"));
            const auto zoomed = m2.columns (10, 20, 40);    // 40 Spalten auf 10 Frames
            for (auto& c : zoomed) expectWithinAbsoluteError (c.max, 0.5f, 1.0e-6f);
            expect (m2.columns (0, 1000, 0).empty());
            expect (m2.columns (500, 500, 10).empty());

            dig::AudioData empty;
            expect (dig::PeakMap::build (empty).isEmpty());
            expectEquals ((int) dig::PeakMap::build (empty).columns (0, 100, 5).size(), 5);
        }
    }
};

//==============================================================================
// Schritt 3.1: Tilt dark ↔ bright
class TiltEqTests final : public juce::UnitTest
{
public:
    TiltEqTests() : juce::UnitTest ("TiltEq", "DIG") {}

    // Sinus durch den EQ schicken (in Blöcken wie im Host), Pegel der zweiten Hälfte in dB zurück.
    static double gainDb (dig::TiltEq& eq, double hz, int seconds = 1)
    {
        const int n = (int) kSr * seconds;
        std::vector<float> l ((size_t) n), r ((size_t) n);
        for (int i = 0; i < n; ++i)
            l[(size_t) i] = r[(size_t) i] = 0.5f * (float) std::sin (6.283185307179586 * hz * i / kSr);
        float* ch[] = { l.data(), r.data() };
        for (int pos = 0; pos < n; pos += 512)
            eq.process (ch, 2, pos, std::min (512, n - pos));
        double in = 0.0, out = 0.0;
        for (int i = n / 2; i < n; ++i)
        {
            const double x = 0.5 * std::sin (6.283185307179586 * hz * i / kSr);
            in += x * x;
            out += (double) l[(size_t) i] * l[(size_t) i];
        }
        return 10.0 * std::log10 (out / in);
    }

    void runTest() override
    {
        beginTest (u8 ("Neutral (Mitte): Ausgabe bitgenau gleich der Eingabe"));
        {
            dig::TiltEq eq;
            eq.prepare (kSr);
            std::vector<float> x (4096);
            uint32_t seed = 1;
            for (auto& v : x)
            {
                seed = seed * 1664525u + 1013904223u;
                v = (float) ((double) (seed >> 8) / 8388608.0 - 1.0);
            }
            auto y = x;
            float* ch[] = { y.data() };
            eq.process (ch, 1, 0, (int) y.size());
            expect (y == x);
        }

        beginTest (u8 ("bright (+1): Höhen +6 dB, Tiefen −6 dB; dark (−1) umgekehrt; Werte wie berechnet"));
        {
            for (float t : { 1.0f, -1.0f, 0.5f })
            {
                dig::TiltEq eq;
                eq.setTilt (t);
                eq.prepare (kSr);
                const double low = gainDb (eq, 60.0), high = gainDb (eq, 12000.0), mid = gainDb (eq, 800.0);
                logMessage (u8 ("    Tilt ") + juce::String (t, 1) + ": 60 Hz " + juce::String (low, 2) + " dB, 800 Hz "
                            + juce::String (mid, 2) + " dB, 12 kHz " + juce::String (high, 2) + " dB");
                expectWithinAbsoluteError (low, -6.0 * t, 0.6);
                expectWithinAbsoluteError (high, 6.0 * t, 0.6);
                expectWithinAbsoluteError (mid, 0.0, 0.1, u8 ("Drehpunkt 800 Hz bleibt unverändert"));
                expectWithinAbsoluteError (low, eq.responseDb (60.0), 0.2);
                expectWithinAbsoluteError (high, eq.responseDb (12000.0), 0.2);
            }
        }

        beginTest (u8 ("Sprung von dark nach bright während ein Ton klingt: kein Knacksen (gleitet in ~20 ms)"));
        {
            dig::TiltEq eq;
            eq.setTilt (-1.0f);
            eq.prepare (kSr);
            const int n = (int) kSr;
            std::vector<float> y ((size_t) n);
            for (int i = 0; i < n; ++i)
                y[(size_t) i] = 0.5f * (float) std::sin (6.283185307179586 * 1000.0 * i / kSr);
            float* ch[] = { y.data() };
            eq.process (ch, 1, 0, n / 2);
            eq.setTilt (1.0f);   // Sprung mitten im Ton
            eq.process (ch, 1, n / 2, n / 2);

            const auto maxStep = [&] (int from, int to)
            {
                float m = 0.0f;
                for (int i = from + 1; i < to; ++i)
                    m = std::max (m, std::abs (y[(size_t) i] - y[(size_t) i - 1]));
                return m;
            };
            const float steady = std::max (maxStep (n / 4, n / 2 - 1), maxStep (3 * n / 4, n - 1));
            const float aroundJump = maxStep (n / 2 - 100, n / 2 + (int) (0.03 * kSr));
            expect (aroundJump <= steady * 1.05f, u8 ("größter Schritt am Sprung ") + juce::String (aroundJump, 4)
                                                     + u8 (" vs. ruhig ") + juce::String (steady, 4));
        }

        beginTest (u8 ("Zurück auf neutral: nach dem Gleiten wieder bitgenau; Werte außerhalb werden begrenzt"));
        {
            dig::TiltEq eq;
            eq.setTilt (0.8f);
            eq.prepare (kSr);
            std::vector<float> warm (2048, 0.25f);
            float* w[] = { warm.data() };
            eq.process (w, 1, 0, 2048);
            eq.setTilt (0.0f);
            std::vector<float> ramp ((size_t) kSr / 10, 0.1f);   // 100 ms, länger als die Gleitzeit
            float* r[] = { ramp.data() };
            eq.process (r, 1, 0, (int) ramp.size());
            std::vector<float> x (512, 0.3f), y = x;
            float* ch[] = { y.data() };
            eq.process (ch, 1, 0, 512);
            expect (x == y);

            eq.setTilt (5.0f);
            expectEquals (eq.getTilt(), 1.0f);
            eq.setTilt (-5.0f);
            expectEquals (eq.getTilt(), -1.0f);
        }
    }
};

//==============================================================================
class PixelFontTests final : public juce::UnitTest
{
public:
    PixelFontTests() : juce::UnitTest ("PixelFont", "DIG") {}

    void runTest() override
    {
        namespace pf = dig::pixelfont;
        beginTest (u8 ("Jede Glyphe: Zeilen genau so breit wie angegeben, nur # und ."));
        {
            const std::u32string all = U" ABCDEFGHIJKLMNOPQRSTUVWXYZÄÖÜß0123456789.,:;-–—−·_/\\()[]<>=+*×%#&'’\"“”„‘‚!?~→≈…★☆●▸◂▾♯";
            int checked = 0;
            for (const char32_t c : all)
            {
                const auto* g = pf::find (c);
                expect (g != nullptr, "fehlt: " + juce::String::charToString ((juce::juce_wchar) c));
                if (g == nullptr)
                    continue;
                expect (g->width >= 1 && g->width <= 7);
                for (const char* row : g->rows)
                {
                    const std::string r (row);
                    expectEquals ((int) r.size(), g->width, "Zeile von " + juce::String::charToString ((juce::juce_wchar) c));
                    expect (r.find_first_not_of ("#.") == std::string::npos);
                }
                ++checked;
            }
            expectEquals (checked, (int) all.size());
        }

        beginTest (u8 ("Kleinbuchstaben, Umlaute, Akzente, ½"));
        {
            expect (pf::find (U'a') == pf::find (U'A'));
            expect (pf::find (U'ö') == pf::find (U'Ö'));
            expect (pf::find (U'é') == pf::find (U'E'));
            expect (pf::prepare (U"½ bar") == U"1/2 BAR");
            expect (pf::supports (U"Testplatte (Demo).wav"));
            expect (! pf::supports (U"レコード.wav"), u8 ("japanisch: normale Schrift nehmen"));
        }

        beginTest (u8 ("Breite und Kürzen"));
        {
            expectEquals (pf::measure (U""), 0);
            expectEquals (pf::measure (U"A"), 5);
            expectEquals (pf::measure (U"AB"), 11);
            expectEquals (pf::measure (U"I."), 5);
            expectEquals (pf::measure (U"120"), 17);
            const std::u32string longText = U"SEHR LANGER DATEINAME DER NICHT PASST";
            const auto cut = pf::fit (longText, 60);
            expect (pf::measure (cut) <= 60 && cut.size() > 2 && cut.back() == U'…');
            expect (pf::fit (U"KURZ", 60) == U"KURZ");
            expect (pf::fit (U"ABC", 3).empty(), u8 ("gar kein Platz: leer"));
        }
    }
};

static PadMapTests padMapTests;
static PeakMapTests peakMapTests;
static ChopTests chopTests;
static RtHandoverTests rtHandoverTests;
static SamplePlayerTests samplePlayerTests;
static RecordLoaderTests recordLoaderTests;
static TiltEqTests tiltEqTests;
static PixelFontTests pixelFontTests;

//==============================================================================
// geteilte Platten/Stems zwischen Instanzen (weak_ptr-Cache)
class SharedCacheTests final : public juce::UnitTest
{
public:
    SharedCacheTests() : juce::UnitTest ("SharedCache", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Gleicher Schlüssel -> derselbe Zeiger; alle Besitzer weg -> frei und aufgeräumt"));
        {
            dig::SharedCache<uint64_t, int> cache;
            expect (cache.find (1) == nullptr);
            auto a = cache.insert (1, std::make_shared<const int> (7));
            expect (cache.find (1) == a);
            auto b = cache.insert (1, std::make_shared<const int> (8));   // zweite Instanz war gleichzeitig fertig
            expect (b == a, u8 ("vorhandener Eintrag gewinnt"));
            auto c = cache.insert (2, std::make_shared<const int> (9));
            expectEquals ((int) cache.numAlive(), 2);
            std::weak_ptr<const int> weak = a;
            a.reset();
            b.reset();
            expect (weak.expired(), u8 ("der Cache hält nichts fest"));
            expect (cache.find (1) == nullptr);
            expectEquals ((int) cache.numAlive(), 1, u8 ("abgelaufener Eintrag weggeräumt"));
            const auto again = cache.insert (1, std::make_shared<const int> (10));
            expect (again != nullptr);
            expectEquals (*cache.find (1), 10);
            expect (cache.find (2) == c);
        }

        beginTest (u8 ("Datei-Schlüssel: Pfad + Zeit + Größe"));
        {
            testing::TempDir tmp;
            const auto f = tmp.file ("a.bin");
            expect (f.replaceWithText ("1234"));
            const auto k1 = dig::FileKey::of (f);
            expect (k1 == dig::FileKey::of (f));
            expect (! (k1 == dig::FileKey::of (tmp.file ("b.bin"))));
            expect (f.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (10.0)));
            const auto k2 = dig::FileKey::of (f);
            expect (! (k1 == k2), u8 ("andere Zeit = andere Datei"));
            const auto t = f.getLastModificationTime();
            expect (f.replaceWithText ("12345"));
            expect (f.setLastModificationTime (t));
            expect (! (k2 == dig::FileKey::of (f)), u8 ("andere Größe = andere Datei"));
        }

        beginTest (u8 ("Platte als Aliasing-Zeiger hält das Analyse-Ergebnis am Leben; IDs prozessweit eindeutig"));
        {
            auto a = std::make_shared<dig::AnalysedRecord>();
            a->record.id = dig::nextSharedRecordId();
            std::weak_ptr<const dig::AnalysedRecord> weak = a;
            auto rec = dig::recordOf (a);
            a.reset();
            expect (! weak.expired());
            expect (dig::nextSharedRecordId() > rec->id);
            rec.reset();
            expect (weak.expired());
            expect (dig::recordOf (nullptr) == nullptr);
        }
    }
};

static SharedCacheTests sharedCacheTests;
