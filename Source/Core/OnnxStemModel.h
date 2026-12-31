#pragma once

#include "StemSeparator.h"

#include <atomic>
#include <memory>
#include <string>

// HTDemucs über ONNX Runtime. ONNX Runtime wird erst beim ersten Gebrauch per dlopen (Windows: LoadLibrary) geladen –
// das Plugin startet also auch ohne installierte Stem-Engine (dann gibt es eben keine Stems, mit Meldung).
// Ablage: ~/Library/Application Support/Crate Cat/stems/{libonnxruntime.dylib, htdemucs.onnx}  (Tools/stem-deps.sh)
//         Windows: %APPDATA%\\Crate Cat\\stems\\{onnxruntime.dll, htdemucs.onnx}
namespace dig
{
    class OnnxStemModel final : public StemModel
    {
    public:
       #ifdef _WIN32
        static constexpr const char* kRuntimeName = "onnxruntime.dll";
       #else
        static constexpr const char* kRuntimeName = "libonnxruntime.dylib";
       #endif

        ~OnnxStemModel() override;

        // Ein Modell für alle CrateCat-Instanzen im Prozess (spart ~300 MB je weiterer Instanz). nullptr + error bei Problemen.
        static std::shared_ptr<OnnxStemModel> shared (std::string& error);
        // Ordner mit dylib + Modell; Umgebungsvariable DIG_STEMS_DIR hat Vorrang (für Tests)
        static std::string defaultDirectory();
        // Eigener Ordner (~/Library/Application Support/Crate Cat/stems); defaultDirectory nimmt den gemeinsamen
        // (/Library/Application Support/Crate Cat/stems, vom Installer), wenn nur dort alles liegt
        static std::string userDirectory();
        static bool isInstalled();   // beide Dateien vorhanden?

        bool run (const float* mix, const float* mag, float* specOut, float* timeOut, std::string& error) override;

        // Core ML: Das Modell startet sofort auf der CPU (0,2 s); Core ML (Neural Engine/GPU, ~2× schneller, ~1/6 der
        // CPU-Last) wird im Hintergrund vorbereitet (einmalig ~40 s Übersetzen, danach ~7 s) und übernimmt, sobald es bereit ist.
        // Umgebungsvariable DIG_STEMS_EP=CPU schaltet Core ML ab (Vergleiche/Tests). Windows rechnet vorerst nur auf der CPU.
        bool isAccelerated() const noexcept;
        bool waitForAcceleration (int timeoutMs) const;   // für Tests: true, sobald Core ML rechnet
        static std::string coreMlCacheDirectory();         // ~/Library/Caches/Crate Cat/CoreML (übersetztes Modell)

        // Große Blöcke von ONNX Runtime gehen nach Gebrauch sofort ans System zurück (sonst behält macOS' malloc
        // nach einer Trennung ~1 GB). Umgebungsvariable DIG_ORT_MALLOC=1 schaltet das ab (Vergleiche).
        bool returnsMemory() const noexcept;
        void releaseScratch() override;   // gibt den Vorrat großer Blöcke ans System zurück (nach jeder Trennung)

        // Schlafen: Nach sleepAfterSeconds ohne Abschnitt gibt das Modell seine Sitzung frei
        // (CPU-Modell ~0,7 GB, mit Core ML zusätzlich ~1,7 GB Grafikspeicher). Der nächste run() weckt es: sofort auf der
        // CPU (0,2 s), Core ML übernimmt im Hintergrund wieder (aus dem Cache ~5–7 s). Nie während Core ML vorbereitet wird.
        static inline std::atomic<double> sleepAfterSeconds { 60.0 };   // Tests: kürzer
        bool isAsleep() const noexcept;
        int getSleepCount() const noexcept;
        int getWakeCount() const noexcept;

        static constexpr int kThreads = 4;   // DAW-freundlich (Probe: 8,8× Echtzeit statt 9,6× mit allen Kernen)
        static int numThreads();             // Mac: kThreads, sonst nach Anzahl der Kerne

    private:
        OnnxStemModel() = default;
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}
