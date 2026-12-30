#include <JuceHeader.h>
#include "Core/DigFilter.h"
#include "TestHelpers.h"

#include <map>
#include <set>

using testing::u8;
namespace df = dig::filter;
namespace dc = dig::discogs;

// Filter-Sheet ohne Oberfläche: Auswahl, Würfel, Discogs-Suche, Filterleiste, Projekt
class FilterCoreTests final : public juce::UnitTest
{
public:
    FilterCoreTests() : juce::UnitTest ("Filter", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Auswahl : 150 Länder (12 Schnellwahl), 7 Jahrzehnte, 5 Stufen, 17 Styles"));
        {
            expectEquals ((int) df::countries().size(), 150);
            std::set<std::string> names;
            for (const auto& c : df::countries())
            {
                expect (c.vinyl >= 99, c.name);
                names.insert (c.name);
            }
            expectEquals ((int) names.size(), 150, u8 ("keine doppelten Namen"));
            for (size_t i = 1; i < df::countries().size(); ++i)
                expect (juce::String (df::countries()[i - 1].name).compareIgnoreCase (df::countries()[i].name) < 0,
                        df::countries()[i].name);
            expectEquals ((int) df::quickCountries().size(), 12);
            for (const auto& q : df::quickCountries())
                expect (df::isKnownCountry (q), q);
            expect (! df::isKnownCountry ("Atlantis"));
            expectEquals ((int) df::decades().size(), 7);
            expectEquals ((int) df::popularities().size(), 5);
            expectEquals ((int) df::styles().size(), 17);
            std::set<std::string> ids;
            for (const auto& s : df::styles())
            {
                expect (! s.tags.empty(), s.id);
                ids.insert (s.id);
                for (const auto& t : s.tags)
                    expectEquals ((int) ! t.genre.empty() + (int) ! t.style.empty() + (int) ! t.label.empty(), 1,
                                  u8 ("Tag = genau eines von Genre/Style/Label: ") + s.id);
            }
            expectEquals ((int) ids.size(), 17);
            expect (df::yearMax() >= 2025);
        }

        beginTest (u8 ("Chips an/aus; Jahrzehnte ↔ freie Spanne; Beliebtheit: nochmal = aus"));
        {
            auto s = df::anySelection();
            expect (s.countries.empty() && s.decades.empty() && s.styles.empty() && s.popularity == dc::Popularity::any);
            df::toggleCountry (s, "Brazil");
            df::toggleCountry (s, "Japan");
            df::toggleCountry (s, "Atlantis");
            expect (s.countries == std::set<std::string> { "Brazil", "Japan" });
            df::toggleCountry (s, "Brazil");
            expect (s.countries == std::set<std::string> { "Japan" });

            df::toggleDecade (s, 1970);
            df::toggleDecade (s, 1960);
            df::toggleDecade (s, 1955);   // gibt es nicht
            expect (s.decades == std::set<int> { 1960, 1970 });
            expect (df::yearSpan (s) == std::pair<int, int> { 1960, 1979 });
            df::setYearSpan (s, 1982, 1965);
            expect (s.decades.empty() && s.yearFrom == 1965 && s.yearTo == 1982);
            expect (df::yearSpan (s) == std::pair<int, int> { 1965, 1982 });
            df::toggleDecade (s, 1990);
            expect (s.yearFrom == 0 && s.decades == std::set<int> { 1990 }, u8 ("Jahrzehnt löscht die freie Spanne"));
            df::setYearSpan (s, 1800, 3000);
            expect (s.yearFrom == 0 && s.decades.empty(), u8 ("ganze Spanne = jedes Jahr"));
            expect (df::yearSpan (s) == std::pair<int, int> { 0, 0 });

            df::togglePopularity (s, dc::Popularity::deep);
            expect (s.popularity == dc::Popularity::deep);
            df::togglePopularity (s, dc::Popularity::hits);
            expect (s.popularity == dc::Popularity::hits);
            df::togglePopularity (s, dc::Popularity::hits);
            expect (s.popularity == dc::Popularity::any);

            df::toggleStyle (s, "mpb");
            df::toggleStyle (s, "library");
            df::toggleStyle (s, "kein-style");
            expect (s.styles == std::set<std::string> { "mpb", "library" });
            df::toggleStyle (s, "mpb");
            expect (s.styles == std::set<std::string> { "library" });
        }

        beginTest (u8 ("Discogs-Suche: Länder, ein Tag je Style (Library = Label), Jahrzehnte oder Spanne, Beliebtheit"));
        {
            std::mt19937 rng (7);
            auto s = df::defaultSelection();
            auto f = df::toDiscogs (s, rng);
            expect (f.countries.empty());
            expectEquals ((int) f.tags.size(), 3);
            expect (f.tags[0].genre == "Funk / Soul" && f.tags[1].genre == "Jazz" && f.tags[2].genre == "Latin");
            expectEquals ((int) f.years.size(), 3);
            expect (f.years[0] == dc::YearRange { 1960, 1969 } && f.years[2] == dc::YearRange { 1980, 1989 });
            expect (f.yearFrom == 0 && f.popularity == dc::Popularity::any && f.format == "Vinyl");

            df::Selection lib;
            lib.styles = { "library" };
            lib.countries = { "UK", "France" };
            df::setYearSpan (lib, 1968, 1979);
            lib.popularity = dc::Popularity::obscure;
            std::set<std::string> labels;
            for (int i = 0; i < 200; ++i)
            {
                const auto g = df::toDiscogs (lib, rng);
                expect (g.tags.size() == 1 && g.tags[0].genre.empty() && ! g.tags[0].label.empty());
                labels.insert (g.tags[0].label);
                expect (g.yearFrom == 1968 && g.yearTo == 1979 && g.years.empty());
                expect (g.countries == std::vector<std::string> { "France", "UK" });
                expect (g.popularity == dc::Popularity::obscure);
            }
            expect (labels.size() >= 15, juce::String ((int) labels.size()));

            // Jahrzehnt 20s endet im aktuellen Jahr
            df::Selection now;
            df::toggleDecade (now, 2020);
            const auto h = df::toDiscogs (now, rng);
            expect (h.years.size() == 1 && h.years[0].to == juce::jmin (2029, df::yearMax()));
            // alles Any = Discogs ohne Einschränkung
            const auto any = df::toDiscogs (df::anySelection(), rng);
            expect (any.countries.empty() && any.tags.empty() && any.years.empty() && any.yearFrom == 0);
        }

        beginTest (u8 ("Filterleiste: kurz und lesbar"));
        {
            expectEquals (df::summary (df::anySelection()),
                          u8 ("Anywhere │ Any year │ Any popularity │ Any style"));
            expectEquals (df::summary (df::defaultSelection()), u8 ("Anywhere │ 1960–1989 │ Any popularity │ Soul · Funk +2"));
            df::Selection s;
            s.countries = { "Japan" };
            s.decades = { 1970 };
            s.popularity = dc::Popularity::obscure;
            s.styles = { "mpb" };
            expectEquals (df::summary (s), u8 ("Japan │ 70s │ Obscure │ MPB"));
            s.countries = { "Japan", "Brazil", "Nigeria" };
            s.decades = { 1960, 1980 };
            expectEquals (df::countriesText (s), juce::String ("Brazil +2"));
            expectEquals (df::yearsText (s), juce::String ("60s, 80s"));
            df::setYearSpan (s, 1965, 1965);
            expectEquals (df::yearsText (s), juce::String ("1965"));
            df::setYearSpan (s, 1965, 1982);
            expectEquals (df::yearsText (s), u8 ("1965–1982"));
        }

        beginTest (u8 ("Würfel: zufällig, aber immer gültig; jede Kategorie für sich"));
        {
            std::mt19937 rng (3);
            std::map<std::string, int> countryCount;
            std::set<int> decadeSeen;
            std::set<dc::Popularity> popSeen;
            std::set<std::string> styleSeen;
            for (int i = 0; i < 400; ++i)
            {
                auto s = df::defaultSelection();
                df::rollCountry (s, rng);
                expectEquals ((int) s.countries.size(), 1);
                expect (s.styles == df::defaultSelection().styles && s.decades == df::defaultSelection().decades,
                        u8 ("Länder-Würfel ändert nur die Länder"));
                for (const auto& c : df::countries())
                    if (c.name == *s.countries.begin())
                        expect (c.vinyl >= 5000, c.name);
                ++countryCount[*s.countries.begin()];

                df::rollAll (s, rng);
                expect (s.countries.size() == 1 && s.decades.size() == 1 && s.styles.size() == 1 && s.yearFrom == 0);
                expect (s.popularity != dc::Popularity::any);
                decadeSeen.insert (*s.decades.begin());
                popSeen.insert (s.popularity);
                styleSeen.insert (*s.styles.begin());
            }
            expect (countryCount.size() >= 30, juce::String ((int) countryCount.size()));
            expectEquals ((int) decadeSeen.size(), 7);
            expectEquals ((int) popSeen.size(), 5);
            expectEquals ((int) styleSeen.size(), 17);

            auto s = df::defaultSelection();
            df::setYearSpan (s, 1965, 1982);
            df::rollYears (s, rng);
            expect (s.yearFrom == 0 && s.decades.size() == 1, u8 ("Jahre-Würfel ersetzt die freie Spanne"));
        }

        beginTest (u8 ("Zählen (6.7): Kombinationen, Jahrzehnte verbunden, Synonyme als Maximum, Labels addiert, Zahl als Text"));
        {
            const auto param = [] (const juce::String& path, const juce::String& key)
            {
                const juce::URL url ("https://api.discogs.com" + path);
                const int i = url.getParameterNames().indexOf (key);
                return i >= 0 ? url.getParameterValues()[i] : juce::String();
            };
            // Startauswahl: überall, 60s–80s als ein Bereich, 3 Styles -> 3 Abfragen
            auto q = df::countQueries (df::defaultSelection());
            expectEquals ((int) q.size(), 3);
            for (const auto& c : q)
            {
                expectEquals (param (c.path, "year"), juce::String ("1960-1989"), c.path);
                expectEquals (param (c.path, "per_page"), juce::String ("1"));
                expectEquals (param (c.path, "format"), juce::String ("Vinyl"));
                expect (param (c.path, "country").isEmpty());
            }
            // alles Any: eine Abfrage ohne Filter außer Vinyl
            q = df::countQueries (df::anySelection());
            expectEquals ((int) q.size(), 1);
            expect (param (q[0].path, "year").isEmpty() && param (q[0].path, "genre").isEmpty());

            // 2 Länder × (60s, 80s getrennt) × Psych (2 Synonym-Styles) = 8 Abfragen in 4 Gruppen, Maximum je Gruppe
            df::Selection s = df::anySelection();
            s.countries = { "Japan", "Brazil" };
            s.decades = { 1960, 1980 };
            s.styles = { "psych" };
            q = df::countQueries (s);
            expectEquals ((int) q.size(), 8);
            std::set<int> combos;
            for (const auto& c : q)
            {
                combos.insert (c.combo);
                expect (! c.sum, u8 ("Synonyme: Maximum"));
            }
            expectEquals ((int) combos.size(), 4);
            expect (param (q[0].path, "year") == "1960-1969" || param (q[0].path, "year") == "1980-1989");
            // freie Spanne, ein Jahr
            s.yearFrom = s.yearTo = 1974;
            s.decades.clear();
            expectEquals (param (df::countQueries (s)[0].path, "year"), juce::String ("1974"));
            // Library: alle Labels, addiert; dazu Jazz als eigene Gruppe
            df::Selection lib = df::anySelection();
            lib.styles = { "library", "jazz" };
            q = df::countQueries (lib);
            int labels = 0;
            for (const auto& c : q)
                if (param (c.path, "label").isNotEmpty())
                {
                    ++labels;
                    expect (c.sum);
                }
            expectEquals (labels, 18);
            expectEquals ((int) q.size(), 19);
            // 70s + 80s + 00s -> 1970-1989 und 2000-2009
            df::Selection d = df::anySelection();
            d.decades = { 1970, 1980, 2000 };
            const auto merged = df::mergedYears (d);
            expectEquals ((int) merged.size(), 2);
            expect (merged[0].from == 1970 && merged[0].to == 1989 && merged[1].from == 2000 && merged[1].to == 2009);

            // Zusammenrechnen: Summe bzw. Maximum je Gruppe, Gruppen addiert; nur gezählte Abfragen
            const std::vector<dc::CountQuery> parts { { "a", 0, false }, { "b", 0, false }, { "c", 1, true }, { "d", 1, true } };
            expectEquals ((int) dc::combineCounts (parts, { 100, 150, 7, 8 }), 150 + 15);
            expectEquals ((int) dc::combineCounts (parts, { 100, 150, 7 }), 157, u8 ("Untergrenze"));

            expectEquals (df::countText (0), juce::String ("0"));
            expectEquals (df::countText (999), juce::String ("999"));
            expectEquals (df::countText (12437), juce::String ("12,400"));
            expectEquals (df::countText (1234567), juce::String ("1,234,600"));
        }

        beginTest (u8 ("Projekt: hin und zurück; Unbekanntes fällt raus; kaputt = Startauswahl"));
        {
            df::Selection s;
            s.countries = { "Curaçao", "Japan" };
            s.decades = { 1970, 1990 };
            s.popularity = dc::Popularity::unheard;
            s.styles = { "afro", "bollywood" };
            const auto back = df::fromJson (df::toJson (s));
            expect (back == s, df::toJson (s));

            df::Selection span;
            df::setYearSpan (span, 1971, 1974);
            expect (df::fromJson (df::toJson (span)) == span);
            expect (df::fromJson (df::toJson (df::anySelection())) == df::anySelection());

            const auto odd = df::fromJson (R"({"countries":["Japan","Atlantis"],"decades":[1970,1975],"popularity":"famous",)"
                                           R"("styles":["jazz","polka"]})");
            expect (odd.countries == std::set<std::string> { "Japan" } && odd.decades == std::set<int> { 1970 });
            expect (odd.popularity == dc::Popularity::any && odd.styles == std::set<std::string> { "jazz" });
            expect (df::fromJson ("kein json") == df::defaultSelection());
            expect (df::fromJson ("") == df::defaultSelection());
        }
    }
};

static FilterCoreTests filterCoreTests;
