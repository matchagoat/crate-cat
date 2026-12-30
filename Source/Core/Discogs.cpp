#include "Discogs.h"

#include <map>

#include <algorithm>
#include <limits>

namespace dig::discogs
{
namespace
{
    // Zum Eingrenzen, wenn kein Genre gewählt ist (ohne „Non-Music“, „Children's“ …)
    const char* const kNarrowGenres[] = { "Funk / Soul", "Jazz", "Latin", "Reggae", "Rock", "Electronic", "Pop",
                                          "Hip Hop", "Folk, World, & Country", "Blues", "Classical", "Stage & Screen" };
    const char* const kSorts[] = { "year", "title", "label", "catno" };

    std::string str (const juce::var& v) { return v.isVoid() || v.isUndefined() ? std::string() : v.toString().toStdString(); }

    int toInt (const juce::var& v)
    {
        if (v.isInt() || v.isInt64() || v.isDouble())
            return (int) v;
        return v.toString().getIntValue();
    }

    std::vector<std::string> strings (const juce::var& arr)
    {
        std::vector<std::string> out;
        if (auto* a = arr.getArray())
            for (const auto& v : *a)
                out.push_back (v.toString().toStdString());
        return out;
    }

    template <typename T>
    const T& pick (std::mt19937& rng, const std::vector<T>& v)
    {
        return v[std::uniform_int_distribution<size_t> (0, v.size() - 1) (rng)];
    }

    int randomInt (std::mt19937& rng, int lo, int hi) { return std::uniform_int_distribution<int> (lo, hi) (rng); }
}

HaveRange haveRange (Popularity p) noexcept
{
    switch (p)
    {
        case Popularity::hits:    return { 1000, std::numeric_limits<int>::max() };
        case Popularity::known:   return { 250, 999 };
        case Popularity::deep:    return { 50, 249 };
        case Popularity::obscure: return { 10, 49 };
        case Popularity::unheard: return { 0, 9 };
        case Popularity::any:     break;
    }
    return { 0, std::numeric_limits<int>::max() };
}

bool sortsDescending (Popularity p) noexcept
{
    return p == Popularity::hits || p == Popularity::known || p == Popularity::deep;
}

bool matchesPopularity (Popularity p, int have, int) noexcept
{
    const auto r = haveRange (p);
    return have >= r.min && have <= r.max;
}

std::string cleanName (const std::string& name)
{
    juce::String s = juce::String::fromUTF8 (name.c_str()).trim();
    // „ (2)“ am Ende: Discogs-Nummer für Namensgleiche
    if (s.endsWithChar (')'))
    {
        const int open = s.lastIndexOfChar ('(');
        if (open > 0 && s.substring (open + 1, s.length() - 1).containsOnly ("0123456789"))
            s = s.substring (0, open).trimEnd();
    }
    while (s.endsWithChar ('*'))
        s = s.dropLastCharacters (1).trimEnd();
    return s.toStdString();
}

std::string youtubeId (const std::string& url)
{
    const juce::String u = juce::String::fromUTF8 (url.c_str());
    if (! u.containsIgnoreCase ("youtube.com") && ! u.containsIgnoreCase ("youtu.be"))
        return {};
    juce::String id;
    if (u.contains ("v="))
        id = u.fromFirstOccurrenceOf ("v=", false, false);
    else if (u.contains ("youtu.be/"))
        id = u.fromFirstOccurrenceOf ("youtu.be/", false, false);
    else if (u.contains ("/embed/"))
        id = u.fromFirstOccurrenceOf ("/embed/", false, false);
    id = id.initialSectionContainingOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
    return id.length() >= 6 ? id.toStdString() : std::string();
}

bool parseSearch (const juce::String& json, SearchPage& out)
{
    const auto root = juce::JSON::parse (json);
    if (! root.isObject())
        return false;
    out = {};
    out.totalItems = toInt (root["pagination"]["items"]);
    if (auto* results = root["results"].getArray())
        for (const auto& r : *results)
        {
            SearchPage::Hit h;
            h.id = (int64_t) (juce::int64) r["id"];
            h.have = toInt (r["community"]["have"]);
            h.want = toInt (r["community"]["want"]);
            if (auto* labels = r["label"].getArray(); labels != nullptr && ! labels->isEmpty())
                h.label = (*labels)[0].toString().toStdString();
            if (h.id > 0)
                out.hits.push_back (h);
        }
    return root.hasProperty ("pagination") || root.hasProperty ("results");
}

bool parseRelease (const juce::String& json, Release& out)
{
    const auto root = juce::JSON::parse (json);
    if (! root.isObject() || ! root.hasProperty ("id"))
        return false;
    out = {};
    out.id = (int64_t) (juce::int64) root["id"];
    out.title = juce::String (str (root["title"])).trim().toStdString();
    if (auto* artists = root["artists"].getArray())
    {
        juce::String a;
        for (int i = 0; i < artists->size(); ++i)
        {
            const auto& art = (*artists)[i];
            a += juce::String::fromUTF8 (cleanName (str (art["anv"]).empty() ? str (art["name"]) : str (art["anv"])).c_str());
            if (i + 1 < artists->size())
            {
                const auto join = juce::String (str (art["join"])).trim();
                a += join.isEmpty() || join == "," ? juce::String (", ") : " " + join + " ";
            }
        }
        out.artist = a.toStdString();
    }
    out.year = toInt (root["year"]);
    out.country = str (root["country"]);
    out.genres = strings (root["genres"]);
    out.styles = strings (root["styles"]);
    if (auto* labels = root["labels"].getArray())
        for (const auto& l : *labels)
            if (const auto name = str (l["name"]); ! name.empty())
                out.labels.push_back (name);
    out.webUrl = str (root["uri"]);
    out.have = toInt (root["community"]["have"]);
    out.want = toInt (root["community"]["want"]);
    if (auto* images = root["images"].getArray())
    {
        for (const auto& img : *images)
            if (img["type"].toString() == "primary")
            {
                out.coverUrl = str (img["uri"]);
                break;
            }
        if (out.coverUrl.empty() && ! images->isEmpty())
            out.coverUrl = str ((*images)[0]["uri"]);
    }
    if (auto* videos = root["videos"].getArray())
        for (const auto& v : *videos)
        {
            Video video;
            video.url = str (v["uri"]);
            video.title = str (v["title"]);
            video.seconds = (double) toInt (v["duration"]);
            if (! youtubeId (video.url).empty())
                out.videos.push_back (video);
        }
    return true;
}

juce::String countPath (const std::string& format, const std::string& country, const Tag& tag, const YearRange& years)
{
    juce::String s = "/database/search?type=release&per_page=1&page=1";
    const auto add = [&s] (const char* key, const std::string& value)
    {
        if (! value.empty())
            s << "&" << key << "=" << juce::URL::addEscapeChars (juce::String::fromUTF8 (value.c_str()), true);
    };
    add ("format", format);
    add ("country", country);
    add ("genre", tag.genre);
    add ("style", tag.style);
    add ("label", tag.label);
    if (years.from > 0)
        add ("year", years.from == years.to ? std::to_string (years.from)
                                            : std::to_string (years.from) + "-" + std::to_string (years.to));
    return s;
}

int64_t combineCounts (const std::vector<CountQuery>& queries, const std::vector<int>& totals)
{
    std::map<int, int64_t> perCombo;
    for (size_t i = 0; i < queries.size() && i < totals.size(); ++i)
    {
        auto& v = perCombo[queries[i].combo];
        v = queries[i].sum ? v + totals[i] : std::max (v, (int64_t) totals[i]);
    }
    int64_t total = 0;
    for (const auto& [combo, v] : perCombo)
        total += v;
    return total;
}

bool labelMatches (const std::string& wanted, const std::string& label)
{
    return wanted.empty() || label.empty()
           || juce::String::fromUTF8 (label.c_str()).containsIgnoreCase (juce::String::fromUTF8 (wanted.c_str()));
}

juce::String errorForStatus (int status)
{
    if (status == 0)
        return juce::String::fromUTF8 ("No connection to Discogs – check your internet");
    if (status == 401 || status == 403)
        return juce::String::fromUTF8 ("Discogs rejected the token – set a new one: gear ▸ Setup");
    if (status == 429)
        return juce::String::fromUTF8 ("Discogs is slowing us down (too many requests) – wait a moment, then try again");
    if (status >= 500)
        return juce::String::fromUTF8 ("Discogs is having trouble (HTTP ") + juce::String (status) + juce::String::fromUTF8 (") – try again later");
    return "Discogs error (HTTP " + juce::String (status) + ")";
}

//==============================================================================
Digger::Digger (Filter f, uint32_t seed, std::set<int64_t> alreadySeen)
    : filter (std::move (f)), rng (seed), seen (std::move (alreadySeen))
{
    if (! filter.countries.empty())
        params.country = pick (rng, filter.countries);
    if (! filter.tags.empty())
    {
        const auto& t = pick (rng, filter.tags);
        params.genre = t.genre;
        params.style = t.style;
        params.label = t.label;
    }
    else
    {
        if (! filter.genres.empty())
            params.genre = pick (rng, filter.genres);
        if (! filter.styles.empty())
            params.style = pick (rng, filter.styles);
    }
    int yearFrom = filter.yearFrom, yearTo = filter.yearTo;
    if (! filter.years.empty())
    {
        const auto& r = pick (rng, filter.years);
        yearFrom = r.from;
        yearTo = r.to;
    }
    if (byPopularity())
    {
        params.sort = "have";
        params.sortOrder = sortsDescending (filter.popularity) ? "desc" : "asc";
    }
    if (yearFrom > 0 || yearTo > 0)
    {
        const int from = yearFrom > 0 ? yearFrom : yearTo;
        const int to = yearTo > 0 ? yearTo : yearFrom;
        narrowYearFrom = std::min (from, to);
        narrowYearTo = std::max (from, to);
        params.year = narrowYearFrom == narrowYearTo ? std::to_string (narrowYearFrom)
                                                     : std::to_string (narrowYearFrom) + "-" + std::to_string (narrowYearTo);
    }
    baseParams = params;
    baseYearFrom = narrowYearFrom;
    baseYearTo = narrowYearTo;
    startCount();
}

void Digger::startCount()
{
    state = State::count;
    page = 1;
    pagesTried = 0;
}

void Digger::resetNarrowing()
{
    params = baseParams;
    narrowYearFrom = baseYearFrom;
    narrowYearTo = baseYearTo;
    narrowedGenre = false;
    narrowedSort = false;
}

bool Digger::narrow()
{
    // 1. ein einzelnes Jahr (ohne Jahresfilter: aus 1950–2025)
    const int from = narrowYearFrom > 0 ? narrowYearFrom : kAnyYearFrom;
    const int to = narrowYearTo > 0 ? narrowYearTo : kAnyYearTo;
    if (to > from)
    {
        const int y = randomInt (rng, from, to);
        narrowYearFrom = narrowYearTo = y;
        params.year = std::to_string (y);
        return true;
    }
    // 2. ein Genre (nur wenn weder Genre noch Style noch Label gewählt ist)
    if (params.genre.empty() && params.style.empty() && params.label.empty())
    {
        params.genre = kNarrowGenres[randomInt (rng, 0, (int) std::size (kNarrowGenres) - 1)];
        narrowedGenre = true;
        return true;
    }
    // 3. zufällige Sortierung: ein anderes Fenster aus 10 000 Treffern (nicht bei Beliebtheit – da zählt die Sortierung)
    if (! narrowedSort && ! byPopularity())
    {
        params.sort = kSorts[randomInt (rng, 0, (int) std::size (kSorts) - 1)];
        params.sortOrder = randomInt (rng, 0, 1) == 0 ? "asc" : "desc";
        narrowedSort = true;
        return true;
    }
    return false;
}

juce::String Digger::searchPath (int p) const
{
    juce::String s = "/database/search?type=release&per_page=" + juce::String (kPerPage) + "&page=" + juce::String (p);
    const auto add = [&s] (const char* key, const std::string& value)
    {
        if (! value.empty())
            s << "&" << key << "=" << juce::URL::addEscapeChars (juce::String::fromUTF8 (value.c_str()), true);
    };
    add ("format", filter.format);
    add ("country", params.country);
    add ("genre", params.genre);
    add ("style", params.style);
    add ("label", params.label);
    add ("year", params.year);
    add ("sort", params.sort);
    add ("sort_order", params.sortOrder);
    return s;
}

juce::String Digger::nextRequest() const
{
    switch (state)
    {
        case State::count:   return searchPath (1);
        case State::page:    return searchPath (page);
        case State::release: return "/releases/" + juce::String (releaseId);
        case State::done:
        case State::failed:  break;
    }
    return {};
}

void Digger::fail (const juce::String& message)
{
    state = State::failed;
    error = message;
}

void Digger::pickCandidate()
{
    candidates.erase (std::remove_if (candidates.begin(), candidates.end(),
                                      [this] (const SearchPage::Hit& h)
                                      { return seen.count (h.id) > 0 || ! matchesPopularity (filter.popularity, h.have, h.want)
                                               || ! labelMatches (params.label, h.label); }),
                      candidates.end());
    if (candidates.empty() && byPopularity())
        return nextPopularityPage();
    if (candidates.empty())
    {
        // Seite gibt nichts her: andere Seite, sonst anders eingrenzen (Label-Suche: mehr Versuche, s. labelPageExhausted)
        if (++pagesTried < (params.label.empty() ? 4 : 6) && pageCount > 1)
        {
            page = randomInt (rng, 1, pageCount);
            state = State::page;
            return;
        }
        return giveUp();
    }
    const auto i = std::uniform_int_distribution<size_t> (0, candidates.size() - 1) (rng);
    releaseId = candidates[i].id;
    candidates.erase (candidates.begin() + (std::ptrdiff_t) i);
    seen.insert (releaseId);
    state = State::release;
}

void Digger::giveUp()
{
    if (++emptyRetries < 4 && (narrowYearTo > narrowYearFrom || baseYearTo > baseYearFrom || baseYearFrom == 0))
    {
        resetNarrowing();
        narrow();
        startCount();
        return;
    }
    fail (byPopularity() ? juce::String::fromUTF8 ("No new record found with this popularity – try another level?")
                         : juce::String::fromUTF8 ("No new record found with these filters – loosen them?"));
    noMatch = true;
}

bool hasAlternatives (const Filter& f) noexcept
{
    return f.countries.size() > 1 || f.tags.size() > 1 || f.years.size() > 1
           || (f.tags.empty() && (f.genres.size() > 1 || f.styles.size() > 1));
}

void Digger::examinePopularityPage (const SearchPage& result)
{
    const auto band = haveRange (filter.popularity);
    candidates.clear();
    int minHave = std::numeric_limits<int>::max(), maxHave = -1;
    for (const auto& h : result.hits)
    {
        minHave = std::min (minHave, h.have);
        maxHave = std::max (maxHave, h.have);
        if (h.have >= band.min && h.have <= band.max && seen.count (h.id) == 0 && labelMatches (params.label, h.label))
            candidates.push_back (h);
    }
    if (! candidates.empty())
        return pickCandidate();

    // Sortiert nach Besitzern: liegt die Stufe weiter hinten oder weiter vorn?
    const bool desc = sortsDescending (filter.popularity);
    if (result.hits.empty())
        hi = page - 1;                                            // hinter dem Ende
    else if (desc ? minHave > band.max : maxHave < band.min)
        lo = page + 1;                                            // noch zu beliebt (absteigend) / zu unbekannt (aufsteigend)
    else if (desc ? maxHave < band.min : minHave > band.max)
        hi = page - 1;
    // sonst: Seite liegt in der Stufe, aber alles schon gehört -> Nachbarseite (nextPopularityPage)
    nextPopularityPage();
}

void Digger::nextPopularityPage()
{
    if (lo > hi || ++pagesTried > 12)
        return giveUp();
    if (page >= lo && page <= hi)
    {
        // Seite liegt in der Stufe: Nachbarseite (in der Nähe sind die Platten ähnlich beliebt)
        const int from = std::max (lo, page - 2), to = std::min (hi, page + 2);
        if (to == from)
            return giveUp();
        int next = page;
        while (next == page)
            next = randomInt (rng, from, to);
        page = next;
    }
    else
        page = randomInt (rng, lo, hi);
    state = State::page;
}

void Digger::feed (int httpStatus, const juce::String& body)
{
    if (isDone())
        return;
    ++requests;

    if (httpStatus != 200)
    {
        if (state == State::release && httpStatus == 404)
            pickCandidate();   // Release gelöscht: nächste Platte von derselben Seite
        else if (state == State::page && httpStatus == 404)
            startCount();      // Seite gibt es nicht mehr: neu zählen
        else
            fail (errorForStatus (httpStatus));
    }
    else if (state == State::count || state == State::page)
    {
        SearchPage result;
        if (! parseSearch (body, result))
            fail (juce::String::fromUTF8 ("Unreadable answer from Discogs"));
        else if (state == State::count)
        {
            currentTotal = result.totalItems;
            if (firstTotal < 0)
                firstTotal = currentTotal;
            if (currentTotal == 0)
            {
                // Eingrenzung zu eng (z. B. ein Jahr ohne Platten): nochmal anders eingrenzen
                const bool narrowed = params.year != baseParams.year || narrowedGenre || narrowedSort;
                if (narrowed && ++emptyRetries < 5)
                {
                    resetNarrowing();
                    narrow();
                    startCount();
                }
                else
                {
                    fail (juce::String::fromUTF8 ("No record fits these filters"));
                    noMatch = true;
                }
            }
            else if (currentTotal > kMaxReachable && narrow())
                startCount();
            else
            {
                pageCount = (std::min (currentTotal, kMaxReachable) + kPerPage - 1) / kPerPage;
                if (byPopularity())
                {
                    lo = 1;
                    hi = std::max (1, pageCount);
                    page = 1;
                    pagesTried = 0;
                    examinePopularityPage (result);
                    return checkRequestLimit();
                }
                page = 1;
                labelPageExhausted (result);   // Seite 1 ohne echte Label-Platte: keine weitere Seite
                page = randomInt (rng, 1, std::max (1, pageCount));
                if (page == 1)
                {
                    candidates = result.hits;
                    pickCandidate();
                }
                else
                    state = State::page;
            }
        }
        else if (byPopularity())
            examinePopularityPage (result);
        else
        {
            labelPageExhausted (result);
            candidates = result.hits;
            pickCandidate();
        }
    }
    else if (state == State::release)
    {
        Release r;
        if (! parseRelease (body, r))
            fail (juce::String::fromUTF8 ("Unreadable answer from Discogs"));
        else
        {
            std::vector<Video> usable;
            for (const auto& v : r.videos)
                if (v.seconds <= 0.0 || (v.seconds >= kMinVideoSeconds && v.seconds <= kMaxVideoSeconds))
                    usable.push_back (v);
            const bool labelOk = params.label.empty() || r.labels.empty()
                                 || std::any_of (r.labels.begin(), r.labels.end(),
                                                 [this] (const std::string& l) { return labelMatches (params.label, l); });
            if (usable.empty() || ! labelOk)
                pickCandidate();   // keine passenden Videos / Label nur als Verlag: andere Platte
            else
            {
                r.chosen = pick (rng, usable);
                release = std::move (r);
                state = State::done;
            }
        }
    }

    checkRequestLimit();
}

void Digger::labelPageExhausted (const SearchPage& result)
{
    // Bei „label=“ stehen die echten Platten des Labels vorn, dahinter nur noch Verlags-Treffer.
    // Seite ohne echte Platte -> ab hier nichts mehr: weitere Seiten nur noch davor suchen.
    if (params.label.empty() || byPopularity())
        return;
    const bool any = std::any_of (result.hits.begin(), result.hits.end(),
                                  [this] (const SearchPage::Hit& h) { return labelMatches (params.label, h.label); });
    if (! any)
        pageCount = std::max (1, std::min (pageCount, page - 1));
}

void Digger::checkRequestLimit()
{
    if (! isDone() && requests >= kMaxRequests)
    {
        fail (juce::String::fromUTF8 ("No matching record after ") + juce::String (kMaxRequests)
              + juce::String::fromUTF8 (" requests – loosen the filters?"));
        noMatch = true;
    }
}
}
