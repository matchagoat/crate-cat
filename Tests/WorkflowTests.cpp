#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Core/Crate.h"
#include "Core/Take.h"
#include "TestHelpers.h"
#include <limits>

// Crates, Settings, Leertaste, SEQ, Hinweise
using testing::u8;

namespace
{
    constexpr double kPi2 = 6.283185307179586;

    juce::File writeSong (testing::TempDir& tmp, const juce::String& name, double hz)
    {
        const auto file = tmp.file (name);
        testing::writeWav (file, 44100.0, 44100 * 12, 2, [hz] (int i, int)
        {
            const float beat = (i % 22050) < 2000 ? 0.6f * (float) std::exp (-(double) (i % 22050) / 400.0) : 0.0f;
            return beat + 0.2f * (float) std::sin (kPi2 * hz * (double) i / 44100.0);
        });
        return file;
    }

    void setParam (DigAudioProcessor& p, const juce::String& id, float value)
    {
        auto* param = p.parameters.getParameter (id);
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }

    void pumpAudio (DigAudioProcessor& p)
    {
        juce::AudioBuffer<float> b (2, 512);
        juce::MidiBuffer m;
        p.processBlock (b, m);
    }
}

class CrateCoreTests final : public juce::UnitTest
{
public:
    CrateCoreTests() : juce::UnitTest ("Crate", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("keep rein/raus, neue oben, jede Platte nur einmal, Zeile"));
        dig::Crate c;
        expect (! c.add ({}), u8 ("ohne Pfad: nichts"));
        expect (c.toggle ({ "/a.wav", "A", 85.0, "A#", 120.0 }));
        expect (c.toggle ({ "/b.wav", "B", 0.0, "", 60.0 }));
        expectEquals ((int) c.size(), 2);
        expectEquals (juce::String (c.entries()[0].path), juce::String ("/b.wav"), u8 ("neue oben"));
        expect (c.add ({ "/a.wav", "A neu", 86.0, "A#m", 120.0 }), u8 ("schon drin: auffrischen"));
        expectEquals ((int) c.size(), 2);
        expectEquals (juce::String (c.entries()[1].title), juce::String ("A neu"), u8 ("Position bleibt"));
        expectEquals (juce::String::fromUTF8 (dig::crateLine (c.entries()[1]).c_str()), juce::String::fromUTF8 ("A neu · 86 BPM · ≈A#m"));
        expectEquals (juce::String::fromUTF8 (dig::crateLine (c.entries()[0]).c_str()), juce::String ("B"));
        {
            dig::CrateEntry bad { "/x/Kaputt.wav", "", std::numeric_limits<double>::infinity(), "", 0.0 };
            expectEquals (juce::String::fromUTF8 (dig::crateLine (bad).c_str()), juce::String ("Kaputt"), u8 ("BPM inf aus dem Projekt"));
            bad.bpm = std::numeric_limits<double>::quiet_NaN();
            expectEquals (juce::String::fromUTF8 (dig::crateLine (bad).c_str()), juce::String ("Kaputt"));
        }
        expect (! c.toggle ({ "/a.wav", "A", 85.0, "A#", 120.0 }), u8 ("nochmal keep = raus"));
        expect (! c.contains ("/a.wav") && c.contains ("/b.wav"));
        expect (! c.remove ("/x.wav"));
        for (int i = 0; i < 600; ++i)
            c.add ({ "/f" + std::to_string (i), "", 0.0, "", 0.0 });
        expectEquals ((int) c.size(), (int) dig::Crate::kMaxEntries, u8 ("höchstens 500"));

        beginTest (u8 ("Crate-Zeile ohne Ordner, lange Titel gekürzt, BPM/Key immer sichtbar"));
        {
            const auto line = [] (const dig::CrateEntry& e) { return juce::String::fromUTF8 (dig::crateLine (e).c_str()); };
            expectEquals (line ({ "/Users/x/Music/Sehr langer Ordner/Soul Agent.wav", "", 0.0, "", 0.0 }), juce::String ("Soul Agent"));
            expectEquals (line ({ "C:\\Musik\\Ordner\\b.m4a", "", 92.0, "", 0.0 }), juce::String::fromUTF8 ("b · 92 BPM"));
            const std::string exact (dig::kCrateTitleChars, 'x');
            expectEquals (line ({ "/a.wav", exact, 0.0, "", 0.0 }), juce::String (exact), u8 ("genau 48: nicht kürzen"));
            std::string longTitle;
            for (int i = 0; i < 20; ++i)
                longTitle += "Ä Wörd ";   // Umlaute: nie mitten im Zeichen schneiden
            const auto l = line ({ "/a.wav", longTitle, 92.0, "Am", 0.0 });
            expect (l.length() <= 64, juce::String (l.length()) + " " + l);
            expect (l.endsWith (juce::String::fromUTF8 ("… · 92 BPM · ≈Am")), l);
            expect (l.startsWith (juce::String::fromUTF8 ("Ä Wörd Ä")), l);
        }

        beginTest (u8 ("gleiche Platte unter anderem Pfad – kein Doppel, Pfad zieht nach"));
        {
            // Test-Regel: gleicher Dateiname-Stamm = gleiche Platte (im Plugin: gleiche YouTube-ID im Crate-Cat-Cache)
            const dig::SameRecord same = [] (const std::string& a, const std::string& b)
            {
                const auto stem = [] (const std::string& p) { return p.substr (p.rfind ('/') + 1, p.rfind ('.') - p.rfind ('/') - 1); };
                return stem (a) == stem (b);
            };
            dig::Crate d;
            d.add ({ "/mac/ID1.m4a", "A", 90.0, "Am", 60.0 });
            d.add ({ "/x.wav", "X", 0.0, "", 1.0 });
            d.add ({ "/win/ID1.m4a", "A alt", 0.0, "", 60.0 });   // Altlast: Doppel aus der Zeit vor D4
            expect (! d.contains ("/own/ID1.flac") && d.contains ("/own/ID1.flac", same));
            expect (d.adoptPath ("/own/ID1.flac", same), u8 ("Pfad nachgezogen"));
            expectEquals ((int) d.size(), 2, u8 ("Doppel zusammengelegt"));
            expect (d.contains ("/own/ID1.flac"));
            expect (! d.adoptPath ("/own/ID1.flac", same), u8 ("zweites Mal: nichts zu tun"));
            expect (! d.adoptPath ("/y.wav", same));
            expect (! d.toggle ({ "/other/ID1.wav", "A", 0.0, "", 0.0 }, same), u8 ("toggle entfernt statt doppelt"));
            expectEquals ((int) d.size(), 1);
            expect (d.toggle ({ "/other/ID1.wav", "A", 0.0, "", 0.0 }, same) && d.size() == 2);
        }
    }
};

static CrateCoreTests crateCoreTests;

class CratePluginTests final : public juce::UnitTest
{
public:
    CratePluginTests() : juce::UnitTest ("Crate im Plugin", "DIG") {}

    void runTest() override
    {
        testing::TempDir tmp;
        const auto songA = writeSong (tmp, "Soul Agent.wav", 220.0);
        const auto songB = writeSong (tmp, "Zweite Platte.wav", 330.0);

        beginTest (u8 ("keep merkt die Platte, Projekt speichern + öffnen stellt die Crate wieder her"));
        juce::MemoryBlock saved;
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            expect (! p.toggleKeepCurrentRecord(), u8 ("ohne Platte: nichts"));
            expectEquals ((int) p.getCrateEntries().size(), 0);

            p.loadFile (songA);
            expect (p.waitForLoadToFinish (20000));
            const int v0 = p.getCrateVersion();
            expect (p.toggleKeepCurrentRecord() && p.isCurrentRecordKept());
            expect (p.getCrateVersion() != v0, u8 ("Änderung sichtbar"));
            const auto entries = p.getCrateEntries();
            expectEquals ((int) entries.size(), 1);
            if (! entries.empty())
            {
                expectEquals (juce::String (entries[0].title), juce::String ("Soul Agent"));
                expect (entries[0].bpm > 100.0 && entries[0].bpm < 140.0, juce::String (entries[0].bpm));
                expect (entries[0].lengthSeconds > 11.9);
            }
            p.loadFile (songB);
            expect (p.waitForLoadToFinish (20000));
            expect (! p.isCurrentRecordKept(), u8 ("andere Platte: nicht behalten"));
            p.toggleKeepCurrentRecord();
            expectEquals ((int) p.getCrateEntries().size(), 2);
            p.getStateInformation (saved);
        }
        {
            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.prepareToPlay (44100.0, 512);
            q.setStateInformation (saved.getData(), (int) saved.getSize());
            expect (q.waitForLoadToFinish (20000));
            const auto entries = q.getCrateEntries();
            expectEquals ((int) entries.size(), 2, u8 ("Crate aus dem Projekt"));
            if (entries.size() == 2)
            {
                expectEquals (juce::String (entries[0].title), juce::String ("Zweite Platte"), u8 ("Reihenfolge bleibt"));
                expectEquals (juce::String (entries[1].title), juce::String ("Soul Agent"));
            }
            expect (q.isCurrentRecordKept(), u8 ("geöffnete Platte ist behalten"));

            // Projekt ohne Crate (alt) -> Crate leer
            DigAudioProcessor fresh;
            juce::MemoryBlock empty;
            fresh.getStateInformation (empty);
            q.setStateInformation (empty.getData(), (int) empty.getSize());
            expectEquals ((int) q.getCrateEntries().size(), 0, u8 ("Projekt ohne Crate"));
        }

        beginTest (u8 ("Fenster: ☆ keep / ★ kept, CRATE n, Menü lädt und entfernt"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            expect (! editor->getKeepButton().isEnabled() && ! editor->getCrateButton().isEnabled(), u8 ("ohne Platte aus"));
            expectEquals (editor->getCrateButton().getButtonText(), juce::String ("CRATE 0"));

            p.loadFile (songA);
            expect (p.waitForLoadToFinish (20000));
            pumpAudio (p);
            editor->refreshFromProcessor();
            expect (editor->getKeepButton().isEnabled());
            editor->getKeepButton().onClick();   // wie ein Klick (triggerClick wäre asynchron)
            editor->refreshFromProcessor();
            expect (p.isCurrentRecordKept(), u8 ("Klick auf keep"));
            expectEquals (editor->getKeepButton().getButtonText(), juce::String::fromUTF8 ("★"));
            expect (editor->getKeepButton().getToggleState());
            expectEquals (editor->getCrateButton().getButtonText(), juce::String ("CRATE 1"));

            p.loadFile (songB);
            expect (p.waitForLoadToFinish (20000));
            editor->refreshFromProcessor();
            expectEquals (editor->getKeepButton().getButtonText(), juce::String::fromUTF8 ("☆"));
            const auto menu = editor->buildCrateMenu();
            int items = 0;
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                items += it.getItem().itemID == 1 ? 1 : 0;
            expectEquals (items, 1, u8 ("Eintrag zum Laden"));
            editor->chooseCrateItem (1);   // Soul Agent laden
            expect (p.waitForLoadToFinish (20000));
            expectEquals (p.getRecordStatus().fileName, juce::String ("Soul Agent.wav"), u8 ("Crate lädt die Platte"));
            editor->refreshFromProcessor();
            expectEquals (editor->getKeepButton().getButtonText(), juce::String::fromUTF8 ("★"));
            {
                // Klick auf die geladene (abgehakte) Platte lädt nicht neu – gezogene Chops bleiben
                const auto before = p.getRecordStatus();
                const int64_t wanted = before.chopStartFrame[2] + (int64_t) (0.5 * before.sampleRate);
                expect (p.moveChop (2, wanted), u8 ("Chop verschoben"));
                const auto moved = p.getRecordStatus();
                expect (moved.chopStartFrame[2] != before.chopStartFrame[2]);
                editor->chooseCrateItem (1);
                expect (p.waitForLoadToFinish (20000));
                const auto after = p.getRecordStatus();
                expectEquals (after.chopVersion, moved.chopVersion, u8 ("Chops unverändert"));
                expect (after.chopStartFrame[2] == moved.chopStartFrame[2], u8 ("Chop-Start unverändert"));
                expect (after.recordId == moved.recordId, u8 ("nicht neu geladen"));
            }
            editor->chooseCrateItem (DigAudioProcessorEditor::kCrateRemoveBase + 0);
            editor->refreshFromProcessor();
            expectEquals ((int) p.getCrateEntries().size(), 0, u8 ("entfernt"));
            expectEquals (editor->getCrateButton().getButtonText(), juce::String ("CRATE 0"));
            expectEquals (editor->getKeepButton().getButtonText(), juce::String::fromUTF8 ("☆"));
        }

        beginTest (u8 ("Crate aus einem Projekt vom anderen Rechner – ★ an, Pfad zieht nach, kein Doppel"));
        {
            struct ScopedCache
            {
                explicit ScopedCache (const juce::File& dir) { dig::fetch::RecordFetcher::cacheDirectory = dir; }
                ~ScopedCache() { dig::fetch::RecordFetcher::cacheDirectory = juce::File(); }
            } cacheScope (tmp.file ("Records"));
            const auto own = dig::fetch::RecordFetcher::getCacheDirectory().getChildFile ("iEYFVWqG0a1/Heads.wav");
            own.getParentDirectory().createDirectory();
            expect (songA.copyFileTo (own));
            juce::MemoryBlock project;
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (44100.0, 512);
                p.loadFile (own);
                expect (p.waitForLoadToFinish (20000));
                p.toggleKeepCurrentRecord();
                p.getStateInformation (project);
            }
            // Projekt „vom Mac“: Eintrag mit fremdem Pfad und anderer Endung, dazu ein Doppel aus der Zeit vor D4
            auto xml = juce::AudioProcessor::getXmlFromBinary (project.getData(), (int) project.getSize());
            expect (xml != nullptr);
            if (xml == nullptr)
                return;
            auto* crateXml = xml->getChildByName ("CRATE");
            expect (crateXml != nullptr && crateXml->getNumChildElements() == 1);
            if (crateXml == nullptr || crateXml->getNumChildElements() != 1)
                return;
            auto* entry = crateXml->getChildElement (0);
            entry->setAttribute ("path", "/Users/x/Library/Caches/Crate Cat/Records/iEYFVWqG0a1/Heads.m4a");
            auto* twin = new juce::XmlElement (*entry);
            twin->setAttribute ("path", "/c/Users/x/AppData/Local/Crate Cat/Cache/Records/iEYFVWqG0a1/Heads.m4a");
            crateXml->addChildElement (twin);
            juce::MemoryBlock foreign;
            juce::AudioProcessor::copyXmlToBinary (*xml, foreign);

            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.prepareToPlay (44100.0, 512);
            q.setStateInformation (foreign.getData(), (int) foreign.getSize());
            expect (q.waitForLoadToFinish (20000));
            auto entries = q.getCrateEntries();
            expectEquals ((int) entries.size(), 1, u8 ("Doppel zusammengelegt"));
            if (entries.size() == 1)
                expectEquals (juce::String::fromUTF8 (entries[0].path.c_str()), own.getFullPathName(), u8 ("Pfad nachgezogen"));
            expect (q.isCurrentRecordKept(), u8 ("★ an"));
            expect (! q.toggleKeepCurrentRecord(), u8 ("★-Klick entfernt"));
            expectEquals ((int) q.getCrateEntries().size(), 0, u8 ("statt doppelt anzulegen"));
        }

        beginTest (u8 ("aus dem Cache geräumte Crate-Platte ist wählbar und bietet RE-DIG an"));
        {
            struct ScopedCache
            {
                explicit ScopedCache (const juce::File& dir) { dig::fetch::RecordFetcher::cacheDirectory = dir; }
                ~ScopedCache() { dig::fetch::RecordFetcher::cacheDirectory = juce::File(); }
            } cacheScope (tmp.file ("q1").getChildFile ("Records"));
            const auto cached = dig::fetch::RecordFetcher::getCacheDirectory().getChildFile ("iEYFVWqG0a2/Heads.wav");
            cached.getParentDirectory().createDirectory();
            expect (songA.copyFileTo (cached));
            const auto mine = tmp.file ("Eigene.wav");
            expect (songB.copyFileTo (mine));

            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            for (const auto& f : { cached, mine })
            {
                p.loadFile (f);
                expect (p.waitForLoadToFinish (20000));
                p.toggleKeepCurrentRecord();
            }
            p.loadFile (songB);
            expect (p.waitForLoadToFinish (20000));
            expect (cached.getParentDirectory().deleteRecursively() && mine.deleteFile());

            // Reihenfolge: neue oben -> 1 = Eigene (fehlt, grau), 2 = Cache-Platte (wählbar, RE-DIG)
            const auto menu = editor->buildCrateMenu();
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
            {
                const auto& item = it.getItem();
                if (item.itemID == 1)
                    expect (! item.isEnabled && item.text.endsWith ("(file missing)"), item.text);
                if (item.itemID == 2)
                    expect (item.isEnabled && item.text.endsWith (juce::String::fromUTF8 ("(removed from cache – RE-DIG)")), item.text);
            }
            editor->chooseCrateItem (1);   // eigene fehlende Datei: nichts
            expect (p.waitForLoadToFinish (20000));
            expect (p.getRecordStatus().missingPath.isEmpty() && p.getRecordStatus().fileName == "Zweite Platte.wav");
            editor->chooseCrateItem (2);
            expect (p.waitForLoadToFinish (20000));
            pumpAudio (p);
            editor->refreshFromProcessor();
            expectEquals (p.getRecordStatus().missingPath, cached.getFullPathName());
            expect (editor->getInfoLine().contains ("missing"), editor->getInfoLine());
            expect (editor->getRedigButton().isVisible(), u8 ("RE-DIG-Knopf"));
        }
        beginTest (u8 ("★-Zustand nur bei Änderung neu prüfen – 200 Cache-Einträge, Refresh ohne Vergleiche"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.loadFile (songA);
            expect (p.waitForLoadToFinish (20000));
            juce::MemoryBlock project;
            p.getStateInformation (project);
            auto xml = juce::AudioProcessor::getXmlFromBinary (project.getData(), (int) project.getSize());
            expect (xml != nullptr);
            if (xml == nullptr)
                return;
            auto* crateXml = xml->getChildByName ("CRATE");
            if (crateXml == nullptr)
                crateXml = xml->createNewChildElement ("CRATE");
            for (int i = 0; i < 200; ++i)
            {
                auto* e = crateXml->createNewChildElement ("ENTRY");
                e->setAttribute ("path", "/Users/x/Library/Caches/Crate Cat/Records/vid" + juce::String (100000 + i) + "/a.m4a");
                e->setAttribute ("title", "R" + juce::String (i));
            }
            juce::MemoryBlock withCrate;
            juce::AudioProcessor::copyXmlToBinary (*xml, withCrate);
            p.setStateInformation (withCrate.getData(), (int) withCrate.getSize());
            expect (p.waitForLoadToFinish (20000));
            expectEquals ((int) p.getCrateEntries().size(), 200);

            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            DigAudioProcessor::sameRecordChecksForTests = 0;
            const auto start = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < 10; ++i)
                editor->refreshFromProcessor();
            expectEquals (DigAudioProcessor::sameRecordChecksForTests.load(), 0, u8 ("10 Refreshes ohne Änderung: keine Vergleiche"));
            expect (juce::Time::getMillisecondCounterHiRes() - start < 500.0, u8 ("schnell"));
            expectEquals (editor->getKeepButton().getButtonText(), juce::String::fromUTF8 ("☆"));
            p.toggleKeepCurrentRecord();
            editor->refreshFromProcessor();
            expect (DigAudioProcessor::sameRecordChecksForTests.load() > 0, u8 ("Crate geändert: neu geprüft"));
            expectEquals (editor->getKeepButton().getButtonText(), juce::String::fromUTF8 ("★"));
        }
    }
};

static CratePluginTests cratePluginTests;

// Settings + Leertaste
class SettingsTests final : public juce::UnitTest
{
public:
    SettingsTests() : juce::UnitTest ("Settings", "DIG") {}

    static bool sameChops (const dig::ChopSet& a, const dig::ChopSet& b)
    {
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].start != b[i].start || a[i].length != b[i].length)
                return false;
        return true;
    }

    static dig::ChopSet statusChops (const DigAudioProcessor& p)
    {
        const auto s = p.getRecordStatus();
        dig::ChopSet c {};
        for (size_t i = 0; i < c.size(); ++i)
            c[i] = { s.chopStartFrame[i], s.chopEndFrame[i] - s.chopStartFrame[i], s.chopBars[i] };
        return c;
    }

    void runTest() override
    {
        testing::TempDir tmp;
        const auto savedOverride = AppSettings::fileOverride;
        AppSettings::fileOverride = tmp.file ("Settings.xml");

        beginTest (u8 ("Datei: Voreinstellung ohne Datei, speichern + laden, kaputte Datei"));
        {
            const auto def = AppSettings::load();
            expect (def.spaceBar == AppSettings::SpaceBar::stop && def.padEngine == AppSettings::PadEngine::high && ! def.samplesHintSeen);
            AppSettings s;
            s.spaceBar = AppSettings::SpaceBar::daw;
            s.padEngine = AppSettings::PadEngine::realtime;
            s.samplesHintSeen = true;
            expect (s.save());
            const auto back = AppSettings::load();
            expect (back.spaceBar == AppSettings::SpaceBar::daw && back.padEngine == AppSettings::PadEngine::realtime && back.samplesHintSeen);
            AppSettings::file().replaceWithText ("<kaputt");
            expect (AppSettings::load().spaceBar == AppSettings::SpaceBar::stop, u8 ("kaputt -> Voreinstellung"));
            AppSettings::file().deleteFile();
        }

        beginTest (u8 ("zwei CrateCat-Instanzen überschreiben sich nicht; Fenstergröße erst, wenn sie ruht"));
        {
            AppSettings::file().deleteFile();
            {
                DigAudioProcessor a, b;   // beide lesen dieselbe (leere) Datei
                a.setSpaceBar (AppSettings::SpaceBar::lastPad);
                b.setSamplesHintSeen (true);
                b.setPadEngine (AppSettings::PadEngine::realtime);
                a.setWindowScale (1.5f);   // (U3: nur noch Stufen 100 / 150 / 200 %)
                a.saveWindowScaleNow();
                const auto back = AppSettings::load();
                expect (back.spaceBar == AppSettings::SpaceBar::lastPad, u8 ("Änderung von A bleibt, obwohl B danach speichert"));
                expect (back.samplesHintSeen && back.padEngine == AppSettings::PadEngine::realtime);
                expectWithinAbsoluteError (back.windowScale, 1.5f, 1.0e-6f);

                // Ziehen: viele Schritte schreiben nichts, erst wenn die Größe ruht (Timer) bzw. beim Schließen
                const auto before = AppSettings::file().getLastModificationTime();
                for (int i = 1; i <= 20; ++i)
                    b.setWindowScale (i % 2 == 0 ? 2.0f : 1.0f);
                b.runTimerTasks();
                expectWithinAbsoluteError (AppSettings::load().windowScale, 1.5f, 1.0e-6f, u8 ("mitten im Ziehen: Datei unverändert"));
                expect (AppSettings::file().getLastModificationTime() == before);
                juce::Thread::sleep (600);
                b.runTimerTasks();
                expectWithinAbsoluteError (AppSettings::load().windowScale, 2.0f, 1.0e-5f, u8 ("ruht: einmal gespeichert"));
                expect (AppSettings::load().spaceBar == AppSettings::SpaceBar::lastPad, u8 ("A's Leertaste bleibt"));
                b.setWindowScale (1.5f);
            }
            expectWithinAbsoluteError (AppSettings::load().windowScale, 1.5f, 1.0e-6f, u8 ("Prozessor weg: ungespeicherte Größe geschrieben"));
            AppSettings::file().deleteFile();
        }

        const auto song = writeSong (tmp, "Song.wav", 220.0);

        beginTest (u8 ("Pad engine umschalten: klingt weiter, Chops bleiben, gilt für neue Instanzen; erneutes prepareToPlay behält Chops"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            pumpAudio (p);
            p.pickAllChops();
            for (int i = 0; i < 3; ++i)
                pumpAudio (p);
            expect (sameChops (p.getEngineChops(), statusChops (p)), u8 ("gewürfelte Chops im Audio-Teil"));

            p.prepareToPlay (44100.0, 512);   // DAW bereitet neu vor (z. B. Puffergröße geändert)
            pumpAudio (p);
            expect (sameChops (p.getEngineChops(), statusChops (p)), u8 ("nach erneutem prepareToPlay: gewürfelte Chops bleiben"));

            // Pitch +3 (Time-Stretch) und Pad 1 halten: in beiden Stufen Klang, kein NaN
            setParam (p, DigAudioProcessor::kPitchParamId, 3.0f);
            for (const auto engine : { AppSettings::PadEngine::realtime, AppSettings::PadEngine::high })
            {
                p.setPadEngine (engine);
                expect (p.getSettings().padEngine == engine);
                pumpAudio (p);
                expect (sameChops (p.getEngineChops(), statusChops (p)), u8 ("Chops bleiben beim Umschalten"));
                p.keyboardState.noteOn (1, 60, 1.0f);
                float peak = 0.0f;
                bool finite = true;
                for (int i = 0; i < 40; ++i)
                {
                    juce::AudioBuffer<float> b (2, 512);
                    juce::MidiBuffer m;
                    p.processBlock (b, m);
                    peak = std::max (peak, b.getMagnitude (0, 512));
                    for (int ch = 0; ch < 2; ++ch)
                        for (int k = 0; k < 512; ++k)
                            finite = finite && std::isfinite (b.getSample (ch, k));
                }
                p.keyboardState.noteOff (1, 60, 0.0f);
                for (int i = 0; i < 20; ++i)
                    pumpAudio (p);
                expect (finite && peak > 0.05f, juce::String (peak));
            }
            p.setPadEngine (AppSettings::PadEngine::realtime);
            expect (AppSettings::load().padEngine == AppSettings::PadEngine::realtime, u8 ("gespeichert"));
            DigAudioProcessor other;
            expect (other.getSettings().padEngine == AppSettings::PadEngine::realtime, u8 ("neue Instanz übernimmt"));
            p.setPadEngine (AppSettings::PadEngine::high);
        }

        beginTest (u8 ("Echtzeit rechnet weniger als Hoch (Time-Stretch)"));
        {
            double ms[2] = {};
            for (const int q : { 0, 1 })
            {
                dig::SamplePlayer player;
                player.prepare (44100.0, q == 1);
                const auto rec = testing::makeSineRecord (44100.0, 44100 * 10, 220.0, 0.5f);
                player.setRecord (rec.get());
                player.setMode (dig::PlayMode::loop, false);
                player.setTranspose (3.0);
                player.padDown (0);
                juce::AudioBuffer<float> b (2, 512);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                for (int i = 0; i < 400; ++i)
                {
                    b.clear();
                    player.render (b.getArrayOfWritePointers(), 2, 0, 512);
                }
                ms[q] = juce::Time::getMillisecondCounterHiRes() - t0;
            }
            logMessage (u8 ("    4,6 s Audio mit Transpose: Hoch ") + juce::String (ms[0], 1) + " ms, Echtzeit " + juce::String (ms[1], 1) + " ms");
            expect (ms[1] < ms[0], u8 ("Echtzeit ist günstiger"));
        }

        beginTest (u8 ("Leertaste: Stop beendet alles, Einstellung wird gespeichert"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            pumpAudio (p);
            p.setPlayMode (dig::PlayMode::loop);
            p.setGateOn (false);
            p.keyboardState.noteOn (1, 60, 1.0f);
            pumpAudio (p);
            p.keyboardState.noteOff (1, 60, 0.0f);
            for (int i = 0; i < 5; ++i)
                pumpAudio (p);
            expectEquals (p.getActivePad(), 0, u8 ("Loop läuft ohne Gate weiter"));
            p.stopAllSound();
            for (int i = 0; i < 20; ++i)
                pumpAudio (p);
            expectEquals (p.getActivePad(), -1, u8 ("Leertaste stoppt"));
            juce::AudioBuffer<float> b (2, 512);
            juce::MidiBuffer m;
            p.processBlock (b, m);
            expect (b.getMagnitude (0, 512) < 1.0e-6f, u8 ("still"));

            p.setSpaceBar (AppSettings::SpaceBar::lastPad);
            expect (AppSettings::load().spaceBar == AppSettings::SpaceBar::lastPad);
        }

        beginTest (u8 ("Fenster: ⚙-Menü zeigt und ändert die Settings; Leertaste je Modus"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            pumpAudio (p);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor != nullptr)
            {
                editor->refreshFromProcessor();
                expect (editor->getSettingsButton().isVisible() && editor->getSettingsButton().getWidth() >= 30);
                const auto ticked = [editor]
                {
                    juce::Array<int> ids;
                    const auto menu = editor->buildSettingsMenu();
                    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                        if (it.getItem().isTicked)
                            ids.add (it.getItem().itemID);
                    return ids;
                };
                editor->chooseSettingsItem (1);
                editor->chooseSettingsItem (11);
                expect (ticked() == juce::Array<int> { 1, 11 }, u8 ("Haken bei Hoch + Stop"));
                editor->chooseSettingsItem (2);
                editor->chooseSettingsItem (13);
                expect (ticked() == juce::Array<int> { 2, 13 }, u8 ("Haken bei Echtzeit + DAW"));
                expect (p.getSettings().padEngine == AppSettings::PadEngine::realtime);

                // DAW: Taste nicht verbrauchen
                expect (! editor->handleSpaceBar (true), u8 ("DAW bekommt die Leertaste"));

                // gewähltes Pad: halten spielt, loslassen gibt frei
                editor->chooseSettingsItem (12);
                p.selectPad (3);
                expect (editor->handleSpaceBar (true));
                expect (p.keyboardState.isNoteOn (1, dig::noteForPad (3)), u8 ("Leertaste spielt Pad 4"));
                expect (editor->handleSpaceBar (false));
                expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (3)), u8 ("loslassen"));

                // Stop
                editor->chooseSettingsItem (11);
                p.setPlayMode (dig::PlayMode::loop);
                p.setGateOn (false);
                p.keyboardState.noteOn (1, dig::noteForPad (0), 1.0f);
                pumpAudio (p);
                p.keyboardState.noteOff (1, dig::noteForPad (0), 0.0f);
                pumpAudio (p);
                expectEquals (p.getActivePad(), 0);
                expect (editor->handleSpaceBar (true));
                for (int i = 0; i < 20; ++i)
                    pumpAudio (p);
                expectEquals (p.getActivePad(), -1, u8 ("Leertaste stoppt"));
                editor->chooseSettingsItem (1);
            }
        }

        beginTest (u8 ("Fenster zu / Fokus weg lässt gehaltene Leertaste, SEQ-Spurnamen und Maus-Pad los"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.setSpaceBar (AppSettings::SpaceBar::lastPad);
            p.selectPad (3);
            const auto holdLane = [] (SeqView& seq, int pad)
            {
                const auto at = seq.laneLabelBounds (pad).getCentre().toFloat();
                const auto now = juce::Time::getCurrentTime();
                seq.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &seq, &seq, now, at, now, 1, false));
            };
            const auto holdPad = [] (PadButton& pad)
            {
                const auto at = pad.getLocalBounds().getCentre().toFloat();
                const auto now = juce::Time::getCurrentTime();
                pad.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                 &pad, &pad, now, at, now, 1, false));
            };
            {
                std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
                auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
                expect (editor != nullptr);
                if (editor != nullptr)
                {
                    // Fokusverlust (DAW angeklickt)
                    expect (editor->handleSpaceBar (true));
                    holdLane (editor->getSeqView(), 5);
                    holdPad (editor->getPad (1));
                    expect (p.keyboardState.isNoteOn (1, dig::noteForPad (3)) && p.keyboardState.isNoteOn (1, dig::noteForPad (5)));
                    expect (p.keyboardState.isNoteOn (1, dig::noteForPad (1)) && editor->getPad (1).isHeld());
                    editor->focusLost (juce::Component::focusChangedByMouseClick);
                    expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (3)), u8 ("Leertaste losgelassen"));
                    expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (5)), u8 ("Spurname losgelassen"));
                    expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (1)), u8 ("Pad (Maus) losgelassen"));
                    expect (! editor->getPad (1).isHeld());

                    // Fenster schließen, während alles gehalten ist
                    expect (editor->handleSpaceBar (true));
                    holdLane (editor->getSeqView(), 5);
                    holdPad (editor->getPad (1));
                    expect (p.keyboardState.isNoteOn (1, dig::noteForPad (3)) && p.keyboardState.isNoteOn (1, dig::noteForPad (5)));
                    expect (p.keyboardState.isNoteOn (1, dig::noteForPad (1)));
                }
            }
            expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (3)), u8 ("Fenster zu: Leertaste losgelassen"));
            expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (5)), u8 ("Fenster zu: Spurname losgelassen"));
            expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (1)), u8 ("Fenster zu: Pad (Maus) losgelassen"));
            p.setSpaceBar (AppSettings::SpaceBar::stop);
        }

        beginTest (u8 ("Hinweis „Samples nicht geklärt“: einmal beim ersten Öffnen, gespeichert, über ⚙ wieder"));
        {
            AppSettings::fileOverride.deleteFile();   // wie ein frisch installiertes Crate Cat
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            expect (! p.getSettings().samplesHintSeen);
            {
                std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
                auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
                expect (editor != nullptr);
                if (editor == nullptr)
                    return;
                expect (editor->isSamplesHintShown(), u8 ("erstes Öffnen zeigt den Hinweis"));
                auto& hint = editor->getSamplesHint();
                auto& pane = editor->getContentPane();
                expect (hint.getBounds() == pane.getLocalBounds(), u8 ("deckt das ganze Fenster ab"));
                expect (hint.getParentComponent() == &pane
                        && pane.getIndexOfChildComponent (&hint) == pane.getNumChildComponents() - 1, u8 ("liegt oben"));
                expect (SamplesHint::bodyText().contains ("sample clearance") && SamplesHint::titleText().isNotEmpty());
                hint.getOkButton().onClick();
                expect (! editor->isSamplesHintShown(), u8 ("Verstanden schließt"));
                expect (p.getSettings().samplesHintSeen);
                expect (AppSettings::load().samplesHintSeen, u8 ("in der Settings-Datei gespeichert"));

                bool inMenu = false;
                const auto menu = editor->buildSettingsMenu();   // der Iterator hält nur eine Referenz
                for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                    inMenu = inMenu || it.getItem().itemID == 21;
                expect (inMenu, u8 ("im ⚙-Menü"));
                editor->chooseSettingsItem (21);
                expect (editor->isSamplesHintShown(), u8 ("über ⚙ wieder sichtbar"));
                hint.getOkButton().onClick();
                expect (! editor->isSamplesHintShown());
            }
            DigAudioProcessor q;   // neues Projekt / zweite Instanz: nicht nochmal
            q.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (q.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr && ! editor->isSamplesHintShown(), u8 ("nur einmal"));
        }

        AppSettings::fileOverride = savedOverride;
    }
};

static SettingsTests settingsTests;

// SEQ – Take aus der Aufnahme, Quantisieren, Raster, Rendern
class TakeCoreTests final : public juce::UnitTest
{
public:
    TakeCoreTests() : juce::UnitTest ("SEQ", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Aufnahme -> Take: eigene Uhr beginnt mit dem ersten Anschlag, ganze Takte, gehaltene Pads"));
        {
            using E = dig::TakeEvent;
            const std::vector<E> ev { { 0, true, 10.0, false }, { 0, false, 10.5, false }, { 2, true, 11.02, false },
                                      { 2, false, 11.3, false }, { 5, true, 15.9, false } };   // Pad 6 noch gehalten
            const auto t = dig::buildTake (ev, 16.4);
            expectWithinAbsoluteError (t.lengthBeats, 8.0, 1.0e-9, u8 ("Anschlag bei Beat 5,9 -> 2 Takte"));
            expectEquals ((int) t.hits.size(), 3);
            if (t.hits.size() == 3)
            {
                expectWithinAbsoluteError (t.hits[0].beat, 0.0, 1.0e-9);
                expectWithinAbsoluteError (t.hits[0].length, 0.5, 1.0e-9);
                expectEquals (t.hits[1].pad, 2);
                expectWithinAbsoluteError (t.hits[1].beat, 1.02, 1.0e-9);
                expectWithinAbsoluteError (t.hits[2].length, 0.5, 1.0e-9, u8 ("gehalten bis zum Stopp"));
            }
            expect (dig::buildTake ({}, 0.0).isEmpty(), u8 ("ohne Anschlag kein Take"));
            expect (dig::buildTake ({ { 1, false, 3.0, false } }, 4.0).isEmpty());
        }

        beginTest (u8 ("DAW-Uhr: Take beginnt am Takt; andere Uhr fällt weg; höchstens 32 Takte"));
        {
            const auto t = dig::buildTake ({ { 3, true, 21.0, true }, { 3, false, 21.25, true }, { 1, true, 22.0, false },
                                             { 4, true, 26.5, true }, { 4, false, 27.0, true } }, 27.0);
            expectWithinAbsoluteError (t.lengthBeats, 8.0, 1.0e-9);
            expectEquals ((int) t.hits.size(), 2, u8 ("Ereignis der eigenen Uhr fällt weg"));
            if (! t.hits.empty())
                expectWithinAbsoluteError (t.hits[0].beat, 1.0, 1.0e-9, u8 ("Takt ab Beat 20"));
            const auto lng = dig::buildTake ({ { 0, true, 0.0, false }, { 0, false, 0.1, false }, { 1, true, 500.0, false } }, 501.0);
            expectWithinAbsoluteError (lng.lengthBeats, 4.0 * dig::kMaxTakeBars, 1.0e-9);
            expectEquals ((int) lng.hits.size(), 1, u8 ("nach 32 Takten abgeschnitten"));

            // Obergrenze in Vierteln – 16/4 hat höchstens 8 Takte (128 Viertel), 32/1 einen Takt
            dig::TakeEvent a { 0, true, 0.0, false, 16, 4 }, b { 1, true, 500.0, false, 16, 4 };
            const auto t16 = dig::buildTake ({ a, b }, 501.0);
            expectEquals (t16.sigNum, 16);
            expectWithinAbsoluteError (t16.lengthBeats, 128.0, 1.0e-9, u8 ("16/4: 8 Takte statt 32"));
            expectEquals (t16.maxBars(), 8);
            expectEquals ((int) t16.hits.size(), 1);
            a.sigNum = b.sigNum = 32;
            a.sigDen = b.sigDen = 1;
            expectWithinAbsoluteError (dig::buildTake ({ a, b }, 501.0).lengthBeats, 128.0, 1.0e-9, u8 ("32/1: 1 Takt"));
            dig::Take waltz;
            waltz.sigNum = 3;
            expectEquals (waltz.maxBars(), 32, u8 ("3/4: 32 Takte = 96 Viertel"));

            // ungültige Taktart im Take -> rechnet als 4/4 (keine Division durch 0)
            dig::Take bad;
            bad.sigDen = 0;
            bad.lengthBeats = 8.0;
            expectWithinAbsoluteError (bad.beatsPerBar(), 4.0, 1.0e-12);
            expectEquals (bad.bars(), 2);
            expectEquals (bad.maxBars(), 32);
            bad.sigNum = 0;
            bad.sigDen = 4;
            expectWithinAbsoluteError (bad.beatsPerBar(), 4.0, 1.0e-12);
        }

        beginTest (u8 ("DAW-Loop – spätere Durchläufe überlagern sich, nichts klebt auf Beat 0"));
        {
            using E = dig::TakeEvent;
            // REC in Takt 3 (ppq 9), DAW springt zurück auf ppq 0, Anschlag bei ppq 1
            const auto t = dig::buildTake ({ E { 0, true, 9.0, true }, E { 0, false, 9.5, true },
                                             E { 1, true, 1.0, true }, E { 1, false, 1.5, true } }, 2.0);
            expectWithinAbsoluteError (t.lengthBeats, 12.0, 1.0e-9, u8 ("Ursprung Takt 1, Anschlag bei 9 -> 3 Takte"));
            expectEquals ((int) t.hits.size(), 2);
            if (t.hits.size() == 2)
            {
                expectEquals (t.hits[0].pad, 1);
                expectWithinAbsoluteError (t.hits[0].beat, 1.0, 1.0e-9);
                expectWithinAbsoluteError (t.hits[0].length, 0.5, 1.0e-9);
                expectEquals (t.hits[1].pad, 0);
                expectWithinAbsoluteError (t.hits[1].beat, 9.0, 1.0e-9);
                expectWithinAbsoluteError (t.hits[1].length, 0.5, 1.0e-9);
            }
            // Loslassen erst nach dem Loop-Sprung (zeitlich vor dem Anschlag): ein Raster statt 0,001
            const auto jump = dig::buildTake ({ E { 2, true, 15.0, true }, E { 2, false, 0.5, true } }, 1.0);
            expectEquals ((int) jump.hits.size(), 1);
            if (! jump.hits.empty())
            {
                expectWithinAbsoluteError (jump.hits[0].beat, 3.0, 1.0e-9);
                expectWithinAbsoluteError (jump.hits[0].length, 0.25, 1.0e-9);
            }
        }

        beginTest (u8 ("großer Sprung zurück verwirft nicht den zuerst gespielten Teil"));
        {
            using E = dig::TakeEvent;
            // REC in Takt 40 (ppq 156), Abspielkopf auf Takt 1 zurück, weiter gespielt
            const auto t = dig::buildTake ({ E { 0, true, 156.0, true }, E { 0, false, 156.5, true },
                                             E { 1, true, 1.0, true }, E { 1, false, 1.5, true } }, 2.0);
            expectEquals ((int) t.hits.size(), 2, u8 ("beide Anschläge bleiben"));
            if (t.hits.size() == 2)
            {
                expectEquals (t.hits[0].pad, 0, u8 ("Ursprung = Takt des ersten Anschlags (ppq 156)"));
                expectWithinAbsoluteError (t.hits[0].beat, 0.0, 1.0e-9);
                expectWithinAbsoluteError (t.hits[0].length, 0.5, 1.0e-9);
                expectEquals (t.hits[1].pad, 1);
                expectWithinAbsoluteError (t.hits[1].beat, 0.0, 1.0e-9, u8 ("davor gespielt -> auf den Anfang"));
            }
            // ungültiges Pad zieht den Ursprung nicht nach vorn
            const auto bad = dig::buildTake ({ E { 0, true, 9.0, true }, E { 0, false, 9.5, true }, E { 99, true, 0.5, true } }, 10.0);
            expectWithinAbsoluteError (bad.lengthBeats, 4.0, 1.0e-9, u8 ("Ursprung Takt 3, ein Takt"));
            if (! bad.hits.empty())
                expectWithinAbsoluteError (bad.hits[0].beat, 1.0, 1.0e-9);
        }

        beginTest (u8 ("Taktart vom Host – 3/4 und 6/8 rasten auf den echten Takt"));
        {
            using E = dig::TakeEvent;
            const auto ev = [] (int pad, bool on, double beat, bool host, int num, int den, double barStart)
            {
                E e { pad, on, beat, host };
                e.sigNum = num;
                e.sigDen = den;
                e.barStart = barStart;
                return e;
            };
            // 3/4, REC in Takt 2 (ppq 3): Take beginnt bei ppq 3 ohne Stille, 1 Takt = 3 Viertel
            const auto t34 = dig::buildTake ({ ev (0, true, 3.0, true, 3, 4, 3.0), ev (0, false, 3.5, true, 3, 4, 3.0),
                                               ev (1, true, 5.5, true, 3, 4, 3.0), ev (1, false, 5.75, true, 3, 4, 3.0) }, 6.0);
            expectEquals (t34.sigNum, 3);
            expectEquals (t34.sigDen, 4);
            expectWithinAbsoluteError (t34.lengthBeats, 3.0, 1.0e-9, u8 ("ein 3/4-Takt"));
            expectEquals (t34.bars(), 1);
            if (t34.hits.size() == 2)
            {
                expectWithinAbsoluteError (t34.hits[0].beat, 0.0, 1.0e-9, u8 ("Ursprung = Takt 2 (ppq 3), keine Stille"));
                expectWithinAbsoluteError (t34.hits[1].beat, 2.5, 1.0e-9);
            }
            const auto t34b = dig::buildTake ({ ev (0, true, 3.0, true, 3, 4, 3.0), ev (1, true, 6.5, true, 3, 4, 6.0) }, 7.0);
            expectWithinAbsoluteError (t34b.lengthBeats, 6.0, 1.0e-9, u8 ("zwei 3/4-Takte"));
            expectEquals (t34b.bars(), 2);
            // 6/8: Takt = 3 Viertel; Taktartwechsel vorher (Takt beginnt bei ppq 10, kein Vielfaches von 3)
            const auto t68 = dig::buildTake ({ ev (2, true, 14.0, true, 6, 8, 13.0), ev (2, false, 14.5, true, 6, 8, 13.0) }, 15.0);
            expectEquals (t68.sigNum, 6);
            expectEquals (t68.sigDen, 8);
            expectWithinAbsoluteError (t68.lengthBeats, 3.0, 1.0e-9);
            if (! t68.hits.empty())
                expectWithinAbsoluteError (t68.hits[0].beat, 1.0, 1.0e-9, u8 ("Ursprung = Taktanfang ppq 13"));
            // eigene Uhr: erster Anschlag ist der Anfang, Länge in 3/4-Takten
            const auto own = dig::buildTake ({ ev (0, true, 10.0, false, 3, 4, 0.0), ev (1, true, 13.5, false, 3, 4, 0.0) }, 14.0);
            expectWithinAbsoluteError (own.lengthBeats, 6.0, 1.0e-9);
            // 4/4 vom Host und ohne Angabe: genau wie vorher
            const auto h44 = dig::buildTake ({ ev (3, true, 21.0, true, 4, 4, 20.0), ev (3, false, 21.25, true, 4, 4, 20.0) }, 22.0);
            const auto none = dig::buildTake ({ E { 3, true, 21.0, true }, E { 3, false, 21.25, true } }, 22.0);
            for (const auto* t : { &h44, &none })
            {
                expectEquals (t->sigNum, 4);
                expectEquals (t->sigDen, 4);
                expectWithinAbsoluteError (t->lengthBeats, 4.0, 1.0e-9);
                if (! t->hits.empty())
                    expectWithinAbsoluteError (t->hits[0].beat, 1.0, 1.0e-9, u8 ("Takt ab Beat 20"));
            }
            // unsinnige Taktart vom Host -> 4/4
            const auto bad = dig::buildTake ({ ev (0, true, 5.0, true, 0, 3, 0.0) }, 6.0);
            expectEquals (bad.sigNum, 4);
            expectWithinAbsoluteError (bad.lengthBeats, 4.0, 1.0e-9);
            // leerer Take: Raster-Klick legt einen Takt der Taktart an
            dig::Take empty;
            empty.sigNum = 3;
            dig::toggleTakeStep (empty, 0, 0);
            expectWithinAbsoluteError (empty.lengthBeats, 3.0, 1.0e-9);
        }

        beginTest (u8 ("Quantisieren auf 1/16 und Raster-Klick"));
        {
            dig::Take t;
            t.lengthBeats = 4.0;
            t.hits = { { 0, 0.03, 0.4 }, { 1, 1.13, 0.05 }, { 0, 3.97, 0.02 }, { 2, 2.01, 0.2 }, { 2, 1.99, 0.2 } };
            dig::quantizeTake (t);
            expectEquals ((int) t.hits.size(), 3, u8 ("3,97 rutscht aufs Ende, Pad 3 doppelt"));
            if (t.hits.size() == 3)
            {
                expectWithinAbsoluteError (t.hits[0].beat, 0.0, 1.0e-9);
                expectWithinAbsoluteError (t.hits[0].length, 0.5, 1.0e-9);
                expectWithinAbsoluteError (t.hits[1].beat, 1.25, 1.0e-9);
                expectWithinAbsoluteError (t.hits[1].length, 0.25, 1.0e-9, u8 ("mindestens ein Schritt"));
                expectWithinAbsoluteError (t.hits[2].beat, 2.0, 1.0e-9);
            }
            expect (dig::toggleTakeStep (t, 6, 4), u8 ("leer -> setzen"));
            expect (! dig::toggleTakeStep (t, 6, 4), u8 ("nochmal -> löschen"));
            expect (! dig::toggleTakeStep (t, 0, 0), u8 ("vorhandenen Anschlag löschen"));
            expect (! dig::toggleTakeStep (t, 0, 16), u8 ("hinter dem Ende: nichts"));
            dig::Take empty;
            expect (dig::toggleTakeStep (empty, 3, 2) && std::abs (empty.lengthBeats - 4.0) < 1.0e-9, u8 ("leerer Take bekommt 1 Takt"));
        }

        beginTest (u8 ("Take rendern: Länge im Tempo, Anschläge an der richtigen Stelle, Stille dazwischen"));
        {
            // 7 Chops à 0,5 s Sinus mit eigener Frequenz
            const auto rec = testing::makeRecord (44100.0, 44100 * 7 / 2, true, [] (int64_t i, int)
            {
                const int pad = (int) (i / 22050);
                return 0.5f * (float) std::sin (kPi2 * (200.0 + 50.0 * pad) * (double) i / 44100.0);
            });
            for (int p = 0; p < dig::kNumPads; ++p)
                rec->chops[(size_t) p] = { (int64_t) p * 22050, 22050, 0 };
            dig::Take t;
            t.lengthBeats = 4.0;
            t.hits = { { 0, 0.0, 0.25 }, { 3, 2.0, 0.25 } };
            dig::ChopRenderSettings s;
            s.sampleRate = 48000.0;
            const auto out = dig::renderTake (*rec, rec->chops, nullptr, s, dig::PlayMode::trig, true, t, 120.0);
            expectEquals ((juce::int64) out.numFrames, (juce::int64) 96000, u8 ("4 Viertel bei 120 BPM = 2 s"));
            const auto rms = [&out] (double fromS, double toS)
            {
                double sum = 0.0;
                const auto a = (size_t) (fromS * 48000.0), b = (size_t) (toS * 48000.0);
                for (size_t i = a; i < b; ++i)
                    sum += (double) out.left[i] * out.left[i];
                return std::sqrt (sum / (double) (b - a));
            };
            expect (rms (0.01, 0.1) > 0.2, u8 ("Pad 1 am Anfang"));
            expect (rms (0.3, 0.95) < 1.0e-3, u8 ("still bis Beat 3"));
            expect (rms (1.01, 1.1) > 0.2, u8 ("Pad 4 auf Beat 3"));
            expect (rms (1.4, 2.0) < 1.0e-3, u8 ("still am Ende"));
            expect (dig::renderTake (*rec, rec->chops, nullptr, s, dig::PlayMode::trig, true, {}, 120.0).numFrames == 0);
        }
    }
};

static TakeCoreTests takeCoreTests;

class SeqPluginTests final : public juce::UnitTest
{
public:
    SeqPluginTests() : juce::UnitTest ("SEQ im Plugin", "DIG") {}

    struct Head final : public juce::AudioPlayHead
    {
        double bpm = 120.0, ppq = 0.0;
        bool playing = true;
        int sigNum = 0, sigDen = 0;   // E3: 0 = keine Taktart-Angabe (wie bisher)
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm (bpm);
            info.setIsPlaying (playing);
            info.setPpqPosition (ppq);
            if (sigNum > 0)
            {
                info.setTimeSignature (juce::AudioPlayHead::TimeSignature { sigNum, sigDen });
                const double bar = sigNum * 4.0 / sigDen;
                info.setPpqPositionOfLastBarStart (std::floor (ppq / bar + 1.0e-9) * bar);
            }
            return info;
        }
    };

    static void block (DigAudioProcessor& p, int note = 0, bool on = true, int at = 0)
    {
        juce::AudioBuffer<float> b (2, 480);
        juce::MidiBuffer m;
        if (note > 0)
            m.addEvent (on ? juce::MidiMessage::noteOn (1, note, 1.0f) : juce::MidiMessage::noteOff (1, note), at);
        p.processBlock (b, m);
    }

    void runTest() override
    {
        beginTest (u8 ("REC ohne DAW-Transport: eigene Uhr, Take beginnt mit dem ersten Anschlag"));
        testing::TempDir tmp;
        dig::exporter::directory = tmp.dir.getChildFile ("Export");
        const auto song = writeSong (tmp, "Mein Song.wav", 220.0);
        DigAudioProcessor p;
        p.setStemsEnabled (false);
        p.prepareToPlay (48000.0, 480);
        p.loadFile (song);
        expect (p.waitForLoadToFinish (20000));
        block (p);
        p.setManualBpm (120.0);
        const int n1 = dig::noteForPad (0), n3 = dig::noteForPad (2);

        {
            expect (! p.isSeqRecording());
            block (p, n1, true);   // vor REC: zählt nicht
            block (p, n1, false);
            p.setSeqRecording (true);
            expect (p.isSeqRecording());
            for (int k = 0; k < 10; ++k) block (p);     // 0,2 Beats warten (120 BPM, 10 ms je Block = 0,02 Beat)
            block (p, n1, true);                           // Beat 0,2 -> Take-Anfang
            for (int k = 0; k < 24; ++k) block (p);
            block (p, n1, false);                          // 25 Blöcke = 0,5 Beat gehalten
            for (int k = 0; k < 24; ++k) block (p);
            block (p, n3, true, 240);                      // Beat 1,21 -> 1,01 im Take
            const auto preview = p.getRecordingPreview();
            expectEquals ((int) preview.hits.size(), 2, u8 ("Vorschau während REC"));
            for (int k = 0; k < 10; ++k) block (p);        // Pad 3 noch gehalten beim Stopp
            p.setSeqRecording (false);
            const auto t = p.getTake();
            expectWithinAbsoluteError (t.lengthBeats, 4.0, 1.0e-9);
            expectEquals ((int) t.hits.size(), 2);
            if (t.hits.size() == 2)
            {
                expectEquals (t.hits[0].pad, 0);
                expectWithinAbsoluteError (t.hits[0].beat, 0.0, 1.0e-6);
                expectWithinAbsoluteError (t.hits[0].length, 0.5, 1.0e-6);
                expectEquals (t.hits[1].pad, 2);
                expectWithinAbsoluteError (t.hits[1].beat, 1.01, 1.0e-6);
                expect (t.hits[1].length > 0.15 && t.hits[1].length < 0.3, juce::String (t.hits[1].length));
            }
            // REC ohne Anschlag: alter Take bleibt
            const int v = p.getTakeVersion();
            p.setSeqRecording (true);
            block (p);
            p.setSeqRecording (false);
            expectEquals ((int) p.getTake().hits.size(), 2, u8 ("leere Aufnahme ersetzt nichts"));
            expect (p.getTakeVersion() != v);
        }

        beginTest (u8 ("REC mit laufender DAW: Projekt-Position, Take beginnt am Takt"));
        {
            Head head;
            head.ppq = 17.0;
            p.setPlayHead (&head);
            p.setTapQuantize (dig::TapQuantize::quarter);   // Test rechnet mit Warten auf den Beat (Standard ist 1/16)
            p.setSeqRecording (true);
            const double perBlock = 480.0 / 48000.0 * head.bpm / 60.0;
            int k = 0;
            const auto step = [&] (int note = 0, bool on = true)
            {
                block (p, note, on);
                head.ppq += perBlock;
                ++k;
            };
            step();
            while (head.ppq < 17.5 - 1.0e-9) step();
            const double hitAt = head.ppq;
            p.keyboardState.noteOn (1, n3, 1.0f);  // Klick im Fenster (nur der wartet auf den Beat)
            step();
            for (int i = 0; i < 40; ++i) step();   // 0,8 Beats halten: über den Beat hinaus (GATE)
            p.keyboardState.noteOff (1, n3, 0.0f);
            step();
            p.setSeqRecording (false);
            p.setPlayHead (nullptr);
            const auto t = p.getTake();
            expectEquals ((int) t.hits.size(), 1);
            if (! t.hits.empty())
                expectWithinAbsoluteError (t.hits[0].beat, std::ceil (hitAt) - 16.0, 1.0e-6,
                                           u8 ("Pad startet auf dem nächsten Beat (SYNC) – so wird es aufgenommen; Takt ab Beat 16"));
            expect (hitAt - std::floor (hitAt) > 0.2, u8 ("Anschlag lag zwischen den Beats"));
        }

        beginTest (u8 ("Rundreise – Take MIDI zurück auf die CrateCat-Spur spielt denselben Take"));
        {
            const auto before = p.getTake();
            dig::Take take;
            take.lengthBeats = 4.0;
            take.hits = { { 0, 0.0, 0.25 }, { 1, 0.25, 0.25 }, { 2, 0.75, 0.125 }, { 0, 1.5, 0.5 }, { 3, 2.875, 0.125 } };
            juce::String error;
            const auto file = dig::exporter::takeMidi ("Rundreise", 120.0, take, error);
            expect (error.isEmpty(), error);
            juce::MidiFile mf;
            juce::FileInputStream in (file);
            expect (in.openedOk() && mf.readFrom (in));
            const auto* track = mf.getNumTracks() > 0 ? mf.getTrack (0) : nullptr;
            expect (track != nullptr);

            Head head;   // 120 BPM: 1 Beat = 24000 Samples, Block 480
            head.ppq = 0.0;
            p.setPlayHead (&head);
            p.setSeqRecording (true);
            const double ticksPerBeat = mf.getTimeFormat();
            for (int b = 0; b < 4 * 24000 / 480 + 2; ++b)
            {
                juce::AudioBuffer<float> buf (2, 480);
                juce::MidiBuffer m;
                for (int i = 0; track != nullptr && i < track->getNumEvents(); ++i)
                {
                    const auto& msg = track->getEventPointer (i)->message;
                    if (! msg.isNoteOnOrOff()) continue;
                    const int at = juce::roundToInt (msg.getTimeStamp() / ticksPerBeat * 24000.0) - b * 480;
                    if (at >= 0 && at < 480)
                        m.addEvent (msg, at);
                }
                p.processBlock (buf, m);
                head.ppq += 480.0 / 24000.0;
            }
            p.setSeqRecording (false);
            p.setPlayHead (nullptr);
            const auto t = p.getTake();
            expectEquals ((int) t.hits.size(), (int) take.hits.size());
            for (size_t i = 0; i < std::min (t.hits.size(), take.hits.size()); ++i)
            {
                expectEquals (t.hits[i].pad, take.hits[i].pad);
                expectWithinAbsoluteError (t.hits[i].beat, take.hits[i].beat, 1.0e-6, juce::String ((int) i));
                expectWithinAbsoluteError (t.hits[i].length, take.hits[i].length, 1.0e-6, juce::String ((int) i));
            }
            p.setTake (before);
        }

        beginTest (u8 ("REC in 3/4 ab Takt 2 – Take sitzt auf dem Takt, MIDI trägt 3/4, Projekt merkt es"));
        {
            const auto before = p.getTake();
            Head head;   // 120 BPM: 1 Beat = 24000 Samples, Block 480
            head.sigNum = 3;
            head.sigDen = 4;
            head.ppq = 3.0;
            p.setPlayHead (&head);
            p.setSeqRecording (true);
            for (int b = 0; b < 100; ++b)   // 2 Beats: Anschlag bei ppq 3 und 4
            {
                block (p, b % 50 == 0 ? n1 : (b % 50 == 10 ? n1 : 0), b % 50 == 0);
                head.ppq += 480.0 / 24000.0;
            }
            p.setSeqRecording (false);
            p.setPlayHead (nullptr);
            const auto t = p.getTake();
            expectEquals (t.sigNum, 3);
            expectEquals (t.sigDen, 4);
            expectWithinAbsoluteError (t.lengthBeats, 3.0, 1.0e-9, u8 ("1 Takt 3/4 statt 4 Viertel"));
            expectEquals ((int) t.hits.size(), 2);
            if (! t.hits.empty())
                expectWithinAbsoluteError (t.hits[0].beat, 0.0, 1.0e-6, u8 ("ohne Stille am Anfang"));

            juce::String error;
            const auto file = dig::exporter::takeMidi ("Walzer", 120.0, t, error);
            expect (error.isEmpty(), error);
            expect (file.getFileName().contains ("1 bar"), file.getFileName());
            juce::MidiFile mf;
            juce::FileInputStream in (file);
            expect (in.openedOk() && mf.readFrom (in));
            int num = 0, den = 0;
            if (const auto* track = mf.getNumTracks() > 0 ? mf.getTrack (0) : nullptr)
                for (int i = 0; i < track->getNumEvents(); ++i)
                    if (const auto& msg = track->getEventPointer (i)->message; msg.isTimeSignatureMetaEvent())
                        msg.getTimeSignatureInfo (num, den);
            expectEquals (num, 3, u8 ("MIDI: Taktart 3/4"));
            expectEquals (den, 4);

            juce::MemoryBlock project;
            p.getStateInformation (project);
            p.setTake ({});
            p.setStateInformation (project.getData(), (int) project.getSize());
            const auto back = p.getTake();
            expectEquals (back.sigNum, 3, u8 ("Projekt speichert die Taktart"));
            expectWithinAbsoluteError (back.lengthBeats, 3.0, 1.0e-9);

            dig::Take t68;   // 6/8 im MIDI-Export
            t68.sigNum = 6;
            t68.sigDen = 8;
            t68.lengthBeats = 6.0;
            t68.hits = { { 0, 0.0, 0.5 } };
            const auto f68 = dig::exporter::takeMidi ("Sechs", 120.0, t68, error);
            expect (f68.getFileName().contains ("2 bars"), f68.getFileName());
            juce::MidiFile m68;
            juce::FileInputStream in68 (f68);
            expect (in68.openedOk() && m68.readFrom (in68));
            num = den = 0;
            if (const auto* track = m68.getNumTracks() > 0 ? m68.getTrack (0) : nullptr)
                for (int i = 0; i < track->getNumEvents(); ++i)
                    if (const auto& msg = track->getEventPointer (i)->message; msg.isTimeSignatureMetaEvent())
                        msg.getTimeSignatureInfo (num, den);
            expectEquals (num, 6, u8 ("MIDI: Taktart 6/8"));
            expectEquals (den, 8);
            p.setTake (before);
        }

        beginTest (u8 ("128 BPM @ 44,1 kHz – Downbeat zwischen zwei Samples, Take beginnt trotzdem am Takt"));
        {
            const auto before = p.getTake();
            p.prepareToPlay (44100.0, 480);
            Head head;
            head.bpm = 128.0;   // 20 671,875 Samples je Beat: Downbeat Takt 2 liegt zwischen zwei Samples
            const double perBeat = 44100.0 * 60.0 / 128.0;
            const int hit = (int) std::floor (4.0 * perBeat);   // Host rundet ab -> ~2,4e-5 Viertel vor dem Takt
            const int startSample = hit - 127;
            p.setPlayHead (&head);
            p.setSeqRecording (true);
            for (int b = 0; b < 20; ++b)
            {
                head.ppq = (startSample + b * 480) / perBeat;
                block (p, b == 0 ? n1 : (b == 10 ? n1 : 0), b == 0, b == 0 ? 127 : 0);
            }
            p.setSeqRecording (false);
            p.setPlayHead (nullptr);
            auto t = p.getTake();
            expectWithinAbsoluteError (t.lengthBeats, 4.0, 1.0e-9, u8 ("ein Takt, nicht zwei"));
            expectEquals ((int) t.hits.size(), 1);
            if (! t.hits.empty())
                expectWithinAbsoluteError (t.hits[0].beat, 0.0, 1.0e-9, u8 ("Anschlag am Take-Anfang (Ursprung ppq 4)"));
            p.quantizeTake();
            expectEquals ((int) p.getTake().hits.size(), 1, u8 ("1/16 löscht den Anschlag nicht"));
            p.prepareToPlay (48000.0, 480);
            p.setTake (before);
        }

        beginTest (u8 ("REC bei geschlossenem Fenster – der Prozessor-Timer holt ab, nichts geht verloren"));
        {
            const auto before = p.getTake();
            p.setSeqRecording (true);
            constexpr int kHits = 1500;   // 3000 Ereignisse > FIFO (2048)
            for (int i = 0; i < kHits; ++i)
            {
                block (p, n1, true);
                block (p, n1, false);
                if (i % 100 == 99)
                    p.runTimerTasks();    // wie der 4-Hz-Timer (kein Fenster offen)
            }
            p.setSeqRecording (false);
            const auto t = p.getTake();
            expectEquals ((int) t.hits.size(), kHits);
            bool lengthsOk = true;
            for (const auto& h : t.hits)
                lengthsOk = lengthsOk && std::abs (h.length - 0.02) < 1.0e-6;
            expect (lengthsOk, u8 ("jedes Note-Off kam an (Länge 1 Block)"));
            p.setTake (before);
        }

        beginTest (u8 ("Bearbeiten, Speichern/Öffnen, Take als WAV und MIDI"));
        {
            p.clearTake();
            expect (p.getTake().isEmpty());
            juce::String error;
            expect (p.exportTakeWav (error) == juce::File() && error.isNotEmpty(), u8 ("ohne Take: nichts"));
            expect (p.toggleTakeStep (0, 0));
            expect (p.toggleTakeStep (3, 8));
            expect (p.toggleTakeStep (6, 12));
            expect (! p.toggleTakeStep (6, 12));
            p.toggleTakeStep (6, 12);

            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.setStateInformation (state.getData(), (int) state.getSize());
            const auto restored = q.getTake();
            expectEquals ((int) restored.hits.size(), 3, u8 ("Take im Projekt"));
            expectWithinAbsoluteError (restored.lengthBeats, 4.0, 1.0e-9);
            expect (q.waitForLoadToFinish (20000));

            const auto wav = p.exportTakeWav (error);
            expect (wav.existsAsFile(), error);
            expect (wav.getFileName() == "Mein Song - Take - 1 bar - 120 BPM.wav", wav.getFileName());
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            if (auto reader = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (wav)))
            {
                expectEquals ((juce::int64) reader->lengthInSamples, (juce::int64) 96000, u8 ("1 Takt bei 120 BPM, 48 kHz"));
                juce::AudioBuffer<float> data (2, (int) reader->lengthInSamples);
                reader->read (&data, 0, data.getNumSamples(), 0, true, true);
                expect (data.getMagnitude (0, 4800) > 0.05f, u8 ("Pad 1 am Anfang hörbar"));
            }
            else
                expect (false, u8 ("WAV nicht lesbar"));

            const auto mid = p.exportTakeMidi (error);
            expect (mid.existsAsFile() && mid.getFileName() == "Mein Song - Take - 1 bar - Pads.mid", mid.getFileName() + error);
            juce::MidiFile midi;
            juce::FileInputStream in (mid);
            expect (in.openedOk() && midi.readFrom (in));
            juce::Array<int> notes;
            double endTick = -1.0;
            if (midi.getNumTracks() == 1)
                for (int e = 0; e < midi.getTrack (0)->getNumEvents(); ++e)
                {
                    const auto& m = midi.getTrack (0)->getEventPointer (e)->message;
                    if (m.isNoteOn())
                        notes.add (m.getNoteNumber());
                    if (m.isEndOfTrackMetaEvent())
                        endTick = m.getTimeStamp();
                }
            expect (notes == juce::Array<int> { dig::noteForPad (0), dig::noteForPad (3), dig::noteForPad (6) }, u8 ("Pad-Noten"));
            expectWithinAbsoluteError (endTick, 3840.0, 0.5, u8 ("1 Takt"));
            expect (p.exportTakeMidi (error) == mid, u8 ("gleicher Take -> gleiche Datei"));
        }

        beginTest (u8 ("Fenster: PADS | SEQ, Raster-Klick, REC-Knopf, Take-Griffe"));
        {
            p.clearTake();
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& seq = editor->getSeqView();
            expect (! editor->isSeqPageShown() && ! seq.isVisible() && editor->getPad (0).isVisible());
            expect (editor->getPadsPageButton().getToggleState() && ! editor->getSeqPageButton().getToggleState());
            editor->getSeqPageButton().onClick();
            expect (editor->isSeqPageShown() && seq.isVisible() && ! editor->getPad (0).isVisible());
            expect (! editor->getHalfButton().isVisible(), u8 ("½/2x gehören zur PADS-Seite"));
            expect (seq.getStatusText().contains ("No take yet"), seq.getStatusText());
            expect (! seq.getQuantButton().isEnabled() && ! seq.getClearButton().isEnabled());

            // Klick in Spur 3, Schritt 5 (Beat 1,25)
            const auto cell = seq.stepBounds (2, 5);
            const auto click = [&seq] (juce::Point<int> at)
            {
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                          &seq, &seq, now, at.toFloat(), now, 1, false);
                seq.mouseDown (e);
                seq.mouseUp (e);
            };
            expect (cell.getWidth() > 10 && cell.getHeight() > 10, cell.toString());
            click (cell.getCentre());
            auto t = p.getTake();
            expectEquals ((int) t.hits.size(), 1);
            if (! t.hits.empty())
            {
                expectEquals (t.hits[0].pad, 2);
                expectWithinAbsoluteError (t.hits[0].beat, 1.25, 1.0e-9);
            }
            expectEquals ((int) seq.getShownTake().hits.size(), 1, u8 ("Raster zeigt den Take"));
            expect (seq.getStatusText().contains ("1 bar"), seq.getStatusText());
            expect (seq.getQuantButton().isEnabled() && seq.getClearButton().isEnabled());
            click (cell.getCentre());
            expect (p.getTake().hits.empty(), u8 ("zweiter Klick löscht"));
            click (seq.stepBounds (6, 15).getCentre());

            // Spur-Kopf spielt das Pad
            const auto label = seq.laneLabelBounds (4).getCentre();
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), label.toFloat(), {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                      &seq, &seq, now, label.toFloat(), now, 1, false);
            seq.mouseDown (e);
            expect (p.keyboardState.isNoteOn (1, dig::noteForPad (4)), u8 ("Spur-Kopf drückt das Pad"));
            seq.mouseUp (e);
            expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (4)));
            expectEquals ((int) p.getTake().hits.size(), 1, u8 ("Spur-Kopf ändert den Take nicht"));
            block (p);   // die Noten des Spur-Kopfs verarbeiten (in der DAW laufen die Blöcke ständig)

            // REC-Knopf: läuft, Raster gesperrt, Status; Pad über die Tastatur-Noten aufnehmen
            seq.getRecButton().onClick();
            expect (p.isSeqRecording());
            seq.refresh();
            expect (seq.getStatusText().contains ("REC"), seq.getStatusText());
            click (seq.stepBounds (0, 0).getCentre());
            p.keyboardState.noteOn (1, dig::noteForPad (1), 1.0f);
            block (p);
            block (p);
            p.keyboardState.noteOff (1, dig::noteForPad (1), 0.0f);
            block (p);
            editor->refreshFromProcessor();
            expectEquals ((int) seq.getShownTake().hits.size(), 1, u8 ("Vorschau während REC"));
            seq.getRecButton().onClick();
            expect (! p.isSeqRecording());
            t = p.getTake();
            expect (t.hits.size() == 1 && t.hits[0].pad == 1, u8 ("Aufnahme ersetzt den Take; Klick während REC zählt nicht"));

            // Griffe
            juce::File dragged;
            seq.getWavGrip().onDragFile = [&dragged] (const juce::File& f) { dragged = f; };
            const auto drag = [] (ExportGrip& grip)
            {
                const auto now2 = juce::Time::getCurrentTime();
                const juce::MouseEvent down (juce::Desktop::getInstance().getMainMouseSource(), { 5.0f, 5.0f }, {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &grip, &grip, now2, { 5.0f, 5.0f }, now2, 1, false);
                const juce::MouseEvent move (juce::Desktop::getInstance().getMainMouseSource(), { 30.0f, 5.0f }, {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                             &grip, &grip, now2, { 5.0f, 5.0f }, now2, 1, true);
                grip.mouseDown (down);
                grip.mouseDrag (move);
                grip.mouseUp (move);
            };
            drag (seq.getWavGrip());
            expect (dragged.existsAsFile() && dragged.hasFileExtension ("wav"), dragged.getFullPathName());
            seq.getMidiGrip().onDragFile = [&dragged] (const juce::File& f) { dragged = f; };
            drag (seq.getMidiGrip());
            expect (dragged.existsAsFile() && dragged.hasFileExtension ("mid"), dragged.getFullPathName());

            // F8: 3/4-Take – 12 Schritte je Takt, Klick-Raster passt, Take bleibt 3/4 und 2 Takte lang
            {
                dig::Take waltz;
                waltz.sigNum = 3;
                waltz.lengthBeats = 6.0;
                waltz.hits.push_back ({ 5, 0.0, 0.25 });
                p.setTake (waltz);
                seq.refresh();
                expectEquals (seq.stepsPerBar(), 12);
                expectEquals (seq.stepsPerCount(), 4);
                const auto first = seq.stepBounds (0, 0), last = seq.stepBounds (0, 23);
                expect (std::abs (seq.stepBounds (0, 12).getX() - (first.getX() + last.getRight()) / 2) <= 1, u8 ("Takt 2 beginnt in der Mitte"));
                click (seq.stepBounds (3, 12).getCentre());
                click (seq.stepBounds (6, 23).getCentre());
                t = p.getTake();
                expect (t.sigNum == 3 && t.sigDen == 4 && std::abs (t.lengthBeats - 6.0) < 1.0e-9, u8 ("bleibt 3/4, 2 Takte"));
                expectEquals ((int) t.hits.size(), 3);
                if (t.hits.size() == 3)
                {
                    expect (t.hits[1].pad == 3 && std::abs (t.hits[1].beat - 3.0) < 1.0e-9, u8 ("Takt 2, Zählzeit 1 = Beat 3"));
                    expect (t.hits[2].pad == 6 && std::abs (t.hits[2].beat - 5.75) < 1.0e-9, u8 ("letztes Sechzehntel"));
                }
                expect (seq.getStatusText().contains ("2 bars"), seq.getStatusText());
                waltz.sigNum = 6;
                waltz.sigDen = 8;
                p.setTake (waltz);
                seq.refresh();
                expect (seq.stepsPerBar() == 12 && seq.stepsPerCount() == 6, u8 ("6/8: 12 Sechzehntel, 3+3 Achtel"));
            }

            seq.getClearButton().onClick();
            expect (p.getTake().isEmpty());
            dragged = juce::File();
            drag (seq.getMidiGrip());
            expect (dragged == juce::File(), u8 ("ohne Take nichts zu ziehen"));
            expect (seq.getStatusText().contains ("No take yet"), seq.getStatusText());
            editor->getPadsPageButton().onClick();
            expect (! seq.isVisible() && editor->getPad (0).isVisible());
        }
        dig::exporter::directory = juce::File();
    }
};

static SeqPluginTests seqPluginTests;
