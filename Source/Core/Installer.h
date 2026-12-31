#pragma once

#include <JuceHeader.h>

#include <atomic>
#include <functional>
#include <mutex>

// Werkzeuge aus der Einrichtung heraus installieren – ohne Terminal.
//   yt-dlp:      offizielle Release-Datei „yt-dlp_macos“ (GitHub yt-dlp/yt-dlp), Prüfsumme aus deren SHA2-256SUMS
//   Stem-Engine: ONNX Runtime (GitHub microsoft/onnxruntime, feste Version + Prüfsumme)
//                + HTDemucs-Modell (Release im CrateCat-Repository, feste Prüfsumme)
// Alles landet in ~/Library/Application Support/Crate Cat (tools/ bzw. stems/). Erst wenn die Prüfsumme stimmt, wird
// die fertige Datei an ihren Platz verschoben – ein abgebrochener Download hinterlässt nie eine halbe Datei.
namespace dig::install
{
    enum class Part { ytDlp, stemEngine };

   #if JUCE_WINDOWS
    inline constexpr const char* kYtDlpUrl = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";
    inline constexpr const char* kYtDlpAsset = "yt-dlp.exe";
   #else
    inline constexpr const char* kYtDlpUrl = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp_macos";
    inline constexpr const char* kYtDlpAsset = "yt-dlp_macos";
   #endif
    inline constexpr const char* kYtDlpSumsUrl = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS";

    inline constexpr const char* kOrtVersion = "1.32.0";
   #if JUCE_WINDOWS
    inline constexpr const char* kOrtUrl =
        "https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-win-x64-1.32.0.zip";
    inline constexpr const char* kOrtSha256 = "aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127";
    inline constexpr const char* kOrtLibInArchive = "onnxruntime-win-x64-1.32.0/lib/onnxruntime.dll";
    inline constexpr int kOrtMegabytes = 97;
   #else
    inline constexpr const char* kOrtUrl =
        "https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-osx-arm64-1.32.0.tgz";
    inline constexpr const char* kOrtSha256 = "8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043";
    inline constexpr const char* kOrtLibInArchive = "onnxruntime-osx-arm64-1.32.0/lib/libonnxruntime.1.32.0.dylib";
    inline constexpr int kOrtMegabytes = 39;
   #endif
    inline constexpr const char* kOrtVersionMarker = "libonnxruntime.version";   // enthält kOrtLibInArchive (H5-4)

    inline constexpr const char* kModelUrl = "https://github.com/matchagoat/crate-cat/releases/download/stem-model-v1/htdemucs.onnx";
    inline constexpr const char* kModelSha256 = "ae8b474220e6b739f6d954cb9ba9452e7aa661d55e98e47e305a30eff36f9489";

    // Ungefähre Größen für die Knöpfe („INSTALL · 38 MB“)
    inline constexpr int kYtDlpMegabytes = 38;
    inline constexpr int kStemEngineMegabytes = kOrtMegabytes + 174;

    // Tests: eigener Wurzelordner statt ~/Library/Application Support/Crate Cat, eigener „Download“ statt Netz
    inline juce::File testRoot;
    using Fetch = std::function<bool (const juce::String& url, const juce::File& dest, const std::function<void (double)>& progress,
                                      const std::function<bool()>& shouldStop, juce::String& error)>;
    inline std::atomic<const Fetch*> testFetch { nullptr };   // atomar: Installer-Thread liest ohne Sperre (TSan)
    inline juce::String testOrtSha256, testModelSha256;   // Tests: Prüfsummen der gefälschten Dateien

    juce::File rootDirectory();        // ~/Library/Application Support/Crate Cat
    juce::File toolsDirectory();       // …/tools (yt-dlp von Crate Cat)
    juce::File stemsDirectory();       // …/stems (wie OnnxStemModel::defaultDirectory)
    bool isOwnYtDlp (const juce::File& ytDlp);   // liegt in Crate Cats tools-Ordner (eigener oder vom Installer) → UPDATE
    // Installer (pkg/exe) legt yt-dlp + Stem-Engine in einen gemeinsamen Ordner (Tests: testRoot/shared)
    juce::File sharedDirectory();      // /Library/Application Support/Crate Cat bzw. C:\ProgramData\Crate Cat
    juce::File sharedToolsDirectory(); // …/tools
    // Stem-Engine, die Crate Cat benutzt: eigener Ordner, wenn dort komplett, sonst der vom Installer
    juce::File activeStemsDirectory();
    bool isStemEngineComplete (const juce::File& dir);
    bool supportsStemEngine();         // Apple Silicon oder Windows (64 Bit, x64)

    juce::String sha256Of (const juce::File& file);
    // Zeile „<hash>  <name>“ aus einer SHA2-256SUMS-Datei; leer = nicht drin
    juce::String checksumFromList (const juce::String& sums, const juce::String& fileName);

    // Hinweis neben der Stem-Engine (Setup, Anzeige während der Trennung); leer = keiner
    juce::String stemSpeedNote();

    // Holt url nach dest (überschreibt). progress 0…1 (−1 = Größe unbekannt). false + error bei Fehler/Abbruch.
    bool fetch (const juce::String& url, const juce::File& dest, const std::function<void (double)>& progress,
                const std::function<bool()>& shouldStop, juce::String& error);

    // Fortschritt: fraction 0…1 über alle Schritte, step = was gerade passiert
    using Progress = std::function<void (double fraction, const juce::String& step)>;
    bool installYtDlp (const Progress& progress, const std::function<bool()>& shouldStop, juce::String& error);
    bool installStemEngine (const Progress& progress, const std::function<bool()>& shouldStop, juce::String& error);

    // Läuft im Hintergrund (gehört dem Processor: Fenster schließen wartet nicht auf den Download)
    struct State
    {
        enum class Kind { idle, running, done, failed, cancelled };
        Kind kind = Kind::idle;
        Part part = Part::ytDlp;
        double fraction = 0.0;
        juce::String step, error;
        int generation = 0;   // zählt jeden Start
    };

    class Installer final : private juce::Thread
    {
    public:
        Installer();
        ~Installer() override;
        bool start (Part part);          // false, wenn schon etwas läuft
        void cancel();
        State get() const;
        bool isBusy() const;

    private:
        void run() override;
        mutable std::mutex lock;
        State state;
    };
}
