#pragma once

#include <JuceHeader.h>
#include "Discogs.h"

#include <random>
#include <set>
#include <string>
#include <vector>

// Filter-Sheet „Choose where to dig“: was du im Sheet auswählst (Länder, Jahrzehnte oder freie Jahresspanne,
// Beliebtheit, Styles) – ohne Oberfläche, damit alles testbar ist. Daraus wird die Discogs-Suche (toDiscogs),
// der Kurztext der Filterleiste (summary) und der Text im Projekt (toJson / fromJson).
namespace dig::filter
{
    // ---- Auswahlmöglichkeiten ----------------------------------------------------
    struct StyleChoice
    {
        const char* id;                       // für das Projekt (bleibt stabil)
        const char* label;                    // Anzeige
        std::vector<dig::discogs::Tag> tags;  // je Suche einer davon (Genre / Style / Label)
    };
    const std::vector<StyleChoice>& styles();        // 17 Styles

    struct Decade { const char* label; int from, to; };
    const std::vector<Decade>& decades();            // 60s … 20s

    struct PopularityChoice { dig::discogs::Popularity value; const char* label; const char* id; const char* explanation; };
    const std::vector<PopularityChoice>& popularities();   // Hits … Unheard

    struct Country { const char* name; int vinyl; };  // Discogs-Name; Vinyl-Releases bei Discogs
    const std::vector<Country>& countries();         // 150 Länder, nach Name sortiert
    const std::vector<std::string>& quickCountries();   // 12 Schnellwahl-Länder
    bool isKnownCountry (const std::string& name);

    constexpr int kYearMin = 1900;
    int yearMax();                                   // aktuelles Jahr

    // ---- Auswahl -----------------------------------------------------------------------------------
    struct Selection
    {
        std::set<std::string> countries;      // leer = Anywhere
        std::set<int> decades;                // Startjahre (1960 …), leer = jedes Jahr (oder freie Spanne)
        int yearFrom = 0, yearTo = 0;         // freie Spanne vom Slider (ersetzt die Jahrzehnte), 0 = keine
        dig::discogs::Popularity popularity = dig::discogs::Popularity::any;
        std::set<std::string> styles;         // StyleChoice::id, leer = Any
        bool operator== (const Selection&) const = default;
    };

    Selection defaultSelection();             // Start: Soul · Funk, Jazz, Latin · 60s 70s 80s (wie bisher)
    Selection anySelection();                 // reset: alles „Any“

    // Umschalten wie im Sheet (Chip nochmal = wieder aus)
    void toggleCountry (Selection&, const std::string& name);
    void toggleDecade (Selection&, int fromYear);          // löscht eine freie Spanne
    void setYearSpan (Selection&, int from, int to);       // freie Spanne; löscht die Jahrzehnte
    void togglePopularity (Selection&, dig::discogs::Popularity);
    void toggleStyle (Selection&, const std::string& id);
    // Jahre, die gerade gelten (für den Slider): Jahrzehnte als Gesamtspanne; {0, 0} = jedes Jahr
    std::pair<int, int> yearSpan (const Selection&);

    // Würfel: setzt in einer Kategorie eine zufällige Auswahl (ein Land mit vielen Platten, ein Jahrzehnt, eine Stufe,
    // ein Style); rollAll würfelt alle vier
    void rollCountry (Selection&, std::mt19937&);
    void rollYears (Selection&, std::mt19937&);
    void rollPopularity (Selection&, std::mt19937&);
    void rollStyle (Selection&, std::mt19937&);
    void rollAll (Selection&, std::mt19937&);

    // Discogs-Suche: je Style ein Tag (Library = eines der Labels), damit jeder Style gleich oft drankommt
    dig::discogs::Filter toDiscogs (const Selection&, std::mt19937&);
    // Zählen: alle Kombinationen Land × Style-Tag × Jahresbereich (zusammenhängende Jahrzehnte = ein Bereich).
    // Beliebtheit lässt sich so nicht zählen (Discogs filtert nicht nach Sammlern) – sie bleibt außen vor.
    std::vector<dig::discogs::CountQuery> countQueries (const Selection&);
    // Jahresbereiche der Auswahl, zusammenhängende Jahrzehnte verbunden; leer = jedes Jahr
    std::vector<dig::discogs::YearRange> mergedYears (const Selection&);
    // „≈ 12 400“: unter 1000 genau, sonst auf Hunderter; Tausender mit Leerzeichen (Pixelschrift)
    juce::String countText (int64_t n);

    // Kurztext der Filterleiste: „Anywhere │ 1960–1989 │ Any │ Soul · Funk +2“
    juce::String summary (const Selection&);
    juce::String countriesText (const Selection&);
    juce::String yearsText (const Selection&);
    juce::String popularityText (const Selection&);
    juce::String stylesText (const Selection&);

    // Im Projekt (unbekannte Werte fallen raus; kaputter Text = defaultSelection)
    juce::String toJson (const Selection&);
    Selection fromJson (const juce::String&);
}
