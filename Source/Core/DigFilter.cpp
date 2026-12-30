#include "DigFilter.h"

#include <algorithm>

namespace dig::filter
{
namespace dc = dig::discogs;

namespace
{
    juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }
    juce::String u8 (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

    template <typename T>
    const T& pick (std::mt19937& rng, const std::vector<T>& v)
    {
        return v[std::uniform_int_distribution<size_t> (0, v.size() - 1) (rng)];
    }

    // Würfel „Land“: nur Länder, aus denen genug Platten kommen (sonst bleibt die Suche oft leer)
    constexpr int kRollCountryMinVinyl = 5000;
}

const std::vector<StyleChoice>& styles()
{
    // alle Namen gibt es bei Discogs (Vinyl-Treffer in Klammern); „Library“ kennt Discogs nicht als Style –
    // Library Music erkennt man an den Labels
    static const std::vector<StyleChoice> list {
        { "soulfunk", "Soul \xc2\xb7 Funk", { { "Funk / Soul", "", "" } } },                       // 813 765
        { "mpb", "MPB", { { "", "MPB", "" } } },                                                      // 24 883
        { "jazz", "Jazz", { { "Jazz", "", "" } } },                                                   // 720 993
        { "library", "Library", { { "", "", "KPM Music" }, { "", "", "De Wolfe" },
                                  { "", "", "Bruton Music" }, { "", "", "Sonoton" }, { "", "", "Conroy" },
                                  { "", "", "Montparnasse 2000" },
                                  { "", "", "Coloursound Library" }, { "", "", "Themes International" },
                                  { "", "", "Cavendish Music" }, { "", "", "Selected Sound" },
                                  { "", "", "Tele Music" }, { "", "", "Parry Music" }, { "", "", "Studio G" },
                                  { "", "", "Southern Library Of Recorded Music" },
                                  { "", "", "Chappell Recorded Music Library" }, { "", "", "Amphonic Music" },
                                  { "", "", "Musique Pour L'Image" }, { "", "", "Peer International Library Limited" } } },
        { "psych", "Psych", { { "", "Psychedelic Rock", "" }, { "", "Psychedelic", "" } } },
        { "soundtrack", "Soundtrack", { { "", "Soundtrack", "" }, { "", "Score", "" } } },
        { "gospel", "Gospel", { { "", "Gospel", "" } } },
        { "disco", "Disco", { { "", "Disco", "" } } },
        { "latin", "Latin", { { "Latin", "", "" } } },
        { "reggae", "Reggae \xc2\xb7 Dub", { { "Reggae", "", "" } } },
        { "afro", "Afro", { { "", "Afrobeat", "" }, { "", "Highlife", "" }, { "", "Afro-Cuban", "" } } },
        { "bollywood", "Bollywood", { { "", "Bollywood", "" } } },
        { "folkworld", "Folk \xc2\xb7 World", { { "Folk, World, & Country", "", "" } } },
        { "rock", "Rock", { { "Rock", "", "" } } },
        { "electronic", "Electronic", { { "Electronic", "", "" } } },
        { "hiphop", "Hip Hop", { { "Hip Hop", "", "" } } },
        { "pop", "Pop", { { "Pop", "", "" } } },
    };
    return list;
}

const std::vector<Decade>& decades()
{
    static const std::vector<Decade> list { { "60s", 1960, 1969 }, { "70s", 1970, 1979 }, { "80s", 1980, 1989 },
                                            { "90s", 1990, 1999 }, { "00s", 2000, 2009 }, { "10s", 2010, 2019 },
                                            { "20s", 2020, 2029 } };
    return list;
}

const std::vector<PopularityChoice>& popularities()
{
    static const std::vector<PopularityChoice> list {
        { dc::Popularity::hits, "Hits", "hits", "1000+ Discogs collectors have it" },
        { dc::Popularity::known, "Known", "known", "250 \xe2\x80\x93 999 collectors" },
        { dc::Popularity::deep, "Deep", "deep", "50 \xe2\x80\x93 249 collectors" },
        { dc::Popularity::obscure, "Obscure", "obscure", "10 \xe2\x80\x93 49 collectors" },
        { dc::Popularity::unheard, "Unheard", "unheard", "fewer than 10 collectors" },
    };
    return list;
}

const std::vector<Country>& countries()
{
    // Die 150 Länder mit den meisten Vinyl-Releases bei Discogs (Discogs-Schreibweise)
    static const std::vector<Country> list {
        { "Algeria", 2969 }, { "Angola", 2368 }, { "Antigua & Barbuda", 107 }, { "Argentina", 54982 },
        { "Aruba", 136 }, { "Australia", 188016 }, { "Austria", 51270 }, { "Bahamas", 787 }, { "Bahrain", 202 },
        { "Bangladesh", 109 }, { "Barbados", 5771 }, { "Belarus", 163 }, { "Belgium", 104608 }, { "Benin", 650 },
        { "Bermuda", 224 }, { "Bolivia", 12156 }, { "Brazil", 118655 }, { "Bulgaria", 9505 }, { "Cambodia", 320 },
        { "Cameroon", 653 }, { "Canada", 332549 }, { "Cape Verde", 129 }, { "Chile", 15470 }, { "China", 4783 },
        { "Colombia", 50361 }, { "Congo", 2549 }, { "Congo, Democratic Republic of the", 1991 },
        { "Congo, Republic of the", 2533 }, { "Costa Rica", 8842 }, { "Croatia", 1785 }, { "Cuba", 6364 },
        { "Curaçao", 373 }, { "Cyprus", 351 }, { "Czech Republic", 7524 }, { "Czechoslovakia", 41868 },
        { "Dahomey", 486 }, { "Denmark", 46859 }, { "Dominican Republic", 2433 }, { "Ecuador", 21740 },
        { "Egypt", 3011 }, { "El Salvador", 3410 }, { "Estonia", 2193 }, { "Ethiopia", 412 },
        { "Faroe Islands", 372 }, { "Finland", 45966 }, { "France", 432677 }, { "French Polynesia", 246 },
        { "Gabon", 205 }, { "Georgia", 222 }, { "German Democratic Republic (GDR)", 19176 }, { "Germany", 669391 },
        { "Ghana", 3046 }, { "Greece", 79465 }, { "Greenland", 99 }, { "Guadeloupe", 847 }, { "Guatemala", 6848 },
        { "Guinea", 226 }, { "Guyana", 290 }, { "Haiti", 487 }, { "Honduras", 517 }, { "Hong Kong", 12372 },
        { "Hungary", 12933 }, { "Iceland", 3660 }, { "India", 24432 }, { "Indonesia", 5796 }, { "Iran", 5122 },
        { "Iraq", 187 }, { "Ireland", 29544 }, { "Israel", 17037 }, { "Italy", 336164 }, { "Ivory Coast", 2016 },
        { "Jamaica", 132668 }, { "Japan", 276688 }, { "Kazakhstan", 116 }, { "Kenya", 7823 }, { "Korea", 20930 },
        { "Kuwait", 476 }, { "Latvia", 600 }, { "Lebanon", 7128 }, { "Libya", 244 }, { "Liechtenstein", 274 },
        { "Lithuania", 1861 }, { "Luxembourg", 1615 }, { "Macedonia", 238 }, { "Madagascar", 3151 },
        { "Malaysia", 10588 }, { "Malta", 483 }, { "Martinique", 531 }, { "Mauritius", 744 }, { "Mexico", 91845 },
        { "Mongolia", 216 }, { "Morocco", 3710 }, { "Mozambique", 1753 }, { "Netherlands", 233288 },
        { "Netherlands Antilles", 484 }, { "New Zealand", 71479 }, { "Nicaragua", 1441 }, { "Nigeria", 12117 },
        { "North Korea", 276 }, { "Norway", 37467 }, { "Pakistan", 8321 }, { "Panama", 11310 }, { "Paraguay", 450 },
        { "Peru", 36235 }, { "Philippines", 19063 }, { "Poland", 27217 }, { "Portugal", 50028 },
        { "Puerto Rico", 5160 }, { "Reunion", 1240 }, { "Rhodesia", 2722 }, { "Romania", 13269 },
        { "Russia", 12840 }, { "Saudi Arabia", 440 }, { "Senegal", 127 }, { "Serbia", 582 }, { "Seychelles", 163 },
        { "Singapore", 14185 }, { "Slovakia", 2453 }, { "Slovenia", 1185 }, { "South Africa", 54986 },
        { "South Korea", 20647 }, { "Spain", 237576 }, { "Sri Lanka", 336 }, { "Sudan", 303 }, { "Suriname", 893 },
        { "Sweden", 96253 }, { "Switzerland", 55849 }, { "Syria", 392 }, { "Taiwan", 13693 }, { "Tanzania", 138 },
        { "Thailand", 20172 }, { "Togo", 138 }, { "Trinidad & Tobago", 4541 }, { "Tunisia", 567 },
        { "Turkey", 23243 }, { "Uganda", 280 }, { "UK", 1015757 }, { "Ukraine", 1756 },
        { "United Arab Emirates", 236 }, { "Upper Volta", 136 }, { "Uruguay", 9117 }, { "US", 2152890 },
        { "USSR", 100612 }, { "Venezuela", 43379 }, { "Vietnam", 1527 }, { "Yemen", 153 }, { "Yugoslavia", 40468 },
        { "Zaire", 2514 }, { "Zambia", 2611 }, { "Zimbabwe", 4014 }
    };
    return list;
}

const std::vector<std::string>& quickCountries()
{
    static const std::vector<std::string> list { "Brazil", "Turkey", "Japan", "Nigeria", "Italy", "India",
                                                 "Greece", "Jamaica", "France", "Ethiopia", "Colombia", "US" };
    return list;
}

bool isKnownCountry (const std::string& name)
{
    const auto& list = countries();
    return std::any_of (list.begin(), list.end(), [&name] (const Country& c) { return name == c.name; });
}

int yearMax()
{
    return juce::jmax (2025, juce::Time::getCurrentTime().getYear());
}

//==============================================================================
Selection defaultSelection()
{
    Selection s;
    s.styles = { "soulfunk", "jazz", "latin" };
    s.decades = { 1960, 1970, 1980 };
    return s;
}

Selection anySelection()
{
    return {};
}

void toggleCountry (Selection& s, const std::string& name)
{
    if (s.countries.erase (name) == 0 && isKnownCountry (name))
        s.countries.insert (name);
}

void toggleDecade (Selection& s, int fromYear)
{
    s.yearFrom = s.yearTo = 0;
    if (s.decades.erase (fromYear) == 0)
        for (const auto& d : decades())
            if (d.from == fromYear)
                s.decades.insert (fromYear);
}

void setYearSpan (Selection& s, int from, int to)
{
    s.decades.clear();
    from = juce::jlimit (kYearMin, yearMax(), from);
    to = juce::jlimit (kYearMin, yearMax(), to);
    if (from > to)
        std::swap (from, to);
    if (from == kYearMin && to == yearMax())
        s.yearFrom = s.yearTo = 0;   // ganze Spanne = jedes Jahr
    else
    {
        s.yearFrom = from;
        s.yearTo = to;
    }
}

void togglePopularity (Selection& s, dc::Popularity p)
{
    s.popularity = s.popularity == p ? dc::Popularity::any : p;
}

void toggleStyle (Selection& s, const std::string& id)
{
    if (s.styles.erase (id) == 0)
        for (const auto& st : styles())
            if (id == st.id)
                s.styles.insert (id);
}

std::pair<int, int> yearSpan (const Selection& s)
{
    if (s.yearFrom > 0)
        return { s.yearFrom, s.yearTo };
    if (s.decades.empty())
        return { 0, 0 };
    const int first = *s.decades.begin(), last = *s.decades.rbegin();
    return { first, juce::jmin (last + 9, yearMax()) };
}

//==============================================================================
void rollCountry (Selection& s, std::mt19937& rng)
{
    std::vector<std::string> candidates;
    for (const auto& c : countries())
        if (c.vinyl >= kRollCountryMinVinyl)
            candidates.push_back (c.name);
    s.countries = { pick (rng, candidates) };
}

void rollYears (Selection& s, std::mt19937& rng)
{
    s.yearFrom = s.yearTo = 0;
    s.decades = { pick (rng, decades()).from };
}

void rollPopularity (Selection& s, std::mt19937& rng)
{
    s.popularity = pick (rng, popularities()).value;
}

void rollStyle (Selection& s, std::mt19937& rng)
{
    s.styles = { pick (rng, styles()).id };
}

void rollAll (Selection& s, std::mt19937& rng)
{
    rollCountry (s, rng);
    rollYears (s, rng);
    rollPopularity (s, rng);
    rollStyle (s, rng);
}

//==============================================================================
dc::Filter toDiscogs (const Selection& s, std::mt19937& rng)
{
    dc::Filter f;
    f.countries.assign (s.countries.begin(), s.countries.end());
    for (const auto& st : styles())
        if (s.styles.count (st.id) > 0)
            f.tags.push_back (pick (rng, st.tags));
    if (s.yearFrom > 0)
    {
        f.yearFrom = s.yearFrom;
        f.yearTo = s.yearTo;
    }
    else
        for (const auto& d : decades())
            if (s.decades.count (d.from) > 0)
                f.years.push_back ({ d.from, juce::jmin (d.to, yearMax()) });
    f.popularity = s.popularity;
    return f;
}

std::vector<dc::YearRange> mergedYears (const Selection& s)
{
    std::vector<dc::YearRange> out;
    if (s.yearFrom > 0)
        return { { s.yearFrom, s.yearTo } };
    for (const auto& d : decades())
        if (s.decades.count (d.from) > 0)
        {
            const dc::YearRange r { d.from, juce::jmin (d.to, yearMax()) };
            if (! out.empty() && out.back().to + 1 == r.from)
                out.back().to = r.to;
            else
                out.push_back (r);
        }
    return out;
}

std::vector<dc::CountQuery> countQueries (const Selection& s)
{
    std::vector<std::string> countryList (s.countries.begin(), s.countries.end());
    if (countryList.empty())
        countryList.push_back ({});
    auto years = mergedYears (s);
    if (years.empty())
        years.push_back ({ 0, 0 });
    struct Group { std::vector<dc::Tag> tags; bool sum; };
    std::vector<Group> groups;
    for (const auto& st : styles())
        if (s.styles.count (st.id) > 0)
            groups.push_back ({ st.tags, ! st.tags.empty() && ! st.tags.front().label.empty() });   // Labels addieren, Synonym-Styles: Maximum
    if (groups.empty())
        groups.push_back ({ { dc::Tag {} }, true });

    std::vector<dc::CountQuery> out;
    int combo = 0;
    for (const auto& c : countryList)
        for (const auto& y : years)
            for (const auto& g : groups)
            {
                for (const auto& t : g.tags)
                    out.push_back ({ dc::countPath ("Vinyl", c, t, y), combo, g.sum });
                ++combo;
            }
    return out;
}

juce::String countText (int64_t n)
{
    if (n >= 1000)
        n = (n + 50) / 100 * 100;
    auto digits = juce::String (n);
    juce::String out;
    for (int i = 0; i < digits.length(); ++i)
    {
        if (i > 0 && (digits.length() - i) % 3 == 0)
            out << ",";
        out << juce::String::charToString (digits[i]);
    }
    return out;
}

juce::String countriesText (const Selection& s)
{
    if (s.countries.empty())
        return "Anywhere";
    auto t = u8 (*s.countries.begin());
    if (s.countries.size() > 1)
        t << " +" << (int) s.countries.size() - 1;
    return t;
}

juce::String yearsText (const Selection& s)
{
    if (s.yearFrom > 0)
        return s.yearFrom == s.yearTo ? juce::String (s.yearFrom)
                                      : juce::String (s.yearFrom) + u8 ("\xe2\x80\x93") + juce::String (s.yearTo);
    if (s.decades.empty())
        return "Any year";
    // zusammenhängende Jahrzehnte als Spanne, sonst einzeln
    bool contiguous = true;
    int prev = -1;
    for (int d : s.decades)
    {
        if (prev >= 0 && d != prev + 10)
            contiguous = false;
        prev = d;
    }
    if (s.decades.size() == 1)
        for (const auto& d : decades())
            if (d.from == *s.decades.begin())
                return d.label;
    if (contiguous)
    {
        const auto span = yearSpan (s);
        return juce::String (span.first) + u8 ("\xe2\x80\x93") + juce::String (span.second);
    }
    juce::StringArray parts;
    for (const auto& d : decades())
        if (s.decades.count (d.from) > 0)
            parts.add (d.label);
    return parts.joinIntoString (", ");
}

juce::String popularityText (const Selection& s)
{
    for (const auto& p : popularities())
        if (p.value == s.popularity)
            return p.label;
    return "Any popularity";
}

juce::String stylesText (const Selection& s)
{
    if (s.styles.empty())
        return "Any style";
    juce::String first;
    for (const auto& st : styles())
        if (s.styles.count (st.id) > 0)
        {
            first = u8 (st.label);
            break;
        }
    if (s.styles.size() > 1)
        first << " +" << (int) s.styles.size() - 1;
    return first;
}

juce::String summary (const Selection& s)
{
    const auto bar = u8 (" \xe2\x94\x82 ");   // „│“
    return countriesText (s) + bar + yearsText (s) + bar + popularityText (s) + bar + stylesText (s);
}

//==============================================================================
juce::String toJson (const Selection& s)
{
    auto* obj = new juce::DynamicObject();
    juce::Array<juce::var> c, d, st;
    for (const auto& x : s.countries)
        c.add (u8 (x));
    for (int x : s.decades)
        d.add (x);
    for (const auto& x : s.styles)
        st.add (u8 (x));
    obj->setProperty ("countries", c);
    obj->setProperty ("decades", d);
    obj->setProperty ("yearFrom", s.yearFrom);
    obj->setProperty ("yearTo", s.yearTo);
    juce::String pop = "any";
    for (const auto& p : popularities())
        if (p.value == s.popularity)
            pop = p.id;
    obj->setProperty ("popularity", pop);
    obj->setProperty ("styles", st);
    return juce::JSON::toString (juce::var (obj), true);
}

Selection fromJson (const juce::String& json)
{
    const auto v = juce::JSON::parse (json);
    if (! v.isObject())
        return defaultSelection();
    Selection s;
    if (auto* a = v.getProperty ("countries", {}).getArray())
        for (const auto& x : *a)
            if (isKnownCountry (x.toString().toStdString()))
                s.countries.insert (x.toString().toStdString());
    if (auto* a = v.getProperty ("decades", {}).getArray())
        for (const auto& x : *a)
            for (const auto& d : decades())
                if ((int) x == d.from)
                    s.decades.insert (d.from);
    const int from = v.getProperty ("yearFrom", 0), to = v.getProperty ("yearTo", 0);
    if (from > 0 && to > 0)
    {
        setYearSpan (s, from, to);
    }
    const auto pop = v.getProperty ("popularity", "any").toString();
    for (const auto& p : popularities())
        if (pop == p.id)
            s.popularity = p.value;
    if (auto* a = v.getProperty ("styles", {}).getArray())
        for (const auto& x : *a)
            for (const auto& st : styles())
                if (x.toString() == st.id)
                    s.styles.insert (st.id);
    return s;
}
}
