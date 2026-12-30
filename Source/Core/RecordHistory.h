#pragma once

#include <functional>
#include <string>
#include <vector>

// Verlauf der geholten Platten: ◀ geht zur vorigen, NEXT RECORD erst durch den Verlauf vorwärts und gräbt
// erst am Ende eine neue (wie „Zurück/Weiter“ bei Zufallswiedergabe). Reine Liste ohne JUCE; nicht thread-sicher.
// shown = gerade geladene Datei. Ist sie im Verlauf, zählt ihre Stelle; sonst (eigene Datei geladen) die zuletzt gezeigte.
namespace dig
{
    class RecordHistory
    {
    public:
        static constexpr size_t kMaxEntries = 200;
        using Exists = std::function<bool (const std::string& path)>;

        // Neue Platte ans Ende (doppelte vorher raus), wird die gezeigte
        void add (const std::string& path);

        // Ziel von ◀ / NEXT RECORD ohne zu bewegen (leer = keins). Fehlende Dateien werden übersprungen.
        std::string peekBack (const std::string& shown, const Exists& exists) const;
        std::string peekForward (const std::string& shown, const Exists& exists) const;
        // Bewegen: gibt das Ziel zurück (leer = keins) und wirft unterwegs fehlende Dateien aus dem Verlauf
        std::string goBack (const std::string& shown, const Exists& exists);
        std::string goForward (const std::string& shown, const Exists& exists);

        // „3/5“-Anzeige: Stelle von shown (1 …), 0 = nicht im Verlauf
        int positionOf (const std::string& shown) const;
        size_t size() const noexcept { return list.size(); }
        const std::vector<std::string>& entries() const noexcept { return list; }
        void clear() { list.clear(); pos = -1; }

    private:
        int indexOf (const std::string& path) const;
        int backTarget (const std::string& shown) const;      // Index vor dem Überspringen (−1 = keins)
        int forwardTarget (const std::string& shown) const;
        std::string move (int target, int step, const Exists& exists, bool commit);

        std::vector<std::string> list;
        int pos = -1;   // zuletzt gezeigte Platte des Verlaufs
    };
}
