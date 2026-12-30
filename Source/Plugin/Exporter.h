#pragma once

#include <JuceHeader.h>
#include "Core/ChopRender.h"
#include "Core/Record.h"
#include "Core/SamplePlayer.h"
#include "Core/StemSeparator.h"
#include "Core/Take.h"

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <vector>

// Export (Pads und SEQ): Pad und Take als WAV / MIDI in den Export-Ordner. Alles im Message-Thread; was gerade klingt,
// stellt der Prozessor als ExportSource zusammen (Kopie unter seiner Sperre), damit hier nichts mehr auf ihn zugreift.
namespace dig::exporter
{
    // Export-Ordner: leer = ~/Music/Crate Cat Export (Tests setzen einen eigenen)
    inline juce::File directory;
    juce::File getDirectory();

    // Eine Momentaufnahme dessen, was gerade klingt
    struct Source
    {
        std::shared_ptr<const dig::Record> record;              // die Platte der Anzeige (Export hält sie selbst, A3)
        dig::ChopSet chops {};
        std::shared_ptr<const dig::StemSet> stems;              // nur, wenn sie zur Platte gehören
        std::shared_ptr<const std::vector<int64_t>> beats;
        juce::String name;                                      // Dateiname der Platte ohne Endung
        dig::ChopRenderSettings render;                         // Pitch/TAPE, Tempo, Tilt, hörbare Stems
        double targetBpm = 0.0;                                 // 0 = keins bekannt
        dig::PlayMode mode = dig::PlayMode::loop;
        bool gate = true;
    };

    // WAV-Griff: Pad so, wie es gerade klingt, als nahtlose Loop (32 bit Float). Gleicher Klang = gleiche Datei,
    // sonst neuer Name. Leer + error bei Problemen.
    juce::File padWav (const Source& source, int pad, juce::String& error);
    // MIDI-Griff: Drums / Bass / Akkorde aus den hörbaren Stems (oder dem Mix), eine Spur je Teil
    juce::File padMidi (const Source& source, int pad, juce::String& error, bool* fromStems);
    // SEQ: Take als WAV (wie gespielt) bzw. als Pad-Noten (MIDI). takeMidi braucht keine Platte (nur name + targetBpm).
    juce::File takeWav (const Source& source, const dig::Take& take, juce::String& error);
    juce::File takeMidi (const juce::String& name, double targetBpm, const dig::Take& take, juce::String& error);

    // Export-Datei speichern: gleicher Inhalt schon da = diese Datei; sonst neuer Name „… (2)“ – nie überschreiben
    // Pad-/Take-WAV nur rendern (Bytes + Dateiname ohne Endung), nichts speichern. padWav/takeWav = das + saveFile.
    // Ohne Sperren und ohne Zugriff auf den Prozessor – läuft auch auf dem Vorab-Thread (PreRender).
    // shouldAbort: je Block abgefragt; true -> false ohne Fehlertext
    bool renderPadWav (const Source& source, int pad, juce::MemoryBlock& bytes, juce::String& base, juce::String& error,
                       const dig::RenderAbort& shouldAbort = {});
    bool renderTakeWav (const Source& source, const dig::Take& take, juce::MemoryBlock& bytes, juce::String& base,
                        juce::String& error, const dig::RenderAbort& shouldAbort = {});

    juce::File saveFile (const juce::String& baseName, const juce::String& extension, const juce::MemoryBlock& bytes,
                         juce::String& error);
    bool wavBytes (const dig::AudioData& audio, juce::MemoryBlock& bytes, juce::String& error);

    // Vorab-Export. Der Message-Thread meldet per update() die aktuelle Lage (Momentaufnahme); was sich
    // geändert hat, verwirft den alten Vorab-Export (Versionszähler je Pad / Take). Was kQuietMs ruht, rendert ein eigener
    // Thread im Hintergrund (Bytes im Speicher). Beim Ziehen nimmt savePad / saveTake das fertige Ergebnis nur, wenn es genau
    // zur Momentaufnahme passt (bitgleich zum synchronen Export) – sonst File() und der Aufrufer rendert wie bisher.
    // Stems in Arbeit, die hörbar mischen (Stem stumm/solo), ändern den Klang laufend: dann kein Vorab-Export.
    class PreRender
    {
    public:
        static constexpr int kTakeJob = dig::kNumPads;   // Job-Index des Takes (0 … kNumPads-1 = Pads)
        static constexpr double kQuietMs = 300.0;
        // Drossel – gewähltes Pad + Take nach kQuietMs, die übrigen Pads erst nach kIdleMs Ruhe (alles);
        // Platzhalter-Chops (bars == 0) gar nicht; zusammen höchstens memoryLimit Bytes (Rest synchron beim Ziehen)
        static constexpr double kIdleMs = 2000.0;
        static constexpr size_t kDefaultMemoryLimit = (size_t) 256 * 1024 * 1024;

        PreRender();
        ~PreRender();

        // Nur Message-Thread. firstPad: kommt zuerst dran (gewähltes Pad); nowMs: Zeit in ms (Tests geben sie vor)
        void update (const Source& source, const dig::Take& take, int takeVersion, int firstPad, double nowMs);
        // Nur Message-Thread: passender Vorab-Export -> gespeicherte Datei (error leer); sonst File()
        juce::File savePad (const Source& source, int pad, juce::String& error);
        juce::File saveTake (const Source& source, const dig::Take& take, int takeVersion, juce::String& error);
        void clear();                       // alles verwerfen (keine Platte, Fenster zu)
        bool waitUntilIdle (int timeoutMs); // Tests: Warteschlange leer und nichts in Arbeit
        int getNumRendered() const noexcept { return numRendered.load(); }   // Tests: fertige Vorab-Exporte
        void setMemoryLimit (size_t bytes) noexcept { memoryLimit = bytes; } // Nur Message-Thread (Tests)

    private:
        struct Job
        {
            int index = 0;
            Source source;
            dig::Take take;
            int takeVersion = 0;
            uint64_t version = 0;
            size_t estimatedBytes = 0;
        };
        struct Result
        {
            bool valid = false;
            Source source;
            int takeVersion = 0;
            juce::MemoryBlock bytes;
            juce::String base;
        };
        struct Seen
        {
            bool valid = false;
            Source source;
            int takeVersion = 0;
            double changedAt = 0.0;
            bool queued = false;
        };
        class Worker;

        static constexpr int kNumJobs = dig::kNumPads + 1;
        void run (Worker& worker);
        juce::File save (int index, const Source& source, int takeVersion, juce::String& error);

        std::array<Seen, kNumJobs> seen;                      // nur Message-Thread
        double lastChangeAt = 0.0;                            // nur Message-Thread: letzte Änderung irgendeines Jobs
        size_t memoryLimit = kDefaultMemoryLimit;             // nur Message-Thread
        std::array<std::atomic<uint64_t>, kNumJobs> versions {};
        juce::CriticalSection lock;                            // queue, results, busy (nie im Audio-Thread)
        std::deque<Job> queue;
        std::array<Result, kNumJobs> results;
        bool busy = false;
        std::atomic<int> numRendered { 0 };
        std::unique_ptr<Worker> worker;
    };
}
