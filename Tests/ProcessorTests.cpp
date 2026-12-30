#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Core/PadMap.h"
#include "Core/SharedRecords.h"
#include "TestHelpers.h"

#include <map>
#include <set>
#include <limits>

using testing::u8;
using testing::scaledTimeoutMs;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 512;
    constexpr int kChopFrames = 4800;   // 0,1 s pro Chop

    // Ein Host-Ersatz, der ein festes Tempo + Transport meldet.
    struct FakePlayHead final : public juce::AudioPlayHead
    {
        double bpm = 97.0;
        bool playing = true;
        std::optional<double> ppq;   // Position in Vierteln (für Start auf dem Beat)

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm (bpm);
            info.setIsPlaying (playing);
            if (ppq.has_value())
                info.setPpqPosition (*ppq);
            return info;
        }
    };

    float peakOf (const juce::AudioBuffer<float>& b)
    {
        return b.getMagnitude (0, b.getNumSamples());
    }

    // Ein Block ohne MIDI; liefert den Puffer.
    juce::AudioBuffer<float> runBlock (DigAudioProcessor& p, juce::MidiBuffer midi = {})
    {
        juce::AudioBuffer<float> buffer (2, kBlock);
        p.processBlock (buffer, midi);
        return buffer;
    }

    juce::MidiBuffer note (int noteNumber, bool on, int samplePos = 0)
    {
        juce::MidiBuffer m;
        m.addEvent (on ? juce::MidiMessage::noteOn (1, noteNumber, (juce::uint8) 100)
                       : juce::MidiMessage::noteOff (1, noteNumber), samplePos);
        return m;
    }

    // Drum-Pattern mit bekanntem Tempo als WAV-Datei (für Tests über den echten Ladeweg).
    bool writeDrumWav (const juce::File& file, double bpm, double seconds)
    {
        const auto track = testing::makeDrumTrack (kSr, seconds, [bpm] (double) { return bpm; });
        const auto& audio = track.record->audio;
        return testing::writeWav (file, kSr, (int) audio.numFrames, 2,
                                  [&audio] (int i, int ch) { return (ch == 0 ? audio.left : audio.right)[(size_t) i]; });
    }

    bool sameChops (const dig::ChopSet& engine, const RecordStatus& s)
    {
        for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
            if (engine[i].start != s.chopStartFrame[i] || engine[i].end() != s.chopEndFrame[i])
                return false;
        return true;
    }

    // Lädt eine Datei und wartet, bis der Audio-Thread sie übernommen hat.
    bool loadAndActivate (DigAudioProcessor& p, const juce::File& file)
    {
        p.loadFile (file);
        if (! p.waitForLoadToFinish (scaledTimeoutMs (10000)))
            return false;
        for (int i = 0; i < 50 && p.getRecordStatus().state == RecordStatus::State::ready; ++i)
        {
            runBlock (p);
            p.collectGarbage();
            if (p.isRecordInEngine() && ! p.getRecordStatus().path.isEmpty())
                return true;
        }
        return false;
    }

    // Steht alles aus „want“ (Attribute, Kinder, Text) gleich in „have“? Weiteres in „have“ ist erlaubt.
    // Kinder mit „id“ (PARAM) werden über die id gefunden, sonst über Tag + Reihenfolge unter gleichnamigen Geschwistern.
    [[maybe_unused]] bool containsXmlSubset (const juce::XmlElement& have, const juce::XmlElement& want, juce::String& missing)
    {
        if (! have.hasTagName (want.getTagName()))
        {
            missing = "Tag " + want.getTagName();
            return false;
        }
        if (want.isTextElement())
        {
            if (have.getText() == want.getText())
                return true;
            missing = "Text in " + want.getTagName();
            return false;
        }
        for (int a = 0; a < want.getNumAttributes(); ++a)
        {
            const auto name = want.getAttributeName (a);
            if (! have.hasAttribute (name) || have.getStringAttribute (name) != want.getAttributeValue (a))
            {
                missing = want.getTagName() + "@" + name;
                return false;
            }
        }
        std::map<juce::String, int> seen;
        for (const auto* child : want.getChildIterator())
        {
            const juce::XmlElement* match = nullptr;
            if (! child->isTextElement() && child->hasAttribute ("id"))
            {
                match = have.getChildByAttribute ("id", child->getStringAttribute ("id"));
            }
            else
            {
                const int index = seen[child->getTagName()]++;
                int n = 0;
                for (const auto* c : have.getChildIterator())
                    if (c->getTagName() == child->getTagName() && c->isTextElement() == child->isTextElement() && n++ == index)
                    {
                        match = c;
                        break;
                    }
            }
            if (match == nullptr)
            {
                missing = want.getTagName() + "/" + (child->isTextElement() ? juce::String ("#text") : child->getTagName());
                return false;
            }
            if (! containsXmlSubset (*match, *child, missing))
                return false;
        }
        return true;
    }
}

class ProcessorTests final : public juce::UnitTest
{
public:
    ProcessorTests() : juce::UnitTest ("Processor", "DIG") {}

    void runTest() override
    {
        testing::TempDir tmp;
        const auto levelsFile = tmp.file ("Testplatte.wav");
        const auto otherFile = tmp.file ("Zweite Platte.wav");
        testing::writeLevelWav (levelsFile, kSr, kChopFrames);
        testing::writeLevelWav (otherFile, kSr, kChopFrames, 2.0f);   // doppelte Pegel
        // P2: dieselbe Datei erneut laden teilt die Platte (gleiche ID) – Tests, die eine neue Platte brauchen, nehmen diese
        const auto thirdFile = tmp.file ("Dritte Platte.wav");
        testing::writeLevelWav (thirdFile, kSr, kChopFrames, 1.5f);

        beginTest (u8 ("Busse: Stereo-Ausgang, kein Eingang, Instrument mit MIDI"));
        {
            DigAudioProcessor p;
            expectEquals (p.getTotalNumInputChannels(), 0);
            expectEquals (p.getTotalNumOutputChannels(), 2);
            expect (p.acceptsMidi());
            expect (! p.producesMidi());
            expectEquals (p.getName(), juce::String ("Crate Cat"));
        }

        beginTest (u8 ("Standard-Modus: LOOP mit GATE an"));
        {
            DigAudioProcessor p;
            expect (p.getPlayMode() == dig::PlayMode::loop);
            expect (p.isGateOn());
        }

        beginTest (u8 ("Ohne Datei: Pads bleiben still, nichts stürzt ab"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            const auto out = runBlock (p, note (60, true));
            expectEquals (peakOf (out), 0.0f);
            expectEquals (p.getActivePad(), -1);
            expect (p.getRecordStatus().state == RecordStatus::State::empty);
        }

        beginTest (u8 ("Datei laden (im Hintergrund) -> Status mit Länge, Samplerate, Chops"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            const auto s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::ready);
            expectEquals (s.fileName, juce::String ("Testplatte.wav"));
            expectWithinAbsoluteError (s.lengthSeconds, 0.7, 1.0e-9);
            expectEquals (s.sampleRate, kSr);
            expect (s.stereo);
            expectWithinAbsoluteError (s.chopStartSeconds[2], 0.2, 1.0e-9);
            expectWithinAbsoluteError (s.chopEndSeconds[6], 0.7, 1.0e-9);
            expect (s.peaks != nullptr && ! s.peaks->isEmpty(), u8 ("Wellenform wurde beim Laden berechnet"));
            expectEquals ((int) s.chopEndFrame[6], 7 * kChopFrames);
        }

        beginTest (u8 ("MIDI-Note 62 spielt Chop 3 – sample-genau ab dem Ereignis"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));

            const auto out = runBlock (p, note (62, true, 100));
            expectEquals (p.getActivePad(), 2);
            expectEquals (out.getMagnitude (0, 0, 100), 0.0f, u8 ("vor dem Ereignis still"));
            expectWithinAbsoluteError (out.getSample (0, 400), p.getRecordStatus().loudnessGain * (testing::chopLevel (2)), 1.0e-3f);
            expectWithinAbsoluteError (out.getSample (1, 400), p.getRecordStatus().loudnessGain * (-testing::chopLevel (2)), 1.0e-3f);

            runBlock (p, note (62, false));
            for (int i = 0; i < 4; ++i) runBlock (p);
            expectEquals (p.getActivePad(), -1, u8 ("GATE: Note-Off beendet"));
            expectEquals (peakOf (runBlock (p)), 0.0f);
        }

        beginTest (u8 ("Noten außerhalb 60–66 machen nichts"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100), 10);
            expectEquals (peakOf (runBlock (p, midi)), 0.0f);
            expectEquals (p.getActivePad(), -1);
        }

        beginTest (u8 ("Klick im Fenster (keyboardState) erreicht den Audio-Thread"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            p.keyboardState.noteOn (1, dig::noteForPad (6), 1.0f);
            const auto out = runBlock (p);
            expectEquals (p.getActivePad(), 6);
            expectWithinAbsoluteError (out.getSample (0, 300), p.getRecordStatus().loudnessGain * (testing::chopLevel (6)), 1.0e-3f);
        }

        beginTest (u8 ("Modus aus der Oberfläche gilt im Audio-Thread (LOOP ohne GATE läuft weiter)"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            p.setPlayMode (dig::PlayMode::loop);
            p.setGateOn (false);
            expect (! p.isGateOn());

            runBlock (p, note (61, true));
            runBlock (p, note (61, false));
            for (int i = 0; i < 40; ++i) runBlock (p);   // > 2 Durchläufe
            expectEquals (p.getActivePad(), 1, u8 ("läuft nach Note-Off weiter"));

            p.setPlayMode (dig::PlayMode::trig);
            expect (p.getPlayMode() == dig::PlayMode::trig);
            for (int i = 0; i < 20; ++i) runBlock (p);
            expectEquals (p.getActivePad(), -1, u8 ("nach Wechsel auf TRIG endet der Durchlauf"));
        }

        beginTest (u8 ("Neue Datei während ein Pad spielt: weicher Wechsel ohne Klick"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            p.setGateOn (false);
            runBlock (p, note (60, true));

            std::vector<float> left;
            auto collect = [&] (const juce::AudioBuffer<float>& b)
            {
                for (int i = 0; i < b.getNumSamples(); ++i)
                    left.push_back (b.getSample (0, i));
            };

            collect (runBlock (p));
            p.loadFile (otherFile);
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            for (int i = 0; i < 10; ++i)
            {
                collect (runBlock (p));
                p.collectGarbage();
            }
            expect (p.isRecordInEngine());
            expectEquals (p.getRecordStatus().fileName, juce::String ("Zweite Platte.wav"));

            // Pad neu anschlagen -> spielt die neue Datei (doppelter Pegel)
            const auto out = runBlock (p, note (60, true));
            expectWithinAbsoluteError (out.getSample (0, 400), p.getRecordStatus().loudnessGain * (2.0f * testing::chopLevel (0)), 1.0e-3f);

            float maxStep = 0.0f;
            for (size_t i = 1; i < left.size(); ++i)
                maxStep = std::max (maxStep, std::abs (left[i] - left[i - 1]));
            expect (maxStep < 0.01f, u8 ("größte Stufe beim Wechsel: ") + juce::String (maxStep, 4));
        }

        beginTest (u8 ("Fehlende Datei: Fehlermeldung, Pfad bleibt fürs Projekt erhalten"));
        {
            DigAudioProcessor p;
            const auto missing = tmp.file ("weg.wav");
            p.loadFile (missing);
            expect (p.waitForLoadToFinish (5000));
            const auto s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::error);
            expect (s.error.contains ("not found"), s.error);
            expectEquals (s.path, missing.getFullPathName());
        }

        beginTest (u8 ("Neue Datei scheitert: alte bleibt geladen, spielbar und im Projekt"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            const auto broken = tmp.file ("kaputt.wav");
            broken.replaceWithText ("kein Audio");
            p.loadFile (broken);
            expect (p.waitForLoadToFinish (5000));

            const auto s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::ready);
            expectEquals (s.path, levelsFile.getFullPathName());
            expect (s.error.contains ("kaputt.wav") && s.error.contains ("not loaded"), s.error);

            const auto out = runBlock (p, note (64, true));
            expectWithinAbsoluteError (out.getSample (0, 400), p.getRecordStatus().loudnessGain * (testing::chopLevel (4)), 1.0e-3f);

            // Danach klappt eine gültige Datei wieder und die Meldung verschwindet
            p.loadFile (otherFile);
            expect (p.waitForLoadToFinish (5000));
            expect (p.getRecordStatus().error.isEmpty());
            expectEquals (p.getRecordStatus().fileName, juce::String ("Zweite Platte.wav"));
        }

        beginTest (u8 ("Neue Datei kommt während des Ladens und scheitert -> Engine und Anzeige zeigen dieselbe Platte"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));                 // A
            const auto idA = p.getRecordStatus().recordId;
            const auto broken = tmp.file ("kaputt-b4.wav");
            broken.replaceWithText ("kein Audio");

            bool fired = false;
            testing::setHook (DigAudioProcessor::testBeforePublishRecord, [&]
            {
                if (! std::exchange (fired, true))
                    p.loadFile (broken);                              // C kommt, während B (fertig analysiert) noch nicht übergeben ist
            });
            p.loadFile (otherFile);                                   // B
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            testing::clearHook (DigAudioProcessor::testBeforePublishRecord);
            expect (fired);

            for (int i = 0; i < 5; ++i)
            {
                runBlock (p);
                p.collectGarbage();
            }
            const auto s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::ready);
            expectEquals ((int) s.recordId, (int) idA);
            expectEquals (s.fileName, juce::String ("Testplatte.wav"));
            expect (sameChops (p.getEngineChops(), s));
            // Die Engine spielt A (einfacher Pegel), nicht B (doppelter Pegel)
            const auto out = runBlock (p, note (60, true));
            expectWithinAbsoluteError (out.getSample (0, 400), s.loudnessGain * testing::chopLevel (0), 1.0e-3f);
        }

        beginTest (u8 ("Ausnahme (zu wenig Speicher) im Lade- und Stem-Job -> Fehlermeldung statt ewig „loading“"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (kSr, kBlock);
            testing::setHook (DigAudioProcessor::testBeforePublishRecord, [] { throw std::bad_alloc(); });
            p.loadFile (levelsFile);
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)), u8 ("Ladevorgang zählt trotz Ausnahme zurück"));
            auto s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::error);
            expect (s.error.contains ("Not enough memory"), s.error);

            // Mit geladener Platte: die alte bleibt, die Meldung kommt dazu
            testing::clearHook (DigAudioProcessor::testBeforePublishRecord);
            expect (loadAndActivate (p, levelsFile));
            const auto idA = p.getRecordStatus().recordId;
            testing::setHook (DigAudioProcessor::testBeforePublishRecord, [] { throw std::runtime_error ("kaputt"); });
            p.loadFile (otherFile);
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            testing::clearHook (DigAudioProcessor::testBeforePublishRecord);
            s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::ready && s.recordId == idA);
            expect (s.error.contains ("not loaded") && s.error.contains ("kaputt"), s.error);

            // Stem-Job wirft: Fehler statt „Separating …“ für immer
            const testing::ScopedHook stemHook (DigAudioProcessor::testInStemJob, [] { throw std::bad_alloc(); });
            DigAudioProcessor q;   // nach dem Hook: endet (samt Stem-Job) vor ihm
            q.setStemsEnabled (true);
            q.prepareToPlay (kSr, kBlock);
            q.loadFile (levelsFile);
            expect (q.waitForLoadToFinish (scaledTimeoutMs (10000)));
            auto st = q.getStemStatus();
            for (int i = 0; i < 1000 && st.state == StemStatus::State::running; ++i)
            {
                juce::Thread::sleep (5);
                st = q.getStemStatus();
            }
            expect (st.state == StemStatus::State::error);
            expect (st.message == "Not enough memory for stems", st.message);
            expect (q.getRecordStatus().state == RecordStatus::State::ready);
        }

        beginTest (u8 ("Ausnahme nach der Analyse – alte Platte bleibt (Anzeige, Projekt, Chops)"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));                 // A
            const auto before = p.getRecordStatus();
            testing::setHook (DigAudioProcessor::testBeforeHandover, [] { throw std::bad_alloc(); });
            p.loadFile (otherFile);
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            testing::clearHook (DigAudioProcessor::testBeforeHandover);
            const auto s = p.getRecordStatus();
            expect (s.state == RecordStatus::State::ready, u8 ("nicht „error“ mit recordId 0"));
            expectEquals ((int) s.recordId, (int) before.recordId);
            expectEquals (s.path, before.path);
            expect (s.error.contains ("not loaded") && s.error.contains ("Not enough memory"), s.error);
            juce::MemoryBlock block;
            p.getStateInformation (block);
            const auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
            expect (xml != nullptr && xml->getStringAttribute ("filePath") == before.path, u8 ("Projekt behält die alte Platte"));
            expect (xml != nullptr && xml->getChildByName ("CHOPS") != nullptr, u8 ("… samt Chops"));

            // ohne alte Platte: Fehler statt „loading“
            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.prepareToPlay (kSr, kBlock);
            testing::setHook (DigAudioProcessor::testBeforeHandover, [] { throw std::bad_alloc(); });
            q.loadFile (otherFile);
            expect (q.waitForLoadToFinish (scaledTimeoutMs (10000)));
            testing::clearHook (DigAudioProcessor::testBeforeHandover);
            expect (q.getRecordStatus().state == RecordStatus::State::error);
        }

        beginTest (u8 ("Stem-Start einer überholten Platte bleibt aus (fasst sie nicht mehr an)"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));                 // A
            const auto idA = p.getRecordStatus().recordId;
            expectEquals ((int) p.getStemStatus().recordId, (int) idA);

            int calls = 0;
            uint64_t stemIdWhenCStarts = 0;
            testing::setHook (DigAudioProcessor::testBeforeStemStart, [&]
            {
                if (++calls == 1)
                    p.loadFile (thirdFile);                           // C kommt zwischen Lade-Ende von B und dessen Stem-Start
                else
                    stemIdWhenCStarts = p.getStemStatus().recordId;   // C startet seine Stems: B hat keine angefangen
            });
            p.loadFile (otherFile);                                   // B
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            testing::clearHook (DigAudioProcessor::testBeforeStemStart);

            expectEquals (calls, 2);
            expectEquals ((int) stemIdWhenCStarts, (int) idA);
            const auto s = p.getRecordStatus();
            expectEquals (s.fileName, juce::String ("Dritte Platte.wav"));
            expect (s.recordId != idA);
            expectEquals ((int) p.getStemStatus().recordId, (int) s.recordId);
        }

        beginTest (u8 ("Host ruft processBlock nie auf – 20 Ladevorgänge ohne „Loading cancelled“, "
                       "im Speicher höchstens aktuelle + neueste Platte"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));                 // spielt in der Engine
            std::vector<std::weak_ptr<const dig::Record>> loaded { p.getCurrentRecordForTests() };
            const auto aliveCount = [&loaded]   // verschiedene lebende Platten (P2: gleiche Datei = geteilte Platte)
            {
                std::vector<std::shared_ptr<const dig::Record>> alive;
                for (const auto& w : loaded)
                    if (auto r = w.lock(); r != nullptr && std::find (alive.begin(), alive.end(), r) == alive.end())
                        alive.push_back (r);
                return (int) alive.size();
            };

            // Ab jetzt kein processBlock mehr (Standalone ohne Audiogerät, deaktivierte Spur …) – der Timer läuft weiter
            int maxAlive = 0;
            bool allReady = true;
            for (int i = 0; i < 20; ++i)
            {
                p.loadFile (i % 2 == 0 ? otherFile : thirdFile);
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                p.runTimerTasks();
                const auto s = p.getRecordStatus();
                allReady = allReady && s.state == RecordStatus::State::ready && s.error.isEmpty();
                loaded.push_back (p.getCurrentRecordForTests());
                maxAlive = std::max (maxAlive, aliveCount());
            }
            expect (allReady, u8 ("jeder Ladevorgang ist fertig, keiner meldet „Loading cancelled“"));
            expectEquals (maxAlive, 2, u8 ("höchstens die spielende + die neueste Platte"));
            expect (! loaded.front().expired(), u8 ("die spielende Platte bleibt, bis der Audio-Thread wechselt"));
            expect (! loaded.back().expired());

            // Audio läuft wieder: die neueste Platte kommt an, die alte wird im Message-Thread freigegeben
            for (int i = 0; i < 5; ++i)
            {
                runBlock (p);
                p.collectGarbage();
            }
            expect (p.isRecordInEngine());
            expect (sameChops (p.getEngineChops(), p.getRecordStatus()));
            expect (loaded.front().expired(), u8 ("alte Platte freigegeben"));
            expectEquals (aliveCount(), 1);
        }

        beginTest (u8 ("zwei Instanzen, gleiche Platte -> einmal im Speicher; geänderte Datei lädt neu; "
                       "alle weg -> frei"));
        {
            const auto drumFile = tmp.file ("Geteilte Platte.wav");
            expect (writeDrumWav (drumFile, 100.0, 40.0));
            std::weak_ptr<const dig::Record> first;
            uint64_t firstId = 0;
            juce::MemoryBlock rolled;
            {
                DigAudioProcessor p, q;
                for (auto* x : { &p, &q })
                {
                    x->setStemsEnabled (false);
                    x->prepareToPlay (kSr, kBlock);
                }
                expect (loadAndActivate (p, drumFile));
                expect (loadAndActivate (q, drumFile));
                first = p.getCurrentRecordForTests();
                firstId = p.getRecordStatus().recordId;
                expect (! first.expired());
                expect (first.lock() == q.getCurrentRecordForTests().lock(), u8 ("derselbe Zeiger in beiden Instanzen"));
                expectEquals ((int) q.getRecordStatus().recordId, (int) firstId);

                // Eigene Chops je Instanz: q würfelt, ein Projekt mit diesen Chops öffnet in r (teilt die Platte mit p)
                q.pickAllChops();
                for (int i = 0; i < 3; ++i)
                    runBlock (q);
                expect (sameChops (q.getEngineChops(), q.getRecordStatus()));
                q.getStateInformation (rolled);
                DigAudioProcessor r;
                r.setStemsEnabled (false);
                r.prepareToPlay (kSr, kBlock);
                r.setStateInformation (rolled.getData(), (int) rolled.getSize());
                expect (r.waitForLoadToFinish (scaledTimeoutMs (10000)));
                for (int i = 0; i < 3; ++i)
                    runBlock (r);
                expect (r.getCurrentRecordForTests().lock() == first.lock());
                expect (sameChops (r.getEngineChops(), r.getRecordStatus()), u8 ("Engine spielt die eigenen Chops"));
                expect (sameChops (r.getEngineChops(), q.getRecordStatus()), u8 ("gespeicherte Chops statt der ersten Auswahl"));
                expect (sameChops (p.getEngineChops(), p.getRecordStatus()));

                // Datei geändert (Größe + Zeit): neu dekodiert, p behält die alte
                expect (writeDrumWav (drumFile, 100.0, 41.0));
                drumFile.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (5.0));
                expect (loadAndActivate (q, drumFile));
                expect (q.getCurrentRecordForTests().lock() != first.lock(), u8 ("geänderte Datei wird neu geladen"));
                expect (q.getRecordStatus().recordId != firstId);
                expect (p.getCurrentRecordForTests().lock() == first.lock());
                p.releaseResources();
                q.releaseResources();
                r.releaseResources();
            }
            expect (first.expired(), u8 ("alle Besitzer weg -> Speicher frei"));
            DigAudioProcessor n;
            n.setStemsEnabled (false);
            n.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (n, drumFile));
            expect (n.getRecordStatus().recordId != firstId, u8 ("nächstes Laden dekodiert neu"));
            expectEquals ((int) dig::sharedRecords().numAlive(), 1);
        }

        beginTest (u8 ("Projekt speichern und laden: Datei, Modus und GATE kommen zurück"));
        {
            juce::MemoryBlock block;
            {
                DigAudioProcessor a;
                a.prepareToPlay (kSr, kBlock);
                expect (loadAndActivate (a, levelsFile));
                a.setPlayMode (dig::PlayMode::trig);
                a.setGateOn (false);
                a.getStateInformation (block);
            }
            expect (block.getSize() > 0);

            DigAudioProcessor b;
            b.prepareToPlay (kSr, kBlock);
            b.setStateInformation (block.getData(), (int) block.getSize());
            expect (b.waitForLoadToFinish (scaledTimeoutMs (10000)));
            const auto s = b.getRecordStatus();
            expect (s.state == RecordStatus::State::ready);
            expectEquals (s.path, levelsFile.getFullPathName());
            expect (b.getPlayMode() == dig::PlayMode::trig);
            expect (! b.isGateOn());
        }

        beginTest (u8 ("Kaputte, leere und alte Zustände stürzen nicht ab"));
        {
            DigAudioProcessor p;
            p.setStateInformation (nullptr, 0);
            const char junk[] = "kein gültiger Zustand";
            p.setStateInformation (junk, (int) sizeof (junk));

            // Zustand der Version 1 (ohne Parameter) -> Standardwerte bleiben
            juce::ValueTree old ("DIG");
            old.setProperty ("stateVersion", 1, nullptr);
            juce::MemoryBlock block;
            juce::AudioProcessor::copyXmlToBinary (*old.createXml(), block);
            p.setStateInformation (block.getData(), (int) block.getSize());
            expect (p.getPlayMode() == dig::PlayMode::loop);
            expect (p.isGateOn());
            expect (p.getRecordStatus().state == RecordStatus::State::empty);

            // Relativer Pfad (z. B. manipuliert) wird ignoriert
            juce::ValueTree rel ("DIG");
            rel.setProperty ("stateVersion", 2, nullptr);
            rel.setProperty ("filePath", "relativ/datei.wav", nullptr);
            block.reset();
            juce::AudioProcessor::copyXmlToBinary (*rel.createXml(), block);
            p.setStateInformation (block.getData(), (int) block.getSize());
            expect (p.getRecordStatus().state == RecordStatus::State::empty);
        }

        beginTest (u8 ("eingefrorener Zustand v0.1.0 lädt unverändert; fehlende Parameter -> Standardwert"));
        {
            const juce::File fixtures (juce::String::fromUTF8 (DIG_TEST_FIXTURES_DIR));
            juce::MemoryBlock bin;
            expect (fixtures.getChildFile ("state-v0.1.0.bin").loadFileAsData (bin) && bin.getSize() > 8, fixtures.getFullPathName());
            const auto fromBin = juce::AudioProcessor::getXmlFromBinary (bin.getData(), (int) bin.getSize());
            const auto readable = juce::parseXML (fixtures.getChildFile ("state-v0.1.0.xml"));
            expect (fromBin != nullptr && readable != nullptr && fromBin->isEquivalentTo (readable.get(), false),
                    u8 (".xml ist die lesbare Kopie der .bin"));
            if (fromBin == nullptr)
                return;
            const auto fakePath = fromBin->getStringAttribute ("filePath");

            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (kSr, kBlock);
            p.setStateInformation (bin.getData(), (int) bin.getSize());
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));

            expect (p.getPlayMode() == dig::PlayMode::trig);
            expect (! p.isGateOn());
            expectWithinAbsoluteError (p.getOutputDb(), -6.5f, 1.0e-4f);
            expectWithinAbsoluteError (p.getTilt(), -0.4f, 1.0e-4f);
            expectWithinAbsoluteError (p.getPitch(), 3.5f, 1.0e-4f);
            expect (p.isTapeOn());
            expectEquals (p.getKeyLock(), 5);
            expect (! p.isStemOn (dig::kStemVox) && p.isStemOn (dig::kStemDrums) && p.isStemOn (dig::kStemBass)
                    && p.isStemOn (dig::kStemMusic));
            expect (p.isStemSolo (dig::kStemDrums) && ! p.isStemSolo (dig::kStemVox) && ! p.isStemSolo (dig::kStemBass)
                    && ! p.isStemSolo (dig::kStemMusic));
            expect (p.isStemLock());
            expectWithinAbsoluteError (p.getManualBpm(), 93.5, 1.0e-9);
            const auto sel = p.getDigSelection();
            expect (sel.countries == std::set<std::string> { "Brazil" } && sel.decades == std::set<int> { 1970 }
                    && sel.styles == std::set<std::string> { "jazz" } && sel.yearFrom == 0 && sel.yearTo == 0
                    && sel.popularity == dig::discogs::Popularity::any, u8 ("Filter"));
            const auto take = p.getTake();
            expectWithinAbsoluteError (take.lengthBeats, 8.0, 1.0e-12);
            expectEquals ((int) take.hits.size(), 3);
            if (take.hits.size() == 3)
            {
                expect (take.hits[0].pad == 0 && std::abs (take.hits[0].beat) < 1.0e-12 && std::abs (take.hits[0].length - 1.0) < 1.0e-12);
                expect (take.hits[1].pad == 3 && std::abs (take.hits[1].beat - 2.5) < 1.0e-12 && std::abs (take.hits[1].length - 0.5) < 1.0e-12);
                expect (take.hits[2].pad == 6 && std::abs (take.hits[2].beat - 7.75) < 1.0e-12 && std::abs (take.hits[2].length - 0.25) < 1.0e-12);
            }
            const auto crateEntries = p.getCrateEntries();
            expectEquals ((int) crateEntries.size(), 1);
            if (crateEntries.size() == 1)
            {
                expectEquals (juce::String::fromUTF8 (crateEntries[0].path.c_str()), fakePath);
                expectEquals (juce::String::fromUTF8 (crateEntries[0].title.c_str()), juce::String ("Drums 100"));
                expectEquals (juce::String::fromUTF8 (crateEntries[0].key.c_str()), juce::String ("A"));
                expectWithinAbsoluteError (crateEntries[0].bpm, 100.0053526159889, 1.0e-9);
                expectWithinAbsoluteError (crateEntries[0].lengthSeconds, 90.0, 1.0e-9);
            }

           #if ! JUCE_WINDOWS   // „/Users/…“ ist unter Windows kein absoluter Pfad (bekannt)
            expect (p.getRecordStatus().state == RecordStatus::State::error, u8 ("Platte fehlt"));
            expectEquals (p.getRecordStatus().path, fakePath);
            // Wieder speichern = derselbe Zustand (Pfad, Chops, Take, Crate, Filter, Parameter); nur pluginVersion zählt nicht
            juce::MemoryBlock again;
            p.getStateInformation (again);
            auto resaved = juce::AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize());
            expect (resaved != nullptr);
            if (resaved != nullptr)
            {
                auto want = std::make_unique<juce::XmlElement> (*fromBin);
                resaved->removeAttribute ("pluginVersion");
                want->removeAttribute ("pluginVersion");
                // Teilmenge statt ganzer Baum – neue Parameter/Attribute (erlaubte Erweiterung) brechen den
                // Test nicht; alles, was die Fixture enthält, muss gleich wieder gespeichert werden. Fixture NICHT neu erzeugen.
                juce::String missing;
                expect (containsXmlSubset (*resaved, *want, missing),
                        u8 ("gespeichert wie geladen (") + missing + "):\n" + resaved->toString() + "\n---\n" + want->toString());
                // Gegenprobe: ein geänderter Wert fällt auf, ein zusätzliches Attribut nicht
                auto changed = std::make_unique<juce::XmlElement> (*resaved);
                if (auto* chops = changed->getChildByName ("CHOPS"); chops != nullptr && chops->getNumChildElements() > 0)
                    chops->getChildElement (0)->setAttribute ("start", chops->getChildElement (0)->getIntAttribute ("start") + 1);
                expect (! containsXmlSubset (*changed, *want, missing), u8 ("Teilmengen-Vergleich erkennt Änderungen"));
                auto extended = std::make_unique<juce::XmlElement> (*resaved);
                extended->setAttribute ("futureSetting", 1);
                expect (containsXmlSubset (*extended, *want, missing), u8 ("neues Attribut bricht den Vergleich nicht"));
            }
           #endif

            // Fehlende Parameter (älteres Projekt / neuer Parameter) -> Standardwert, auch auf einer laufenden Instanz
            auto older = std::make_unique<juce::XmlElement> (*fromBin);
            for (const auto* id : { "tilt", "output", "tape", "solo_drums" })
                if (auto* e = older->getChildByAttribute ("id", id))
                    older->removeChildElement (e, true);
            juce::MemoryBlock olderBin;
            juce::AudioProcessor::copyXmlToBinary (*older, olderBin);
            p.setStateInformation (olderBin.getData(), (int) olderBin.getSize());
            expectWithinAbsoluteError (p.getTilt(), 0.0f, 1.0e-6f, u8 ("tilt fehlt -> 0"));
            expectWithinAbsoluteError (p.getOutputDb(), 0.0f, 1.0e-6f, u8 ("output fehlt -> 0 dB"));
            expect (! p.isTapeOn() && ! p.isStemSolo (dig::kStemDrums), u8 ("tape/solo fehlen -> aus"));
            expectWithinAbsoluteError (p.getPitch(), 3.5f, 1.0e-4f, u8 ("vorhandene bleiben"));

            // Ohne Versionsfeld (Host/Werkzeug hat es verloren): wird trotzdem geladen
            auto noVersion = std::make_unique<juce::XmlElement> (*fromBin);
            noVersion->removeAttribute ("stateVersion");
            juce::MemoryBlock noVersionBin;
            juce::AudioProcessor::copyXmlToBinary (*noVersion, noVersionBin);
            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.setStateInformation (noVersionBin.getData(), (int) noVersionBin.getSize());
            expect (q.waitForLoadToFinish (scaledTimeoutMs (10000)));
            expect (q.getPlayMode() == dig::PlayMode::trig && q.isTapeOn() && std::abs (q.getPitch() - 3.5f) < 1.0e-4f);
        }

        beginTest (u8 ("96-kHz-Platte – alte Projekt-Chops (Frames der Datei) passen weiter, Speichern unverändert"));
        {
            const juce::File fixtures (juce::String::fromUTF8 (DIG_TEST_FIXTURES_DIR));
            const auto fixture = juce::parseXML (fixtures.getChildFile ("state-v0.1.0.xml"));
            expect (fixture != nullptr);
            const auto hiRes = tmp.file ("Vinyl 96k.wav");
            const auto fileFrames = fixture != nullptr ? fixture->getChildByName ("CHOPS")->getIntAttribute ("numFrames") : 0;
            expectEquals (fileFrames, 4320000, u8 ("Fixture: 45 s bei 96 kHz"));
            expect (testing::writeWav (hiRes, 96000.0, fileFrames, 2, [] (int i, int ch)
            {
                const double t = i / 96000.0;
                const float kick = std::fmod (t, 0.6) < 0.05 ? 0.6f * (float) std::exp (-std::fmod (t, 0.6) * 60.0) : 0.0f;
                return kick + (ch == 0 ? 0.2f : 0.15f) * (float) std::sin (6.283185307179586 * 220.0 * t);
            }));
            if (fixture != nullptr)
            {
                auto xml = std::make_unique<juce::XmlElement> (*fixture);
                xml->setAttribute ("filePath", hiRes.getFullPathName());
                juce::MemoryBlock block;
                juce::AudioProcessor::copyXmlToBinary (*xml, block);
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                p.setStateInformation (block.getData(), (int) block.getSize());
                expect (p.waitForLoadToFinish (scaledTimeoutMs (20000)));
                const auto s = p.getRecordStatus();
                expect (s.state == RecordStatus::State::ready, s.error);
                expectEquals (s.sampleRate, 48000.0, u8 ("im Speicher 48 kHz"));
                expectEquals (s.fileSampleRate, 96000.0);
                {
                    std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
                    if (auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get()))
                    {
                        editor->refreshFromProcessor();
                        expect (editor->getInfoLine().contains (juce::String::fromUTF8 ("96 → 48 kHz")),
                                u8 ("Metazeile zeigt Datei- und Speicher-Rate: ") + editor->getInfoLine());
                    }
                    else
                        expect (false);
                }
                const auto* chops = fixture->getChildByName ("CHOPS");
                for (int i = 0; i < dig::kNumPads; ++i)
                {
                    const auto* pad = chops->getChildElement (i);
                    expectEquals ((juce::int64) s.chopStartFrame[(size_t) i], (juce::int64) pad->getIntAttribute ("start") / 2,
                                  u8 ("Chop in Frames der Platte = halbe Datei-Frames"));
                    expectEquals ((juce::int64) (s.chopEndFrame[(size_t) i] - s.chopStartFrame[(size_t) i]),
                                  (juce::int64) pad->getIntAttribute ("length") / 2);
                }
                juce::MemoryBlock again;
                p.getStateInformation (again);
                const auto resaved = juce::AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize());
                expect (resaved != nullptr && resaved->getChildByName ("CHOPS") != nullptr
                        && resaved->getChildByName ("CHOPS")->isEquivalentTo (chops, false),
                        u8 ("gespeichert in Frames der Datei, wie geladen"));
            }
        }

        beginTest (u8 ("30-kHz-Ton einer 96-kHz-Platte bleibt im 44,1-kHz-Projekt unhörbar (kein Aliasing)"));
        {
            const auto ultra = tmp.file ("Ultraschall 96k.wav");
            expect (testing::writeWav (ultra, 96000.0, 96000 * 4, 2, [] (int i, int)
            {
                return (float) (0.5 * std::sin (6.283185307179586 * 30000.0 * i / 96000.0));
            }));
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, kBlock);
            expect (loadAndActivate (p, ultra));
            float peak = 0.0f;
            runBlock (p, note (dig::noteForPad (0), true));
            for (int b = 0; b < 40; ++b)
                peak = std::max (peak, peakOf (runBlock (p)));
            const double db = 20.0 * std::log10 (std::max (1.0e-9f, peak) / 0.5);
            logMessage (u8 ("    30 kHz -> Ausgang ") + juce::String (db, 1) + " dB");
            expect (db < -60.0, juce::String (db, 1) + " dB");
        }

        beginTest (u8 ("Offline (Bounce/Freeze) wartet auf Platte und Stems, Echtzeit nie"));
        {
            const auto timedBlock = [] (DigAudioProcessor& p, juce::MidiBuffer midi, float& peak)
            {
                const double t0 = juce::Time::getMillisecondCounterHiRes();
                const auto b = runBlock (p, std::move (midi));
                peak = peakOf (b);
                return juce::Time::getMillisecondCounterHiRes() - t0;
            };
            for (const bool offline : { false, true })
            {
                // Hook vor dem Prozessor: bleibt gesetzt, bis dessen Lade-Job sicher fertig ist (TSan, Echtzeit-Fall)
                const testing::ScopedHook slowPublish (DigAudioProcessor::testBeforePublishRecord, [] { juce::Thread::sleep (300); });
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                p.setNonRealtime (offline);
                p.loadFile (levelsFile);
                float peak = 0.0f;
                const double ms = timedBlock (p, note (dig::noteForPad (0), true), peak);
                if (offline)
                {
                    expect (ms >= 250.0, u8 ("Offline: wartet auf die Platte (") + juce::String (ms, 0) + " ms)");
                    expect (peak > 0.01f, u8 ("Offline: die erste Note klingt schon"));
                }
                else
                {
                    expect (ms < 200.0, u8 ("Echtzeit: wartet nie (") + juce::String (ms, 0) + " ms)");
                    expect (peak < 1.0e-6f, u8 ("Echtzeit: Platte ist noch nicht da"));
                }
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            }

            // Stem-Mix aktiv (VOX stumm), Trennung läuft: offline warten, bis sie vorbei ist; ohne Stumm/Solo nicht
            for (const bool muted : { false, true })
            {
                juce::WaitableEvent inJob;
                const testing::ScopedHook stemHook (DigAudioProcessor::testInStemJob, [&inJob]
                {
                    inJob.signal();
                    juce::Thread::sleep (400);
                    throw std::runtime_error ("Testende");
                });
                DigAudioProcessor p;   // nach dem Hook: endet (samt Stem-Job) vor ihm
                p.setStemsEnabled (true);
                p.setStemLock (true);
                p.setStemOn (dig::kStemVox, ! muted);
                p.prepareToPlay (kSr, kBlock);
                p.setNonRealtime (true);
                p.loadFile (levelsFile);
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                expect (inJob.wait (scaledTimeoutMs (5000)));
                expect (p.getStemStatus().state == StemStatus::State::running);
                float peak = 0.0f;
                const double ms = timedBlock (p, {}, peak);
                if (muted)
                {
                    expect (ms >= 250.0, u8 ("VOX stumm: wartet auf die Stems (") + juce::String (ms, 0) + " ms)");
                    expect (p.getStemStatus().state != StemStatus::State::running);
                }
                else
                    expect (ms < 200.0, u8 ("alle Stems an: kein Warten (") + juce::String (ms, 0) + " ms)");
                for (int i = 0; i < 400 && p.getStemStatus().state == StemStatus::State::running; ++i)
                    juce::Thread::sleep (5);
            }

            // „bereit“ gilt je Platte und Chops – neue Chops (PICK/Würfeln) werden einmal neu geprüft
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                p.setNonRealtime (true);
                expect (loadAndActivate (p, levelsFile));
                runBlock (p);
                const int checks = p.offlineReadyChecksForTests.load();
                runBlock (p);
                expectEquals (p.offlineReadyChecksForTests.load(), checks, u8 ("gleiche Chops: keine neue Prüfung"));
                p.pickAllChops();
                runBlock (p);
                runBlock (p);
                expectEquals (p.offlineReadyChecksForTests.load(), checks + 1, u8 ("neue Chops: genau einmal neu prüfen"));
            }

            // Frist abgelaufen: einmal warten, danach nicht in jedem Block erneut
            {
                const double oldLimit = DigAudioProcessor::offlineWaitLimitSeconds;
                DigAudioProcessor::offlineWaitLimitSeconds = 0.15;
                juce::WaitableEvent inJob, release;
                const testing::ScopedHook stemHook (DigAudioProcessor::testInStemJob, [&]
                {
                    inJob.signal();
                    release.wait (scaledTimeoutMs (10000));
                    throw std::runtime_error ("Testende");
                });
                DigAudioProcessor p;   // nach dem Hook: endet (samt Stem-Job) vor ihm
                p.setStemsEnabled (true);
                p.setStemLock (true);
                p.setStemOn (dig::kStemVox, false);
                p.prepareToPlay (kSr, kBlock);
                p.setNonRealtime (true);
                p.loadFile (levelsFile);
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                expect (inJob.wait (scaledTimeoutMs (5000)));
                float peak = 0.0f;
                const double first = timedBlock (p, {}, peak);
                const double second = timedBlock (p, {}, peak);
                expect (first >= 120.0 && second < 100.0, juce::String (first, 0) + " / " + juce::String (second, 0) + " ms");
                release.signal();
                for (int i = 0; i < 400 && p.getStemStatus().state == StemStatus::State::running; ++i)
                    juce::Thread::sleep (5);
                DigAudioProcessor::offlineWaitLimitSeconds = oldLimit;
            }
        }

        beginTest (u8 ("Tempo und Transport vom Host werden übernommen"));
        {
            DigAudioProcessor p;
            FakePlayHead head;
            p.setPlayHead (&head);
            p.prepareToPlay (kSr, kBlock);
            runBlock (p);
            expectWithinAbsoluteError (p.getHostBpm(), 97.0, 1.0e-9);
            expect (p.isHostPlaying());

            head.bpm = 140.0;
            head.playing = false;
            runBlock (p);
            expectWithinAbsoluteError (p.getHostBpm(), 140.0, 1.0e-9);
            expect (! p.isHostPlaying());
            p.setPlayHead (nullptr);
        }

        beginTest (u8 ("Fenster: Größe, Dateianzeige, Drag & Drop, Modus-Knöpfe"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;

            expectEquals (editor->getWidth(), DigAudioProcessorEditor::kWidth);
            expectEquals (editor->getHeight(), DigAudioProcessorEditor::kHeight);
            expectEquals (editor->getTitleLine(), juce::String ("No record yet"));
            expect (editor->getInfoLine().isEmpty(), editor->getInfoLine());           // Hinweis nur in der Drop-Fläche
            expect (! editor->getOverview().hasWaveform());
            expect (! editor->getPad (0).hasWaveform());

            // Drag & Drop: Audio ja, Text nein
            const auto txt = tmp.file ("notiz.txt");
            txt.replaceWithText ("hallo");
            expect (editor->isInterestedInFileDrag ({ levelsFile.getFullPathName() }));
            expect (! editor->isInterestedInFileDrag ({ txt.getFullPathName() }));

            editor->fileDragEnter ({ levelsFile.getFullPathName() }, 10, 10);
            expect (editor->isShowingDropHint());
            editor->filesDropped ({ txt.getFullPathName(), levelsFile.getFullPathName() }, 10, 10);
            expect (! editor->isShowingDropHint());
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            editor->refreshFromProcessor();
            expectEquals (editor->getTitleLine(), juce::String ("Testplatte"));   // ohne Endung
            expectEquals (editor->getTitleArea().getTooltip(), juce::String ("Testplatte.wav"));
            expect (editor->getInfoLine().contains ("Stereo"), editor->getInfoLine());
            expect (editor->getInfoLine().contains ("48 kHz"), editor->getInfoLine());

            // Wellenformen: Übersicht mit Fähnchen in Chop-Reihenfolge, jedes Pad mit eigener Wellenform
            expect (editor->getOverview().hasWaveform());
            for (int i = 0; i < dig::kNumPads; ++i)
                expect (editor->getPad (i).hasWaveform());
            expect (editor->getOverview().markerX (0) >= 0);
            for (int i = 1; i < dig::kNumPads; ++i)
                expect (editor->getOverview().markerX (i) > editor->getOverview().markerX (i - 1), u8 ("Fähnchen von links nach rechts"));

            // Modus-Knöpfe (onClick direkt, da ohne Message-Loop)
            editor->getTrigButton().onClick();
            expect (p.getPlayMode() == dig::PlayMode::trig);
            expect (editor->getTrigButton().getToggleState() && ! editor->getLoopButton().getToggleState());
            editor->getGateButton().onClick();
            expect (! p.isGateOn());
            expect (! editor->getGateButton().getToggleState());
            editor->getLoopButton().onClick();
            expect (p.getPlayMode() == dig::PlayMode::loop);

            // Pad leuchtet, wenn es spielt
            runBlock (p);
            p.collectGarbage();
            runBlock (p, note (63, true));
            editor->refreshFromProcessor();
            expect (editor->isPadLit (3));
            expect (! editor->isPadLit (2));
        }

        beginTest (u8 ("Drum-Datei: Tempo erkannt, Chops auf Takten, Anzeige mit BPM und Taktraster"));
        {
            // 97 BPM, 40 s, als echte WAV-Datei über den normalen Ladeweg
            const auto track = testing::makeDrumTrack (kSr, 40.0, [] (double) { return 97.0; });
            const auto& audio = track.record->audio;
            const auto drums = tmp.file ("Drums 97.wav");
            expect (testing::writeWav (drums, kSr, (int) audio.numFrames, 2,
                                       [&audio] (int i, int ch) { return (ch == 0 ? audio.left : audio.right)[(size_t) i]; }));

            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (loadAndActivate (p, drums));
            const auto s = p.getRecordStatus();
            expectWithinAbsoluteError (s.bpm, 97.0, 0.5);
            expect (s.beats != nullptr && s.barStarts != nullptr);
            if (s.barStarts == nullptr || editor == nullptr)
                return;

            const std::set<int64_t> bars (s.barStarts->begin(), s.barStarts->end());
            for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
            {
                expect (s.chopBars[i] == 1 || s.chopBars[i] == 2 || s.chopBars[i] == 4);
                expect (bars.count (s.chopStartFrame[i]) == 1 && bars.count (s.chopEndFrame[i]) == 1,
                        "Pad " + juce::String (i + 1) + u8 (" liegt auf Takten"));
            }
            expectEquals (s.chopBars[0], 4);

            editor->refreshFromProcessor();
            expect (editor->getInfoLine().contains ("97 BPM"), editor->getInfoLine());
            expect (editor->getPad (0).getChopText().startsWith ("4 bars"), editor->getPad (0).getChopText());
            expectEquals (editor->getPad (5).getChopText().substring (0, 5), juce::String ("1 bar"));
            expectEquals (editor->getPad (0).countBeatTicks(), 15, u8 ("4 Takte = 16 Beats, 15 Striche zwischen Anfang und Ende"));

            // Pad 1 als Loop (gehalten): läuft über die Takt-Grenze hinaus weiter und fängt vorne wieder an
            runBlock (p, note (60, true));
            const int blocks = (int) ((s.chopEndFrame[0] - s.chopStartFrame[0]) / kBlock) + 20;
            for (int b = 0; b < blocks; ++b)
                runBlock (p);
            expectEquals (p.getActivePad(), 0);
            expect (p.getPadProgress() < 0.1f, u8 ("nach einem Durchlauf wieder am Anfang: ") + juce::String (p.getPadProgress()));
        }

        // ---- Schritt 2.3: PICK, Würfel, ½ / 2x ------------------------------------------
        const auto drumFile = tmp.file ("Drums 100.wav");
        expect (writeDrumWav (drumFile, 100.0, 90.0));


        beginTest (u8 ("Tonart: Akkord-Datei in A#-Moll -> Status und Infozeile zeigen „key ≈A#m“"));
        {
            const auto rec = testing::makeChordTrack (kSr, 30.0, 10, true);
            const auto& audio = rec->audio;
            const auto chords = tmp.file ("Chords A#m.wav");
            expect (testing::writeWav (chords, kSr, (int) audio.numFrames, 2,
                                       [&audio] (int i, int ch) { return (ch == 0 ? audio.left : audio.right)[(size_t) i]; }));

            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (loadAndActivate (p, chords));
            expectEquals (p.getRecordStatus().key, juce::String ("A#m"));
            if (editor != nullptr)
            {
                editor->refreshFromProcessor();
                expect (editor->getInfoLine().endsWith (juce::String::fromUTF8 ("key ≈A#m")), editor->getInfoLine());
            }

            // Stille Datei: keine Tonart, kein „key“ in der Infozeile
            const auto quiet = tmp.file ("Stille.wav");
            expect (testing::writeWav (quiet, kSr, (int) (kSr * 10), 2, [] (int, int) { return 0.0f; }));
            expect (loadAndActivate (p, quiet));
            expect (p.getRecordStatus().key.isEmpty());
            if (editor != nullptr)
            {
                editor->refreshFromProcessor();
                expect (! editor->getInfoLine().contains ("key"), editor->getInfoLine());
            }
        }

        beginTest (u8 ("PICK: neue Chops für alle Pads, Audio-Thread übernimmt sie"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            const auto before = p.getRecordStatus();
            expect (sameChops (p.getEngineChops(), before), u8 ("Engine hat die Lade-Chops"));

            p.pickAllChops();
            const auto after = p.getRecordStatus();
            expect (after.chopVersion > before.chopVersion);
            bool changed = false;
            for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
            {
                changed = changed || after.chopStartFrame[i] != before.chopStartFrame[i];
                expect (after.chopBars[i] >= 1);
                expect (! after.chopIsAlternative[i]);
            }
            expect (changed);
            runBlock (p);
            expect (sameChops (p.getEngineChops(), after), u8 ("Engine folgt nach einem Block"));
        }

        beginTest (u8 ("Würfel am Pad: andere Stelle, nochmal = zurück zum ersten Chop; Pad wird gewählt"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            const auto first = p.getRecordStatus();

            p.rollPadChop (3);
            auto s = p.getRecordStatus();
            expect (s.chopIsAlternative[3]);
            expect (s.chopStartFrame[3] != first.chopStartFrame[3]);
            expectEquals (s.chopBars[3], first.chopBars[3]);
            expectEquals (p.getSelectedPad(), 3);
            for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
                if (i != 3)
                    expect (s.chopStartFrame[i] == first.chopStartFrame[i], u8 ("andere Pads bleiben"));
            runBlock (p);
            expect (sameChops (p.getEngineChops(), s));

            p.rollPadChop (3);
            s = p.getRecordStatus();
            expect (! s.chopIsAlternative[3]);
            expect (s.chopStartFrame[3] == first.chopStartFrame[3] && s.chopEndFrame[3] == first.chopEndFrame[3], u8 ("zurück"));
            runBlock (p);
            expect (sameChops (p.getEngineChops(), s));

            // Dritter Klick: wieder eine andere Stelle
            p.rollPadChop (3);
            expect (p.getRecordStatus().chopIsAlternative[3]);
        }

        beginTest (u8 ("schnelle Chop-Änderungen (Ziehen) kommen ohne Aufräumen sofort in der Engine an"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            // Kein Timer, kein collectGarbage: wie 40 Rasterschritte Ziehen innerhalb einer Timer-Pause (250 ms)
            int lagging = 0;
            for (int i = 0; i < 40; ++i)
            {
                p.rollPadChop (3);
                runBlock (p);
                if (! sameChops (p.getEngineChops(), p.getRecordStatus()))
                    ++lagging;
            }
            expectEquals (lagging, 0, u8 ("Engine hinkt nicht hinterher"));
            const int freed = p.collectGarbage();
            expect (freed >= 39, u8 ("der Message-Thread gibt die übernommenen Updates danach frei: ") + juce::String (freed));
        }

        beginTest (u8 ("Fähnchen ziehen: Chop rastet auf Beats, Pad gewählt, Engine + Projekt, Würfel = zurück"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            const auto first = p.getRecordStatus();
            expect (first.beats != nullptr && first.beats->size() > 20);
            if (first.beats == nullptr || first.beats->size() <= 20)
                return;
            const auto& beats = *first.beats;
            const auto len = first.chopEndFrame[4] - first.chopStartFrame[4];
            // ein Beat, der nicht der jetzige Start ist und noch Platz bis zum Ende lässt
            int64_t target = -1;
            for (const auto b : beats)
                if (b != first.chopStartFrame[4] && b + len < first.chopStartFrame[4] && b > 0)
                    target = b;
            if (target < 0)
                for (const auto b : beats)
                    if (b > first.chopStartFrame[4] && b + len <= (int64_t) (first.lengthSeconds * kSr))
                    {
                        target = b;
                        break;
                    }
            expect (target > 0);

            const auto preview = p.previewChopMove (4, target + 200);
            expect (preview.has_value() && preview->start == target, u8 ("Vorschau rastet auf den Beat"));
            expect (p.getRecordStatus().chopStartFrame[4] == first.chopStartFrame[4], u8 ("Vorschau ändert nichts"));

            expect (p.moveChop (4, target + 200));
            auto s = p.getRecordStatus();
            expectEquals ((juce::int64) s.chopStartFrame[4], (juce::int64) target);
            expectEquals (s.chopBars[4], first.chopBars[4], u8 ("Länge in Takten bleibt"));
            expect (s.chopIsAlternative[4]);
            expectEquals (p.getSelectedPad(), 4);
            for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
                if (i != 4)
                    expect (s.chopStartFrame[i] == first.chopStartFrame[i], u8 ("andere Pads bleiben"));
            runBlock (p);
            expect (sameChops (p.getEngineChops(), s), u8 ("Engine übernimmt"));
            expect (! p.moveChop (4, target), u8 ("gleiche Stelle: nichts zu tun"));

            // Projekt speichern + öffnen behält die verschobene Stelle
            {
                juce::MemoryBlock state;
                p.getStateInformation (state);
                DigAudioProcessor q;
                q.prepareToPlay (kSr, kBlock);
                q.setStateInformation (state.getData(), (int) state.getSize());
                expect (q.waitForLoadToFinish (20000));
                expectEquals ((juce::int64) q.getRecordStatus().chopStartFrame[4], (juce::int64) target, u8 ("Projekt behält es"));
            }

            // zweimal ziehen, dann Würfel: zurück an die Stelle vor dem ersten Ziehen
            expect (p.moveChop (4, beats[beats.size() / 3]) || p.getRecordStatus().chopStartFrame[4] == beats[beats.size() / 3]);
            p.rollPadChop (4);
            s = p.getRecordStatus();
            expect (! s.chopIsAlternative[4]);
            expect (s.chopStartFrame[4] == first.chopStartFrame[4] && s.chopEndFrame[4] == first.chopEndFrame[4], u8 ("Würfel = zurück"));

            DigAudioProcessor empty;
            expect (! empty.moveChop (0, 1000) && ! empty.previewChopMove (0, 1000).has_value());
            expect (! p.moveChop (-1, 0) && ! p.moveChop (7, 0));
        }

        beginTest (u8 ("½ / 2x wirken auf das zuletzt gespielte Pad; Grenzen werden gemeldet"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            runBlock (p, note (61, true));
            runBlock (p, note (61, false));
            expectEquals (p.getSelectedPad(), 1);

            const int bars = p.getRecordStatus().chopBars[1];
            const auto start = p.getRecordStatus().chopStartFrame[1];
            if (bars >= 2)
            {
                expect (p.canResizeChop (1, false));
                expect (p.resizeSelectedChop (false));
                expectEquals (p.getRecordStatus().chopBars[1], bars / 2);
                expect (p.getRecordStatus().chopStartFrame[1] == start);
            }
            while (p.resizeSelectedChop (false)) {}
            expectEquals (p.getRecordStatus().chopBars[1], 1);
            expect (! p.canResizeChop (1, false), u8 ("½ bei 1 Takt geht nicht"));
            expect (p.resizeSelectedChop (true));
            expectEquals (p.getRecordStatus().chopBars[1], 2);
            while (p.resizeSelectedChop (true)) {}
            expectEquals (p.getRecordStatus().chopBars[1], dig::kMaxChopBars);
            expect (! p.canResizeChop (1, true), u8 ("2x über 8 Takte geht nicht"));
            runBlock (p);
            expect (sameChops (p.getEngineChops(), p.getRecordStatus()));

            // Ohne Datei: nichts geht, nichts stürzt ab
            DigAudioProcessor empty;
            empty.prepareToPlay (kSr, kBlock);
            empty.pickAllChops();
            empty.rollPadChop (2);
            expect (! empty.resizeSelectedChop (true));
            expect (! empty.canResizeChop (0, true));
            empty.rollPadChop (-1);
            empty.rollPadChop (99);
        }

        beginTest (u8 ("Pad spielt, während sein Chop gewürfelt wird: läuft weiter, ab neuer Stelle"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            runBlock (p, note (62, true));
            for (int b = 0; b < 120; ++b)   // ~1,4 s: auch bei 4 Takten (9,6 s) deutlich über 5 %
                runBlock (p);
            expect (p.getPadProgress() > 0.05f, juce::String (p.getPadProgress()));
            p.rollPadChop (2);
            runBlock (p);
            expectEquals (p.getActivePad(), 2);
            expect (p.getPadProgress() < 0.05f, u8 ("neuer Chop von vorn: ") + juce::String (p.getPadProgress()));
        }

        beginTest (u8 ("Chops für eine neue Platte, die noch wartet, gehen nicht verloren"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));
            runBlock (p, note (60, true));                 // Pad hält -> neue Platte muss warten
            p.loadFile (drumFile);
            expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
            p.rollPadChop (4);                             // für die neue Platte, bevor der Audio-Thread sie hat
            p.pickAllChops();
            const auto wanted = p.getRecordStatus();
            for (int b = 0; b < 20; ++b)
            {
                runBlock (p);
                p.collectGarbage();
            }
            expect (sameChops (p.getEngineChops(), wanted), u8 ("Engine hat die zuletzt gewürfelten Chops"));
        }

        beginTest (u8 ("Projekt speichern + öffnen: gewürfelte Chops kommen zurück (nur bei gleicher Datei)"));
        {
            juce::MemoryBlock saved;
            RecordStatus wanted;
            {
                DigAudioProcessor p;
                p.prepareToPlay (kSr, kBlock);
                expect (loadAndActivate (p, drumFile));
                p.pickAllChops();
                p.rollPadChop (5);
                p.selectPad (0);
                p.resizeSelectedChop (true);
                wanted = p.getRecordStatus();
                p.getStateInformation (saved);
            }
            {
                DigAudioProcessor p;
                p.prepareToPlay (kSr, kBlock);
                p.setStateInformation (saved.getData(), (int) saved.getSize());
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                for (int b = 0; b < 5; ++b) runBlock (p);
                const auto s = p.getRecordStatus();
                for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
                {
                    expect (s.chopStartFrame[i] == wanted.chopStartFrame[i] && s.chopEndFrame[i] == wanted.chopEndFrame[i],
                            "Pad " + juce::String ((int) i + 1));
                    expectEquals (s.chopBars[i], wanted.chopBars[i]);
                    expect (s.chopIsAlternative[i] == wanted.chopIsAlternative[i]);
                }
                expect (sameChops (p.getEngineChops(), s), u8 ("Engine spielt die gespeicherten Chops"));

                // nochmal Würfel an Pad 6 = zurück zum ersten Chop (auch nach dem Öffnen)
                p.rollPadChop (5);
                expect (! p.getRecordStatus().chopIsAlternative[5]);

                // Zustand erneut setzen, obwohl die Datei schon geladen ist (Rückgängig in der DAW)
                p.setStateInformation (saved.getData(), (int) saved.getSize());
                expect (p.getRecordStatus().chopIsAlternative[5]);
            }
            {
                // Andere Datei unter demselben Pfad (Länge anders) -> gespeicherte Chops passen nicht -> neu
                const auto copy = tmp.file ("Umbenannt.wav");
                expect (writeDrumWav (copy, 100.0, 60.0));
                auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
                expect (xml != nullptr);
                if (xml != nullptr)
                {
                    xml->setAttribute ("filePath", copy.getFullPathName());
                    juce::MemoryBlock other;
                    juce::AudioProcessor::copyXmlToBinary (*xml, other);
                    DigAudioProcessor p;
                    p.prepareToPlay (kSr, kBlock);
                    p.setStateInformation (other.getData(), (int) other.getSize());
                    expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                    const auto s = p.getRecordStatus();
                    expect (s.state == RecordStatus::State::ready);
                    for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
                        expect (s.chopEndFrame[i] <= (int64_t) (60.0 * kSr) && ! s.chopIsAlternative[i]);
                }

                // Kaputte Chop-Daten -> ignoriert, kein Absturz
                auto bad = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
                if (bad != nullptr)
                {
                    if (auto* chops = bad->getChildByName ("CHOPS"))
                        if (auto* pad = chops->getChildElement (2))
                            pad->setAttribute ("length", -50);
                    juce::MemoryBlock broken;
                    juce::AudioProcessor::copyXmlToBinary (*bad, broken);
                    DigAudioProcessor p;
                    p.prepareToPlay (kSr, kBlock);
                    p.setStateInformation (broken.getData(), (int) broken.getSize());
                    expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                    expect (p.getRecordStatus().state == RecordStatus::State::ready);
                    expect (p.getRecordStatus().chopEndFrame[2] > p.getRecordStatus().chopStartFrame[2]);
                }
            }
        }

        beginTest (u8 ("Speichern, während die Platte lädt oder fehlt, behält die Chops aus dem Projekt"));
        {
            juce::MemoryBlock saved;
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                expect (loadAndActivate (p, drumFile));
                p.pickAllChops();
                p.rollPadChop (5);
                p.getStateInformation (saved);
            }
            const auto chopsOf = [] (const juce::MemoryBlock& block) -> std::unique_ptr<juce::XmlElement>
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                if (xml == nullptr || xml->getChildByName ("CHOPS") == nullptr)
                    return nullptr;
                return std::make_unique<juce::XmlElement> (*xml->getChildByName ("CHOPS"));
            };
            const auto original = chopsOf (saved);
            expect (original != nullptr);
            const auto sameAsOriginal = [&] (const juce::MemoryBlock& block)
            {
                const auto c = chopsOf (block);
                return c != nullptr && original != nullptr && c->isEquivalentTo (original.get(), false);
            };

            // 1. Host speichert, während die Platte noch lädt
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                juce::MemoryBlock during;
                RecordStatus::State stateDuring = RecordStatus::State::ready;
                testing::setHook (DigAudioProcessor::testBeforePublishRecord, [&]
                {
                    stateDuring = p.getRecordStatus().state;
                    p.getStateInformation (during);
                });
                p.setStateInformation (saved.getData(), (int) saved.getSize());
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                testing::clearHook (DigAudioProcessor::testBeforePublishRecord);
                expect (stateDuring == RecordStatus::State::loading);
                expect (sameAsOriginal (during), u8 ("CHOPS während des Ladens unverändert gespeichert"));
                juce::MemoryBlock after;
                p.getStateInformation (after);
                expect (sameAsOriginal (after), u8 ("nach dem Laden: dieselben (echten) Chops"));
            }

            // 2. Datei fehlt: speichern behält die Chops, auch mehrfach; eine andere Datei ersetzt sie
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
                expect (xml != nullptr);
                if (xml != nullptr)
                {
                    const auto missing = tmp.file ("weg-c1.wav");
                    missing.deleteFile();
                    xml->setAttribute ("filePath", missing.getFullPathName());
                    juce::MemoryBlock gone;
                    juce::AudioProcessor::copyXmlToBinary (*xml, gone);
                    DigAudioProcessor p;
                    p.setStemsEnabled (false);
                    p.prepareToPlay (kSr, kBlock);
                    p.setStateInformation (gone.getData(), (int) gone.getSize());
                    expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                    expect (p.getRecordStatus().state == RecordStatus::State::error);
                    juce::MemoryBlock again;
                    p.getStateInformation (again);
                    expect (sameAsOriginal (again), u8 ("fehlende Datei: CHOPS bleiben im Projekt"));
                    p.setStateInformation (again.getData(), (int) again.getSize());
                    expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                    juce::MemoryBlock third;
                    p.getStateInformation (third);
                    expect (sameAsOriginal (third), u8 ("auch nach erneutem Öffnen + Speichern"));
                    auto thirdXml = juce::AudioProcessor::getXmlFromBinary (third.getData(), (int) third.getSize());
                    expect (thirdXml != nullptr && thirdXml->getStringAttribute ("filePath") == missing.getFullPathName());

                    expect (loadAndActivate (p, otherFile));
                    juce::MemoryBlock other;
                    p.getStateInformation (other);
                    expect (! sameAsOriginal (other), u8 ("andere Datei: eigene Chops"));
                }
            }
        }

        beginTest (u8 ("zweites Öffnen während des Ladens, zurückgekommene Platte"));
        {
            const auto stateWith = [&] (int rolls)
            {
                juce::MemoryBlock block;
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                expect (loadAndActivate (p, drumFile));
                for (int i = 0; i < rolls; ++i)
                    p.rollPadChop (i);
                p.getStateInformation (block);
                return block;
            };
            const auto chopsOf = [] (const juce::MemoryBlock& block) -> std::unique_ptr<juce::XmlElement>
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                if (xml == nullptr || xml->getChildByName ("CHOPS") == nullptr)
                    return nullptr;
                return std::make_unique<juce::XmlElement> (*xml->getChildByName ("CHOPS"));
            };
            const auto same = [&] (const juce::MemoryBlock& a, const juce::MemoryBlock& b)
            {
                const auto ca = chopsOf (a), cb = chopsOf (b);
                return ca != nullptr && cb != nullptr && ca->isEquivalentTo (cb.get(), false);
            };
            const auto stateA = stateWith (1), stateB = stateWith (4);
            expect (! same (stateA, stateB), u8 ("Testvoraussetzung: verschiedene Chops"));

            // C1-1: A öffnen, während A lädt B öffnen (gleiche Datei) -> danach gelten B, gespeichert wird B
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (kSr, kBlock);
                juce::WaitableEvent entered, proceed;
                std::atomic<int> calls { 0 };
                testing::setHook (DigAudioProcessor::testBeforePublishRecord, [&]
                {
                    if (calls++ == 0)
                    {
                        entered.signal();
                        proceed.wait (scaledTimeoutMs (10000));
                    }
                });
                p.setStateInformation (stateA.getData(), (int) stateA.getSize());
                expect (entered.wait (scaledTimeoutMs (10000)));
                expect (p.getRecordStatus().state == RecordStatus::State::loading);
                p.setStateInformation (stateB.getData(), (int) stateB.getSize());
                proceed.signal();
                expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                testing::clearHook (DigAudioProcessor::testBeforePublishRecord);
                expect (p.getRecordStatus().state == RecordStatus::State::ready);
                juce::MemoryBlock after;
                p.getStateInformation (after);
                expect (same (after, stateB), u8 ("nach dem Laden gelten die Chops des zweiten Aufrufs"));
            }

            // C1-2: Platte fehlt beim Öffnen, kommt zurück (gleicher Pfad), Nutzer lädt sie -> Chops aus dem Projekt
            {
                const auto back = tmp.file ("zurueck-c1.wav");
                back.deleteFile();
                auto xml = juce::AudioProcessor::getXmlFromBinary (stateB.getData(), (int) stateB.getSize());
                expect (xml != nullptr);
                if (xml != nullptr)
                {
                    xml->setAttribute ("filePath", back.getFullPathName());
                    juce::MemoryBlock gone;
                    juce::AudioProcessor::copyXmlToBinary (*xml, gone);
                    DigAudioProcessor p;
                    p.setStemsEnabled (false);
                    p.prepareToPlay (kSr, kBlock);
                    p.setStateInformation (gone.getData(), (int) gone.getSize());
                    expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                    expect (p.getRecordStatus().state == RecordStatus::State::error);
                    expect (drumFile.copyFileTo (back));
                    expect (loadAndActivate (p, back));
                    juce::MemoryBlock after;
                    p.getStateInformation (after);
                    expect (same (after, stateB), u8 ("zurückgekommene Platte hat ihre Chops wieder"));

                    // Danach bearbeitet und dieselbe Datei neu geladen: frische Chops, keine alten Projekt-Chops mehr
                    p.setStateInformation (after.getData(), (int) after.getSize());   // gleiche Datei geladen -> nur Chops
                    p.pickAllChops();
                    juce::MemoryBlock edited;
                    p.getStateInformation (edited);
                    expect (! same (edited, stateB));
                    testing::setHook (DigAudioProcessor::testBeforePublishRecord, [&]
                    {
                        juce::MemoryBlock during;
                        p.getStateInformation (during);
                        expect (! same (during, stateB), u8 ("beim Neuladen keine veralteten Projekt-Chops"));
                    });
                    p.loadFile (back);
                    expect (p.waitForLoadToFinish (scaledTimeoutMs (10000)));
                    testing::clearHook (DigAudioProcessor::testBeforePublishRecord);
                    back.deleteFile();
                }
            }
        }

        beginTest (u8 ("Tilt: Parameter für die DAW, Regler im Fenster, wirkt auf den Klang, wird gespeichert"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            auto* param = p.parameters.getParameter (DigAudioProcessor::kTiltParamId);
            expect (param != nullptr && param->isAutomatable());
            if (param == nullptr)
                return;
            expectEquals (p.getTilt(), 0.0f);
            expectEquals (param->getText (param->convertTo0to1 (0.0f), 32), juce::String ("neutral"));
            expectEquals (param->getText (param->convertTo0to1 (-0.5f), 32), juce::String ("dark 50 %"));
            expectEquals (param->getText (param->convertTo0to1 (1.0f), 32), juce::String ("bright 100 %"));
            expectWithinAbsoluteError (param->convertFrom0to1 (param->getValueForText ("bright 30 %")), 0.3f, 0.011f);

            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& slider = editor->getTiltSlider();
            expect (slider.isVisible() && slider.getWidth() >= 50 && slider.getHeight() >= 50, u8 ("Drehregler sichtbar"));
            expect (slider.isRotary());
            expect (slider.isDoubleClickReturnEnabled() && std::abs (slider.getDoubleClickReturnValue()) < 0.005);
            slider.setValue (0.6, juce::sendNotificationSync);
            expectWithinAbsoluteError (p.getTilt(), 0.6f, 0.011f);

            // Klang: dunkel vs. hell mit derselben Datei -> hell hat mehr Höhen (Rauschen in den Pads)
            const auto renderHigh = [&] (float tiltValue)
            {
                DigAudioProcessor q;
                q.prepareToPlay (kSr, kBlock);
                q.parameters.getParameter (DigAudioProcessor::kTiltParamId)->setValueNotifyingHost (
                    q.parameters.getParameter (DigAudioProcessor::kTiltParamId)->convertTo0to1 (tiltValue));
                expect (loadAndActivate (q, drumFile));
                juce::AudioBuffer<float> buffer (2, kBlock);
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
                double diffEnergy = 0.0;   // Energie der Differenz benachbarter Samples ~ Höhenanteil
                float prev = 0.0f;
                for (int b = 0; b < 200; ++b)
                {
                    q.processBlock (buffer, midi);
                    midi.clear();
                    for (int i = 0; i < kBlock; ++i)
                    {
                        const float x = buffer.getSample (0, i);
                        diffEnergy += (double) (x - prev) * (x - prev);
                        prev = x;
                    }
                }
                return diffEnergy;
            };
            const double dark = renderHigh (-1.0f), bright = renderHigh (1.0f);
            expect (bright > dark * 4.0, juce::String (bright) + " vs " + juce::String (dark));

            // Projekt speichern / öffnen
            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectWithinAbsoluteError (restored.getTilt(), 0.6f, 0.011f);
        }

        beginTest (u8 ("Pitch + TAPE: Parameter, Regler, Knopf, Klang schneller/höher, wird gespeichert"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            auto* pitch = p.parameters.getParameter (DigAudioProcessor::kPitchParamId);
            auto* tape = p.parameters.getParameter (DigAudioProcessor::kTapeParamId);
            expect (pitch != nullptr && pitch->isAutomatable() && tape != nullptr && tape->isAutomatable());
            if (pitch == nullptr || tape == nullptr)
                return;
            expectEquals (p.getPitch(), 0.0f);
            expect (! p.isTapeOn());
            expectEquals (p.getTapeSpeed(), 1.0);
            expectEquals (pitch->getText (pitch->convertTo0to1 (0.0f), 32), juce::String ("0 st"));
            expectEquals (pitch->getText (pitch->convertTo0to1 (3.0f), 32), juce::String ("+3 st"));
            expectEquals (pitch->getText (pitch->convertTo0to1 (-12.0f), 32), juce::String ("-12 st"));
            expectEquals (pitch->getText (pitch->convertTo0to1 (-2.5f), 32), juce::String ("-2.5 st"));
            expectWithinAbsoluteError (pitch->convertFrom0to1 (pitch->getValueForText ("+7 st")), 7.0f, 0.011f);
            expectWithinAbsoluteError (pitch->convertFrom0to1 (pitch->getValueForText ("-4")), -4.0f, 0.011f);

            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& slider = editor->getPitchSlider();
            expect (slider.isVisible() && slider.getWidth() >= 50 && slider.getHeight() >= 50, u8 ("Drehregler sichtbar"));
            expect (slider.isRotary());
            expect (slider.isDoubleClickReturnEnabled() && std::abs (slider.getDoubleClickReturnValue()) < 0.005);
            expectEquals (slider.getMinimum(), -12.0);
            expectEquals (slider.getMaximum(), 12.0);

            // Pitch ohne TAPE: Tempo bleibt (Time-Stretch), Hinweis sagt es
            slider.setValue (12.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (p.getPitch(), 12.0f, 0.011f);
            expectEquals (p.getTapeSpeed(), 1.0);
            expectEquals (editor->getPitchText(), juce::String ("+12 st"));
            expect (editor->getPitchHint().contains ("tempo stays"), editor->getPitchHint());

            // TAPE an: +12 st = doppelt so schnell
            auto& tapeButton = editor->getTapeButton();
            expect (tapeButton.isVisible());
            tapeButton.onClick();
            expect (p.isTapeOn());
            expect (tapeButton.getToggleState());
            expectWithinAbsoluteError (p.getTapeSpeed(), 2.0, 0.002);
            expect (editor->getPitchHint().contains (u8 ("higher")), editor->getPitchHint());
            slider.setValue (-12.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (p.getTapeSpeed(), 0.5, 0.001);
            expect (editor->getPitchHint().contains ("lower"), editor->getPitchHint());
            slider.setValue (0.0, juce::sendNotificationSync);
            expectEquals (p.getTapeSpeed(), 1.0);
            expect (editor->getPitchHint().isEmpty());

            // Klang: TRIG-Durchlauf von Pad 1 dauert mit TAPE +12 halb so lang wie ohne
            const auto playedSamples = [&] (bool tapeOn, float semis)
            {
                DigAudioProcessor q;
                q.prepareToPlay (kSr, kBlock);
                q.setPlayMode (dig::PlayMode::trig);
                q.setGateOn (false);
                q.setTapeOn (tapeOn);
                auto* qp = q.parameters.getParameter (DigAudioProcessor::kPitchParamId);
                qp->setValueNotifyingHost (qp->convertTo0to1 (semis));
                expect (loadAndActivate (q, drumFile));
                juce::AudioBuffer<float> buffer (2, kBlock);
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
                int lastLoud = 0;
                for (int b = 0; b < 3000; ++b)
                {
                    q.processBlock (buffer, midi);
                    midi.clear();
                    if (buffer.getMagnitude (0, kBlock) > 1.0e-4f)
                        lastLoud = (b + 1) * kBlock;
                    if (b * kBlock > lastLoud + (int) kSr)
                        break;
                }
                return lastLoud;
            };
            const int plain = playedSamples (false, 0.0f);
            const int normal = playedSamples (false, 12.0f);   // ohne TAPE: Time-Stretch, Tempo bleibt
            expectWithinAbsoluteError ((double) normal / plain, 1.0, 0.01, u8 ("ohne TAPE gleich lang: ")
                                       + juce::String (normal) + " / " + juce::String (plain));
            const int fast = playedSamples (true, 12.0f);
            const int slow = playedSamples (true, -12.0f);
            expect (normal > 0);
            expectWithinAbsoluteError ((double) fast / normal, 0.5, 0.02, juce::String (fast) + " / " + juce::String (normal));
            expectWithinAbsoluteError ((double) slow / normal, 2.0, 0.04, juce::String (slow) + " / " + juce::String (normal));

            // Projekt speichern / öffnen
            slider.setValue (5.0, juce::sendNotificationSync);
            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectWithinAbsoluteError (restored.getPitch(), 5.0f, 0.011f);
            expect (restored.isTapeOn());
        }

        beginTest (u8 ("Key-Lock: Parameter, hörbare Tonhöhe am echten Ladeweg (halten / Ziel-Tonart), Speichern"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            auto* lockParam = p.parameters.getParameter (DigAudioProcessor::kKeyLockParamId);
            expect (lockParam != nullptr && lockParam->isAutomatable());
            if (lockParam == nullptr)
                return;
            expectEquals (p.getKeyLock(), dig::kKeyLockOff);
            expectEquals (lockParam->getNumSteps(), dig::kKeyLockChoices);
            expectEquals (lockParam->getText (lockParam->convertTo0to1 (0.0f), 32), juce::String ("off"));
            expectEquals (lockParam->getText (lockParam->convertTo0to1 (1.0f), 32), juce::String ("hold"));
            expectEquals (lockParam->getText (lockParam->convertTo0to1 (2.0f), 32), juce::String ("C"));
            expectEquals (lockParam->getText (lockParam->convertTo0to1 (12.0f), 32), juce::String ("A#"));
            p.setKeyLock (99);
            expectEquals (p.getKeyLock(), dig::kKeyLockChoices - 1);
            p.setKeyLock (dig::kKeyLockOff);

            // 220-Hz-Sinus (7 s) als Datei: die Tonhöhe ist exakt messbar
            const auto sineFile = tmp.file ("Sinus 220.wav");
            expect (testing::writeWav (sineFile, kSr, (int) (kSr * 7.0), 2, [] (int i, int)
                                       { return 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / kSr); }));

            // Pad 3 im LOOP halten, Grundfrequenz über ~0,4 s messen
            const auto measure = [&] (bool tapeOn, float semis, int lockChoice, RecordStatus* statusOut)
            {
                DigAudioProcessor q;
                q.prepareToPlay (kSr, kBlock);
                q.setTapeOn (tapeOn);
                auto* qp = q.parameters.getParameter (DigAudioProcessor::kPitchParamId);
                qp->setValueNotifyingHost (qp->convertTo0to1 (semis));
                q.setKeyLock (lockChoice);
                expect (loadAndActivate (q, sineFile));
                if (statusOut != nullptr)
                    *statusOut = q.getRecordStatus();
                std::vector<float> out;
                juce::AudioBuffer<float> buffer (2, kBlock);
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, 62, 1.0f), 0);
                for (int b = 0; b < 60; ++b)
                {
                    q.processBlock (buffer, midi);
                    midi.clear();
                    if (b >= 10)
                        out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + kBlock);
                }
                double first = -1.0, last = -1.0;
                int c = 0;
                for (size_t i = 1; i < out.size(); ++i)
                    if (out[i - 1] < 0.0f && out[i] >= 0.0f)
                    {
                        const double at = (double) (i - 1) + (double) (-out[i - 1] / (out[i] - out[i - 1]));
                        if (first < 0.0) first = at;
                        last = at;
                        ++c;
                    }
                return c >= 2 ? (c - 1) * kSr / (last - first) : 0.0;
            };

            RecordStatus st;
            const double plain = measure (false, 0.0f, dig::kKeyLockOff, &st);
            logMessage (u8 ("    Sinus 220 Hz: erkannt „") + st.key + u8 ("“, Stimmung ") + juce::String (st.tuningCents, 1)
                        + " ct, gemessen " + juce::String (plain, 2) + " Hz");
            expectWithinAbsoluteError (plain, 220.0, 0.5);
            const double tapeUp = measure (true, 7.0f, dig::kKeyLockOff, nullptr);
            expectWithinAbsoluteError (tapeUp, 220.0 * std::pow (2.0, 7.0 / 12.0), 1.5, u8 ("TAPE ohne Lock: höher"));
            const double held = measure (true, 7.0f, dig::kKeyLockHold, nullptr);
            expectWithinAbsoluteError (held, 220.0, 1.1, u8 ("TAPE +7 mit Key-Lock: Tonhöhe bleibt ") + juce::String (held, 2));
            const double heldNoTape = measure (false, 5.0f, dig::kKeyLockHold, nullptr);
            expectWithinAbsoluteError (heldNoTape, 220.0, 0.5, u8 ("Key-Lock ohne TAPE: Regler wirkt nicht"));

            // Ziel-Tonart C: Verschiebung aus der erkannten Tonart + Stimmung
            const double toC = measure (false, 0.0f, dig::kKeyLockFirstTarget + 0, nullptr);
            const double shift = st.keyTonic >= 0 ? dig::keyShiftSemitones (st.keyTonic, 0) - st.tuningCents / 100.0 : 0.0;
            const double wantC = 220.0 * std::pow (2.0, shift / 12.0);
            logMessage (u8 ("    Ziel C: ") + juce::String (toC, 2) + " Hz (soll " + juce::String (wantC, 2) + ")");
            expectWithinAbsoluteError (toC, wantC, wantC * 0.005);
            expect (st.keyTonic < 0 || std::abs (shift) > 0.5, u8 ("Sinus-Tonart sollte nicht schon C sein"));

            // Projekt speichern / öffnen
            p.setKeyLock (dig::kKeyLockFirstTarget + 7);
            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (restored.getKeyLock(), dig::kKeyLockFirstTarget + 7);
        }

        beginTest (u8 ("Key-Lock im Fenster: Key-Feld zeigt hörbare Tonart, LED, Menü, Hinweise, Regler abgeblendet"));
        {
            const auto rec = testing::makeChordTrack (kSr, 30.0, 10, true);   // A#-Moll
            const auto& audio = rec->audio;
            const auto chords = tmp.file ("Chords A#m fuer Key-Lock.wav");
            expect (testing::writeWav (chords, kSr, (int) audio.numFrames, 2,
                                       [&audio] (int i, int ch) { return (ch == 0 ? audio.left : audio.right)[(size_t) i]; }));

            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& keyField = editor->getKeyField();
            expect (keyField.isVisible() && keyField.getWidth() >= 80);
            expectEquals (keyField.getKeyText(), u8 ("–"), u8 ("ohne Platte"));
            expect (! keyField.isLocked());

            expect (loadAndActivate (p, chords));
            editor->refreshFromProcessor();
            expectEquals (p.getRecordStatus().keyTonic, 10);
            expect (p.getRecordStatus().keyMinor);
            expectEquals (keyField.getKeyText(), u8 ("≈A#m"));

            // Pitch ohne Lock: Key-Feld zeigt die neue Tonart
            auto& slider = editor->getPitchSlider();
            slider.setValue (3.0, juce::sendNotificationSync);
            editor->refreshFromProcessor();
            expectEquals (keyField.getKeyText(), u8 ("≈C#m"));
            expectEquals (p.getSoundingKey(), juce::String ("C#m"));

            // Menü: aus, halten, 12 Ziel-Tonarten (mit Halbton-Angabe), aktuelle Wahl abgehakt
            {
                const auto menu = editor->buildKeyMenu();
                int items = 0, ticked = 0, enabled = 0;
                juce::StringArray labels;
                for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                {
                    const auto& item = it.getItem();
                    if (item.itemID == 0)
                        continue;
                    ++items;
                    ticked += item.isTicked ? 1 : 0;
                    enabled += item.isEnabled ? 1 : 0;
                    labels.add (item.text);
                }
                expectEquals (items, 14);
                expectEquals (ticked, 1);
                expectEquals (enabled, 14);
                expect (labels[0].contains ("off") && labels[1].contains (u8 ("≈A#m")), labels.joinIntoString (" | "));
                expect (labels[2].startsWith ("Cm") && labels[2].contains ("+2 st"), labels[2]);
                expect (labels[12].startsWith ("A#m") && labels[12].contains ("same"), labels[12]);
                expect (labels[9].startsWith ("Gm") && labels[9].contains ("-3 st"), labels[9]);
            }

            // Halten: Tonart zurück auf das Original, Regler ohne TAPE abgeblendet
            editor->chooseKeyLock (dig::kKeyLockHold);
            expectEquals (p.getKeyLock(), dig::kKeyLockHold);
            expect (keyField.isLocked());
            expectEquals (keyField.getKeyText(), u8 ("≈A#m"));
            expect (! slider.isEnabled());
            expect (editor->getPitchHint().contains ("key fixed"), editor->getPitchHint());

            // TAPE an: Regler wieder aktiv, ändert nur das Tempo
            editor->getTapeButton().onClick();
            expect (slider.isEnabled());
            expect (editor->getPitchHint().contains ("faster only"), editor->getPitchHint());
            slider.setValue (-4.0, juce::sendNotificationSync);
            editor->refreshFromProcessor();
            expect (editor->getPitchHint().contains ("slower only"), editor->getPitchHint());
            expectEquals (keyField.getKeyText(), u8 ("≈A#m"));

            // Ziel-Tonart C -> Cm (+2 st), auch mit TAPE
            editor->chooseKeyLock (dig::kKeyLockFirstTarget + 0);
            expectEquals (keyField.getKeyText(), u8 ("≈Cm"));
            expect (keyField.getTooltip().contains ("Original"), keyField.getTooltip());
            const auto plan = p.getPitchPlan();
            expectWithinAbsoluteError (plan.keyShift, 2.0 - p.getRecordStatus().tuningCents / 100.0, 1.0e-9);
            expectWithinAbsoluteError (plan.varispeed, std::pow (2.0, -4.0 / 12.0), 1.0e-3);

            // Ungültige Menü-Auswahl ändert nichts; aus = wie vorher
            editor->chooseKeyLock (-5);
            editor->chooseKeyLock (99);
            expectEquals (p.getKeyLock(), dig::kKeyLockFirstTarget + 0);
            editor->chooseKeyLock (dig::kKeyLockOff);
            expect (! keyField.isLocked());
            expect (slider.isEnabled());
            expectEquals (keyField.getKeyText(), u8 ("≈F#m"), u8 ("TAPE −4 ohne Lock: A#m − 4 = F#m"));

            // Ohne erkannte Tonart: Ziel-Tonarten gesperrt, halten geht
            const auto quiet = tmp.file ("Stille fuer Key-Lock.wav");
            expect (testing::writeWav (quiet, kSr, (int) (kSr * 10), 2, [] (int, int) { return 0.0f; }));
            expect (loadAndActivate (p, quiet));
            editor->refreshFromProcessor();
            expectEquals (keyField.getKeyText(), u8 ("–"));
            int enabled = 0;
            const auto silentMenu = editor->buildKeyMenu();
            for (juce::PopupMenu::MenuItemIterator it (silentMenu); it.next();)
                if (it.getItem().itemID != 0 && it.getItem().isEnabled)
                    ++enabled;
            expectEquals (enabled, 2);
        }

        beginTest (u8 ("SYNC: Pads starten bei laufendem Transport auf dem nächsten Beat (sample-genau)"));
        {
            DigAudioProcessor p;
            FakePlayHead head;
            head.bpm = 120.0;              // 1 Beat = 24000 Samples
            head.playing = false;
            p.setPlayHead (&head);
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, levelsFile));

            // Rendert `blocks` Blöcke ab ppq; MIDI im ersten Block (und optional im zweiten); liefert linken Kanal
            const auto play = [&] (double startPpq, int blocks, juce::MidiBuffer first, juce::MidiBuffer second = {},
                                   std::function<void (int)> beforeBlock = {})
            {
                std::vector<float> out;
                double ppq = startPpq;
                for (int b = 0; b < blocks; ++b)
                {
                    if (beforeBlock) beforeBlock (b);
                    head.ppq = ppq;
                    juce::AudioBuffer<float> buffer (2, kBlock);
                    auto midi = b == 0 ? first : (b == 1 ? second : juce::MidiBuffer {});
                    p.processBlock (buffer, midi);
                    for (int i = 0; i < kBlock; ++i)
                        out.push_back (buffer.getSample (0, i));
                    ppq += kBlock * head.bpm / 60.0 / kSr;
                }
                return out;
            };
            const auto firstSound = [] (const std::vector<float>& x)
            {
                for (size_t i = 0; i < x.size(); ++i)
                    if (std::abs (x[i]) > 1.0e-4f)
                        return (int) i;
                return -1;
            };
            const auto silence = [&]   // alle Pads los, ausklingen lassen
            {
                runBlock (p, note (60, false));
                runBlock (p, note (61, false));
                for (int i = 0; i < 40; ++i)
                    runBlock (p);
            };

            // Antippen im Fenster (Pad-Klick/Taste): kommt über keyboardState, im Block bei Sample 0
            const auto tapAt = [&] (int block, int noteNumber, bool on = true)
            {
                return [&p, block, noteNumber, on] (int b)
                {
                    if (b != block) return;
                    if (on) p.keyboardState.noteOn (1, noteNumber, 1.0f);
                    else    p.keyboardState.noteOff (1, noteNumber, 0.0f);
                };
            };

            // Transport läuft, Raster 1/4, Fenster-Klick mitten im Beat (ppq 0,5) -> Start bei Sample 12000 (ppq 1,0)
            p.setTapQuantize (dig::TapQuantize::quarter);
            head.playing = true;
            auto out = play (0.5, 30, {}, {}, tapAt (0, 60));
            logMessage (u8 ("    Fenster-Klick bei ppq 0,5, hörbar ab ") + juce::String (firstSound (out)) + u8 (" (Beat bei 12000)"));
            expectWithinAbsoluteError (firstSound (out), 12000, 2);
            silence();

            // Tap quantize wählbar – 1/16 wartet höchstens 1/16, 1/8 bis zur Achtel, „off“ sofort
            // ppq 0,65 = 75 ms nach 0,5 – mehr als die Toleranz „knapp zu spät“, also warten
            for (const auto& [q, expectedAt] : { std::pair { dig::TapQuantize::sixteenth, 2400 },   // ppq 0,65 -> 0,75
                                                 std::pair { dig::TapQuantize::eighth, 8400 },      // ppq 0,65 -> 1,0
                                                 std::pair { dig::TapQuantize::off, 0 } })
            {
                p.setTapQuantize (q);
                out = play (0.65, 30, {}, {}, tapAt (0, 60));
                expectWithinAbsoluteError (firstSound (out), expectedAt, 2, juce::String (expectedAt));
                if (q == dig::TapQuantize::sixteenth)
                    expect (firstSound (out) <= 6000, u8 ("höchstens eine 1/16 bei 120 BPM"));
                p.keyboardState.noteOff (1, 60, 0.0f);
                silence();
            }
            p.setTapQuantize (dig::TapQuantize::quarter);

            // knapp nach dem Beat getippt (ppq 1,05 = 25 ms) -> sofort, nicht erst beim nächsten Beat
            out = play (1.05, 30, {}, {}, tapAt (0, 60));
            expectEquals (firstSound (out), 0, u8 ("knapp zu spät spielt sofort"));
            p.keyboardState.noteOff (1, 60, 0.0f);
            silence();

            // Note aus der DAW mitten im Beat spielt sample-genau (kein Warten auf den Beat)
            out = play (0.5, 4, note (60, true, 100));
            logMessage (u8 ("    DAW-Note bei Sample 100 (ppq 0,5), hörbar ab ") + juce::String (firstSound (out)));
            expectWithinAbsoluteError (firstSound (out), 100, 1);
            expectEquals (p.getPendingPad(), -1);
            silence();
            // Achtel/Sechzehntel/Swing aus dem Clip: genau dort, wo sie liegen
            for (const auto& [startPpq, at] : { std::pair { 0.25, 0 }, std::pair { 0.75, 37 }, std::pair { 1.125, 511 } })
            {
                out = play (startPpq, 3, note (61, true, at));
                expectWithinAbsoluteError (firstSound (out), at, 1, juce::String (startPpq));
                silence();
            }

            // Wartet über mehrere Blöcke: nach dem ersten Block ist das Pad vorgemerkt
            {
                head.ppq = 2.25;
                p.keyboardState.noteOn (1, 61, 1.0f);
                juce::AudioBuffer<float> buffer (2, kBlock);
                juce::MidiBuffer midi;
                p.processBlock (buffer, midi);
                expectEquals (p.getPendingPad(), 1);
                expectEquals (p.getActivePad(), -1);
                expectEquals (peakOf (buffer), 0.0f);
                p.keyboardState.noteOff (1, 61, 0.0f);
            }
            silence();

            // MIDI genau auf dem Beat (Clip in der DAW) -> sofort, kein Versatz
            out = play (4.0, 4, note (60, true, 0));
            expectWithinAbsoluteError (firstSound (out), 0, 1);
            silence();

            // Transport steht -> sofort (Fenster und DAW)
            head.playing = false;
            out = play (0.5, 4, note (60, true, 100));
            expectWithinAbsoluteError (firstSound (out), 100, 1);
            silence();
            out = play (0.5, 4, {}, {}, tapAt (0, 60));
            expectWithinAbsoluteError (firstSound (out), 0, 1);
            p.keyboardState.noteOff (1, 60, 0.0f);
            silence();

            // GATE: Fenster-Klick vor dem Beat wieder losgelassen -> spielt gar nicht
            head.playing = true;
            {
                out = play (0.5, 40, {}, {}, [&] (int b) { tapAt (0, 60) (b); tapAt (0, 60, false) (b); });
                expectEquals (firstSound (out), -1);
                expectEquals (p.getPendingPad(), -1);
            }

            // GATE, Fenster-Pad wartet, DAW schickt Note-Off desselben Pads, dann Maus los
            // -> keine hängende Note (das Loslassen muss den wartenden Klick verwerfen)
            {
                out = play (0.5, 40, {}, note (61, false, 0), [&] (int b) { tapAt (0, 61) (b); tapAt (2, 61, false) (b); });
                expectEquals (firstSound (out), -1, u8 ("nach dem Beat still"));
                expectEquals (p.getPendingPad(), -1);
                expectEquals (p.getActivePad(), -1);
                silence();
            }

            // GATE mit kurzer DAW-Note (1/16 = 6000 Samples, hier 300) -> klingt, genau so lange
            {
                auto midi = note (60, true, 100);
                midi.addEvent (juce::MidiMessage::noteOff (1, 60), 400);
                out = play (0.5, 8, midi);
                expectWithinAbsoluteError (firstSound (out), 100, 1);
                expectEquals (p.getActivePad(), -1);
                silence();
            }

            // zwei DAW-Noten im selben Viertel -> beide (die zweite übernimmt bei ihrem Sample)
            {
                auto midi = note (60, true, 100);
                midi.addEvent (juce::MidiMessage::noteOn (1, 61, (juce::uint8) 100), 300);
                out = play (0.5, 2, midi);
                expectWithinAbsoluteError (firstSound (out), 100, 1);
                expectEquals (p.getActivePad(), 1);
                expectEquals (p.getPendingPad(), -1);
                silence();
            }

            // Tempo ändert sich, während ein Fenster-Klick wartet -> Start auf dem Beat im neuen Tempo
            const auto waitLoop = [&] (std::function<void (int, double&)> change)
            {
                std::vector<float> o;
                double ppq = 0.5;
                head.bpm = 120.0;
                for (int b = 0; b < 60; ++b)
                {
                    change (b, ppq);
                    if (b == 0) p.keyboardState.noteOn (1, 60, 1.0f);
                    head.ppq = ppq;
                    juce::AudioBuffer<float> buffer (2, kBlock);
                    juce::MidiBuffer none;
                    p.processBlock (buffer, none);
                    for (int i = 0; i < kBlock; ++i)
                        o.push_back (buffer.getSample (0, i));
                    ppq += kBlock * head.bpm / 60.0 / kSr;
                }
                p.keyboardState.noteOff (1, 60, 0.0f);
                head.bpm = 120.0;
                return o;
            };
            {
                out = waitLoop ([&] (int b, double&) { if (b == 1) head.bpm = 60.0; });
                const double expected = kBlock + (1.0 - 0.5 - kBlock * 2.0 / kSr) * kSr;   // Rest-Beat bei 60 BPM
                logMessage (u8 ("    Tempo 120 -> 60 während Warten: hörbar ab ") + juce::String (firstSound (out))
                            + u8 (" (Beat bei ") + juce::String (expected, 0) + ")");
                expectWithinAbsoluteError ((double) firstSound (out), expected, 2.0);
                silence();
                // Sprung (Locate/Loop) während Warten: nächster Beat ab der neuen Position
                out = waitLoop ([&] (int b, double& ppq) { if (b == 1) ppq = 3.9; });
                expectWithinAbsoluteError ((double) firstSound (out), kBlock + 0.1 * 24000.0, 2.0);
                silence();
            }

            // Fenster-Note-Off und DAW-Note-On desselben Pads am selben Sample -> Note-Off zuerst,
            // die DAW-Note klingt (vorher: an und im selben Sample wieder aus)
            head.playing = false;
            out = play (0.5, 3, {}, note (60, true, 0), [&] (int b) { tapAt (0, 60) (b); tapAt (1, 60, false) (b); });
            expectEquals (p.getActivePad(), 0, u8 ("DAW-Note klingt nach dem Fenster-Loslassen"));
            head.playing = true;
            silence();

            // Host meldet „spielt“, aber ppq steht (Vorlauf/Count-in) -> spätestens 2 Beats + 1 Block
            {
                std::vector<float> o;
                head.ppq = 0.5;
                for (int b = 0; b < 100; ++b)
                {
                    if (b == 0) p.keyboardState.noteOn (1, 60, 1.0f);
                    juce::AudioBuffer<float> buffer (2, kBlock);
                    juce::MidiBuffer none;
                    p.processBlock (buffer, none);
                    for (int i = 0; i < kBlock; ++i)
                        o.push_back (buffer.getSample (0, i));
                }
                p.keyboardState.noteOff (1, 60, 0.0f);
                logMessage (u8 ("    ppq steht: hörbar ab ") + juce::String (firstSound (o)) + u8 (" (Grenze 48512)"));
                expectWithinAbsoluteError (firstSound (o), 2 * 24000 + kBlock, 2);
                expectEquals (p.getPendingPad(), -1);
                silence();
            }

            // Transport hält an, während ein Pad wartet -> spielt sofort im nächsten Block
            out = play (0.5, 4, {}, {}, [&] (int b) { head.playing = b == 0; tapAt (0, 60) (b); });
            expectWithinAbsoluteError (firstSound (out), kBlock, 1);
            p.keyboardState.noteOff (1, 60, 0.0f);
            head.playing = true;
            silence();

            // LOOP ohne GATE: dasselbe Pad nochmal antippen stoppt sofort (nicht erst auf dem Beat)
            p.setGateOn (false);
            runBlock (p);
            play (1.0, 4, note (60, true, 0));
            expectEquals (p.getActivePad(), 0);
            play (1.5, 2, note (60, true, 10));
            expectEquals (p.getActivePad(), -1);
            expectEquals (p.getPendingPad(), -1);
            p.setGateOn (true);
            p.setPlayHead (nullptr);
        }

        beginTest (u8 ("SYNC: Platte folgt dem DAW-Tempo (Tonhöhe bleibt), halb/doppelt, manuelles Tempo, Speichern"));
        {
            DigAudioProcessor p;
            FakePlayHead head;
            head.playing = false;
            head.bpm = 120.0;
            p.prepareToPlay (kSr, kBlock);
            expect (loadAndActivate (p, drumFile));
            const double rec = p.getRecordBpm();
            expectWithinAbsoluteError (rec, 100.0, 1.0, u8 ("erkanntes Tempo"));
            expectEquals (p.getSyncRatio(), 1.0);
            expectWithinAbsoluteError (p.getTargetBpm(), rec, 1.0e-9);

            p.setPlayHead (&head);
            runBlock (p);
            expect (p.isSyncedToHost());
            expectWithinAbsoluteError (p.getSyncRatio(), 120.0 / rec, 1.0e-6);
            expectWithinAbsoluteError (p.getTargetBpm(), 120.0, 1.0e-9);
            head.bpm = 200.0;  runBlock (p);
            expectWithinAbsoluteError (p.getSyncRatio(), 100.0 / rec, 1.0e-6, u8 ("200 = doppelt so schnell -> gleich"));
            head.bpm = 75.0;   runBlock (p);
            expectWithinAbsoluteError (p.getSyncRatio(), 75.0 / rec, 1.0e-6);
            p.setPlayHead (nullptr);
            runBlock (p);
            expect (! p.isSyncedToHost());
            expectEquals (p.getSyncRatio(), 1.0);

            // Manuelles Tempo (Standalone): Grenzen, 0 = Original
            p.setManualBpm (500.0);  expectEquals (p.getManualBpm(), 240.0);
            p.setManualBpm (10.0);   expectEquals (p.getManualBpm(), 40.0);
            p.setManualBpm (-1.0);   expectEquals (p.getManualBpm(), 0.0);
            p.setManualBpm (125.0);  runBlock (p);
            expectWithinAbsoluteError (p.getSyncRatio(), 125.0 / rec, 1.0e-6, u8 ("manuell: keine Halb/Doppelt-Faltung"));
            expectWithinAbsoluteError (p.getTargetBpm(), 125.0, 1.0e-9);

            // Schalter SYNC aus: in der DAW Original- bzw. manuelles Tempo; an: wieder DAW
            head.bpm = 120.0;
            p.setManualBpm (0.0);
            p.setPlayHead (&head);
            expect (p.isSyncOn(), u8 ("Standard: an"));
            p.setSyncOn (false);
            runBlock (p);
            expect (! p.isSyncedToHost() && p.getHostBpm() > 0.0);
            expectEquals (p.getSyncRatio(), 1.0);
            expectWithinAbsoluteError (p.getTargetBpm(), rec, 1.0e-9);
            p.setManualBpm (110.0);
            runBlock (p);
            expectWithinAbsoluteError (p.getSyncRatio(), 110.0 / rec, 1.0e-6);

            // Antippen bei laufendem Transport: ohne SYNC sofort, mit SYNC wartet es auf das Raster
            head.playing = true;
            head.ppq = 0.6;
            p.setTapQuantize (dig::TapQuantize::quarter);
            p.keyboardState.noteOn (1, dig::noteForPad (0), 1.0f);
            runBlock (p);
            expectEquals (p.getPendingPad(), -1, u8 ("ohne SYNC sofort"));
            p.keyboardState.noteOff (1, dig::noteForPad (0), 0.0f);
            runBlock (p);
            p.setSyncOn (true);
            p.keyboardState.noteOn (1, dig::noteForPad (0), 1.0f);
            runBlock (p);
            expectEquals (p.getPendingPad(), 0, u8 ("mit SYNC wartet das Pad auf den Beat"));
            p.keyboardState.noteOff (1, dig::noteForPad (0), 0.0f);
            head.playing = false;
            head.ppq.reset();
            for (int i = 0; i < 20; ++i)
                runBlock (p);
            expectWithinAbsoluteError (p.getSyncRatio(), 120.0 / rec, 1.0e-6);

            // Speichern: aus bleibt aus; Projekte ohne den Wert folgen der DAW
            {
                p.setSyncOn (false);
                juce::MemoryBlock saved;
                p.getStateInformation (saved);
                DigAudioProcessor q;
                q.setStateInformation (saved.getData(), (int) saved.getSize());
                expect (! q.isSyncOn(), u8 ("SYNC aus wird gespeichert"));
                p.setSyncOn (true);
            }
            p.setPlayHead (nullptr);
            p.setManualBpm (125.0);
            runBlock (p);

            // Hörbar: TRIG-Durchlauf von Pad 1 bei DAW 120 BPM ist um den Faktor kürzer
            const auto playedSamples = [&] (double hostBpm)
            {
                DigAudioProcessor q;
                FakePlayHead h;
                h.bpm = hostBpm;
                h.playing = false;
                if (hostBpm > 0.0)
                    q.setPlayHead (&h);
                q.prepareToPlay (kSr, kBlock);
                q.setPlayMode (dig::PlayMode::trig);
                q.setGateOn (false);
                expect (loadAndActivate (q, drumFile));
                juce::AudioBuffer<float> buffer (2, kBlock);
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
                int lastLoud = 0;
                for (int b = 0; b < 3000; ++b)
                {
                    q.processBlock (buffer, midi);
                    midi.clear();
                    if (buffer.getMagnitude (0, kBlock) > 1.0e-4f)
                        lastLoud = (b + 1) * kBlock;
                    if (b * kBlock > lastLoud + (int) kSr)
                        break;
                }
                q.setPlayHead (nullptr);
                return lastLoud;
            };
            const int plain = playedSamples (0.0), synced = playedSamples (120.0);
            logMessage (u8 ("    Pad 1: ") + juce::String (plain) + u8 (" Samples, mit DAW 120 BPM ") + juce::String (synced));
            expectWithinAbsoluteError ((double) synced / plain, rec / 120.0, 0.015);

            // Projekt speichern / öffnen: manuelles Tempo bleibt
            p.setManualBpm (133.0);
            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (restored.getManualBpm(), 133.0);
            p.setManualBpm (0.0);
            p.getStateInformation (state);
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (restored.getManualBpm(), 0.0);

            // Tap quantize wird gespeichert; alte Projekte ohne Wert -> 1/16 (Standard)
            p.setTapQuantize (dig::TapQuantize::sixteenth);
            p.getStateInformation (state);
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expect (restored.getTapQuantize() == dig::TapQuantize::sixteenth);
            p.setTapQuantize (dig::TapQuantize::quarter);
            if (auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()))
            {
                expect (xml->hasAttribute ("tapQuantize"));
                xml->removeAttribute ("tapQuantize");
                juce::MemoryBlock old;
                juce::AudioProcessor::copyXmlToBinary (*xml, old);
                restored.setStateInformation (old.getData(), (int) old.getSize());
                expect (restored.getTapQuantize() == dig::TapQuantize::sixteenth, u8 ("ohne Wert -> 1/16"));
            }
            else
                expect (false, "Zustand nicht lesbar");
        }

        beginTest (u8 ("SYNC im Fenster: BPM-Zahl, −/+, Ziehen, Doppelklick = Original, Hinweis mit DAW-Tempo"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& field = editor->getBpmField();

            // Ohne Platte: nichts einstellbar
            editor->refreshFromProcessor();
            expect (! field.isEditable());
            expectEquals (field.getValueText(), u8 ("–"));
            expect (! editor->getBpmMinusButton().isVisible());

            expect (loadAndActivate (p, drumFile));
            editor->refreshFromProcessor();
            const int rec = juce::roundToInt (p.getRecordBpm());
            expect (field.isEditable());
            expect (editor->getBpmMinusButton().isVisible() && editor->getBpmPlusButton().isVisible());
            expectEquals (editor->getTempoStatusText(), juce::String ("original tempo"));

            editor->getBpmPlusButton().onClick();
            expectEquals (p.getManualBpm(), (double) rec + 1.0);
            editor->getBpmMinusButton().onClick();
            editor->getBpmMinusButton().onClick();
            expectEquals (p.getManualBpm(), (double) rec - 1.0);
            expectEquals (field.getValueText(), juce::String (rec - 1));
            expect (editor->getTempoStatusText().startsWith ("Original "), editor->getTempoStatusText());

            field.onDragSteps (10);   // wie Ziehen nach oben
            expectEquals (p.getManualBpm(), (double) rec + 9.0);
            field.onReset();          // Doppelklick
            expectEquals (p.getManualBpm(), 0.0);
            expectEquals (editor->getTempoStatusText(), juce::String ("original tempo"));

            // Echte Mausgesten auf dem Feld
            {
                const auto centre = field.getLocalBounds().getCentre().toFloat();
                const auto mouse = juce::Desktop::getInstance().getMainMouseSource();
                const auto event = [&] (juce::Point<float> pos, int clicks)
                {
                    return juce::MouseEvent (mouse, pos, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &field, &field, juce::Time::getCurrentTime(), centre, juce::Time::getCurrentTime(),
                                             clicks, false);
                };
                field.mouseDown (event (centre, 1));
                field.mouseDrag (event (centre.translated (0.0f, -20.0f), 1));   // 20 px hoch = +5
                expectEquals (p.getManualBpm(), (double) rec + 5.0);
                field.mouseDrag (event (centre.translated (0.0f, 8.0f), 1));     // zurück + 2 tiefer = −2
                expectEquals (p.getManualBpm(), (double) rec - 2.0);
                field.mouseDoubleClick (event (centre, 2));
                expectEquals (p.getManualBpm(), 0.0);
            }

            // Mit DAW-Tempo: Zahl kommt vom Host, nicht einstellbar, Hinweis SYNC
            FakePlayHead head;
            head.bpm = 97.0;
            p.setPlayHead (&head);
            runBlock (p);
            editor->refreshFromProcessor();
            expectEquals (field.getValueText(), juce::String ("97"));
            expect (! field.isEditable());
            expect (! editor->getBpmPlusButton().isVisible());
            expectEquals (editor->getTempoStatusText(), u8 ("SYNC · DAW TEMPO"));   // U2d: kurz, Satz im Tooltip
            expect (editor->getBpmField().getTooltip().contains ("in time with your DAW"));
            editor->nudgeBpm (3);
            expectEquals (p.getManualBpm(), 0.0, u8 ("mit DAW-Tempo bleibt das manuelle Tempo unberührt"));

            // SYNC-Knopf: aus -> Tempo der Platte, einstellbar; ohne DAW-Tempo gesperrt
            auto& sync = editor->getSyncButton();
            expect (sync.isEnabled() && sync.getToggleState());
            sync.onClick();
            runBlock (p);
            editor->refreshFromProcessor();
            expect (! p.isSyncOn() && ! sync.getToggleState());
            expectEquals (field.getValueText().getIntValue(), rec);
            expectEquals (editor->getTempoStatusText(), juce::String ("original tempo"));
            expect (field.isEditable() && editor->getBpmPlusButton().isVisible());
            sync.onClick();
            editor->refreshFromProcessor();
            expectEquals (field.getValueText(), juce::String ("97"));
            p.setPlayHead (nullptr);
            runBlock (p);
            editor->refreshFromProcessor();
            expect (! sync.isEnabled());
            p.setPlayHead (nullptr);
        }

        beginTest (u8 ("Fenster: PICK, Würfel am Pad, ½ / 2x und „pad N“"));
        {
            DigAudioProcessor p;
            p.prepareToPlay (kSr, kBlock);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;

            editor->refreshFromProcessor();
            expect (! editor->getPickButton().isEnabled(), u8 ("ohne Datei kein PICK"));
            expect (! editor->getHalfButton().isEnabled() && ! editor->getDoubleButton().isEnabled());
            expect (! editor->getPad (0).getDiceButton().isVisible());

            expect (loadAndActivate (p, drumFile));
            editor->refreshFromProcessor();
            expect (editor->getPickButton().isEnabled());
            expect (editor->getPad (0).getDiceButton().isVisible());
            expectEquals (editor->getSelectedPadText(), juce::String ("pad 1"));

            const auto oldText = editor->getPad (4).getChopText();
            editor->getPad (4).getDiceButton().onClick();
            editor->refreshFromProcessor();   // im Plugin macht das der Timer der Oberfläche
            expect (editor->getPad (4).getDiceButton().isFilled(), u8 ("Würfel zeigt: andere Stelle aktiv"));
            expect (editor->getPad (4).getChopText() != oldText, editor->getPad (4).getChopText());
            expectEquals (editor->getSelectedPadText(), juce::String ("pad 5"));
            editor->getPad (4).getDiceButton().onClick();
            editor->refreshFromProcessor();
            expect (! editor->getPad (4).getDiceButton().isFilled());
            expectEquals (editor->getPad (4).getChopText(), oldText);

            runBlock (p, note (60, true));
            runBlock (p, note (60, false));
            editor->refreshFromProcessor();
            expectEquals (editor->getSelectedPadText(), juce::String ("pad 1"));
            const int bars = p.getRecordStatus().chopBars[0];
            expect (editor->getHalfButton().isEnabled() == (bars > 1));
            editor->getDoubleButton().onClick();
            expectEquals (p.getRecordStatus().chopBars[0], bars * 2);
            expect (editor->getPad (0).getChopText().startsWith (juce::String (bars * 2) + " bars"), editor->getPad (0).getChopText());

            const auto beforePick = editor->getPad (2).getChopText() + editor->getPad (3).getChopText();
            editor->getPickButton().onClick();
            expect (editor->getPad (2).getChopText() + editor->getPad (3).getChopText() != beforePick);
        }
    }
};

static ProcessorTests processorTests;
