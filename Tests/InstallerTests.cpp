#include <JuceHeader.h>
#include "Core/Paths.h"
#include "Core/Installer.h"
#include "Core/OnnxStemModel.h"
#include "Core/Setup.h"
#include "TestHelpers.h"
#include <atomic>
#include <thread>
#include <vector>

#if ! JUCE_WINDOWS
 #include <sys/stat.h>
#endif

// Werkzeuge aus der Einrichtung installieren – nie echtes Netz, nie der echte CrateCat-Ordner
using testing::u8;

namespace
{
    namespace di = dig::install;

    // Temp-Ordner als CrateCat-Wurzel + gefälschter Download aus einer Tabelle url → Inhalt
    struct ScopedInstallHooks
    {
        testing::TempDir temp;
        std::map<juce::String, juce::MemoryBlock> files;
        std::atomic<int> fetches { 0 };
        std::atomic<bool> hang { false };
        ScopedInstallHooks()
        {
            di::testRoot = temp.file ("Crate Cat");
            testing::setHook (di::testFetch, [this] (const juce::String& url, const juce::File& dest, const std::function<void (double)>& progress,
                                    const std::function<bool()>& stop, juce::String& error)
            {
                ++fetches;
                while (hang && ! stop())
                    juce::Thread::sleep (2);
                if (stop && stop())
                {
                    error = "Cancelled";
                    return false;
                }
                const auto it = files.find (url);
                if (it == files.end())
                {
                    error = "Download failed (server answered 404)";
                    return false;
                }
                if (progress)
                {
                    progress (0.5);
                    progress (1.0);
                }
                return dest.replaceWithData (it->second.getData(), it->second.getSize());
            });
        }
        ~ScopedInstallHooks()
        {
            di::testRoot = juce::File();
            testing::clearHook (di::testFetch);
            di::testOrtSha256 = {};
            di::testModelSha256 = {};
        }
        void put (const juce::String& url, const juce::String& text) { files[url] = juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()); }
        void put (const juce::String& url, const juce::File& f) { f.loadFileAsData (files[url]); }
        bool noLeftovers() const
        {
            for (const auto& f : di::testRoot.findChildFiles (juce::File::findFilesAndDirectories, true, "*"))
                if (f.getFileName().startsWith (".download-"))
                    return false;
            return true;
        }
    };

    juce::String shaOfText (const juce::String& t)
    {
        return juce::SHA256 (t.toRawUTF8(), t.getNumBytesAsUTF8()).toHexString();
    }

    int modeOf (const juce::File& f)
    {
       #if JUCE_WINDOWS
        return f.existsAsFile() ? 0755 : -1;   // Windows kennt keine Unix-Rechte
       #else
        struct stat st {};
        return ::stat (f.getFullPathName().toRawUTF8(), &st) == 0 ? (int) (st.st_mode & 0777) : -1;
       #endif
    }
}

class InstallerTests final : public juce::UnitTest
{
public:
    InstallerTests() : juce::UnitTest ("Installer", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Prüfsummen: SHA-256 bekannter Wert, Zeile aus SHA2-256SUMS (auch mit *), Unsinn = leer"));
        {
            testing::TempDir tmp;
            const auto f = tmp.file ("abc.txt");
            f.replaceWithText ("abc");
            expectEquals (di::sha256Of (f), juce::String ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
            expect (di::sha256Of (tmp.file ("fehlt")).isEmpty());
            const juce::String sums = "1111111111111111111111111111111111111111111111111111111111111111  yt-dlp\n"
                                      "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA *yt-dlp_macos\n"
                                      "2222222222222222222222222222222222222222222222222222222222222222  yt-dlp_macos.zip\n";
            expectEquals (di::checksumFromList (sums, "yt-dlp_macos"), juce::String ("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
            expect (di::checksumFromList (sums, "yt-dlp_linux").isEmpty());
            expect (di::checksumFromList ("kaputt yt-dlp_macos\n<html>", "yt-dlp_macos").isEmpty());
            expect (juce::String (di::kYtDlpUrl).startsWith ("https://github.com/yt-dlp/yt-dlp/releases/"));
            expect (juce::String (di::kOrtUrl).startsWith ("https://github.com/microsoft/onnxruntime/releases/"));
            expect (juce::String (di::kModelUrl).startsWith ("https://github.com/"));
        }

        beginTest (u8 ("yt-dlp installieren: Prüfsumme stimmt → tools/yt-dlp ausführbar, wird gefunden; falsch → nichts"));
        {
            ScopedInstallHooks hooks;
            const juce::String binary = "#!/bin/sh\necho fake yt-dlp\n";
            hooks.put (di::kYtDlpUrl, binary);
            hooks.put (di::kYtDlpSumsUrl, "0000000000000000000000000000000000000000000000000000000000000000  yt-dlp\n"
                                          + shaOfText (binary) + "  " + juce::String (di::kYtDlpAsset) + "\n");
            std::vector<double> seen;
            juce::String error;
            expect (di::installYtDlp ([&seen] (double f, const juce::String&) { seen.push_back (f); }, {}, error), error);
            const auto target = di::toolsDirectory().getChildFile (dig::paths::executable ("yt-dlp"));
            expect (target.existsAsFile() && target.loadFileAsString() == binary);
            expectEquals (modeOf (target), 0755);
            expect (di::isOwnYtDlp (target));
            expect (target.isAChildOf (hooks.temp.dir), u8 ("nur im Test-Ordner"));
            expect (dig::setup::findYtDlp().path == target, u8 ("Einrichtung + Graben finden Crate Cats yt-dlp zuerst"));
            expect (! seen.empty() && seen.back() >= 0.9 && std::is_sorted (seen.begin(), seen.end()), u8 ("Fortschritt steigt"));
            expect (hooks.noLeftovers());

            // Update: neue Version ersetzt die alte
            const juce::String newer = "#!/bin/sh\necho newer\n";
            hooks.put (di::kYtDlpUrl, newer);
            hooks.put (di::kYtDlpSumsUrl, shaOfText (newer) + "  " + juce::String (di::kYtDlpAsset) + "\n");
            expect (di::installYtDlp ([] (double, const juce::String&) {}, {}, error), error);
            expect (target.loadFileAsString() == newer);

            // falsche Prüfsumme: alte Version bleibt, nichts Halbes liegt herum
            hooks.put (di::kYtDlpUrl, "manipuliert");
            expect (! di::installYtDlp ([] (double, const juce::String&) {}, {}, error));
            expect (error.contains ("checksum"), error);
            expect (target.loadFileAsString() == newer, u8 ("alte Version bleibt"));
            expect (hooks.noLeftovers());

            // Liste ohne macOS-Eintrag / Server-Fehler
            hooks.put (di::kYtDlpSumsUrl, shaOfText (newer) + "  yt-dlp\n");
            expect (! di::installYtDlp ([] (double, const juce::String&) {}, {}, error) && error.contains (di::kYtDlpAsset), error);
            hooks.files.erase (di::kYtDlpSumsUrl);
            expect (! di::installYtDlp ([] (double, const juce::String&) {}, {}, error) && error.contains ("404"), error);
            expect (hooks.noLeftovers());
        }

        beginTest (u8 ("Stem-Engine installieren: Laufzeit aus dem Archiv + Modell, Prüfsummen, schon da = nicht nochmal"));
        {
            ScopedInstallHooks hooks;
            if (! di::supportsStemEngine())
            {
                juce::String error;
                expect (! di::installStemEngine ([] (double, const juce::String&) {}, {}, error) && error.contains ("Apple Silicon"));
            }
            else   // (früher „return“: übersprang auf Linux alle folgenden Installer-Tests)
            {
                // gefälschtes ONNX-Runtime-Archiv mit derselben Ordnerstruktur wie das echte
                testing::TempDir build;
                const auto libInArchive = build.dir.getChildFile (di::kOrtLibInArchive);
                libInArchive.getParentDirectory().createDirectory();
                libInArchive.replaceWithText ("fake dylib");
                const auto topFolder = juce::String (di::kOrtLibInArchive).upToFirstOccurrenceOf ("/", false, false);
                const auto readme = build.dir.getChildFile (topFolder + "/README.md");
                readme.replaceWithText ("readme");
                const auto tgz = hooks.temp.file ("ort.archive");
               #if JUCE_WINDOWS
                {
                    juce::ZipFile::Builder zip;
                    zip.addFile (readme, 9, topFolder + "/README.md");
                    zip.addFile (libInArchive, 9, di::kOrtLibInArchive);
                    juce::FileOutputStream out (tgz);
                    expect (out.openedOk() && zip.writeToStream (out, nullptr));
                }
               #else
                juce::ChildProcess tar;
                expect (tar.start (juce::StringArray { "/usr/bin/tar", "-czf", tgz.getFullPathName(), "-C", build.dir.getFullPathName(), topFolder })
                        && tar.waitForProcessToFinish (20000) && tgz.existsAsFile());
               #endif
                hooks.put (di::kOrtUrl, tgz);
                hooks.put (di::kModelUrl, juce::String ("fake model"));
                di::testOrtSha256 = di::sha256Of (tgz);
                di::testModelSha256 = shaOfText ("fake model");

                juce::String error;
                double last = 0.0;
                expect (di::installStemEngine ([&last] (double f, const juce::String&) { last = f; }, {}, error), error);
                const auto dir = di::stemsDirectory();
                expect (dir.isAChildOf (hooks.temp.dir));
                expect (dir.getChildFile (dig::OnnxStemModel::kRuntimeName).loadFileAsString() == "fake dylib");
                expect (dir.getChildFile ("htdemucs.onnx").loadFileAsString() == "fake model");
                expect (! dir.getChildFile ("README.md").exists(), u8 ("nur die Bibliothek aus dem Archiv"));
                expect (last > 0.9);
                expect (hooks.noLeftovers());

                const int before = hooks.fetches;
                expect (di::installStemEngine ([] (double, const juce::String&) {}, {}, error));
                expectEquals (hooks.fetches.load(), before, u8 ("alles schon da: nichts laden"));

                // Laufzeit einer anderen Version (Marker passt nicht / fehlt) wird ersetzt
                const auto marker = dir.getChildFile (di::kOrtVersionMarker);
                expect (marker.loadFileAsString() == di::kOrtLibInArchive);
                dir.getChildFile (dig::OnnxStemModel::kRuntimeName).replaceWithText ("alte dylib");
                marker.deleteFile();
                expect (di::installStemEngine ([] (double, const juce::String&) {}, {}, error), error);
                expect (dir.getChildFile (dig::OnnxStemModel::kRuntimeName).loadFileAsString() == "fake dylib", u8 ("alte Laufzeit ersetzt"));
                expect (marker.loadFileAsString() == di::kOrtLibInArchive);
                expect (hooks.noLeftovers());

                // kaputtes Modell wird erkannt und ersetzt; falsche Prüfsumme der Laufzeit: nichts installiert
                dir.getChildFile ("htdemucs.onnx").replaceWithText ("halb");
                expect (di::installStemEngine ([] (double, const juce::String&) {}, {}, error));
                expect (dir.getChildFile ("htdemucs.onnx").loadFileAsString() == "fake model");
                dir.deleteRecursively();
                di::testOrtSha256 = shaOfText ("anders");
                expect (! di::installStemEngine ([] (double, const juce::String&) {}, {}, error) && error.contains ("checksum"), error);
                expect (! dir.getChildFile (dig::OnnxStemModel::kRuntimeName).exists() && ! dir.getChildFile ("htdemucs.onnx").exists());
                expect (hooks.noLeftovers());
            }
        }

        beginTest (u8 ("Im Hintergrund: läuft → fertig; zweiter Start während des Laufs geht nicht; Abbrechen hinterlässt nichts"));
        {
            ScopedInstallHooks hooks;
            const juce::String binary = "bin";
            hooks.put (di::kYtDlpUrl, binary);
            hooks.put (di::kYtDlpSumsUrl, shaOfText (binary) + "  " + juce::String (di::kYtDlpAsset) + "\n");
            di::Installer installer;
            expect (installer.get().kind == di::State::Kind::idle);
            hooks.hang = true;
            expect (installer.start (di::Part::ytDlp));
            expect (installer.isBusy() && installer.get().kind == di::State::Kind::running);
            expect (! installer.start (di::Part::stemEngine), u8 ("eins nach dem anderen"));
            installer.cancel();
            for (int i = 0; i < 500 && installer.isBusy(); ++i)
                juce::Thread::sleep (5);

            // zwei Threads starten gleichzeitig → genau einer läuft
            {
                std::atomic<int> started { 0 };
                std::atomic<bool> go { false };
                std::vector<std::thread> callers;
                for (int t = 0; t < 4; ++t)
                    callers.emplace_back ([&] { while (! go.load()) {} if (installer.start (di::Part::ytDlp)) ++started; });
                go = true;
                for (auto& t : callers)
                    t.join();
                expectEquals (started.load(), 1, u8 ("gleichzeitige Starts"));
                expect (installer.isBusy());
            }
            installer.cancel();
            for (int i = 0; i < 500 && installer.isBusy(); ++i)
                juce::Thread::sleep (5);
            expect (installer.get().kind == di::State::Kind::cancelled, installer.get().error);
            expect (! di::toolsDirectory().getChildFile (dig::paths::executable ("yt-dlp")).exists());
            expect (hooks.noLeftovers());

            hooks.hang = false;
            const int gen = installer.get().generation;
            expect (installer.start (di::Part::ytDlp));
            for (int i = 0; i < 500 && installer.isBusy(); ++i)
                juce::Thread::sleep (5);
            const auto st = installer.get();
            expect (st.kind == di::State::Kind::done && juce::exactlyEqual (st.fraction, 1.0) && st.generation == gen + 1, st.error);
            expect (di::toolsDirectory().getChildFile (dig::paths::executable ("yt-dlp")).existsAsFile());

            hooks.files.clear();
            expect (installer.start (di::Part::ytDlp));
            for (int i = 0; i < 500 && installer.isBusy(); ++i)
                juce::Thread::sleep (5);
            expect (installer.get().kind == di::State::Kind::failed && installer.get().error.isNotEmpty());
        }

        beginTest (u8 ("Installer-Paket: yt-dlp + Stem-Engine im gemeinsamen Ordner werden gefunden; eigener Ordner geht vor"));
        {
            namespace ds = dig::setup;
            ScopedInstallHooks hooks;
            const auto exe = dig::paths::executable ("yt-dlp");
            expect (di::sharedDirectory() == di::testRoot.getChildFile ("shared"));
            expect (! ds::findYtDlp().found && ! ds::isStemEngineInstalled());

            // wie nach dem Installer: nur der gemeinsame Ordner
            const auto sharedYt = di::sharedToolsDirectory().getChildFile (exe);
            expect (sharedYt.create().wasOk() && sharedYt.replaceWithText ("x"));
            const auto sharedStems = di::sharedDirectory().getChildFile ("stems");
            expect (sharedStems.getChildFile ("htdemucs.onnx").create().wasOk());
            expect (sharedStems.getChildFile (dig::OnnxStemModel::kRuntimeName).create().wasOk());
            expect (ds::findYtDlp().path == sharedYt, ds::findYtDlp().path.getFullPathName());
            expect (di::isOwnYtDlp (sharedYt), u8 ("UPDATE möglich (legt die neue Version in den eigenen Ordner)"));
            expect (ds::isStemEngineInstalled());
            expectEquals (ds::stemEngineDirectory(), sharedStems.getFullPathName());

            // eigener Ordner geht vor, die Stem-Engine nur, wenn sie dort komplett ist
            const auto ownYt = di::toolsDirectory().getChildFile (exe);
            expect (ownYt.create().wasOk() && ownYt.replaceWithText ("y"));
            expect (ds::findYtDlp().path == ownYt);
            expect (di::stemsDirectory().getChildFile ("htdemucs.onnx").create().wasOk());
            expectEquals (ds::stemEngineDirectory(), sharedStems.getFullPathName(), u8 ("halb installiert zählt nicht"));
            expect (di::stemsDirectory().getChildFile (dig::OnnxStemModel::kRuntimeName).create().wasOk());
            expectEquals (ds::stemEngineDirectory(), di::stemsDirectory().getFullPathName());
        }
    }
};

static InstallerTests installerTests;
