#pragma once

#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/Ui/Controls.h"
#include "Core/DigFilter.h"

#include <array>
#include <memory>
#include <random>
#include <set>
#include <vector>

// Filterleiste im Kopf: kleines Pixel-Display „Anywhere │ 1960–1989 │ Soul · Funk +2“ mit Schaufel; Klick öffnet das Sheet
class FilterBar final : public juce::Button
{
public:
    FilterBar() : juce::Button ("Filter") {}
    void setText (const juce::String& newText);
    const juce::String& getText() const noexcept { return text; }
    static juce::String textFor (const dig::filter::Selection&);   // Beliebtheit „Any“ fällt weg (Platz)

protected:
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String text;
};

// Doppelgriff-Regler für eine freie Jahresspanne (1900 … heute); ganz offen = jedes Jahr
class YearSpanSlider final : public juce::Component, public juce::SettableTooltipClient
{
public:
    YearSpanSlider();
    void setSpan (int from, int to);          // {0, 0} = jedes Jahr (Griffe an den Enden)
    int getFrom() const noexcept { return from; }
    int getTo() const noexcept { return to; }
    std::function<void (int from, int to)> onChange;   // während des Ziehens
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    // für Tests: Griff ziehen (0 = links, 1 = rechts) auf ein Jahr
    void dragHandleTo (int handle, int year);

private:
    juce::Rectangle<int> track() const;
    int xForYear (int year) const;
    int yearForX (int x) const;
    int from = 0, to = 0;
    int dragging = -1;
};

// Länderliste: alle 150 mit Suchfeld; Klick = an/aus, Zahl = Vinyl-Platten bei Discogs
class CountryList final : public juce::Component, public juce::SettableTooltipClient
{
public:
    void setSelection (const std::set<std::string>* selected, const juce::String& search);
    std::function<void (const std::string&)> onToggle;
    const std::vector<std::string>& getShown() const noexcept { return shown; }
    int getRowHeight() const noexcept { return 20; }
    static constexpr int kColumns = 3;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    juce::Rectangle<int> cellFor (int index) const;

private:
    const std::set<std::string>* selection = nullptr;
    std::vector<std::string> shown;
};

// Filter-Sheet „Choose where to dig“: liegt über dem ganzen Fenster. Vier Kategorien mit Würfel,
// oben Würfel für alles, reset und done; unten der breite dig-Knopf. Bearbeitet eine Kopie – done/dig geben sie zurück.
class FilterSheet final : public juce::Component
{
public:
    FilterSheet();
    void open (const dig::filter::Selection& current);
    void close();
    const dig::filter::Selection& getSelection() const noexcept { return editing; }
    std::function<void (const dig::filter::Selection&)> onDone;   // done / Escape
    std::function<void (const dig::filter::Selection&)> onDig;    // dig: übernehmen + neue Platte
    // Zählen: Sheet meldet jede geänderte Auswahl, bekommt die Nummer der Zählung zurück; setCount zeigt das Ergebnis
    std::function<int (const dig::filter::Selection&)> onCount;
    void setCount (const dig::fetch::CountResult&);
    juce::String getCountLine() const;   // Text der Zählzeile (für Tests)

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    // für Tests und Snapshots
    juce::TextButton* findChip (const juce::String& label);
    DiceButton& getDice (int category) noexcept { return *dice[(size_t) category]; }   // 0 alle · 1 Land · 2 Jahre · 3 Beliebtheit · 4 Style
    juce::TextButton& getResetButton() noexcept { return resetButton; }
    juce::TextButton& getDoneButton() noexcept { return doneButton; }
    juce::TextButton& getDigButton() noexcept { return digButton; }
    juce::TextButton& getMoreButton() noexcept { return moreButton; }
    YearSpanSlider& getYearSlider() noexcept { return yearSlider; }
    juce::TextEditor& getSearchField() noexcept { return search; }
    CountryList& getCountryList() noexcept { return countryList; }
    bool isCountryListShown() const noexcept { return countryPage; }
    void showCountryList (bool shouldShow);
    juce::String getPopularityLine() const;   // Erklärung unter den Stufen

private:
    void changed();                 // Chips + Texte nach der Auswahl stellen
    void rebuildCountryChips();     // Schnellwahl + weitere gewählte Länder
    juce::TextButton& addChip (std::vector<std::unique_ptr<juce::TextButton>>& list, const juce::String& label,
                               std::function<void()> onClick);
    struct Areas
    {
        juce::Rectangle<int> panel, header, countryLabel, countryChips, yearLabel, yearChips, yearSlider, yearText,
                             popLabel, popChips, popLine, styleLabel, styleChips, countLine, digButton, listHeader, list;
    };
    Areas areas() const;
    int layoutChips (std::vector<juce::TextButton*> chips, juce::Rectangle<int> area, bool place) const;   // Höhe

    void requestCount();
    void paintCountLine (juce::Graphics&, juce::Rectangle<int>) const;
    dig::filter::Selection editing;
    dig::filter::Selection counted;             // zuletzt zum Zählen geschickt
    bool hasCounted = false;
    int countGeneration = -1;
    dig::fetch::CountResult count;
    std::mt19937 rng { (uint32_t) juce::Random::getSystemRandom().nextInt() };
    std::array<std::unique_ptr<DiceButton>, 5> dice;
    juce::TextButton resetButton, doneButton, digButton, moreButton, backButton;
    std::vector<std::unique_ptr<juce::TextButton>> countryChips, decadeChips, popChips, styleChips;
    juce::TextButton anyCountry, anyYear, anyStyle;
    std::vector<std::string> countryChipNames;   // zu countryChips
    YearSpanSlider yearSlider;
    bool countryPage = false;
    juce::TextEditor search;
    juce::Viewport listViewport;
    CountryList countryList;
};
