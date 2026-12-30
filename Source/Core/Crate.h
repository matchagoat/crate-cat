#pragma once

#include <string>
#include <vector>

// Crate: die Platten, die man mit „☆ keep“ behalten hat – wird mit dem DAW-Projekt gespeichert.
// Reine Liste ohne JUCE (Speichern/Laden macht das Plugin). Nicht thread-sicher: der Besitzer sperrt.
namespace dig
{
    struct CrateEntry
    {
        std::string path;        // Datei (später: Katalog-ID); Schlüssel – jede Platte nur einmal
        std::string title;       // Anzeige-Name
        double bpm = 0.0;        // 0 = unbekannt
        std::string key;         // "A#m", leer = unbekannt
        double lengthSeconds = 0.0;
    };

    // „gleiche Platte“ über den Pfad hinaus (das Plugin: gleiche YouTube-ID im Crate-Cat-Cache, auch von einem
    // anderen Rechner oder nach RE-DIG). nullptr = nur gleicher Pfad.
    using SameRecord = bool (*) (const std::string& entryPath, const std::string& otherPath);

    class Crate
    {
    public:
        static constexpr size_t kMaxEntries = 500;   // Schutz gegen riesige Projekte

        // Neue Platten kommen nach oben. Schon drin (gleicher Pfad oder same): Eintrag ersetzen (auch der Pfad), Position
        // bleibt, weitere Doppel fliegen raus. false, wenn voll oder Pfad leer.
        bool add (const CrateEntry& entry, SameRecord same = nullptr);
        bool remove (const std::string& path);
        bool contains (const std::string& path, SameRecord same = nullptr) const;
        // keep-Knopf: drin -> raus (alle Doppel), sonst rein. Ergebnis: danach behalten?
        bool toggle (const CrateEntry& entry, SameRecord same = nullptr);
        // D4: Platte unter neuem Pfad geladen -> passenden Eintrag auf den Pfad ziehen, Doppel zusammenlegen. true = geändert
        bool adoptPath (const std::string& path, SameRecord same);

        const std::vector<CrateEntry>& entries() const noexcept { return list; }
        size_t size() const noexcept { return list.size(); }
        void clear() { list.clear(); }

    private:
        std::vector<CrateEntry> list;
    };

    // „Soul Agent · 85 BPM · ≈A#“ – Zeile in der Crate-Liste (UTF-8). ohne Titel der Dateiname (nie der
    // Ordner), Titel auf maxTitleChars Zeichen gekürzt + „…“; BPM/Key bleiben immer sichtbar.
    static constexpr size_t kCrateTitleChars = 48;
    std::string crateLine (const CrateEntry& entry, size_t maxTitleChars = kCrateTitleChars);
}
