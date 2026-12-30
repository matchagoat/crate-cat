#pragma once

#include <JuceHeader.h>

#include <cstdint>
#include <random>
#include <set>
#include <string>
#include <vector>

// Plattenquelle: sucht über die Discogs-API eine zufällige Platte, die zu den Filtern passt, und wählt
// eines ihrer YouTube-Videos. Ohne eigenes Netz: der Digger sagt, welche Adresse als Nächstes abgefragt werden muss
// (nextRequest), und bekommt die Antwort zurück (feed). So ist er offline mit Test-Antworten prüfbar; das Holen
// im Hintergrund hängt nur das echte HTTP davor.
//
// Discogs zeigt je Suche nur die ersten 10 000 Treffer. Gibt es mehr, grenzt der Digger zufällig ein (ein Jahr aus
// dem Bereich, dann ein Genre, dann eine zufällige Sortierung) – so bleibt der ganze Katalog erreichbar.
namespace dig::discogs
{
    constexpr int kMaxReachable = 10000;   // Discogs: Seite × Treffer pro Seite darf 10 000 nicht übersteigen
    constexpr int kPerPage = 50;
    constexpr int kMaxRequests = 20;       // danach gibt der Digger mit einer Meldung auf (Beliebtheit braucht ein paar Seiten mehr)
    constexpr int kAnyYearFrom = 1950, kAnyYearTo = 2025;   // „egal“ beim Eingrenzen ohne Jahresfilter
    constexpr double kMinVideoSeconds = 90.0, kMaxVideoSeconds = 600.0;

    // Beliebtheit nach Besitzern bei Discogs („have“): Hits ≥ 1000 · Known 250–999 · Deep 50–249 ·
    // Obscure 10–49 · Unheard < 10. Gesucht wird nach Besitzern sortiert (Hits/Known/Deep absteigend, Obscure/Unheard
    // aufsteigend) – der Digger halbiert die Seiten, bis er die passende Stufe trifft.
    enum class Popularity { any, hits, known, deep, obscure, unheard };
    struct HaveRange { int min = 0, max = 0; };   // einschließlich
    HaveRange haveRange (Popularity p) noexcept;
    bool sortsDescending (Popularity p) noexcept;

    // Ein Style-Chip: Genre ODER Style ODER Label (Library Music erkennt Discogs nur an den Labels)
    struct Tag
    {
        std::string genre, style, label;
        bool operator== (const Tag&) const = default;
    };
    struct YearRange
    {
        int from = 0, to = 0;
        bool operator== (const YearRange&) const = default;
    };

    struct Filter
    {
        std::vector<std::string> countries;   // leer = weltweit; mehrere = je Suche eines zufällig
        std::vector<std::string> genres;      // Discogs-Genres („Funk / Soul“), leer = alle
        std::vector<std::string> styles;      // Discogs-Styles („Jazz-Funk“), leer = alle
        std::vector<Tag> tags;                // Style-Chips: je Suche einer zufällig; ersetzt genres/styles
        int yearFrom = 0, yearTo = 0;         // 0 = egal
        std::vector<YearRange> years;         // mehrere Bereiche (Jahrzehnte): je Suche einer zufällig; ersetzt yearFrom/yearTo
        Popularity popularity = Popularity::any;
        std::string format = "Vinyl";
        bool operator== (const Filter&) const = default;
    };

    // ---- Zählen: „N records fit“ -------------------------------------------------------------
    // Eine Suche mit per_page=1 je Kombination; Discogs nennt die Trefferzahl. Abfragen derselben Gruppe (combo)
    // werden addiert (sum, z. B. Library-Labels) oder – bei Synonym-Styles wie Psychedelic / Psychedelic Rock, die sich
    // fast ganz überschneiden – das Maximum genommen. Die Gruppen werden addiert.
    struct CountQuery
    {
        juce::String path;
        int combo = 0;
        bool sum = true;
    };
    // Suchpfad zum Zählen; years.from == 0 = jedes Jahr
    juce::String countPath (const std::string& format, const std::string& country, const Tag& tag, const YearRange& years);
    // Summe aus den Trefferzahlen (totals[i] zu queries[i]; nur die ersten totals.size() Abfragen)
    int64_t combineCounts (const std::vector<CountQuery>& queries, const std::vector<int>& totals);

    // Beliebtheit aus have/want (s. oben)
    bool matchesPopularity (Popularity p, int have, int want) noexcept;

    struct Video
    {
        std::string url, title;
        double seconds = 0.0;   // 0 = unbekannt
    };

    struct Release
    {
        int64_t id = 0;
        std::string artist, title, country, webUrl, coverUrl;
        int year = 0;           // 0 = unbekannt
        std::vector<std::string> genres, styles;
        std::vector<std::string> labels;   // nur echte Labels (Verlage/Firmen stehen bei Discogs extra)
        int have = 0, want = 0;
        std::vector<Video> videos;   // nur YouTube
        Video chosen;                // das gewählte Stück
    };

    // „The Love Unlimited Orchestra* (2)“ -> „The Love Unlimited Orchestra“ (Discogs-Zusätze weg)
    std::string cleanName (const std::string& name);
    // YouTube-ID aus einer Adresse (watch?v=…, youtu.be/…, embed/…), leer = keine YouTube-Adresse
    std::string youtubeId (const std::string& url);

    // Antworten lesen (false = unbrauchbar)
    struct SearchPage
    {
        int totalItems = 0;
        struct Hit { int64_t id = 0; int have = 0, want = 0; std::string label; };   // label = erstes Label (davor Firmen/Verlage)
        std::vector<Hit> hits;
    };
    bool parseSearch (const juce::String& json, SearchPage& out);
    bool parseRelease (const juce::String& json, Release& out);

    // Label-Suche (Library): Discogs findet bei „label=“ auch Platten, auf denen die Firma nur Verlag ist
    // (z. B. Neil Diamond bei „KPM Music“). Echt ist eine Platte, wenn ihr Label den Namen enthält
    // („Music De Wolfe“ passt zu „De Wolfe“). Leeres Label = unbekannt = passt.
    bool labelMatches (const std::string& wanted, const std::string& label);

    // Fehlertext (Deutsch) für einen HTTP-Status; 0 = keine Verbindung
    juce::String errorForStatus (int status);

    class Digger
    {
    public:
        Digger (Filter filter, uint32_t seed, std::set<int64_t> alreadySeen = {});

        // Nächste Abfrage (Pfad + Parameter, z. B. „/database/search?type=release&…“), leer wenn fertig
        juce::String nextRequest() const;
        // Antwort auf nextRequest(): HTTP-Status (0 = keine Verbindung) und Inhalt
        void feed (int httpStatus, const juce::String& body);

        bool isDone() const noexcept { return state == State::done || state == State::failed; }
        bool succeeded() const noexcept { return state == State::done; }
        const Release& getRelease() const noexcept { return release; }
        const juce::String& getError() const noexcept { return error; }
        bool failedForNoMatch() const noexcept { return noMatch; }   // nichts gefunden (nicht Netz/Token)
        int getRequestCount() const noexcept { return requests; }
        int getTotalMatches() const noexcept { return firstTotal; }   // Trefferzahl der ersten Suche (für den Zähler)

    private:
        enum class State { count, page, release, done, failed };
        struct Params
        {
            std::string country, genre, style, label, year, sort, sortOrder;
        };

        void startCount();
        bool narrow();          // true = eine Stufe enger gemacht
        void pickCandidate();   // aus den Treffern der Seite eine Platte wählen (oder neue Seite)
        // Beliebtheit: Seite (nach Besitzern sortiert) prüfen – passende Platten wählen oder Seitenfenster halbieren
        void examinePopularityPage (const SearchPage& result);
        void nextPopularityPage();   // nächste Seite im Fenster lo … hi, sonst anders eingrenzen / aufgeben
        void giveUp();               // keine (neue) Platte gefunden: anders eingrenzen oder Meldung
        void checkRequestLimit();
        void labelPageExhausted (const SearchPage&);
        bool byPopularity() const noexcept { return filter.popularity != Popularity::any; }
        void fail (const juce::String& message);
        juce::String searchPath (int page) const;

        void resetNarrowing();

        Filter filter;
        std::mt19937 rng;
        std::set<int64_t> seen;
        Params params, baseParams;
        int narrowYearFrom = 0, narrowYearTo = 0, baseYearFrom = 0, baseYearTo = 0;
        int pageCount = 1;
        bool narrowedGenre = false, narrowedSort = false;
        State state = State::count;
        int page = 1, pagesTried = 0, emptyRetries = 0;
        int lo = 1, hi = 1;   // Seitenfenster bei Beliebtheit
        int requests = 0, firstTotal = -1, currentTotal = 0;
        std::vector<SearchPage::Hit> candidates;
        int64_t releaseId = 0;
        Release release;
        juce::String error;
        bool noMatch = false;
    };
    // Mehr als eine Kombination (Länder × Styles × Jahre) – ein anderer Versuch kann woanders graben
    bool hasAlternatives (const Filter& f) noexcept;
}
