#pragma once

#include <JuceHeader.h>

#include "ChopPicker.h"
#include "KeyAnalyzer.h"
#include "Loudness.h"
#include "PeakMap.h"
#include "Record.h"
#include "StemSeparator.h"
#include "TempoAnalyzer.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// Laufen mehrere CrateCat-Instanzen im selben Prozess (DAW, mehrere Spuren) mit derselben Platte,
// wird sie nur einmal dekodiert/analysiert/gehalten und die Stem-Trennung nur einmal gerechnet (fertiges Ergebnis).
// Der Cache hält nur weak_ptr: Sind alle Besitzer weg, ist der Speicher frei; das nächste Laden dekodiert neu.
// Nur aus Lade-/Hintergrund-Threads benutzen (Mutex) – nie im Audio-Thread.
namespace dig
{
    // Schlüssel einer Datei: Pfad + Änderungszeit + Größe (geänderte Datei = neuer Schlüssel = neu laden)
    struct FileKey
    {
        std::string path;
        int64_t modifiedMs = 0;
        int64_t size = 0;

        static FileKey of (const juce::File& file)
        {
            return { file.getFullPathName().toStdString(), file.getLastModificationTime().toMilliseconds(), file.getSize() };
        }
        bool operator== (const FileKey& o) const noexcept
        {
            return path == o.path && modifiedMs == o.modifiedMs && size == o.size;
        }
    };

    // Schlüssel -> weak_ptr<const T>. Abgelaufene Einträge werden bei jedem Zugriff weggeräumt.
    template <typename Key, typename T>
    class SharedCache
    {
    public:
        std::shared_ptr<const T> find (const Key& key)
        {
            const std::lock_guard<std::mutex> lock (mutex);
            purgeLocked();
            for (const auto& e : entries)
                if (e.first == key)
                    return e.second.lock();
            return nullptr;
        }

        // Legt `value` ab. Hat inzwischen jemand anderes dieselbe Platte fertig (zwei Instanzen gleichzeitig), gewinnt
        // der vorhandene Eintrag – zurück kommt immer das, was ab jetzt geteilt wird.
        std::shared_ptr<const T> insert (const Key& key, std::shared_ptr<const T> value)
        {
            const std::lock_guard<std::mutex> lock (mutex);
            purgeLocked();
            for (auto& e : entries)
            {
                if (e.first == key)
                {
                    if (auto existing = e.second.lock())
                        return existing;
                    e.second = value;
                    return value;
                }
            }
            entries.emplace_back (key, value);
            return value;
        }

        size_t numAlive()
        {
            const std::lock_guard<std::mutex> lock (mutex);
            purgeLocked();
            return entries.size();
        }

    private:
        void purgeLocked()
        {
            entries.erase (std::remove_if (entries.begin(), entries.end(), [] (const auto& e) { return e.second.expired(); }),
                           entries.end());
        }

        std::mutex mutex;
        std::vector<std::pair<Key, std::weak_ptr<const T>>> entries;
    };

    // Eindeutige Platten-ID im ganzen Prozess (geteilte Platten tragen in allen Instanzen dieselbe ID – so passen
    // auch geteilte Stems, StemSet::recordId).
    inline uint64_t nextSharedRecordId() noexcept
    {
        static std::atomic<uint64_t> counter { 0 };
        return ++counter;
    }

    // Eine fertig dekodierte und analysierte Platte – alles, was nur vom Inhalt abhängt. record.chops = Auswahl beim
    // ersten Laden (eigene/gespeicherte Chops einer Instanz kommen getrennt an die Engine).
    struct AnalysedRecord
    {
        Record record;
        TempoResult tempo;
        KeyResult key;
        loudness::Result loudness;
        std::shared_ptr<const BarGrid> grid;
        uint32_t seedBase = 0;
        std::shared_ptr<const PeakMap> peaks;
    };

    // Die Platte als eigener shared_ptr (Aliasing: hält das ganze AnalysedRecord am Leben)
    inline std::shared_ptr<const Record> recordOf (const std::shared_ptr<const AnalysedRecord>& a)
    {
        return a != nullptr ? std::shared_ptr<const Record> (a, &a->record) : nullptr;
    }

    // Die geteilten Caches des Prozesses (Platten nach Datei, fertige Stems nach Platten-ID)
    inline SharedCache<FileKey, AnalysedRecord>& sharedRecords()
    {
        static SharedCache<FileKey, AnalysedRecord> cache;
        return cache;
    }
    inline SharedCache<uint64_t, StemSet>& sharedStems()
    {
        static SharedCache<uint64_t, StemSet> cache;
        return cache;
    }
}
