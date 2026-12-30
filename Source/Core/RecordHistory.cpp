#include "RecordHistory.h"

#include <algorithm>

namespace dig
{
void RecordHistory::add (const std::string& path)
{
    if (path.empty())
        return;
    if (const int i = indexOf (path); i >= 0)
        list.erase (list.begin() + i);
    list.push_back (path);
    while (list.size() > kMaxEntries)
        list.erase (list.begin());
    pos = (int) list.size() - 1;
}

int RecordHistory::indexOf (const std::string& path) const
{
    if (path.empty())
        return -1;
    const auto it = std::find (list.begin(), list.end(), path);
    return it == list.end() ? -1 : (int) (it - list.begin());
}

int RecordHistory::positionOf (const std::string& shown) const
{
    return indexOf (shown) + 1;
}

int RecordHistory::backTarget (const std::string& shown) const
{
    if (list.empty())
        return -1;
    const int i = indexOf (shown);
    if (i >= 0)
        return i - 1;
    // Eigene Datei geladen: ◀ führt zurück zur zuletzt gezeigten Platte
    return std::clamp (pos, 0, (int) list.size() - 1);
}

int RecordHistory::forwardTarget (const std::string& shown) const
{
    if (list.empty())
        return -1;
    const int i = indexOf (shown);
    const int target = (i >= 0 ? i : pos) + 1;
    return target < (int) list.size() ? target : -1;
}

std::string RecordHistory::move (int target, int step, const Exists& exists, bool commit)
{
    while (target >= 0 && target < (int) list.size())
    {
        if (! exists || exists (list[(size_t) target]))
        {
            if (commit)
                pos = target;
            return list[(size_t) target];
        }
        // Datei fehlt (Cache aufgeräumt): raus aus dem Verlauf, weiter in dieselbe Richtung
        list.erase (list.begin() + target);
        if (pos > target || pos >= (int) list.size())
            --pos;
        if (step < 0)
            --target;
    }
    return {};
}

std::string RecordHistory::goBack (const std::string& shown, const Exists& exists)
{
    return move (backTarget (shown), -1, exists, true);
}

std::string RecordHistory::goForward (const std::string& shown, const Exists& exists)
{
    return move (forwardTarget (shown), +1, exists, true);
}

std::string RecordHistory::peekBack (const std::string& shown, const Exists& exists) const
{
    auto copy = *this;
    return copy.goBack (shown, exists);
}

std::string RecordHistory::peekForward (const std::string& shown, const Exists& exists) const
{
    auto copy = *this;
    return copy.goForward (shown, exists);
}
}
