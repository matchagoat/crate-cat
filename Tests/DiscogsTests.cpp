#include <JuceHeader.h>
#include "Core/Discogs.h"
#include "TestHelpers.h"

#include <functional>
#include <map>
#include <set>

using testing::u8;
namespace dc = dig::discogs;

namespace
{
    // Antworten im Aufbau der echten Discogs-API (gekürzt)
    const char* kReleaseJson = R"J({
        "id": 4242, "title": " Fever, Fever, Fever ", "year": 1969, "country": "US",
        "uri": "https://www.discogs.com/release/4242-Bobby-Eaton-Fever",
        "artists": [ { "name": "Bobby Eaton (2)", "anv": "", "join": "&" }, { "name": "The Soul Brothers*", "anv": "", "join": "" } ],
        "genres": [ "Funk / Soul" ], "styles": [ "Soul", "Funk" ],
        "community": { "have": 29, "want": 117 },
        "images": [ { "type": "secondary", "uri": "https://i.discogs.com/back.jpg" },
                    { "type": "primary", "uri": "https://i.discogs.com/front.jpg" } ],
        "videos": [ { "uri": "https://www.youtube.com/watch?v=AbCdEfGhIjK", "title": "Fever", "duration": 185 },
                    { "uri": "https://vimeo.com/12345", "title": "Live", "duration": 200 },
                    { "uri": "https://youtu.be/ZyXwVuTsRqP?t=3", "title": "B-Side", "duration": 2400 } ]
    })J";

    // Nachgebauter Discogs-Server: Suche liefert totalFor(params) Treffer, IDs = Seite * 1000 + Index
    struct FakeDiscogs
    {
        std::function<int (const juce::StringPairArray&)> totalFor = [] (const juce::StringPairArray&) { return 120; };
        std::function<int (int64_t)> haveFor = [] (int64_t id) { return (int) ((id * 37) % 600); };   // je Seite gemischt: 0–599
        std::function<juce::String (int64_t)> videosFor = [] (int64_t id)
        {
            return "[{\"uri\":\"https://www.youtube.com/watch?v=vid" + juce::String (id) + "xx\",\"title\":\"Track\",\"duration\":200}]";
        };
        std::function<int (const juce::String&)> statusFor = [] (const juce::String&) { return 200; };
        juce::StringArray log;
        std::map<int64_t, int> sortedHave;   // nach Besitzern sortierte Suche: have je ID (für die Release-Antwort)
        // Label-Suche wie bei Discogs: die ersten realLabel Treffer sind echte Platten des Labels („Music <Label>“),
        // dahinter nur Platten, auf denen das Label Verlag ist (erstes Label „MCA Records“). -1 = ohne Label-Angabe.
        int realLabel = -1;
        std::function<bool (int64_t)> releaseLabelIsReal = [] (int64_t) { return true; };   // Release-Details
        std::map<int64_t, bool> realById;
        juce::String lastLabel = "Testlabel";
        // Besitzer nach Rang (0 = beliebteste): 20000, 10000 … Hits bis Rang 19, Known 20–79, Deep 80–399,
        // Obscure 400–1999, Unheard ab 2000
        static int haveAtRank (int rank) { return 20000 / (1 + rank); }

        std::pair<int, juce::String> answer (const juce::String& path)
        {
            log.add (path);
            if (const int st = statusFor (path); st != 200)
                return { st, "{\"message\":\"nope\"}" };
            const juce::URL url ("https://api.discogs.com" + path);
            juce::StringPairArray p;
            for (int i = 0; i < url.getParameterNames().size(); ++i)
                p.set (url.getParameterNames()[i], url.getParameterValues()[i]);
            if (path.startsWith ("/database/search"))
            {
                const int total = totalFor (p);
                const int perPage = p["per_page"].getIntValue(), page = p["page"].getIntValue();
                const bool byHave = p["sort"] == "have", desc = p["sort_order"] != "asc";
                if (p["label"].isNotEmpty())
                    lastLabel = p["label"];
                juce::String results;
                for (int i = 0; i < perPage && (page - 1) * perPage + i < juce::jmin (total, dc::kMaxReachable); ++i)
                {
                    const int64_t id = (int64_t) page * 1000 + i;
                    const int rank = (page - 1) * perPage + i;
                    const int have = byHave ? haveAtRank (desc ? rank : total - 1 - rank) : haveFor (id);
                    if (byHave)
                        sortedHave[id] = have;
                    results << (results.isEmpty() ? "" : ",") << "{\"id\":" << juce::String (id)
                            << ",\"community\":{\"have\":" << have << ",\"want\":5}";
                    if (realLabel >= 0 && p["label"].isNotEmpty())
                    {
                        const bool real = rank < realLabel;
                        realById[id] = real;
                        results << ",\"label\":[\"" << (real ? "Music " + p["label"] : juce::String ("MCA Records"))
                                << "\",\"" << p["label"] << " Ltd.\"]";
                    }
                    results << "}";
                }
                return { 200, "{\"pagination\":{\"items\":" + juce::String (total) + "},\"results\":[" + results + "]}" };
            }
            const auto id = path.fromLastOccurrenceOf ("/", false, false).getLargeIntValue();
            return { 200, "{\"id\":" + juce::String (id) + ",\"title\":\"Platte " + juce::String (id)
                              + "\",\"artists\":[{\"name\":\"Artist\"}],\"community\":{\"have\":"
                              + juce::String (sortedHave.count (id) > 0 ? sortedHave[id] : haveFor (id))
                              + ",\"want\":5},\"labels\":[{\"name\":\""
                              + ((realById.count (id) == 0 || realById[id]) && releaseLabelIsReal (id) ? "Music " + lastLabel
                                                                                                        : juce::String ("MCA Records"))
                              + "\"}],\"videos\":" + videosFor (id) + "}" };
        }

        // Digger bis zum Ende laufen lassen
        void run (dc::Digger& d)
        {
            for (int guard = 0; guard < 40 && ! d.isDone(); ++guard)
            {
                const auto [status, body] = answer (d.nextRequest());
                d.feed (status, body);
            }
        }
    };

    juce::String param (const juce::String& path, const juce::String& key)
    {
        const juce::URL url ("https://api.discogs.com" + path);
        const int i = url.getParameterNames().indexOf (key);
        return i >= 0 ? url.getParameterValues()[i] : juce::String();
    }
}

class DiscogsTests final : public juce::UnitTest
{
public:
    DiscogsTests() : juce::UnitTest ("Discogs", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Namen säubern, YouTube-IDs erkennen"));
        {
            expectEquals (juce::String (dc::cleanName ("Bobby Eaton (2)")), juce::String ("Bobby Eaton"));
            expectEquals (juce::String (dc::cleanName ("O'Neal Twins*")), juce::String ("O'Neal Twins"));
            expectEquals (juce::String (dc::cleanName ("Chic (Band)")), juce::String ("Chic (Band)"), u8 ("Klammer ohne Zahl bleibt"));
            expectEquals (juce::String (dc::youtubeId ("https://www.youtube.com/watch?v=AbCdEfGhIjK&t=4")), juce::String ("AbCdEfGhIjK"));
            expectEquals (juce::String (dc::youtubeId ("https://youtu.be/ZyXwVuTsRqP?t=3")), juce::String ("ZyXwVuTsRqP"));
            expectEquals (juce::String (dc::youtubeId ("https://www.youtube.com/embed/Qq1Ww2Ee3Rr")), juce::String ("Qq1Ww2Ee3Rr"));
            expect (dc::youtubeId ("https://vimeo.com/12345").empty());
            expect (dc::matchesPopularity (dc::Popularity::known, 250, 0) && ! dc::matchesPopularity (dc::Popularity::known, 249, 900));
            expect (dc::matchesPopularity (dc::Popularity::known, 999, 0) && ! dc::matchesPopularity (dc::Popularity::known, 1000, 0));
            expect (dc::matchesPopularity (dc::Popularity::hits, 1000, 0) && dc::matchesPopularity (dc::Popularity::hits, 900000, 0));
            expect (dc::matchesPopularity (dc::Popularity::deep, 50, 0) && dc::matchesPopularity (dc::Popularity::deep, 249, 0));
            expect (dc::matchesPopularity (dc::Popularity::obscure, 10, 0) && ! dc::matchesPopularity (dc::Popularity::obscure, 50, 0));
            expect (dc::matchesPopularity (dc::Popularity::unheard, 0, 0) && ! dc::matchesPopularity (dc::Popularity::unheard, 10, 0));
            expect (dc::matchesPopularity (dc::Popularity::any, 0, 0) && dc::matchesPopularity (dc::Popularity::any, 123456, 0));
            expect (dc::sortsDescending (dc::Popularity::deep) && ! dc::sortsDescending (dc::Popularity::obscure));
        }

        beginTest (u8 ("Release lesen: Artists mit „&“, Cover = Vorderseite, nur YouTube-Videos"));
        {
            dc::Release r;
            expect (dc::parseRelease (kReleaseJson, r));
            expectEquals ((int) r.id, 4242);
            expectEquals (juce::String::fromUTF8 (r.artist.c_str()), juce::String ("Bobby Eaton & The Soul Brothers"));
            expectEquals (juce::String::fromUTF8 (r.title.c_str()), juce::String ("Fever, Fever, Fever"));
            expectEquals (r.year, 1969);
            expectEquals (juce::String (r.coverUrl), juce::String ("https://i.discogs.com/front.jpg"));
            expectEquals (r.have, 29);
            expectEquals ((int) r.videos.size(), 2, u8 ("Vimeo fällt raus"));
            expect (r.styles.size() == 2 && r.styles[0] == "Soul");
            expect (! dc::parseRelease ("kein json", r) && ! dc::parseRelease ("{\"message\":\"x\"}", r));
            dc::SearchPage page;
            expect (dc::parseSearch (R"({"pagination":{"items":"2659"},"results":[{"id":7,"community":{"have":91,"want":906}}]})", page));
            expectEquals (page.totalItems, 2659);
            expect (page.hits.size() == 1 && page.hits[0].have == 91 && page.hits[0].want == 906);
        }

        beginTest (u8 ("Suchadresse: Filter landen richtig kodiert in der Abfrage"));
        {
            dc::Filter f;
            f.genres = { "Funk / Soul" };
            f.styles = { "Jazz-Funk" };
            f.countries = { "Brazil" };
            f.yearFrom = 1970;
            f.yearTo = 1979;
            dc::Digger d (f, 1);
            const auto req = d.nextRequest();
            expect (req.startsWith ("/database/search?type=release&per_page=50&page=1"), req);
            expect (req.contains ("genre=Funk%20%2F%20Soul") && req.contains ("style=Jazz-Funk"), req);
            expectEquals (param (req, "year"), juce::String ("1970-1979"));
            expectEquals (param (req, "country"), juce::String ("Brazil"));
            expectEquals (param (req, "format"), juce::String ("Vinyl"));
            expect (! req.contains ("token"), u8 ("Token gehört nie in die Adresse"));
        }

        beginTest (u8 ("Ganzer Ablauf: zählen → Seite → Release → Video; gleiche Saat = gleiche Platte"));
        {
            dc::Filter f;
            f.styles = { "Jazz-Funk" };
            f.yearFrom = f.yearTo = 1975;
            FakeDiscogs server;
            dc::Digger d (f, 99);
            server.run (d);
            expect (d.succeeded(), d.getError());
            expectEquals (d.getTotalMatches(), 120);
            const auto& r = d.getRelease();
            expect (r.id > 0 && ! dc::youtubeId (r.chosen.url).empty(), juce::String (r.chosen.url));
            expect (d.getRequestCount() <= 3, juce::String (d.getRequestCount()));

            FakeDiscogs again;
            dc::Digger d2 (f, 99);
            again.run (d2);
            expect (d2.succeeded() && d2.getRelease().id == r.id && server.log == again.log);
        }

        beginTest (u8 ("Mehr als 10 000 Treffer: grenzt ein (Jahr → Genre → Sortierung), Seite bleibt erreichbar"));
        {
            FakeDiscogs server;
            server.totalFor = [] (const juce::StringPairArray& p)
            {
                if (p["year"].isEmpty()) return 8000000;
                if (p["genre"].isEmpty()) return 90000;
                if (p["sort"].isEmpty()) return 30000;
                return 25000;   // auch sortiert noch zu viele: nimmt das Fenster der ersten 10 000
            };
            dc::Digger d ({}, 5);
            server.run (d);
            expect (d.succeeded(), d.getError());
            expectEquals (d.getTotalMatches(), 8000000);
            const auto& l = server.log;
            expect (l.size() >= 5, l.joinIntoString ("\n"));
            const int y = param (l[1], "year").getIntValue();
            expect (y >= dc::kAnyYearFrom && y <= dc::kAnyYearTo, l[1]);
            expect (param (l[2], "genre").isNotEmpty(), l[2]);
            expect (param (l[3], "sort").isNotEmpty() && param (l[3], "sort_order").isNotEmpty(), l[3]);
            for (const auto& req : l)
                if (req.startsWith ("/database/search"))
                    expect (param (req, "page").getIntValue() * dc::kPerPage <= dc::kMaxReachable, req);
        }

        beginTest (u8 ("Jahresbereich mit zu vielen Treffern: ein Jahr innerhalb des Bereichs"));
        {
            dc::Filter f;
            f.yearFrom = 1970;
            f.yearTo = 1979;
            FakeDiscogs server;
            server.totalFor = [] (const juce::StringPairArray& p) { return p["year"].contains ("-") ? 1500000 : 4000; };
            dc::Digger d (f, 3);
            server.run (d);
            expect (d.succeeded(), d.getError());
            const int y = param (server.log[1], "year").getIntValue();
            expect (y >= 1970 && y <= 1979, server.log[1]);
        }

        beginTest (u8 ("Leeres Jahr beim Eingrenzen: anderes Jahr; Filter ganz ohne Treffer: klare Meldung"));
        {
            FakeDiscogs server;
            int emptyYears = 0;
            server.totalFor = [&emptyYears] (const juce::StringPairArray& p)
            {
                if (p["year"].isEmpty()) return 50000;
                return emptyYears++ < 2 ? 0 : 300;
            };
            dc::Filter f;
            f.genres = { "Latin" };
            dc::Digger d (f, 11);
            server.run (d);
            expect (d.succeeded(), d.getError());

            FakeDiscogs none;
            none.totalFor = [] (const juce::StringPairArray&) { return 0; };
            dc::Filter g;
            g.countries = { "Atlantis" };
            g.yearFrom = g.yearTo = 1975;
            dc::Digger e (g, 1);
            none.run (e);
            expect (! e.succeeded() && e.getError().contains ("No record fits"), e.getError());
            expectEquals (e.getRequestCount(), 1);
        }

        beginTest (u8 ("Beliebtheit: 5 Stufen – sortiert nach Besitzern, Seiten halbieren bis zur Stufe"));
        {
            for (auto pop : { dc::Popularity::hits, dc::Popularity::known, dc::Popularity::deep, dc::Popularity::obscure,
                              dc::Popularity::unheard })
                for (uint32_t seed = 1; seed <= 6; ++seed)
                {
                    dc::Filter f;
                    f.styles = { "Soul" };
                    f.yearFrom = f.yearTo = 1972;
                    f.popularity = pop;
                    FakeDiscogs server;
                    server.totalFor = [] (const juce::StringPairArray&) { return 5000; };
                    dc::Digger d (f, seed);
                    server.run (d);
                    expect (d.succeeded(), d.getError() + " | " + server.log.joinIntoString (" ; "));
                    const int have = d.getRelease().have;
                    expect (dc::matchesPopularity (pop, have, 0), juce::String ((int) pop) + ": " + juce::String (have));
                    expect (d.getRequestCount() <= 12, juce::String (d.getRequestCount()));
                    expectEquals (param (server.log[0], "sort"), juce::String ("have"));
                    expectEquals (param (server.log[0], "sort_order"),
                                  juce::String (dc::sortsDescending (pop) ? "desc" : "asc"));
                }

            // Stufe gibt es in der Auswahl nicht (nur 15 Platten, alle Hits): klare Meldung statt Endlosschleife
            dc::Filter f;
            f.styles = { "Soul" };
            f.yearFrom = f.yearTo = 1972;
            f.popularity = dc::Popularity::unheard;
            FakeDiscogs few;
            few.totalFor = [] (const juce::StringPairArray&) { return 15; };
            dc::Digger d (f, 3);
            few.run (d);
            expect (! d.succeeded() && d.getError().contains ("popularity"), d.getError());

            // ohne Beliebtheit: keine Sortierung nach Besitzern; beim Eingrenzen keine Sortierung, wenn Beliebtheit zählt
            dc::Filter any;
            FakeDiscogs big;
            big.totalFor = [] (const juce::StringPairArray& p) { return p["year"].isEmpty() ? 8000000 : (p["genre"].isEmpty() ? 90000 : 30000); };
            dc::Digger anyDigger (any, 4);
            big.run (anyDigger);
            expect (param (big.log[0], "sort").isEmpty());
            dc::Filter known;
            known.popularity = dc::Popularity::known;
            FakeDiscogs big2;
            big2.totalFor = big.totalFor;
            dc::Digger knownDigger (known, 4);
            big2.run (knownDigger);
            expect (knownDigger.succeeded(), knownDigger.getError());
            for (const auto& req : big2.log)
                if (req.startsWith ("/database/search"))
                    expect (param (req, "sort") == "have" && param (req, "sort_order") == "desc", req);
        }

        beginTest (u8 ("Style-Chips (Genre / Style / Label) und mehrere Jahrzehnte: je Suche eines davon"));
        {
            dc::Filter f;
            f.tags = { { "Funk / Soul", "", "" }, { "", "MPB", "" }, { "", "", "KPM Music" } };
            f.years = { { 1960, 1969 }, { 1980, 1989 } };
            f.genres = { "Rock" };   // wird von tags ersetzt
            std::set<juce::String> seenTags, seenYears;
            for (uint32_t seed = 1; seed <= 40; ++seed)
            {
                dc::Digger d (f, seed);
                const auto req = d.nextRequest();
                const auto genre = param (req, "genre"), style = param (req, "style"), label = param (req, "label");
                expect ((int) genre.isNotEmpty() + (int) style.isNotEmpty() + (int) label.isNotEmpty() == 1, req);
                expect (genre != "Rock", req);
                seenTags.insert (genre + "|" + style + "|" + label);
                seenYears.insert (param (req, "year"));
            }
            expectEquals ((int) seenTags.size(), 3);
            expect (seenTags.count ("||KPM Music") == 1);
            expect (seenYears == std::set<juce::String> { "1960-1969", "1980-1989" });

            // Label + zu viele Treffer: grenzt nach Jahr ein, aber nie mit einem zusätzlichen Genre
            dc::Filter lib;
            lib.tags = { { "", "", "De Wolfe" } };
            FakeDiscogs server;
            server.totalFor = [] (const juce::StringPairArray& p) { return p["year"].isEmpty() ? 20000 : 300; };
            dc::Digger d (lib, 9);
            server.run (d);
            expect (d.succeeded(), d.getError());
            for (const auto& req : server.log)
                if (req.startsWith ("/database/search"))
                    expect (param (req, "label") == "De Wolfe" && param (req, "genre").isEmpty(), req);
        }

        beginTest (u8 ("Label-Suche (Library): nur echte Platten des Labels, nicht wo es nur Verlag ist"));
        {
            expect (dc::labelMatches ("De Wolfe", "Music De Wolfe") && dc::labelMatches ("kpm music", "KPM Music Library"));
            expect (! dc::labelMatches ("KPM Music", "MCA Records") && dc::labelMatches ("", "MCA Records") && dc::labelMatches ("KPM", ""));

            dc::Filter lib;
            lib.tags = { { "", "", "Testlabel" } };
            {
                dc::SearchPage page;
                expect (dc::parseSearch ("{\"pagination\":{\"items\":1},\"results\":[{\"id\":5,\"label\":[\"Tower\",\"Weinberger Ltd.\"]}]}", page));
                expect (page.hits.size() == 1 && page.hits[0].label == "Tower");
                dc::Release r;
                expect (dc::parseRelease ("{\"id\":5,\"labels\":[{\"name\":\"KPM Music\"},{\"name\":\"EMI\"}]}", r));
                expect (r.labels == std::vector<std::string> { "KPM Music", "EMI" });
            }
            // 2000 Treffer (40 Seiten), echt nur die ersten 300 (6 Seiten): findet trotzdem zuverlässig eine echte
            int found = 0, maxRequests = 0;
            for (uint32_t seed = 1; seed <= 30; ++seed)
            {
                FakeDiscogs server;
                server.totalFor = [] (const juce::StringPairArray&) { return 2000; };
                server.realLabel = 300;
                dc::Digger d (lib, seed);
                server.run (d);
                if (d.succeeded())
                {
                    ++found;
                    const auto id = d.getRelease().id;
                    expect (server.realById.count (id) > 0 && server.realById[id], juce::String (id));
                }
                maxRequests = juce::jmax (maxRequests, server.log.size());
            }
            expect (found >= 28, juce::String (found) + "/30");
            expect (maxRequests <= 12, juce::String (maxRequests));
            // gar keine echte Platte: klare Meldung (und Ersatz-Label möglich)
            {
                FakeDiscogs server;
                server.totalFor = [] (const juce::StringPairArray&) { return 400; };
                server.realLabel = 0;
                dc::Digger d (lib, 3);
                server.run (d);
                expect (! d.succeeded() && d.failedForNoMatch());
                expect (server.log.size() <= dc::kMaxRequests, juce::String (server.log.size()));   // versucht noch andere Jahre
            }
            // Suchtreffer sagt „echt“, aber die Release-Details nennen das Label nicht: andere Platte
            {
                FakeDiscogs server;
                server.totalFor = [] (const juce::StringPairArray&) { return 40; };
                server.realLabel = 40;
                server.releaseLabelIsReal = [] (int64_t id) { return id % 2 == 1; };
                for (uint32_t seed = 1; seed <= 10; ++seed)
                {
                    dc::Digger d (lib, seed);
                    server.run (d);
                    expect (d.succeeded() && d.getRelease().id % 2 == 1, juce::String (d.getRelease().id));
                }
            }
            // mit Beliebtheit: auch nur echte
            {
                dc::Filter deep = lib;
                deep.popularity = dc::Popularity::obscure;
                FakeDiscogs server;
                server.totalFor = [] (const juce::StringPairArray&) { return 3000; };
                server.realLabel = 3000;
                server.releaseLabelIsReal = [] (int64_t id) { return id % 3 != 0; };
                dc::Digger d (deep, 4);
                server.run (d);
                expect (d.succeeded() && d.getRelease().id % 3 != 0, d.getError());
            }
        }

        beginTest (u8 ("Schon gehörte Platten kommen nicht nochmal; ohne Videos/zu lang: nächste Platte"));
        {
            dc::Filter f;
            f.styles = { "Soul" };
            f.yearFrom = f.yearTo = 1972;
            FakeDiscogs server;
            server.totalFor = [] (const juce::StringPairArray&) { return 3; };   // 1 Seite, IDs 1000–1002
            server.videosFor = [] (int64_t id)
            {
                return id == 1002 ? juce::String ("[{\"uri\":\"https://www.youtube.com/watch?v=okokokokok1\",\"duration\":240}]")
                                  : juce::String ("[{\"uri\":\"https://www.youtube.com/watch?v=toolongtoo1\",\"duration\":3600}]");
            };
            dc::Digger d (f, 2, { 1001 });
            server.run (d);
            expect (d.succeeded(), d.getError());
            expectEquals ((int) d.getRelease().id, 1002);

            dc::Digger all (f, 2, { 1000, 1001, 1002 });
            FakeDiscogs s2;
            s2.totalFor = server.totalFor;
            s2.run (all);
            expect (! all.succeeded() && all.getError().contains ("No new record"), all.getError());
            expect (all.getRequestCount() <= dc::kMaxRequests);
        }

        beginTest (u8 ("Fehler: Token abgelehnt, keine Verbindung, gebremst; gelöschtes Release wird übersprungen"));
        {
            dc::Filter f;
            f.styles = { "Soul" };
            f.yearFrom = f.yearTo = 1972;
            const auto failWith = [&] (int status)
            {
                FakeDiscogs server;
                server.statusFor = [status] (const juce::String&) { return status; };
                dc::Digger d (f, 1);
                server.run (d);
                expect (! d.succeeded() && d.getRequestCount() == 1);
                return d.getError();
            };
            expect (failWith (401).contains ("token"), failWith (401));
            expect (failWith (0).contains ("No connection"), failWith (0));
            expect (failWith (429).contains ("slowing"), failWith (429));
            expect (failWith (503).contains ("503"), failWith (503));

            FakeDiscogs server;
            bool first = true;
            server.statusFor = [&first] (const juce::String& path)
            {
                if (path.startsWith ("/releases/") && first)
                {
                    first = false;
                    return 404;
                }
                return 200;
            };
            dc::Digger d (f, 4);
            server.run (d);
            expect (d.succeeded(), d.getError());
        }

        beginTest (u8 ("Nie mehr als 14 Abfragen, auch wenn nichts passt"));
        {
            FakeDiscogs server;
            server.videosFor = [] (int64_t) { return juce::String ("[]"); };   // keine Platte hat Videos
            dc::Digger d ({}, 8);
            server.run (d);
            expect (! d.succeeded(), u8 ("ohne Videos kein Ergebnis"));
            expect (d.getRequestCount() <= dc::kMaxRequests, juce::String (d.getRequestCount()));
            expect (d.getError().isNotEmpty() && d.nextRequest().isEmpty());
        }
    }
};

static DiscogsTests discogsTests;
