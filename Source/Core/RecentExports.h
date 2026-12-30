#pragma once

#include <algorithm>
#include <string>
#include <vector>

// Export-Verlauf – die zuletzt per Griff gezogenen WAV/MIDI-Dateien (⚙ ▸ Recent exports).
// Neueste zuerst, höchstens kMaxEntries, keine Doppelten (gleicher Pfad wandert nach oben). Reine Liste ohne JUCE;
// nicht thread-sicher (der Prozessor schützt sie).
namespace dig
{
    class RecentExports
    {
    public:
        static constexpr size_t kMaxEntries = 7;

        void add (const std::string& path)
        {
            if (path.empty())
                return;
            list.erase (std::remove (list.begin(), list.end(), path), list.end());
            list.insert (list.begin(), path);
            if (list.size() > kMaxEntries)
                list.resize (kMaxEntries);
        }
        // Aus dem Projekt: in gespeicherter Reihenfolge (neueste zuerst); Doppelte / zu viele fallen weg
        void assign (const std::vector<std::string>& paths)
        {
            list.clear();
            for (auto it = paths.rbegin(); it != paths.rend(); ++it)
                add (*it);
        }
        const std::vector<std::string>& entries() const noexcept { return list; }
        size_t size() const noexcept { return list.size(); }
        void clear() { list.clear(); }

    private:
        std::vector<std::string> list;
    };
}
