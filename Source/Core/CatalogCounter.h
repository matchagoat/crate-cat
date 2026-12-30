#pragma once

#include <JuceHeader.h>
#include "Discogs.h"
#include "HttpCanceller.h"

#include <map>
#include <mutex>

// Zählen fürs Filter-Sheet: „≈ 12 400 records in the whole catalog fit“. Eigener Thread, wartet kurz, bis sich die
// Auswahl nicht mehr ändert, fragt dann je Kombination Discogs nach der Trefferzahl (per_page=1). Schon gezählte
// Kombinationen merkt er sich (keine zweite Abfrage). Höchstens maxRequests neue Abfragen je Zählung – reicht das nicht,
// ist das Ergebnis eine Untergrenze („more than“).
namespace dig::fetch
{
    struct CountResult
    {
        enum class State { idle, counting, done, error };
        State state = State::idle;
        int generation = 0;          // zu welcher Anfrage (request) das Ergebnis gehört
        int64_t total = 0;
        bool partial = false;        // nicht alle Kombinationen gezählt: total ist eine Untergrenze
        juce::String message;        // bei error
    };

    class CatalogCounter final : private juce::Thread
    {
    public:
        CatalogCounter();
        ~CatalogCounter() override;

        // Neue Zählung (bricht eine laufende ab); gibt die Nummer zurück, die das Ergebnis tragen wird
        int request (std::vector<dig::discogs::CountQuery> queries);
        CountResult getResult() const;
        bool waitUntilIdle (int timeoutMs) const;   // für Tests
        int getRequestsSent() const noexcept { return requestsSent.load(); }   // für Tests

        static inline int debounceMs = 450;      // so lange nach der letzten Änderung warten
        static inline int requestGapMs = 250;    // Abstand zwischen Abfragen (Discogs: 60 pro Minute, Graben braucht auch welche)
        static inline int maxRequests = 30;

    private:
        void run() override;
        void publish (const std::function<void (CountResult&)>& change);

        mutable std::mutex lock;
        std::vector<dig::discogs::CountQuery> pending;
        int pendingGeneration = 0;
        double pendingSince = 0.0;
        CountResult result;
        std::map<juce::String, int> cache;   // Suchpfad -> Trefferzahl (nur im Zähl-Thread)
        std::atomic<int> requestsSent { 0 };
        std::atomic<bool> working { false };
        HttpCanceller httpCanceller;   // nur beim Beenden: laufende Abfrage abbrechen
    };
}
