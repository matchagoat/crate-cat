#include "Crate.h"

#include <algorithm>
#include <cmath>

namespace dig
{
    namespace
    {
        bool matches (const CrateEntry& e, const std::string& path, SameRecord same)
        {
            return e.path == path || (same != nullptr && ! path.empty() && same (e.path, path));
        }
    }

    bool Crate::add (const CrateEntry& entry, SameRecord same)
    {
        if (entry.path.empty())
            return false;
        const auto it = std::find_if (list.begin(), list.end(), [&] (const CrateEntry& e) { return matches (e, entry.path, same); });
        if (it != list.end())
        {
            *it = entry;
            const auto keep = (size_t) (it - list.begin());
            for (size_t i = list.size(); i-- > keep + 1;)
                if (matches (list[i], entry.path, same))
                    list.erase (list.begin() + (std::ptrdiff_t) i);
            return true;
        }
        if (list.size() >= kMaxEntries)
            return false;
        list.insert (list.begin(), entry);
        return true;
    }

    bool Crate::remove (const std::string& path)
    {
        const auto before = list.size();
        list.erase (std::remove_if (list.begin(), list.end(), [&] (const CrateEntry& e) { return e.path == path; }), list.end());
        return list.size() != before;
    }

    bool Crate::contains (const std::string& path, SameRecord same) const
    {
        return std::any_of (list.begin(), list.end(), [&] (const CrateEntry& e) { return matches (e, path, same); });
    }

    bool Crate::toggle (const CrateEntry& entry, SameRecord same)
    {
        if (contains (entry.path, same))
        {
            list.erase (std::remove_if (list.begin(), list.end(), [&] (const CrateEntry& e) { return matches (e, entry.path, same); }),
                        list.end());
            return false;
        }
        return add (entry, same);
    }

    bool Crate::adoptPath (const std::string& path, SameRecord same)
    {
        const auto it = std::find_if (list.begin(), list.end(), [&] (const CrateEntry& e) { return matches (e, path, same); });
        if (it == list.end())
            return false;
        auto entry = *it;
        const auto before = list.size();
        const bool moved = entry.path != path;
        entry.path = path;
        add (entry, same);
        return moved || list.size() != before;
    }

    namespace
    {
        std::string fileStem (const std::string& path)
        {
            const auto slash = path.find_last_of ("/\\");
            auto name = slash == std::string::npos ? path : path.substr (slash + 1);
            const auto dot = name.rfind ('.');
            if (dot != std::string::npos && dot > 0)
                name.resize (dot);
            return name;
        }

        // höchstens maxChars Zeichen (UTF-8-Codepoints), sonst gekürzt + „…“
        std::string clip (const std::string& s, size_t maxChars)
        {
            size_t chars = 0;
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (((unsigned char) s[i] & 0xc0) == 0x80)
                    continue;
                if (chars == maxChars - 1 && maxChars > 0)
                {
                    size_t rest = 0;   // passt der Rest genau? dann nicht kürzen
                    for (size_t j = i; j < s.size(); ++j)
                        rest += ((unsigned char) s[j] & 0xc0) != 0x80 ? size_t { 1 } : size_t { 0 };
                    if (rest <= 1)
                        return s;
                    auto cut = s.substr (0, i);
                    while (! cut.empty() && cut.back() == ' ')
                        cut.pop_back();
                    return cut + "\xe2\x80\xa6";   // …
                }
                ++chars;
            }
            return s;
        }
    }

    std::string crateLine (const CrateEntry& entry, size_t maxTitleChars)
    {
        std::string line = clip (entry.title.empty() ? fileStem (entry.path) : entry.title, maxTitleChars);
        if (std::isfinite (entry.bpm) && entry.bpm > 0.0 && entry.bpm < 10000.0)   // Wert aus dem Projekt (inf -> UB)
            line += " \xc2\xb7 " + std::to_string ((int) std::lround (entry.bpm)) + " BPM";
        if (! entry.key.empty())
            line += " \xc2\xb7 \xe2\x89\x88" + entry.key;   // · ≈
        return line;
    }
}
