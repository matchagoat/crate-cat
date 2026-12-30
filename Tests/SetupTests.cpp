#include <JuceHeader.h>
#include "Core/Paths.h"
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Core/Setup.h"
#include "Core/RecordFetcher.h"
#include "Core/Installer.h"
#include "TestHelpers.h"

#if ! JUCE_WINDOWS
 #include <sys/stat.h>
#endif

// Einrichtung im Programm – Discogs-Token speichern + prüfen, Werkzeuge, Einrichtungsseite
using testing::u8;

namespace
{
    namespace ds = dig::setup;
    namespace df = dig::fetch;

    const juce::String kToken = "AbCdEfGhIjKlMnOpQrStUvWxYz0123456789abcd";   // 40 Zeichen, erfunden

    // Token-Datei im Temp-Ordner (nie die echte), Netz gefälscht; räumt alles wieder auf
    struct ScopedSetupHooks
    {
        testing::TempDir temp;
        std::atomic<int> requests { 0 };
        juce::String lastPath;
        std::mutex pathLock;
        std::atomic<int> answer { 200 };
        ScopedSetupHooks()
        {
            df::RecordFetcher::tokenFile = temp.file ("Crate Cat").getChildFile ("discogs-token");
            testing::setHook (df::RecordFetcher::testHttp, [this] (const juce::String& path)
            {
                ++requests;
                {
                    const std::lock_guard<std::mutex> g (pathLock);
                    lastPath = path;
                }
                const int a = answer.load();
                return df::HttpResult { a, a == 200 ? juce::String ("{\"id\":1,\"username\":\"digger\"}") : juce::String() };
            });
        }
        ~ScopedSetupHooks()
        {
            df::RecordFetcher::tokenFile = juce::File();
            testing::clearHook (df::RecordFetcher::testHttp);
            testing::clearHook (df::RecordFetcher::testHttpAbort);
            testing::clearHook (df::RecordFetcher::testDownload);
            testing::clearHook (dig::web::testOpen);
        }
        juce::String path()
        {
            const std::lock_guard<std::mutex> g (pathLock);
            return lastPath;
        }
    };

    ds::TokenCheck waitForCheck (ds::TokenChecker& checker)
    {
        for (int i = 0; i < 300 && checker.get().result == ds::TokenCheck::Result::checking; ++i)
            juce::Thread::sleep (10);
        return checker.get();
    }
}

class SetupTests final : public juce::UnitTest
{
public:
    SetupTests() : juce::UnitTest ("Setup", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Token speichern: Leerzeichen weg, zu kurz = nichts, Datei nur für dich lesbar, ersetzen, löschen"));
        {
            ScopedSetupHooks hooks;
            const auto file = ds::discogsTokenFile();
            expect (file == df::RecordFetcher::tokenFile, u8 ("Tests schreiben nie in die echte Datei"));
            expect (! ds::hasDiscogsToken());
            expect (ds::saveDiscogsToken ("  abc \n") == ds::SaveResult::tooShort);
            expect (! file.exists(), u8 ("zu kurz: nichts gespeichert"));

            expect (ds::saveDiscogsToken ("  " + kToken.substring (0, 20) + " \n" + kToken.substring (20) + "\r\n") == ds::SaveResult::saved);
            expectEquals (file.loadFileAsString(), kToken, u8 ("Leerzeichen und Zeilenumbrüche aus dem Einfügen fallen weg"));
            expectEquals (df::loadDiscogsToken(), kToken, u8 ("Graben liest denselben Token"));
            expect (ds::hasDiscogsToken());
           #if ! JUCE_WINDOWS
            struct stat st {};
            expect (::stat (file.getFullPathName().toRawUTF8(), &st) == 0 && (st.st_mode & 0777) == 0600,
                    juce::String::formatted ("%o", (unsigned) (st.st_mode & 0777)));
           #endif
            expect (! file.getSiblingFile (file.getFileName() + ".tmp").exists(), u8 ("keine Zwischendatei bleibt liegen"));
            expectEquals (file.getParentDirectory().getNumberOfChildFiles (juce::File::findFilesAndDirectories), 1,
                          u8 ("keine fremde Temp-Datei (mit Standardrechten) neben dem Token"));

            const auto other = kToken.toUpperCase();
            expect (ds::saveDiscogsToken (other) == ds::SaveResult::saved);
            expectEquals (df::loadDiscogsToken(), other, u8 ("neuer Token ersetzt den alten"));
            expect (ds::removeDiscogsToken() && ! file.exists() && ! ds::hasDiscogsToken());
            expect (ds::removeDiscogsToken(), u8 ("ohne Datei: kein Fehler"));
        }

        beginTest (u8 ("Token prüfen: /oauth/identity, Token nie in der Adresse; ok / abgelehnt / offline / Fehler; leer = keine Abfrage"));
        {
            ScopedSetupHooks hooks;
            auto c = ds::checkDiscogsToken (kToken);
            expect (c.result == ds::TokenCheck::Result::ok);
            expectEquals (c.username, juce::String ("digger"));
            expectEquals (hooks.path(), juce::String ("/oauth/identity"));
            expect (! hooks.path().contains (kToken));
            expectEquals (ds::describe (c), juce::String ("Connected as digger"));

            hooks.answer = 401;
            c = ds::checkDiscogsToken (kToken);
            expect (c.result == ds::TokenCheck::Result::rejected && ds::describe (c).contains ("rejected"), ds::describe (c));
            hooks.answer = 0;
            c = ds::checkDiscogsToken (kToken);
            expect (c.result == ds::TokenCheck::Result::offline && ds::describe (c).contains ("can't reach"), ds::describe (c));
            hooks.answer = 502;
            c = ds::checkDiscogsToken (kToken);
            expect (c.result == ds::TokenCheck::Result::error && ds::describe (c).contains ("502"), ds::describe (c));

            const int before = hooks.requests.load();
            c = ds::checkDiscogsToken ({});
            expect (c.result == ds::TokenCheck::Result::none && hooks.requests.load() == before, u8 ("ohne Token keine Abfrage"));
        }

        beginTest (u8 ("Prüfen im Hintergrund: „checking“, dann Ergebnis; Neustart nimmt den neuen Token"));
        {
            ScopedSetupHooks hooks;
            ds::TokenChecker checker;
            expect (checker.get().result == ds::TokenCheck::Result::none);
            expect (ds::saveDiscogsToken (kToken) == ds::SaveResult::saved);
            checker.start();
            auto c = waitForCheck (checker);
            expect (c.result == ds::TokenCheck::Result::ok && c.username == "digger", ds::describe (c));
            const int gen = checker.getGeneration();

            hooks.answer = 401;
            for (int i = 0; i < 5; ++i)
                checker.start();   // mehrfach schnell hintereinander
            c = waitForCheck (checker);
            expect (c.result == ds::TokenCheck::Result::rejected, ds::describe (c));
            expect (checker.getGeneration() > gen);

            // Neustart genau, wenn der alte Lauf endet – nie auf „checking“ hängen
            for (int i = 0; i < 50; ++i)
            {
                checker.start();
                while (checker.get().result == ds::TokenCheck::Result::checking) {}   // sofort nach dem Ende neu starten
            }
            checker.start();
            c = waitForCheck (checker);
            expect (c.result == ds::TokenCheck::Result::rejected, u8 ("nach schnellen Neustarts: ") + ds::describe (c));

            ds::removeDiscogsToken();
            checker.start();
            c = waitForCheck (checker);
            expect (c.result == ds::TokenCheck::Result::none, u8 ("Token gelöscht -> keiner"));
        }

        beginTest (u8 ("Schließen während einer hängenden Token-Prüfung bricht sie ab, statt zu warten"));
        {
            ScopedSetupHooks hooks;
            expect (ds::saveDiscogsToken (kToken) == ds::SaveResult::saved);
            juce::WaitableEvent inRequest, aborted;
            std::atomic<int> aborts { 0 };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String&)
            {
                inRequest.signal();
                if (! aborted.wait (testing::scaledTimeoutMs (30000)))   // hängt wie eine echte Abfrage ohne Antwort
                    return df::HttpResult { 200, "{\"username\":\"digger\"}" };
                return df::HttpResult {};                                 // abgebrochen: wie „keine Verbindung“
            });
            testing::setHook (df::RecordFetcher::testHttpAbort, [&] { ++aborts; aborted.signal(); });
            auto checker = std::make_unique<ds::TokenChecker>();
            checker->start();
            expect (inRequest.wait (testing::scaledTimeoutMs (10000)), u8 ("Prüfung läuft"));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            checker.reset();   // Thread ist danach sicher beendet (stopThread ohne Zeitgrenze, nie killThread)
            const auto took = juce::Time::getMillisecondCounterHiRes() - t0;
            expect (took < testing::scaledTimeoutMs (1000), u8 ("Destruktor wartet ") + juce::String (took, 1) + " ms");
            expectEquals (aborts.load(), 1, u8 ("laufende Prüfung abgebrochen"));

            // Ohne laufende Prüfung: kein Abbruch-Aufruf
            aborts = 0;
            checker = std::make_unique<ds::TokenChecker>();
            checker.reset();
            expectEquals (aborts.load(), 0);
        }

        beginTest (u8 ("Bereit zum Graben: braucht Token und yt-dlp; Werkzeuge wie beim Graben gesucht"));
        {
            ScopedSetupHooks hooks;
            testing::clearHook (df::RecordFetcher::testHttp);
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&) { return juce::File(); });
            expect (! ds::readyToDig(), u8 ("ohne Token nicht bereit"));
            expect (ds::saveDiscogsToken (kToken) == ds::SaveResult::saved);
            expect (ds::readyToDig(), u8 ("Token + (Test-)yt-dlp = bereit"));
            testing::clearHook (df::RecordFetcher::testDownload);
            expect (ds::readyToDig() == ds::findYtDlp().found, u8 ("ohne Test-Hook zählt das echte yt-dlp"));
            expectEquals (ds::findYtDlp().path.getFullPathName(), df::findTool ("yt-dlp", df::defaultToolDirs()).getFullPathName());
            expectEquals (ds::findFfmpeg().path.getFullPathName(), df::findTool ("ffmpeg", df::defaultToolDirs()).getFullPathName());
            const juce::File stemsDir (ds::stemEngineDirectory());
            expect ((stemsDir.getFileName() == "stems" && stemsDir.getParentDirectory().getFileName() == "Crate Cat")
                    || std::getenv ("DIG_STEMS_DIR") != nullptr, stemsDir.getFullPathName());
        }
    }
};

class SetupPluginTests final : public juce::UnitTest
{
public:
    SetupPluginTests() : juce::UnitTest ("Setup im Plugin", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("NEXT RECORD ohne Token öffnet die Einrichtung statt zu graben; ⚙ → Setup öffnet sie auch"));
        {
            ScopedSetupHooks hooks;
            testing::clearHook (df::RecordFetcher::testHttp);   // ohne Token: nicht bereit
            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& sheet = editor->getSetupSheet();
            expect (! sheet.isVisible());
            const int gen = processor.getDigStatus().generation;
            editor->getNextButton().onClick();
            expect (sheet.isVisible(), u8 ("Einrichtung offen"));
            expectEquals (processor.getDigStatus().generation, gen, u8 ("nichts gegraben"));
            expect (sheet.getTokenLine().startsWith ("No token yet"), sheet.getTokenLine());
            expect (editor->keyPressed (juce::KeyPress ('a')), u8 ("Pad-Taste geht an die Einrichtung (Token tippen spielt nicht)"));
            expect (editor->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && ! sheet.isVisible(), u8 ("Esc schließt"));
            // Taste N wirkt wie NEXT RECORD (hier: Einrichtung statt Graben); mit ⌘ bleibt sie beim Host
            expect (! editor->keyPressed (juce::KeyPress ('n', juce::ModifierKeys::commandModifier, 'n')) && ! sheet.isVisible());
            expect (editor->keyPressed (juce::KeyPress ('n', {}, 'n')) && sheet.isVisible(), u8 ("N öffnet die Einrichtung"));
            expectEquals (processor.getDigStatus().generation, gen, u8 ("nichts gegraben"));
            expect (editor->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && ! sheet.isVisible());

            bool listed = false;
            const auto menu = editor->buildSettingsMenu();
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                listed = listed || (it.getItem().itemID == 31 && it.getItem().text.startsWith ("Setup"));
            expect (listed, u8 ("⚙-Menü hat „Setup …“"));
            editor->chooseSettingsItem (31);
            expect (sheet.isVisible());
            sheet.getDoneButton().onClick();
            expect (! sheet.isVisible(), u8 ("Done schließt"));

            // Filter-Sheet „dig“ ohne Token: auch erst einrichten
            editor->getFilterSheet().open (processor.getDigSelection());
            editor->getFilterSheet().getDigButton().onClick();
            expect (sheet.isVisible() && ! editor->getFilterSheet().isVisible());
            expectEquals (processor.getDigStatus().generation, gen);
        }

        beginTest (u8 ("Einrichtungsseite: Token einfügen + SAVE, zu kurz, abgelehnt, Link, Werkzeug-Zeilen, Tooltips"));
        {
            ScopedSetupHooks hooks;
            juce::URL opened;
            testing::setHook (dig::web::testOpen, [&opened] (const juce::URL& u) { opened = u; });
            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& sheet = editor->getSetupSheet();
            editor->openSetup();
            expect (sheet.getBounds() == editor->getContentPane().getLocalBounds(), u8 ("deckt das ganze Fenster"));

            sheet.getTokenField().setText ("short");
            sheet.getSaveButton().onClick();
            expect (sheet.getTokenLine().contains ("too short") && ! ds::hasDiscogsToken(), sheet.getTokenLine());

            sheet.getTokenField().setText (" " + kToken + "\n");
            sheet.getSaveButton().onClick();
            expect (sheet.getTokenField().isEmpty(), u8 ("Feld ist nach dem Speichern leer"));
            expectEquals (df::loadDiscogsToken(), kToken);
            waitForCheck (processor.getTokenChecker());
            expectEquals (sheet.getTokenLine(), juce::String ("Connected as digger"));
            expect (sheet.isTokenOk());

            hooks.answer = 401;
            sheet.close();
            editor->openSetup();   // öffnen prüft den gespeicherten Token neu
            waitForCheck (processor.getTokenChecker());
            expect (sheet.getTokenLine().contains ("rejected") && ! sheet.isTokenOk(), sheet.getTokenLine());

            sheet.getLinkButton().onClick();
            expectEquals (opened.toString (false), juce::String (SetupSheet::kTokenPage));

            expect (sheet.getToolLine (0).startsWith (ds::findYtDlp().found ? "Ready" : "Missing"), sheet.getToolLine (0));
            expect (sheet.getToolLine (1).startsWith (ds::findFfmpeg().found ? "Ready" : "Missing"), sheet.getToolLine (1));
            expect (sheet.getToolLine (2).startsWith (ds::isStemEngineInstalled() ? "Ready" : "Missing"), sheet.getToolLine (2));

            for (auto* b : { (juce::Component*) &sheet.getTokenField(), (juce::Component*) &sheet.getSaveButton(),
                             (juce::Component*) &sheet.getLinkButton(), (juce::Component*) &sheet.getDoneButton() })
            {
                auto* tip = dynamic_cast<juce::TooltipClient*> (b);
                expect (tip != nullptr && tip->getTooltip().isNotEmpty() && b->isVisible() && ! b->getBounds().isEmpty());
            }

            sheet.getTokenField().setText ("half typed");
            sheet.close();
            expect (sheet.getTokenField().isEmpty(), u8 ("Schließen löscht halb Eingetipptes"));
        }

        beginTest (u8 ("Download-Knöpfe: INSTALL mit Größe, Fortschritt, Ready + UPDATE, CANCEL, Fehler in Rot"));
        {
            ScopedSetupHooks hooks;
            namespace di = dig::install;
            di::testRoot = hooks.temp.file ("Root");
            std::map<juce::String, juce::String> served;
            std::atomic<bool> hang { false };
            // vor dem Prozessor: endet erst, wenn dessen Installer-Thread weg ist
            const testing::ScopedHook fetchHook (di::testFetch, [&] (const juce::String& url, const juce::File& dest,
                                                                       const std::function<void (double)>& progress,
                                                                       const std::function<bool()>& stop, juce::String& error)
            {
                while (hang && ! stop())
                    juce::Thread::sleep (2);
                if (stop())
                {
                    error = "Cancelled";
                    return false;
                }
                if (served.count (url) == 0)
                {
                    error = "No connection - check the internet and try again";
                    return false;
                }
                if (progress)
                    progress (1.0);
                const auto& t = served[url];
                return dest.replaceWithData (t.toRawUTF8(), t.getNumBytesAsUTF8());   // replaceWithText macht \r\n
            });
            const juce::String bin = "#!/bin/sh\necho yt\n";
            served[di::kYtDlpUrl] = bin;
            served[di::kYtDlpSumsUrl] = juce::SHA256 (bin.toRawUTF8(), bin.getNumBytesAsUTF8()).toHexString() + "  " + juce::String (di::kYtDlpAsset) + "\n";

            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& sheet = editor->getSetupSheet();
            editor->openSetup();
            auto& ytButton = sheet.getInstallButton (0);
            auto& stemButton = sheet.getInstallButton (2);
            expect (sheet.getToolLine (0).startsWith ("Missing"), sheet.getToolLine (0));
            expect (ytButton.isVisible() && ytButton.getButtonText().contains ("INSTALL") && ytButton.getButtonText().contains ("MB"));
            expect (ytButton.getTooltip().contains ("official"), ytButton.getTooltip());
            expect (stemButton.isVisible() == di::supportsStemEngine());
            expect (! ytButton.getBounds().intersects (stemButton.getBounds()) && sheet.getLocalBounds().contains (ytButton.getBounds()));
            const auto waitDone = [&]
            {
                for (int i = 0; i < 1000 && processor.getInstaller().isBusy(); ++i)
                    juce::Thread::sleep (5);
                sheet.poll();   // wie der Timer der Seite
            };

            // CANCEL während des Downloads
            hang = true;
            ytButton.onClick();
            expect (processor.getInstaller().isBusy());
            juce::Thread::sleep (50);
            sheet.poll();
            expectEquals (ytButton.getButtonText(), juce::String ("CANCEL"));
            expect (! stemButton.isEnabled() || ! stemButton.isVisible(), u8 ("eins nach dem anderen"));
            expect (sheet.getToolLine (0).contains ("%"), sheet.getToolLine (0));
            ytButton.onClick();
            waitDone();
            expect (processor.getInstaller().get().kind == di::State::Kind::cancelled);
            expect (sheet.getToolLine (0).startsWith ("Missing"), sheet.getToolLine (0));
            hang = false;

            // INSTALL → Ready (Crate Cats Ordner) + UPDATE
            ytButton.onClick();
            waitDone();
            expect (sheet.getToolLine (0).startsWith ("Ready") && sheet.getToolLine (0).contains ("tools"), sheet.getToolLine (0));
            expectEquals (ytButton.getButtonText(), juce::String ("UPDATE"));
            expect (ds::readyToDig() || ! ds::hasDiscogsToken(), u8 ("mit Token wäre Crate Cat jetzt bereit"));

            // Update schlägt fehl (kein Netz): rot, alte Version bleibt
            served.clear();
            ytButton.onClick();
            waitDone();
            expect (sheet.getToolLine (0).startsWith ("Update failed") && sheet.getToolLine (0).contains ("No connection"), sheet.getToolLine (0));
            expect (di::toolsDirectory().getChildFile (dig::paths::executable ("yt-dlp")).existsAsFile());
            expect (sheet.getToolLine (1).startsWith ("Missing") || sheet.getToolLine (1).startsWith ("Ready"), u8 ("ffmpeg ohne Knopf"));
            sheet.close();
            di::testRoot = juce::File();
        }

        beginTest (u8 ("ffmpeg aus dem Installer-Ordner wird gefunden; ohne M4A-Leser (Windows) Pflicht"));
        {
            ScopedSetupHooks hooks;
            namespace di = dig::install;
            di::testRoot = hooks.temp.file ("Root");
            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& sheet = editor->getSetupSheet();

            expect (! ds::findFfmpeg().found, u8 ("eigener CrateCat-Ordner ohne ffmpeg"));
            editor->openSetup();
            const auto missing = sheet.getToolLine (1);
            expect (missing.startsWith ("Missing"), missing);
            if (df::kConvertDownloads)
            {
                expectEquals (SetupSheet::getToolNeed (1), juce::String ("required"));
                expect (missing.contains ("installer"), u8 ("Windows: Hinweis auf den Installer statt brew – ") + missing);
                expect (SetupSheet::getToolWhat (1).contains ("Converts"), SetupSheet::getToolWhat (1));
            }
            else
            {
                expectEquals (SetupSheet::getToolNeed (1), juce::String ("optional"));
                expect (missing.contains ("brew install ffmpeg"), missing);
            }
            expectEquals (SetupSheet::getToolNeed (0), juce::String ("required"));
            expectEquals (SetupSheet::getToolNeed (2), juce::String ("optional"));
            sheet.close();

            // Wie nach dem Windows-Installer: ffmpeg liegt neben yt-dlp im gemeinsamen Ordner (%ProgramData%\Crate Cat\tools)
            expect (di::sharedToolsDirectory().createDirectory().wasOk());
            const auto installed = di::sharedToolsDirectory().getChildFile (dig::paths::executable ("ffmpeg"));
            expect (installed.replaceWithText ("#!/bin/sh\n"));
            expect (ds::findFfmpeg().found && ds::findFfmpeg().path == installed, ds::findFfmpeg().path.getFullPathName());
            editor->openSetup();
            expect (sheet.getToolLine (1).startsWith ("Ready"), sheet.getToolLine (1));
            sheet.close();
            di::testRoot = juce::File();
        }

        beginTest (u8 ("Mit Token + yt-dlp gräbt NEXT RECORD wie gewohnt (Einrichtung bleibt zu)"));
        {
            ScopedSetupHooks hooks;
            expect (ds::saveDiscogsToken (kToken) == ds::SaveResult::saved);
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>& stop, juce::String& error, bool&)
            {
                while (! stop())
                    juce::Thread::sleep (5);
                error = "stop";
                return juce::File();
            });
            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const int gen = processor.getDigStatus().generation;
            editor->getNextButton().onClick();
            expect (! editor->getSetupSheet().isVisible());
            expect (processor.getDigStatus().generation > gen, u8 ("gräbt"));
            processor.cancelDig();
        }
    }
};

static SetupTests setupTests;
static SetupPluginTests setupPluginTests;
