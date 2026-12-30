#pragma once

#include <JuceHeader.h>
#include "DigFilter.h"
#include "RecordFetcher.h"
#include "RecordHistory.h"

#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <atomic>

// Graben (6.3 – 6.6) ohne Plugin-Hülle: NEXT RECORD, Verlauf (◀ / ▶), stilles Vorladen der nächsten Platte und die
// Filter-Auswahl mit Versionen. Eine reine Zustandsmaschine im Message-Thread; geladen wird über host.loadFile.
//
// Threads: alles im Message-Thread, außer getSelection / setSelection / getSelectionVersion (thread-sicher – das
// Speichern kommt aus der DAW) sowie canGoBack / hasForward / getHistoryPosition (unter historyMutex).
namespace dig
{
    class DigSession
    {
    public:
        struct Host
        {
            std::function<juce::String()> currentPath;              // Pfad der geladenen Platte (thread-sicher)
            std::function<void (const juce::File&)> loadFile;       // Platte laden (Message-Thread)
            fetch::RecordFetcher::FileCheck fileCheck;              // kann der Besitzer die Datei öffnen?
            // fehlt diese Platte noch (RE-DIG-Ziel)? Sonst wird das RE-DIG verworfen. Leer = immer ja.
            std::function<bool (const juce::File&)> stillMissing;
        };

        explicit DigSession (Host host);
        ~DigSession();

        // Holer beenden (bricht yt-dlp ab). Der Besitzer ruft das, bevor etwas stirbt, das fileCheck benutzt.
        void shutdown();

        // NEXT RECORD: erst im Verlauf vorwärts, am Ende die vorgeladene Platte, sonst eine neue graben.
        // forwardInHistory = false: immer eine neue Platte („dig“ im Filter-Sheet).
        void next (bool forwardInHistory = true);
        void cancel();
        // V4 RE-DIG: fehlende Platte aus dem Cache (Pfad <…>/Records/<ID>/<Datei>) neu holen und danach laden – ohne
        // Verlauf, ohne Discogs. false = Pfad gehört zu keiner geholten Platte. Status wie beim Graben (redownload = true).
        bool redig (const juce::File& missingFile);
        fetch::Status getStatus() const;     // zeigt nur Holen, auf das du wartest (stilles Vorladen bleibt unsichtbar)
        bool back();                         // ◀ – false = keine vorige Platte
        bool forward();                      // ▶ – nur im Verlauf vor (gräbt nie)
        bool canGoBack() const;
        bool hasForward() const;
        juce::String getHistoryPosition() const;   // „3/5“; leer, wenn die Platte nicht aus dem Verlauf ist
        bool isNextRecordReady() const;
        bool isPreloading() const;
        void setPreloadEnabled (bool shouldPreload) noexcept { preloadEnabled = shouldPreload; }
        // Timer (Message-Thread): fertig geholte Platte laden / Vorladen weiterführen. true = gerade Laden gestartet.
        bool poll();

        // Filter-Auswahl, thread-sicher
        filter::Selection getSelection() const;
        void setSelection (const filter::Selection&);
        int getSelectionVersion() const noexcept { return filterVersion.load(); }
        discogs::Filter currentFilter();     // Discogs-Suche zur Auswahl (je Style ein zufälliges Tag), Message-Thread

    private:
        void startDig (bool wanted);   // Holer mit der aktuellen Auswahl starten
        void ensureFetcher();
        void refreshPreload();         // altes Vorladen verwerfen / mit neuem Filter neu starten
        void startPreload();
        void loadDugRecord (const juce::File& file);   // in den Verlauf + laden
        void cancelRedig();            // RD2: laufendes RE-DIG verwerfen (andere Platte kommt)
        bool redigStillWanted (const juce::File& file) const;

        Host host;
        std::unique_ptr<fetch::RecordFetcher> fetcher;
        int loadedDigGeneration = 0;   // nur Message-Thread
        // Vorladen, alles nur Message-Thread
        bool preloadEnabled = true;
        bool digWanted = false;        // NEXT RECORD wartet auf das laufende Holen; false = still vorladen
        bool digStarted = false;       // erst nach dem ersten NEXT RECORD wird vorgeladen (nie beim bloßen Öffnen)
        juce::File preloadedFile;      // fertig vorgeladene Platte (im Cache)
        juce::File redigFile;          // RD2: Ziel des laufenden RE-DIG (leer = keins)
        // Filter: Version zählt jede Änderung; Holen und Vorgeladenes merken sich ihre Version
        mutable std::mutex filterMutex;
        filter::Selection selection = filter::defaultSelection();
        std::atomic<int> filterVersion { 0 };
        int fetchFilterVersion = 0;    // Filter des laufenden / letzten Holens (Message-Thread)
        int preloadedVersion = 0;      // Filter der vorgeladenen Platte
        int preloadAttemptVersion = -1;   // letztes Vorladen startete mit dieser Version (nach Fehler nicht endlos neu)
        std::mt19937 filterRng { (uint32_t) juce::Random::getSystemRandom().nextInt() };
        mutable std::mutex historyMutex;
        RecordHistory history;

        JUCE_DECLARE_NON_COPYABLE (DigSession)
    };
}
