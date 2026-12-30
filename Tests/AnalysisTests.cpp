#include <JuceHeader.h>
#include "Core/TempoAnalyzer.h"
#include "Core/ChopPicker.h"
#include "Core/KeyAnalyzer.h"
#include "Core/DrumShare.h"
#include "TestHelpers.h"

#include <set>

using testing::u8;
using testing::scaledTimeoutMs;

namespace
{
    constexpr double kSr = 44100.0;
    int64_t ms (double milliseconds, double sr = kSr) { return (int64_t) (milliseconds * sr / 1000.0); }
}

//==============================================================================
class TempoAnalyzerTests final : public juce::UnitTest
{
public:
    TempoAnalyzerTests() : juce::UnitTest ("TempoAnalyzer", "DIG") {}

    void runTest() override
    {
        for (double bpm : { 85.0, 97.0, 120.0, 140.0 })
        {
            beginTest (u8 ("Festes Tempo ") + juce::String (bpm, 0) + u8 (" BPM: Tempo, Beats und Taktanfänge"));
            const auto track = testing::makeDrumTrack (kSr, 40.0, [bpm] (double) { return bpm; });
            const auto r = dig::analyzeTempo (track.record->audio);

            expect (r.isValid());
            logMessage (u8 ("    erkannt: ") + juce::String (r.bpm, 3) + u8 (" BPM, Sicherheit ") + juce::String (r.confidence, 2)
                        + ", Beats " + juce::String (testing::matchRatio (track.beats, r.beats, ms (3)) * 100.0, 0) + u8 (" % auf ±3 ms"));
            expectWithinAbsoluteError (r.bpm, bpm, 0.5, u8 ("erkannt: ") + juce::String (r.bpm, 2));
            const double beatHits = testing::matchRatio (track.beats, r.beats, ms (10));
            expect (beatHits >= 0.95, u8 ("Beats auf ±10 ms: ") + juce::String (beatHits * 100.0, 1) + " %");
            const double barHits = testing::matchRatio (track.bars, r.barStarts(), ms (10), 1);
            expect (barHits >= 0.9, u8 ("Taktanfänge auf ±10 ms: ") + juce::String (barHits * 100.0, 1) + " %");
        }

        beginTest (u8 ("Schwankendes Tempo (94 → 102 BPM, wie ein echter Drummer): Beats folgen"));
        {
            const auto track = testing::makeDrumTrack (kSr, 40.0, [] (double t) { return 94.0 + 8.0 * t / 40.0; });
            const auto r = dig::analyzeTempo (track.record->audio);
            expect (r.isValid());
            expectWithinAbsoluteError (r.bpm, 98.0, 2.0, u8 ("mittleres Tempo: ") + juce::String (r.bpm, 2));
            const double hits = testing::matchRatio (track.beats, r.beats, ms (15));
            expect (hits >= 0.9, u8 ("Beats auf ±15 ms: ") + juce::String (hits * 100.0, 1) + " %");
        }

        beginTest (u8 ("96 kHz (größeres Analysefenster) funktioniert genauso"));
        {
            const auto track = testing::makeDrumTrack (96000.0, 30.0, [] (double) { return 97.0; });
            const auto r = dig::analyzeTempo (track.record->audio);
            expectWithinAbsoluteError (r.bpm, 97.0, 0.5);
            expect (testing::matchRatio (track.beats, r.beats, ms (10, 96000.0)) >= 0.95);
        }

        beginTest (u8 ("Stille, Rauschen und zu kurze Dateien: kein Tempo, kein Absturz"));
        {
            const auto silent = testing::makeRecord (kSr, (int64_t) (kSr * 20), false, [] (int64_t, int) { return 0.0f; });
            expect (! dig::analyzeTempo (silent->audio).isValid());

            uint32_t st = 7u;
            const auto noisy = testing::makeRecord (kSr, (int64_t) (kSr * 20), false, [&st] (int64_t, int)
            {
                st = st * 1664525u + 1013904223u;
                return 0.3f * (float) ((double) (st >> 8) / 8388608.0 - 1.0);
            });
            dig::analyzeTempo (noisy->audio);   // Ergebnis egal – darf nur nicht abstürzen

            const auto shortTrack = testing::makeDrumTrack (kSr, 3.0, [] (double) { return 100.0; });
            expect (! dig::analyzeTempo (shortTrack.record->audio).isValid(), u8 ("unter 6 s kein Tempo"));
        }

        beginTest (u8 ("Gleiche Datei -> gleiches Ergebnis; Abbruch liefert leeres Ergebnis"));
        {
            const auto track = testing::makeDrumTrack (kSr, 20.0, [] (double) { return 110.0; });
            const auto a = dig::analyzeTempo (track.record->audio);
            const auto b = dig::analyzeTempo (track.record->audio);
            expect (a.beats == b.beats && a.downbeatIndex == b.downbeatIndex);
            expect (! dig::analyzeTempo (track.record->audio, [] { return true; }).isValid());
        }
    }
};

//==============================================================================
class ChopPickerTests final : public juce::UnitTest
{
public:
    ChopPickerTests() : juce::UnitTest ("ChopPicker", "DIG") {}

    void runTest() override
    {
        // 97 BPM, 3 s Stille vorne, 70 s lang
        const auto track = testing::makeDrumTrack (kSr, 70.0, [] (double) { return 97.0; }, 3.0);
        const auto& audio = track.record->audio;
        const auto tempo = dig::analyzeTempo (audio);
        const auto bars = tempo.barStarts();
        const auto seed = dig::contentSeed (audio);
        const auto chops = dig::pickBarChops (audio, tempo, seed);

        beginTest (u8 ("Alle Chops beginnen und enden auf Taktanfängen, 1/2/4 Takte lang"));
        {
            const std::set<int64_t> barSet (bars.begin(), bars.end());
            for (int i = 0; i < dig::kNumPads; ++i)
            {
                const auto& c = chops[(size_t) i];
                expect (c.bars == 1 || c.bars == 2 || c.bars == 4, "Pad " + juce::String (i + 1) + ": " + juce::String (c.bars));
                expect (barSet.count (c.start) == 1, "Pad " + juce::String (i + 1) + u8 (" beginnt auf einem Takt"));
                expect (barSet.count (c.end()) == 1, "Pad " + juce::String (i + 1) + u8 (" endet auf einem Takt"));
                expect (c.start >= 0 && c.end() <= audio.numFrames);
            }
        }

        beginTest (u8 ("Pad 1 = 4 Takte ab dem ersten hörbaren Takt (Stille am Anfang übersprungen)"));
        {
            expectEquals (chops[0].bars, 4);
            expect (chops[0].start >= (int64_t) (2.9 * kSr), u8 ("nicht in der Stille"));
            expect (chops[0].start <= (int64_t) (3.0 * kSr) + (int64_t) (4 * 60.0 / 97.0 * kSr), u8 ("erster Takt nach der Stille"));
        }

        beginTest (u8 ("Pad 6 (Drum-Break) ist 1 Takt; Pads 2–7 überlappen sich nicht"));
        {
            expectEquals (chops[5].bars, 1);
            for (int a = 1; a < dig::kNumPads; ++a)
                for (int b = a + 1; b < dig::kNumPads; ++b)
                {
                    const bool overlap = chops[(size_t) a].start < chops[(size_t) b].end() && chops[(size_t) b].start < chops[(size_t) a].end();
                    expect (! overlap, "Pad " + juce::String (a + 1) + " / " + juce::String (b + 1));
                }
        }

        beginTest (u8 ("Gleicher Inhalt -> gleiche Chops (Projekt öffnet mit denselben Chops)"));
        {
            const auto again = dig::pickBarChops (audio, dig::analyzeTempo (audio), dig::contentSeed (audio));
            for (int i = 0; i < dig::kNumPads; ++i)
                expect (again[(size_t) i].start == chops[(size_t) i].start && again[(size_t) i].length == chops[(size_t) i].length);
        }

        beginTest (u8 ("Ohne Tempo: 7 gleich lange Stücke (bars = 0)"));
        {
            const auto fallback = dig::pickBarChops (audio, dig::TempoResult {}, seed);
            for (auto& c : fallback)
                expectEquals (c.bars, 0);
            expectEquals (fallback[6].end(), audio.numFrames);
        }

        const auto grid = dig::makeBarGrid (audio, tempo);
        const std::set<int64_t> barSet (grid.starts.begin(), grid.starts.end());
        const auto onBars = [&barSet] (const dig::ChopRegion& c)
        {
            return barSet.count (c.start) == 1 && barSet.count (c.end()) == 1;
        };

        beginTest (u8 ("PICK: andere Chops bei jedem Wurf, weiter auf Takten, Pad 6 = 1 Takt"));
        {
            std::set<int64_t> pad1Starts;
            int differentSets = 0;
            for (uint32_t roll = 1; roll <= 10; ++roll)
            {
                const auto picked = dig::pickBarChops (grid, seed + 0x9E3779B9u * roll, false);
                pad1Starts.insert (picked[0].start);
                bool differs = false;
                for (int i = 0; i < dig::kNumPads; ++i)
                {
                    expect (onBars (picked[(size_t) i]));
                    differs = differs || picked[(size_t) i].start != chops[(size_t) i].start;
                }
                expectEquals (picked[5].bars, 1);
                differentSets += differs ? 1 : 0;
            }
            expectEquals (differentSets, 10, u8 ("jeder Wurf ändert etwas"));
            expect (pad1Starts.size() >= 2, u8 ("PICK würfelt auch Pad 1"));
        }

        beginTest (u8 ("Würfel am Pad: neue Stelle, gleiche Länge, auf Takten, nicht über anderen Pads"));
        {
            // Längere Platte (2:30), damit für jedes Pad freie Stellen existieren
            const auto longTrack = testing::makeDrumTrack (kSr, 150.0, [] (double) { return 97.0; });
            const auto longGrid = dig::makeBarGrid (longTrack.record->audio, dig::analyzeTempo (longTrack.record->audio));
            const std::set<int64_t> longBars (longGrid.starts.begin(), longGrid.starts.end());
            const auto longChops = dig::pickBarChops (longGrid, seed, true);
            for (int pad = 0; pad < dig::kNumPads; ++pad)
            {
                for (uint32_t roll = 1; roll <= 5; ++roll)
                {
                    const auto another = dig::pickAnotherChop (longGrid, longChops, pad, longChops[(size_t) pad], seed + roll);
                    expect (another.start != longChops[(size_t) pad].start);
                    expectEquals (another.bars, longChops[(size_t) pad].bars);
                    expect (longBars.count (another.start) == 1 && longBars.count (another.end()) == 1);
                    for (int other = 0; other < dig::kNumPads; ++other)
                        if (other != pad)
                            expect (! (another.start < longChops[(size_t) other].end() && longChops[(size_t) other].start < another.end()),
                                    "Pad " + juce::String (pad + 1) + " vs " + juce::String (other + 1));
                }
            }

            // Kurze, volle Platte: es darf überlappen, muss aber eine andere Stelle sein
            for (int pad = 0; pad < dig::kNumPads; ++pad)
            {
                const auto another = dig::pickAnotherChop (grid, chops, pad, chops[(size_t) pad], seed);
                expect (another.start != chops[(size_t) pad].start && onBars (another));
            }
            // `avoid` wird gemieden (damit „anderer Chop“ nie der erste Chop ist)
            auto current = chops;
            current[2] = dig::pickAnotherChop (grid, chops, 2, chops[2], seed);
            for (uint32_t roll = 1; roll <= 20; ++roll)
                expect (dig::pickAnotherChop (grid, current, 2, chops[2], seed + roll).start != chops[2].start);
        }

        beginTest (u8 ("½ / 2x mit Takten: 4 → 2 → 1, 1 → 2 → 4 → 8, Grenzen, Ende der Platte"));
        {
            auto c = chops[0];
            expectEquals (c.bars, 4);
            expect (dig::halveChop (grid, c));   expectEquals (c.bars, 2);  expect (onBars (c));
            expect (dig::halveChop (grid, c));   expectEquals (c.bars, 1);  expect (onBars (c));
            expect (c.start == chops[0].start, u8 ("Start bleibt"));
            const auto one = c;
            expect (! dig::halveChop (grid, c), u8 ("unter 1 Takt geht nicht"));
            expect (c == one, u8 ("unverändert, wenn es nicht geht"));
            expect (dig::doubleChop (grid, c));  expectEquals (c.bars, 2);
            expect (dig::doubleChop (grid, c));  expectEquals (c.bars, 4);
            expect (dig::doubleChop (grid, c));  expectEquals (c.bars, 8);  expect (onBars (c));
            expect (! dig::doubleChop (grid, c), u8 ("über 8 Takte geht nicht"));

            // Am Ende der Platte: Start rückt nach vorn, Ende = letzter Takt
            dig::ChopRegion last { grid.starts[(size_t) grid.numBars() - 1], grid.starts.back() - grid.starts[(size_t) grid.numBars() - 1], 1 };
            expect (dig::doubleChop (grid, last));
            expectEquals (last.bars, 2);
            expect (last.end() == grid.starts.back());
            expect (onBars (last));
        }

        beginTest (u8 ("Verschieben: rastet auf Beats, Takt-Start = Taktlänge, Ende passt; ½ / 2x danach"));
        {
            const auto& beats = tempo.beats;
            expect (beats.size() > 40);
            const std::set<int64_t> beatSet (beats.begin(), beats.end());
            const std::set<int64_t> barStarts (bars.begin(), bars.end());
            const dig::ChopRegion c { bars[5], bars[9] - bars[5], 4 };   // 4 Takte
            // irgendwohin zwischen zwei Beats -> nächster Beat
            const size_t k = beats.size() / 2 + 1;
            const int64_t between = beats[k] + (beats[k + 1] - beats[k]) / 3;
            const auto moved = dig::moveChop (grid, beats, c, between);
            expectEquals ((juce::int64) moved.start, (juce::int64) beats[k], u8 ("nächster Beat"));
            expect (moved.bars == c.bars && std::llabs (moved.length - c.length) < (int64_t) (0.05 * kSr), u8 ("Länge bleibt"));
            const auto moved2 = dig::moveChop (grid, beats, c, beats[k + 1] - (beats[k + 1] - beats[k]) / 4);
            expectEquals ((juce::int64) moved2.start, (juce::int64) beats[k + 1]);

            // auf einem Taktanfang: Chop endet wieder genau auf einem Takt
            const auto onBar = dig::moveChop (grid, beats, c, bars[bars.size() / 2] + 30);
            expect (barStarts.count (onBar.start) == 1 && barStarts.count (onBar.end()) == 1 && onBar.bars == c.bars);

            // ganz nach hinten: passt noch ganz hinein, Start auf einem Beat
            const auto atEnd = dig::moveChop (grid, beats, c, grid.numFrames + 100000);
            expect (atEnd.end() <= grid.numFrames && beatSet.count (atEnd.start) == 1, juce::String (atEnd.end()));
            const auto atStart = dig::moveChop (grid, beats, c, -5000);
            expect (atStart.start >= 0 && beatSet.count (atStart.start) == 1);

            // ohne Beats: frei, aber in der Datei
            const auto free = dig::moveChop (grid, {}, c, 123457);
            expectEquals ((juce::int64) free.start, (juce::int64) 123457);
            expectEquals ((juce::int64) dig::moveChop (grid, {}, c, grid.numFrames).end(), (juce::int64) grid.numFrames);

            // zwischen den Takten: ½ / 2x gehen trotzdem (anteilig), Start bleibt
            auto off = moved;
            if (barStarts.count (off.start) == 0 && off.bars == 4)
            {
                expect (dig::halveChop (grid, off));
                expect (off.bars == 2 && off.start == moved.start && std::llabs (off.length - moved.length / 2) <= 1);
                expect (dig::doubleChop (grid, off));
                expect (off.bars == 4 && off.start == moved.start);
                expect (dig::doubleChop (grid, off) && off.bars == 8 && off.end() <= grid.numFrames);
                expect (! dig::doubleChop (grid, off), u8 ("über 8 Takte geht nicht"));
            }
            else
                expect (false, u8 ("Testannahme: zwischen den Takten"));
        }

        beginTest (u8 ("Ohne Tempo: PICK, Würfel und ½ / 2x arbeiten mit Sekunden"));
        {
            dig::BarGrid noBars;
            noBars.numFrames = (int64_t) (60 * kSr);
            noBars.sampleRate = kSr;
            const auto equal = dig::pickBarChops (noBars, seed, true);
            expect (equal[0].start == 0 && equal[6].end() == noBars.numFrames, u8 ("beim Laden: lückenlos wie bisher"));
            const auto picked = dig::pickBarChops (noBars, seed + 1, false);
            bool moved = false;
            for (int i = 0; i < dig::kNumPads; ++i)
            {
                const auto& c = picked[(size_t) i];
                expect (c.start >= 0 && c.end() <= noBars.numFrames && c.length > 0 && c.bars == 0);
                moved = moved || c.start != equal[(size_t) i].start;
            }
            expect (moved);

            const auto another = dig::pickAnotherChop (noBars, equal, 3, equal[3], seed);
            expect (another.start != equal[3].start && another.length == equal[3].length && another.end() <= noBars.numFrames);

            auto c = equal[1];
            const auto len = c.length;
            expect (dig::halveChop (noBars, c));  expectEquals (c.length, len / 2);
            expect (dig::doubleChop (noBars, c)); expectEquals (c.length, (len / 2) * 2);
            dig::ChopRegion tiny { 0, (int64_t) (0.3 * kSr), 0 };
            expect (! dig::halveChop (noBars, tiny), u8 ("unter 0,25 s geht nicht"));
            dig::ChopRegion big { 1000, noBars.numFrames - 1000, 0 };
            expect (! dig::doubleChop (noBars, big), u8 ("länger als die Datei geht nicht"));
        }

        beginTest (u8 ("Sehr kurze Platte (10 s): trotzdem gültige Chops"));
        {
            const auto shortTrack = testing::makeDrumTrack (kSr, 10.0, [] (double) { return 97.0; });
            const auto& a = shortTrack.record->audio;
            const auto c = dig::pickBarChops (a, dig::analyzeTempo (a), dig::contentSeed (a));
            for (auto& chop : c)
                expect (chop.length > 0 && chop.start >= 0 && chop.end() <= a.numFrames);
        }
    }
};

//==============================================================================
class KeyAnalyzerTests final : public juce::UnitTest
{
public:
    KeyAnalyzerTests() : juce::UnitTest ("KeyAnalyzer", "DIG") {}

    void expectKey (const dig::KeyResult& r, const std::string& want, const juce::String& what)
    {
        logMessage (u8 ("    ") + what + u8 (": erkannt ") + juce::String (r.isValid() ? r.name() : std::string ("-"))
                    + u8 (", Sicherheit ") + juce::String (r.confidence, 2) + u8 (", Stimmung ")
                    + juce::String (r.tuningCents, 1) + " ct");
        expect (r.name() == want, what + u8 (": erwartet ") + juce::String (want) + u8 (", erkannt ") + juce::String (r.name()));
    }

    void runTest() override
    {
        beginTest (u8 ("Namen: Kreuz-Schreibweise  (≈A#), Moll mit „m“"));
        {
            expectEquals (juce::String (dig::pitchClassName (0)), juce::String ("C"));
            expectEquals (juce::String (dig::pitchClassName (10)), juce::String ("A#"));
            expectEquals (juce::String (dig::pitchClassName (-1)), juce::String ("B"));
            dig::KeyResult r;
            expect (r.name().empty() && ! r.isValid());
            r.tonic = 10;
            expect (r.name() == "A#");
            r.minor = true;
            expect (r.name() == "A#m");
        }

        beginTest (u8 ("Akkordfolgen in 8 Dur- und Molltonarten werden erkannt"));
        {
            const std::vector<std::pair<int, bool>> keys { { 0, false }, { 10, false }, { 7, false }, { 4, false },
                                                           { 9, true }, { 6, true }, { 3, true }, { 1, true } };
            for (const auto& [tonic, minor] : keys)
            {
                const auto rec = testing::makeChordTrack (kSr, 32.0, tonic, minor);
                const std::string want = std::string (dig::pitchClassName (tonic)) + (minor ? "m" : "");
                expectKey (dig::analyzeKey (rec->audio), want, juce::String (want));
            }
        }

        beginTest (u8 ("Verstimmte Platte (+35 ct / −40 ct): Tonart stimmt, Stimmung wird gemessen"));
        {
            for (double cents : { 35.0, -40.0 })
            {
                const auto rec = testing::makeChordTrack (kSr, 32.0, 2, false, cents);
                const auto r = dig::analyzeKey (rec->audio);
                expectKey (r, "D", juce::String (cents, 0) + " ct");
                expectWithinAbsoluteError (r.tuningCents, cents, 6.0);
            }
        }

        beginTest (u8 ("Mit Drums darüber (Kick, Snare, Hi-Hat): Tonart bleibt"));
        {
            auto rec = testing::makeChordTrack (kSr, 40.0, 5, true);
            const auto drums = testing::makeDrumTrack (kSr, 40.0, [] (double) { return 96.0; });
            for (size_t i = 0; i < rec->audio.left.size(); ++i)
            {
                rec->audio.left[i] += drums.record->audio.left[i];
                rec->audio.right[i] += drums.record->audio.right[i];
            }
            expectKey (dig::analyzeKey (rec->audio), "Fm", "F-Moll + Drums");
        }

        beginTest (u8 ("96 kHz und Mono funktionieren genauso"));
        {
            auto rec = testing::makeChordTrack (96000.0, 24.0, 11, false);
            expectKey (dig::analyzeKey (rec->audio), "B", "96 kHz");
            auto mono = testing::makeChordTrack (kSr, 24.0, 8, true);
            mono->audio.right.clear();
            expectKey (dig::analyzeKey (mono->audio), "G#m", "Mono");
        }

        beginTest (u8 ("Stille, zu kurz, leer: keine Tonart, kein Absturz"));
        {
            dig::AudioData silence;
            silence.numFrames = (int64_t) (kSr * 20.0);
            silence.left.assign ((size_t) silence.numFrames, 0.0f);
            expect (! dig::analyzeKey (silence).isValid(), "Stille");

            const auto shortRec = testing::makeChordTrack (kSr, 0.3, 0, false);
            expect (! dig::analyzeKey (shortRec->audio).isValid(), "0,3 s");

            expect (! dig::analyzeKey (dig::AudioData {}).isValid(), "leer");
        }

        beginTest (u8 ("Gleiche Datei -> gleiches Ergebnis; Abbruch liefert leeres Ergebnis; 10 min unter 2 s"));
        {
            const auto rec = testing::makeChordTrack (kSr, 30.0, 9, false);
            const auto a = dig::analyzeKey (rec->audio);
            const auto b = dig::analyzeKey (rec->audio);
            expect (a.name() == b.name() && std::abs (a.confidence - b.confidence) < 1.0e-12 && a.chroma == b.chroma);
            expect (! dig::analyzeKey (rec->audio, [] { return true; }).isValid());

            // 10 min = 37,5 Durchläufe der 16-s-Akkordfolge: einmal erzeugen und kacheln (gleiche Samples, viel schneller)
            const auto cycle = testing::makeChordTrack (kSr, 16.0, 9, false);
            auto longRec = std::make_unique<dig::Record>();
            longRec->audio.sampleRate = kSr;
            longRec->audio.numFrames = (int64_t) (600.0 * kSr);
            for (auto* ch : { &longRec->audio.left, &longRec->audio.right })
            {
                const auto& src = ch == &longRec->audio.left ? cycle->audio.left : cycle->audio.right;
                ch->resize ((size_t) longRec->audio.numFrames);
                for (size_t i = 0; i < ch->size(); ++i)
                    (*ch)[i] = src[i % src.size()];
            }
            const auto start = juce::Time::getMillisecondCounterHiRes();
            const auto r = dig::analyzeKey (longRec->audio);
            const auto took = juce::Time::getMillisecondCounterHiRes() - start;
            logMessage (u8 ("    10 min Audio: ") + juce::String (took, 0) + " ms");
            expectKey (r, "A", "10 min");
            expect (took < scaledTimeoutMs (2000), juce::String (took, 0) + " ms");
        }
    }
};

//==============================================================================
// Schritt 2.5: Drum-Break (Pad 6) und Wild Card (Pad 7)
class DrumBreakTests final : public juce::UnitTest
{
public:
    DrumBreakTests() : juce::UnitTest ("DrumBreak", "DIG") {}

    // 100 BPM, 72 s: Drums + Akkorde (ähnlich laut, wie in echter Musik), nur in den Takten 14–15 spielen
    // die Drums allein (der Break).
    struct BreakTrack
    {
        std::unique_ptr<dig::Record> record;
        int64_t breakStart = 0, breakEnd = 0;
    };

    static BreakTrack makeBreakTrack()
    {
        BreakTrack t;
        auto drums = testing::makeDrumTrack (kSr, 72.0, [] (double) { return 100.0; });
        auto chords = testing::makeChordTrack (kSr, 72.0, 9, true, 0.0, 0.05f);
        t.breakStart = drums.bars[14];
        t.breakEnd = drums.bars[16];
        auto& a = drums.record->audio;
        for (size_t i = 0; i < a.left.size(); ++i)
        {
            const bool inBreak = (int64_t) i >= t.breakStart && (int64_t) i < t.breakEnd;
            const float c = inBreak ? 0.0f : chords->audio.left[i];
            a.left[i] += c;
            a.right[i] += c;
        }
        t.record = std::move (drums.record);
        return t;
    }

    static float shareOf (const dig::AudioData& audio)
    {
        const auto r = dig::measureDrumShare (audio, { 0, audio.numFrames });
        return r.share.empty() ? -1.0f : r.share[0];
    }

    static bool inside (const dig::ChopRegion& c, int64_t from, int64_t to) { return c.start >= from && c.end() <= to; }

    void runTest() override
    {
        beginTest (u8 ("Schlagzeug-Anteil: nur Drums hoch, nur Akkorde niedrig, gemischt dazwischen"));
        {
            const auto drums = testing::makeDrumTrack (kSr, 20.0, [] (double) { return 100.0; });
            const auto chords = testing::makeChordTrack (kSr, 20.0, 0, false, 0.0, 0.05f);
            auto mix = testing::makeDrumTrack (kSr, 20.0, [] (double) { return 100.0; });
            for (size_t i = 0; i < mix.record->audio.left.size(); ++i)
            {
                mix.record->audio.left[i] += chords->audio.left[i];
                mix.record->audio.right[i] += chords->audio.right[i];
            }
            const float d = shareOf (drums.record->audio), c = shareOf (chords->audio), m = shareOf (mix.record->audio);
            logMessage (u8 ("    Drums ") + juce::String (d, 2) + u8 (", Akkorde ") + juce::String (c, 2) + u8 (", gemischt ") + juce::String (m, 2));
            // Absolute Werte sind nicht geeicht (es zählt nur der Vergleich der Takte untereinander)
            expect (d > c + 0.3f, juce::String (d) + " / " + juce::String (c));
            expect (m > c + 0.05f && m < d - 0.05f, juce::String (m));
        }

        beginTest (u8 ("Je Takt gemessen: die zwei Break-Takte haben den höchsten Anteil"));
        const auto track = makeBreakTrack();
        const auto& audio = track.record->audio;
        const auto tempo = dig::analyzeTempo (audio);
        const auto grid = dig::makeBarGrid (audio, tempo);
        {
            expect (grid.hasBars());
            expectEquals ((int) grid.drumShare.size(), grid.numBars());
            expectEquals ((int) grid.drumEnergy.size(), grid.numBars());
            juce::String line = u8 ("    Drums je Takt (Break = Takt bei ") + juce::String ((double) track.breakStart / kSr, 1) + " s):";
            for (int b = 0; b < grid.numBars(); ++b)
                line << " " << juce::String ((double) grid.starts[(size_t) b] / kSr, 1) << "s=" << juce::roundToInt (grid.drumShare[(size_t) b] * 100.0f);
            logMessage (line);
            const auto best = dig::drumBreakCandidates (grid, 1);
            expect (best.size() >= 2);
            if (best.size() >= 2)
                for (int i = 0; i < 2; ++i)
                {
                    const auto& c = grid.starts[(size_t) best[(size_t) i]];
                    expect (c >= track.breakStart - (int64_t) (0.05 * kSr) && c < track.breakEnd,
                            u8 ("Platz ") + juce::String (i + 1) + u8 (" liegt im Break: ") + juce::String ((double) c / kSr, 2) + " s");
                }
        }

        beginTest (u8 ("Laden: Pad 6 = 1 Takt im Break; Pad 7 woanders; keine Überlappungen"));
        {
            const auto chops = dig::pickBarChops (grid, dig::contentSeed (audio), true);
            const auto slack = (int64_t) (0.05 * kSr);
            expectEquals (chops[(size_t) dig::kDrumPad].bars, 1);
            expect (inside (chops[(size_t) dig::kDrumPad], track.breakStart - slack, track.breakEnd + slack),
                    u8 ("Pad 6 bei ") + juce::String ((double) chops[(size_t) dig::kDrumPad].start / kSr, 2) + " s");
            for (int a = 0; a < dig::kNumPads; ++a)
                for (int b = a + 1; b < dig::kNumPads; ++b)
                {
                    const auto& x = chops[(size_t) a];
                    const auto& y = chops[(size_t) b];
                    expect (! (x.start < y.end() && y.start < x.end()), "Pad " + juce::String (a + 1) + " / " + juce::String (b + 1));
                }
            // Loop-Pads 2–5 bleiben von vorn nach hinten sortiert
            for (int pad = 1; pad + 1 < dig::kDrumPad; ++pad)
                expect (chops[(size_t) pad].start < chops[(size_t) pad + 1].start, "Pad " + juce::String (pad + 1));
        }

        beginTest (u8 ("PICK: Pad 6 immer unter den besten Drum-Takten; Wild Card überall, 1/2/4 Takte"));
        {
            const auto best = dig::drumBreakCandidates (grid, 1);
            const std::set<int> top (best.begin(), best.begin() + (ptrdiff_t) std::min<size_t> (8, best.size()));
            int inBreak = 0, early = 0, late = 0;
            std::set<int64_t> wildStarts;
            for (uint32_t roll = 1; roll <= 30; ++roll)
            {
                const auto chops = dig::pickBarChops (grid, roll * 0x9E3779B9u, false);
                const auto& drum = chops[(size_t) dig::kDrumPad];
                const auto& wild = chops[(size_t) dig::kWildPad];
                const auto bar = (int) (std::lower_bound (grid.starts.begin(), grid.starts.end(), drum.start) - grid.starts.begin());
                expect (top.count (bar) == 1, u8 ("Pad 6 in Takt ") + juce::String (bar));
                inBreak += inside (drum, track.breakStart - (int64_t) (0.05 * kSr), track.breakEnd + (int64_t) (0.05 * kSr)) ? 1 : 0;
                expect (wild.bars == 1 || wild.bars == 2 || wild.bars == 4);
                (wild.start < audio.numFrames / 2 ? early : late)++;
                wildStarts.insert (wild.start);
            }
            logMessage (u8 ("    Pad 6 im Break: ") + juce::String (inBreak) + u8 ("/30, Wild Card vorn/hinten: ")
                        + juce::String (early) + "/" + juce::String (late) + u8 (", verschiedene Stellen: ") + juce::String ((int) wildStarts.size()));
            expect (inBreak >= 10, juce::String (inBreak));
            expect (early >= 5 && late >= 5);
            expect (wildStarts.size() >= 10);
        }

        beginTest (u8 ("Würfel an Pad 6: neue Stelle bleibt unter den besten Drum-Takten"));
        {
            auto chops = dig::pickBarChops (grid, dig::contentSeed (audio), true);
            const auto best = dig::drumBreakCandidates (grid, 1);
            const std::set<int> top (best.begin(), best.begin() + (ptrdiff_t) std::min<size_t> (8, best.size()));
            const auto first = chops[(size_t) dig::kDrumPad];
            for (uint32_t roll = 1; roll <= 10; ++roll)
            {
                const auto other = dig::pickAnotherChop (grid, chops, dig::kDrumPad, first, roll * 0x85EBCA6Bu);
                expect (other.start != first.start);
                expectEquals (other.bars, 1);
                const auto bar = (int) (std::lower_bound (grid.starts.begin(), grid.starts.end(), other.start) - grid.starts.begin());
                expect (top.count (bar) == 1, u8 ("Takt ") + juce::String (bar));
            }
        }

        beginTest (u8 ("Ohne Schlagzeug-Messung (Abbruch): Pad 6 trotzdem 1 gültiger Takt"));
        {
            const auto noDrums = dig::makeBarGrid (audio, tempo, [] { return true; });
            expect (noDrums.hasBars() && noDrums.drumShare.empty());
            expect (dig::drumBreakCandidates (noDrums, 1).empty());
            const auto chops = dig::pickBarChops (noDrums, 7u, true);
            expectEquals (chops[(size_t) dig::kDrumPad].bars, 1);
            expect (chops[(size_t) dig::kDrumPad].end() <= audio.numFrames);
        }

        beginTest (u8 ("Stille, zu kurz, falsche Grenzen, Abbruch: leeres Ergebnis, kein Absturz"));
        {
            dig::AudioData silence;
            silence.numFrames = (int64_t) (kSr * 10.0);
            silence.left.assign ((size_t) silence.numFrames, 0.0f);
            const auto quiet = dig::measureDrumShare (silence, { 0, silence.numFrames / 2, silence.numFrames });
            expectEquals ((int) quiet.share.size(), 2);
            expect (juce::exactlyEqual (quiet.share[0], 0.0f) && juce::exactlyEqual (quiet.energy[0], 0.0f));

            dig::AudioData tiny;
            tiny.numFrames = 1000;
            tiny.left.assign (1000, 0.1f);
            expect (dig::measureDrumShare (tiny, { 0, 1000 }).share.empty());
            expect (dig::measureDrumShare (audio, { 0 }).share.empty());
            expect (dig::measureDrumShare (audio, { 0, audio.numFrames }, [] { return true; }).share.empty());
        }

        beginTest (u8 ("5 min Audio: Schlagzeug-Messung unter 1,5 s"));
        {
            const auto longTrack = testing::makeDrumTrack (kSr, 300.0, [] (double) { return 100.0; });
            std::vector<int64_t> bounds;
            for (int64_t f = 0; f <= longTrack.record->audio.numFrames; f += (int64_t) (2.4 * kSr))
                bounds.push_back (f);
            const auto start = juce::Time::getMillisecondCounterHiRes();
            const auto r = dig::measureDrumShare (longTrack.record->audio, bounds);
            const auto took = juce::Time::getMillisecondCounterHiRes() - start;
            logMessage (u8 ("    5 min: ") + juce::String (took, 0) + " ms");
            expectEquals (r.share.size(), bounds.size() - 1);
            expect (took < scaledTimeoutMs (1500), juce::String (took, 0) + " ms");
        }
    }
};

static TempoAnalyzerTests tempoAnalyzerTests;
static ChopPickerTests chopPickerTests;
static KeyAnalyzerTests keyAnalyzerTests;
static DrumBreakTests drumBreakTests;
