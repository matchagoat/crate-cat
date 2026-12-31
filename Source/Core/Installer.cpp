#include "Installer.h"
#include "Paths.h"
#include "OnnxStemModel.h"

#if ! JUCE_WINDOWS
 #include <sys/stat.h>
#endif
#if JUCE_MAC
 #include <sys/xattr.h>
#endif

namespace dig::install
{
    juce::File rootDirectory()
    {
        if (testRoot != juce::File())
            return testRoot;
        return dig::paths::appData();
    }

    juce::File toolsDirectory() { return rootDirectory().getChildFile ("tools"); }

    juce::File stemsDirectory()
    {
        if (testRoot != juce::File())
            return testRoot.getChildFile ("stems");
        return juce::File (juce::String::fromUTF8 (dig::OnnxStemModel::userDirectory().c_str()));
    }

    juce::File sharedDirectory()
    {
        if (testRoot != juce::File())
            return testRoot.getChildFile ("shared");
        return dig::paths::sharedData();
    }

    juce::File sharedToolsDirectory() { return sharedDirectory().getChildFile ("tools"); }

    bool isStemEngineComplete (const juce::File& dir)
    {
        return dir.getChildFile ("htdemucs.onnx").existsAsFile() && dir.getChildFile (dig::OnnxStemModel::kRuntimeName).existsAsFile();
    }

    juce::File activeStemsDirectory()
    {
        if (testRoot == juce::File())
            return juce::File (juce::String::fromUTF8 (dig::OnnxStemModel::defaultDirectory().c_str()));
        const auto own = stemsDirectory(), shared = sharedDirectory().getChildFile ("stems");
        return ! isStemEngineComplete (own) && isStemEngineComplete (shared) ? shared : own;
    }

    bool isOwnYtDlp (const juce::File& ytDlp)
    {
        // auch das vom Installer: UPDATE legt eine neuere Version in den eigenen Ordner, der zuerst gesucht wird
        return ytDlp.existsAsFile()
               && (ytDlp.getParentDirectory() == toolsDirectory() || ytDlp.getParentDirectory() == sharedToolsDirectory());
    }

    bool supportsStemEngine()
    {
       #if DIG_HAS_ONNX && (defined (__aarch64__) || defined (__arm64__) || defined (_M_X64))
        return true;
       #else
        return false;
       #endif
    }

    juce::String stemSpeedNote()
    {
       #if JUCE_WINDOWS
        return juce::String::fromUTF8 ("Stem splitting isn't optimized for Windows yet and can take longer. A faster version will follow.");
       #else
        return {};
       #endif
    }

    juce::String sha256Of (const juce::File& file)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return {};
        return juce::SHA256 (in).toHexString().toLowerCase();
    }

    juce::String checksumFromList (const juce::String& sums, const juce::String& fileName)
    {
        for (const auto& line : juce::StringArray::fromLines (sums))
        {
            auto t = juce::StringArray::fromTokens (line.trim(), " \t", "");
            t.removeEmptyStrings();
            if (t.size() == 2 && t[1].trimCharactersAtStart ("*") == fileName && t[0].length() == 64
                && t[0].containsOnly ("0123456789abcdefABCDEF"))
                return t[0].toLowerCase();
        }
        return {};
    }

    bool fetch (const juce::String& url, const juce::File& dest, const std::function<void (double)>& progress,
                const std::function<bool()>& shouldStop, juce::String& error)
    {
        if (const auto* hook = testFetch.load (std::memory_order_acquire))
            return (*hook) (url, dest, progress, shouldStop, error);

        int status = 0;
        auto stream = juce::URL (url).createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                             .withConnectionTimeoutMs (20000)
                                                             .withNumRedirectsToFollow (8)
                                                             .withStatusCode (&status));
        if (stream == nullptr)
        {
            error = juce::String::fromUTF8 ("No connection – check the internet and try again");
            return false;
        }
        if (status != 0 && status != 200)
        {
            error = juce::String::fromUTF8 ("Download failed (server answered ") + juce::String (status) + ")";
            return false;
        }
        dest.deleteFile();
        juce::FileOutputStream out (dest);
        if (! out.openedOk())
        {
            error = juce::String::fromUTF8 ("Can't write ") + dest.getFullPathName();
            return false;
        }
        const auto total = stream->getTotalLength();
        juce::HeapBlock<char> buffer (1 << 16);
        juce::int64 done = 0;
        for (;;)
        {
            if (shouldStop && shouldStop())
            {
                error = juce::String::fromUTF8 ("Cancelled");
                return false;
            }
            const int n = stream->read (buffer.get(), 1 << 16);
            if (n <= 0)
                break;
            if (! out.write (buffer.get(), (size_t) n))
            {
                error = juce::String::fromUTF8 ("Disk full?");
                return false;
            }
            done += n;
            if (progress)
                progress (total > 0 ? (double) done / (double) total : -1.0);
        }
        out.flush();
        if (total > 0 && done != total)
        {
            error = juce::String::fromUTF8 ("Download broke off – try again");
            return false;
        }
        return done > 0;
    }

    namespace
    {
        // Temporärer Ordner neben dem Ziel (gleiches Laufwerk: Verschieben ist ein Umbenennen)
        struct Scratch
        {
            juce::File dir;
            explicit Scratch (const juce::File& parent)
                : dir (parent.getChildFile (".download-" + juce::Uuid().toString())) { dir.createDirectory(); }
            ~Scratch() { dir.deleteRecursively(); }
        };

        bool placeFile (const juce::File& from, const juce::File& to, bool executable, juce::String& error)
        {
            if (! to.getParentDirectory().createDirectory())
            {
                error = juce::String::fromUTF8 ("Can't create ") + to.getParentDirectory().getFullPathName();
                return false;
            }
           #if ! JUCE_WINDOWS
            ::chmod (from.getFullPathName().toRawUTF8(), executable ? 0755 : 0644);
           #else
            juce::ignoreUnused (executable);
           #endif
            if (! from.moveFileTo (to))
            {
                error = juce::String::fromUTF8 ("Can't write ") + to.getFullPathName();
                return false;
            }
           #if JUCE_MAC
            // geprüfte Datei: kein „aus dem Internet geladen“-Stempel (sonst blockt macOS das Starten / Laden)
            ::removexattr (to.getFullPathName().toRawUTF8(), "com.apple.quarantine", 0);
           #endif
            return true;
        }

        // Eine Datei aus dem ONNX-Runtime-Archiv nach destRoot (gleicher Unterpfad): Windows .zip, sonst .tgz
        bool unpackOne (const juce::File& archive, const juce::String& entryName, const juce::File& destRoot)
        {
           #if JUCE_WINDOWS
            juce::ZipFile zip (archive);
            const int index = zip.getIndexOfFileName (entryName);
            const auto* entry = zip.getEntry (index);
            std::unique_ptr<juce::InputStream> in (entry != nullptr ? zip.createStreamForEntry (index) : nullptr);
            const auto dest = destRoot.getChildFile (entryName);
            if (in == nullptr || dest.create().failed())
                return false;
            juce::FileOutputStream out (dest);
            if (! out.openedOk() || out.writeFromInputStream (*in, -1) != entry->uncompressedSize)
                return false;
            out.flush();
            return out.getStatus().wasOk();
           #else
            juce::ChildProcess tar;
            return tar.start (juce::StringArray { "/usr/bin/tar", "-xzf", archive.getFullPathName(), "-C",
                                                  destRoot.getFullPathName(), entryName })
                   && tar.waitForProcessToFinish (120000) && tar.getExitCode() == 0;
           #endif
        }

        bool verify (const juce::File& f, const juce::String& expected, const juce::String& what, juce::String& error)
        {
            if (expected.isEmpty() || sha256Of (f) != expected.toLowerCase())
            {
                error = what + juce::String::fromUTF8 (" failed the checksum – nothing installed");
                return false;
            }
            return true;
        }
    }

    bool installYtDlp (const Progress& progress, const std::function<bool()>& shouldStop, juce::String& error)
    {
        const auto target = toolsDirectory().getChildFile (dig::paths::executable ("yt-dlp"));
        if (! toolsDirectory().createDirectory())
        {
            error = juce::String::fromUTF8 ("Can't create ") + toolsDirectory().getFullPathName();
            return false;
        }
        Scratch scratch (toolsDirectory());
        const auto sumsFile = scratch.dir.getChildFile ("SHA2-256SUMS");
        progress (0.0, juce::String::fromUTF8 ("Checking the latest version …"));
        if (! fetch (kYtDlpSumsUrl, sumsFile, {}, shouldStop, error))
            return false;
        const auto expected = checksumFromList (sumsFile.loadFileAsString(), kYtDlpAsset);
        if (expected.isEmpty())
        {
            error = juce::String::fromUTF8 ("yt-dlp's checksum list has no ") + kYtDlpAsset + " – nothing installed";
            return false;
        }
        const auto binary = scratch.dir.getChildFile (dig::paths::executable ("yt-dlp"));
        if (! fetch (kYtDlpUrl, binary,
                     [&progress] (double f) { progress (f >= 0.0 ? 0.02 + 0.95 * f : 0.5, juce::String::fromUTF8 ("Downloading yt-dlp")); },
                     shouldStop, error))
            return false;
        progress (0.98, juce::String::fromUTF8 ("Checking …"));
        if (! verify (binary, expected, "yt-dlp", error))
            return false;
        return placeFile (binary, target, true, error);
    }

    bool installStemEngine (const Progress& progress, const std::function<bool()>& shouldStop, juce::String& error)
    {
        if (! supportsStemEngine())
        {
            error = juce::String::fromUTF8 ("The stem engine needs an Apple Silicon Mac or 64-bit Windows");
            return false;
        }
        const auto dir = stemsDirectory();
        if (! dir.createDirectory())
        {
            error = juce::String::fromUTF8 ("Can't create ") + dir.getFullPathName();
            return false;
        }
        Scratch scratch (dir);
        constexpr double ortShare = (double) kOrtMegabytes / kStemEngineMegabytes;   // Anteil am Fortschrittsbalken nach Größe

        // 1. ONNX Runtime (nur die eine Bibliothek aus dem Archiv)
        // Versionsmarker neben der Bibliothek – passt er nicht (älteres Crate Cat, ORT-Update), neu laden
        const auto lib = dir.getChildFile (dig::OnnxStemModel::kRuntimeName);
        const auto libVersion = dir.getChildFile (kOrtVersionMarker);
        if (! lib.existsAsFile() || libVersion.loadFileAsString().trim() != juce::String (kOrtLibInArchive))
        {
            const auto archive = scratch.dir.getChildFile ("onnxruntime.archive");
            if (! fetch (kOrtUrl, archive,
                         [&] (double f) { progress (f >= 0.0 ? ortShare * f : 0.1, juce::String::fromUTF8 ("Downloading ONNX Runtime")); },
                         shouldStop, error))
                return false;
            if (! verify (archive, testOrtSha256.isNotEmpty() ? testOrtSha256 : juce::String (kOrtSha256), "ONNX Runtime", error))
                return false;
            progress (ortShare, juce::String::fromUTF8 ("Unpacking …"));
            if (! unpackOne (archive, kOrtLibInArchive, scratch.dir))
            {
                error = juce::String::fromUTF8 ("Couldn't unpack ONNX Runtime");
                return false;
            }
            if (! placeFile (scratch.dir.getChildFile (kOrtLibInArchive), lib, true, error))
                return false;
            if (! libVersion.replaceWithText (kOrtLibInArchive))
            {
                error = juce::String::fromUTF8 ("Can't write ") + libVersion.getFullPathName();
                return false;
            }
        }

        // 2. Modell
        const auto model = dir.getChildFile ("htdemucs.onnx");
        const juce::String modelSha = testModelSha256.isNotEmpty() ? testModelSha256 : juce::String (kModelSha256);
        if (! model.existsAsFile() || sha256Of (model) != modelSha)
        {
            const auto part = scratch.dir.getChildFile ("htdemucs.onnx");
            if (! fetch (kModelUrl, part,
                         [&] (double f) { progress (ortShare + (1.0 - ortShare) * (f >= 0.0 ? f : 0.5),
                                                    juce::String::fromUTF8 ("Downloading the stem model")); },
                         shouldStop, error))
                return false;
            progress (0.99, juce::String::fromUTF8 ("Checking …"));
            if (! verify (part, modelSha, "The stem model", error))
                return false;
            model.deleteFile();
            if (! placeFile (part, model, false, error))
                return false;
        }
        return true;
    }

    //==============================================================================
    Installer::Installer() : juce::Thread ("Crate Cat installer") {}

    Installer::~Installer()
    {
        signalThreadShouldExit();
        stopThread (10000);
    }

    bool Installer::start (Part part)
    {
        // Prüfen und Setzen in einem Schritt – zwei gleichzeitige Aufrufer starten nie beide
        {
            const std::lock_guard<std::mutex> g (lock);
            if (state.kind == State::Kind::running)
                return false;
            const int gen = state.generation + 1;
            state = {};
            state.kind = State::Kind::running;
            state.part = part;
            state.generation = gen;
            state.step = juce::String::fromUTF8 ("Starting …");
        }
        // Ein beendeter Lauf hat sein Ergebnis schon geschrieben und kehrt nur noch zurück: ohne Frist warten,
        // sonst täte startThread() nichts und der Zustand bliebe für immer „running“
        stopThread (-1);
        startThread();
        return true;
    }

    void Installer::cancel() { signalThreadShouldExit(); }

    State Installer::get() const
    {
        const std::lock_guard<std::mutex> g (lock);
        return state;
    }

    bool Installer::isBusy() const { return get().kind == State::Kind::running; }

    void Installer::run()
    {
        Part part;
        {
            const std::lock_guard<std::mutex> g (lock);
            part = state.part;
        }
        const auto progress = [this] (double f, const juce::String& step)
        {
            const std::lock_guard<std::mutex> g (lock);
            state.fraction = juce::jlimit (0.0, 1.0, f);
            state.step = step;
        };
        const auto stop = [this] { return threadShouldExit(); };
        juce::String error;
        const bool ok = part == Part::ytDlp ? installYtDlp (progress, stop, error) : installStemEngine (progress, stop, error);
        const std::lock_guard<std::mutex> g (lock);
        state.kind = ok ? State::Kind::done : (threadShouldExit() ? State::Kind::cancelled : State::Kind::failed);
        state.fraction = ok ? 1.0 : state.fraction;
        state.error = ok ? juce::String() : error;
    }
}
