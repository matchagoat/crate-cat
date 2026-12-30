#include "Plugin/Ui/FilterSheet.h"
#include "Plugin/Theme.h"

#include <algorithm>
#include <map>

// Filter-Sheet „Choose where to dig“ – Filterleiste, Jahres-Regler, Länderliste, Sheet
namespace
{
    namespace df = dig::filter;
    using dig::theme::text;

    juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }
    juce::String u8 (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

    constexpr int kChipHeight = 24;
    constexpr int kChipGap = 6;

    // Großbuchstaben inkl. Umlaute (toUpperCase lässt ä/ö/ü je nach System stehen)
    juce::String upper (const juce::String& s)
    {
        return s.toUpperCase().replace (u8 ("\xc3\xa4"), u8 ("\xc3\x84")).replace (u8 ("\xc3\xb6"), u8 ("\xc3\x96"))
                              .replace (u8 ("\xc3\xbc"), u8 ("\xc3\x9c"));
    }

    void printText (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r, float size, juce::Colour c,
                    juce::Justification just = juce::Justification::centredLeft)
    {
        g.setColour (c);
        g.setFont (dig::theme::label (size));
        g.drawFittedText (upper (s), r, just, 1, 0.8f);
    }

    void drawShovel (juce::Graphics& g, int x, int y, juce::Colour c)
    {
        dig::theme::drawPixelIcon (g, { ".........##", "........###", ".......###.", "......##...", ".....##....", "..#.##.....",
                                        "..###......", ".####......", "#####......", "####.......", ".##........" }, x, y, 1, c);
    }

    void setChipOn (juce::TextButton& b, bool on)
    {
        if ((bool) b.getProperties()["signalColour"] != on)
        {
            b.getProperties().set ("signalColour", on);
            b.repaint();
        }
    }

    void styleKey (juce::Button& b)
    {
        b.setWantsKeyboardFocus (false);
        b.setMouseClickGrabsKeyboardFocus (false);
    }

    // 2152890 -> „2.2M“, 132668 -> „133,000“ wäre zu lang: „133k“
    juce::String shortCount (int n)
    {
        if (n >= 1000000)
            return juce::String ((double) n / 1.0e6, 1) + "M";
        if (n >= 1000)
            return juce::String (juce::roundToInt ((double) n / 1000.0)) + "k";
        return juce::String (n);
    }

    // Suche ohne Groß/Klein und Akzente („curacao“ findet „Curaçao“)
    juce::String foldForSearch (const juce::String& s)
    {
        juce::String out;
        for (auto c : s.toLowerCase())
        {
            switch (c)
            {
                case 0xE7: c = 'c'; break;                                          // ç
                case 0xE9: case 0xE8: case 0xEA: c = 'e'; break;
                case 0xE1: case 0xE0: case 0xE2: case 0xE4: c = 'a'; break;
                case 0xF3: case 0xF4: case 0xF6: c = 'o'; break;
                case 0xFA: case 0xFC: c = 'u'; break;
                case 0xED: c = 'i'; break;
                default: break;
            }
            out << juce::String::charToString (c);
        }
        return out;
    }
}

//==============================================================================
juce::String FilterBar::textFor (const dig::filter::Selection& s)
{
    const auto bar = u8 (" \xe2\x94\x82 ");
    // zusammenhängende Jahrzehnte kurz: „60s–80s“ statt „1960–1989“ (Platz in der Leiste)
    auto years = df::yearsText (s);
    if (s.yearFrom == 0 && s.decades.size() > 1)
    {
        juce::String first, last;
        for (const auto& d : df::decades())
            if (s.decades.count (d.from) > 0)
            {
                if (first.isEmpty())
                    first = d.label;
                last = d.label;
            }
        if (! years.contains (","))
            years = first + u8 ("\xe2\x80\x93") + last;
    }
    auto t = df::countriesText (s) + bar + years;
    if (s.popularity != dig::discogs::Popularity::any)
        t << bar << df::popularityText (s);
    return t + bar + df::stylesText (s);
}

void FilterBar::setText (const juce::String& newText)
{
    if (newText != text)
    {
        text = newText;
        setTooltip (u8 ("Where to dig: ") + newText + u8 (" – click to open the filters"));
        repaint();
    }
}

void FilterBar::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    auto in = drawScreen (g, getLocalBounds(), 4).reduced (8, 0);
    if (highlighted || down)
    {
        g.setColour (hair);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 5.0f, 1.0f);
    }
    // Schaufel rechts, solange der Text daneben noch passt
    if (pixelWidth (text, 1) <= in.getWidth() - 19)
    {
        const auto shovel = in.removeFromRight (11);
        drawShovel (g, shovel.getX(), shovel.getCentreY() - 5, highlighted ? amber : pixDim);
        in.removeFromRight (8);
    }
    drawPixelText (g, text, in, 1, amber);
}

//==============================================================================
YearSpanSlider::YearSpanSlider()
{
    setTooltip (text ("Free year range: drag the handles (fully open = any year)"));
}

void YearSpanSlider::setSpan (int newFrom, int newTo)
{
    if (newFrom <= 0 || newTo <= 0)
    {
        newFrom = df::kYearMin;
        newTo = df::yearMax();
    }
    if (newFrom != from || newTo != to)
    {
        from = newFrom;
        to = newTo;
        repaint();
    }
}

juce::Rectangle<int> YearSpanSlider::track() const
{
    return getLocalBounds().reduced (8, 0).withSizeKeepingCentre (getWidth() - 16, 4).translated (0, -4);
}

int YearSpanSlider::xForYear (int year) const
{
    const auto t = track();
    const double f = (double) (year - df::kYearMin) / (double) juce::jmax (1, df::yearMax() - df::kYearMin);
    return t.getX() + juce::roundToInt (f * t.getWidth());
}

int YearSpanSlider::yearForX (int x) const
{
    const auto t = track();
    const double f = juce::jlimit (0.0, 1.0, (double) (x - t.getX()) / (double) juce::jmax (1, t.getWidth()));
    return df::kYearMin + juce::roundToInt (f * (df::yearMax() - df::kYearMin));
}

void YearSpanSlider::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const auto t = track();
    g.setColour (key);
    g.fillRect (t);
    // gewählte Spanne in Signalfarbe
    const int x0 = xForYear (from), x1 = xForYear (to);
    const bool open = from <= df::kYearMin && to >= df::yearMax();
    g.setColour (open ? hair : signalColour);
    g.fillRect (x0, t.getY(), juce::jmax (1, x1 - x0), t.getHeight());
    // Skala: Jahrzehnte als Striche, ein paar Jahre gedruckt
    g.setColour (print2);
    for (int y = 1900; y <= df::yearMax(); y += 10)
        g.fillRect (xForYear (y), t.getBottom() + 4, 1, y % 50 == 0 ? 4 : 2);
    for (int y : { 1900, 1950, 2000 })
    {
        // 9,5 px: „1900“ ist breiter als der Rand links – dann bündig ab dem Rand statt abgeschnitten
        const juce::Rectangle<int> r (xForYear (y) - 20, t.getBottom() + 9, 40, 12);
        const bool atEdge = r.getX() < 0;
        printText (g, juce::String (y), atEdge ? r.withX (0) : r, 9.5f, print2,
                   atEdge ? juce::Justification::centredLeft : juce::Justification::centred);
    }
    // Griffe
    for (int x : { x0, x1 })
    {
        const juce::Rectangle<float> h ((float) x - 5.0f, (float) t.getCentreY() - 9.0f, 10.0f, 18.0f);
        drawKeyBody (g, h, false, keyHi);
        g.setColour (print2);
        g.fillRect (juce::Rectangle<float> (h.getCentreX() - 0.5f, h.getY() + 5.0f, 1.0f, 6.0f));
    }
}

void YearSpanSlider::mouseDown (const juce::MouseEvent& e)
{
    const int x = e.getPosition().x;
    dragging = std::abs (x - xForYear (from)) <= std::abs (x - xForYear (to)) ? 0 : 1;
    if (from == to)
        dragging = x < xForYear (from) ? 0 : 1;
    mouseDrag (e);
}

void YearSpanSlider::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging >= 0)
        dragHandleTo (dragging, yearForX (e.getPosition().x));
}

void YearSpanSlider::dragHandleTo (int handle, int year)
{
    year = juce::jlimit (df::kYearMin, df::yearMax(), year);
    if (handle == 0)
        from = juce::jmin (year, to);
    else
        to = juce::jmax (year, from);
    repaint();
    if (onChange)
        onChange (from, to);
}

//==============================================================================
void CountryList::setSelection (const std::set<std::string>* selected, const juce::String& searchText)
{
    selection = selected;
    shown.clear();
    const auto needle = foldForSearch (searchText.trim());
    for (const auto& c : df::countries())
        if (needle.isEmpty() || foldForSearch (u8 (c.name)).contains (needle))
            shown.push_back (c.name);
    const int rows = ((int) shown.size() + kColumns - 1) / kColumns;
    setSize (getWidth(), juce::jmax (getRowHeight(), rows * getRowHeight()));
    repaint();
}

juce::Rectangle<int> CountryList::cellFor (int index) const
{
    const int rows = juce::jmax (1, ((int) shown.size() + kColumns - 1) / kColumns);
    const int col = index / rows, row = index % rows;   // spaltenweise alphabetisch
    const int w = getWidth() / kColumns;
    return { col * w, row * getRowHeight(), w - 12, getRowHeight() };
}

void CountryList::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    if (shown.empty())
    {
        printText (g, text ("No country found"), getLocalBounds().withHeight (getRowHeight()), 10.0f, print2);
        return;
    }
    std::map<std::string, int> counts;
    for (const auto& c : df::countries())
        counts[c.name] = c.vinyl;
    for (int i = 0; i < (int) shown.size(); ++i)
    {
        auto cell = cellFor (i);
        const bool on = selection != nullptr && selection->count (shown[(size_t) i]) > 0;
        drawLed (g, cell.removeFromLeft (10).withSizeKeepingCentre (6, 4), on);
        cell.removeFromLeft (4);
        const auto count = cell.removeFromRight (40);
        g.setColour (on ? amber : print);
        g.setFont (font (13.0f));
        g.drawFittedText (u8 (shown[(size_t) i]), cell, juce::Justification::centredLeft, 1, 0.8f);
        printText (g, shortCount (counts[shown[(size_t) i]]), count, 9.5f, print2, juce::Justification::centredRight);
    }
}

void CountryList::mouseDown (const juce::MouseEvent& e)
{
    for (int i = 0; i < (int) shown.size(); ++i)
        if (cellFor (i).contains (e.getPosition()))
        {
            if (onToggle)
                onToggle (shown[(size_t) i]);
            repaint();
            return;
        }
}

//==============================================================================
FilterSheet::FilterSheet()
{
    setWantsKeyboardFocus (true);
    for (size_t i = 0; i < dice.size(); ++i)
    {
        dice[i] = std::make_unique<DiceButton>();
        addAndMakeVisible (*dice[i]);
    }
    dice[0]->setTooltip (text ("Rolls all four categories"));
    dice[0]->onClick = [this] { df::rollAll (editing, rng); rebuildCountryChips(); changed(); };
    dice[1]->setTooltip (text ("Rolls a country (one with many records)"));
    dice[1]->onClick = [this] { df::rollCountry (editing, rng); rebuildCountryChips(); changed(); };
    dice[2]->setTooltip (text ("Rolls a decade"));
    dice[2]->onClick = [this] { df::rollYears (editing, rng); changed(); };
    dice[3]->setTooltip (text ("Rolls a popularity"));
    dice[3]->onClick = [this] { df::rollPopularity (editing, rng); changed(); };
    dice[4]->setTooltip (text ("Rolls a style"));
    dice[4]->onClick = [this] { df::rollStyle (editing, rng); changed(); };

    const auto key = [this] (juce::TextButton& b, const juce::String& label, const juce::String& tip, std::function<void()> click)
    {
        b.setButtonText (label);
        b.setTooltip (tip);
        b.onClick = std::move (click);
        styleKey (b);
        addAndMakeVisible (b);
    };
    key (resetButton, "reset", text ("Everything to \"Any\" (anywhere, any year, any popularity, any style)"),
         [this] { editing = df::anySelection(); rebuildCountryChips(); changed(); });
    key (doneButton, "done", text ("Apply the filters and close (Esc)"), [this]
    {
        const auto chosen = editing;
        close();
        if (onDone)
            onDone (chosen);
    });
    key (digButton, "dig", text ("Apply the filters and dig a matching record right away"), [this]
    {
        const auto chosen = editing;
        close();
        if (onDig)
            onDig (chosen);
    });
    digButton.getProperties().set ("signalColour", true);
    digButton.getProperties().set ("bigText", true);
    key (moreButton, "+" + juce::String ((int) df::countries().size() - (int) df::quickCountries().size()) + " more",
         text ("All 150 countries, with search"), [this] { showCountryList (true); });
    key (backButton, "back", text ("Back to the filters"), [this] { showCountryList (false); });
    key (anyCountry, "Anywhere", text ("Dig anywhere (no countries chosen)"), [this]
    {
        editing.countries.clear();
        rebuildCountryChips();
        changed();
    });
    key (anyYear, "Any year", text ("Any year"), [this] { editing.decades.clear(); editing.yearFrom = editing.yearTo = 0; changed(); });
    key (anyStyle, "Any", text ("Any style"), [this] { editing.styles.clear(); changed(); });

    for (const auto& d : df::decades())
    {
        const int from = d.from;
        addChip (decadeChips, d.label, [this, from] { df::toggleDecade (editing, from); changed(); })
            .setTooltip (juce::String (d.from) + text ("–") + juce::String (juce::jmin (d.to, df::yearMax())) + text (" (pick several)"));
    }
    for (const auto& p : df::popularities())
    {
        const auto value = p.value;
        addChip (popChips, p.label, [this, value] { df::togglePopularity (editing, value); changed(); })
            .setTooltip (u8 (p.label) + text (": ") + u8 (p.explanation) + text (" (again = any popularity)"));
    }
    for (const auto& st : df::styles())
    {
        const std::string id = st.id;
        addChip (styleChips, u8 (st.label), [this, id] { df::toggleStyle (editing, id); changed(); })
            .setTooltip (text ("Pick several – each record comes from one of them"));
    }

    yearSlider.onChange = [this] (int from, int to)
    {
        df::setYearSpan (editing, from, to);
        changed();
    };
    addAndMakeVisible (yearSlider);

    // Länderliste mit Suche
    search.setTextToShowWhenEmpty (text ("Search country …"), dig::theme::print2);
    search.setTooltip (text ("Search a country (accents don't matter) – Enter picks the only match, Esc = back"));
    search.setFont (dig::theme::font (14.0f));
    search.setColour (juce::TextEditor::backgroundColourId, dig::theme::key);
    search.setColour (juce::TextEditor::textColourId, dig::theme::print);
    search.setColour (juce::TextEditor::outlineColourId, dig::theme::hair);
    search.setColour (juce::TextEditor::focusedOutlineColourId, dig::theme::signalColour);
    search.setColour (juce::CaretComponent::caretColourId, dig::theme::signalColour);
    search.onTextChange = [this]
    {
        countryList.setSelection (&editing.countries, search.getText());
        listViewport.setViewPosition (0, 0);
    };
    search.onEscapeKey = [this] { showCountryList (false); };
    search.onReturnKey = [this]
    {
        // Enter: einziges Suchergebnis an/aus
        if (countryList.getShown().size() == 1)
        {
            df::toggleCountry (editing, countryList.getShown().front());
            countryList.repaint();
            changed();
        }
    };
    addChildComponent (search);
    countryList.onToggle = [this] (const std::string& name) { df::toggleCountry (editing, name); changed(); };
    countryList.setTooltip (text ("Click = country on/off (pick several) · number = vinyl records on Discogs"));
    listViewport.setViewedComponent (&countryList, false);
    listViewport.setScrollBarsShown (true, false);
    listViewport.setScrollBarThickness (8);
    listViewport.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, dig::theme::hair);
    listViewport.getVerticalScrollBar().setColour (juce::ScrollBar::trackColourId, dig::theme::key);
    addChildComponent (listViewport);
    addChildComponent (backButton);

    editing = df::defaultSelection();
    rebuildCountryChips();
    changed();
}

juce::TextButton& FilterSheet::addChip (std::vector<std::unique_ptr<juce::TextButton>>& list, const juce::String& label,
                                        std::function<void()> onClick)
{
    auto b = std::make_unique<juce::TextButton> (label);
    b->onClick = std::move (onClick);
    styleKey (*b);
    addAndMakeVisible (*b);
    list.push_back (std::move (b));
    return *list.back();
}

void FilterSheet::open (const dig::filter::Selection& current)
{
    editing = current;
    hasCounted = false;   // beim Öffnen immer neu zählen (Gezähltes kommt aus dem Cache)
    countryPage = false;
    search.clear();
    rebuildCountryChips();
    changed();
    showCountryList (false);
    setVisible (true);
    toFront (false);
    if (isShowing())
        grabKeyboardFocus();
}

void FilterSheet::close()
{
    setVisible (false);
}

void FilterSheet::showCountryList (bool shouldShow)
{
    countryPage = shouldShow;
    if (! shouldShow)
        rebuildCountryChips();   // gewählte Länder aus der Liste als Chips zeigen
    for (auto* c : getChildren())
        c->setVisible (! shouldShow);
    search.setVisible (shouldShow);
    listViewport.setVisible (shouldShow);
    backButton.setVisible (shouldShow);
    for (auto* b : { (juce::Component*) &resetButton, (juce::Component*) &doneButton, (juce::Component*) &digButton,
                     (juce::Component*) dice[0].get() })
        b->setVisible (true);
    if (shouldShow)
    {
        countryList.setSelection (&editing.countries, search.getText());
        if (isShowing())
            search.grabKeyboardFocus();
    }
    else if (isShowing())
        grabKeyboardFocus();
    changed();
    resized();
    repaint();
}

void FilterSheet::rebuildCountryChips()
{
    std::vector<std::string> names = df::quickCountries();
    for (const auto& c : editing.countries)
        if (std::find (names.begin(), names.end(), c) == names.end())
            names.push_back (c);
    if (names == countryChipNames && countryChips.size() == names.size())
        return;
    for (auto& b : countryChips)
        removeChildComponent (b.get());
    countryChips.clear();
    countryChipNames = names;
    for (const auto& n : names)
    {
        const std::string name = n;
        addChip (countryChips, u8 (name), [this, name] { df::toggleCountry (editing, name); rebuildCountryChips(); changed(); })
            .setTooltip (text ("Pick several – each record comes from one of them"));
        countryChips.back()->setVisible (! countryPage);
    }
    resized();
}

void FilterSheet::requestCount()
{
    if (! onCount || (hasCounted && counted == editing))
        return;
    counted = editing;
    hasCounted = true;
    countGeneration = onCount (editing);
    count = {};
    count.state = dig::fetch::CountResult::State::counting;
    count.generation = countGeneration;
    digButton.setEnabled (true);
}

void FilterSheet::setCount (const dig::fetch::CountResult& r)
{
    if (r.generation != countGeneration || r.state == dig::fetch::CountResult::State::counting
        || (r.state == count.state && r.total == count.total && r.partial == count.partial && r.message == count.message))
        return;
    count = r;
    // keine passende Platte im ganzen Katalog: „dig“ würde nur scheitern
    const bool none = count.state == dig::fetch::CountResult::State::done && count.total == 0 && ! count.partial;
    digButton.setEnabled (! none);
    digButton.setTooltip (none ? text ("No record fits – loosen the filters")
                               : text ("Apply the filters and dig a matching record right away"));
    repaint();
}

juce::String FilterSheet::getCountLine() const
{
    using State = dig::fetch::CountResult::State;
    switch (count.state)
    {
        case State::idle:
        case State::counting:  return text ("Counting the catalog …");
        case State::error:     return text ("Can't count right now · ") + count.message;
        case State::done:      break;
    }
    if (count.total == 0 && ! count.partial)
        return "No record in the whole catalog fits these filters.";
    auto line = (count.partial ? text ("More than ") : text ("≈ ")) + df::countText (count.total)
                + (count.total == 1 ? " record" : " records") + " in the whole catalog fit";
    if (editing.popularity != dig::discogs::Popularity::any)
        line << text (" · before popularity");
    return line;
}

void FilterSheet::paintCountLine (juce::Graphics& g, juce::Rectangle<int> r) const
{
    using namespace dig::theme;
    using State = dig::fetch::CountResult::State;
    if (! onCount)
        return;
    const auto in = drawScreen (g, r, 4).reduced (8, 0);
    const bool none = count.state == State::done && count.total == 0 && ! count.partial;
    const bool dim = count.state != State::done;
    drawPixelText (g, getCountLine(), in, 1, none ? signalColour : (dim ? pixDim : amber));
}

void FilterSheet::changed()
{
    requestCount();
    setChipOn (anyCountry, editing.countries.empty());
    for (size_t i = 0; i < countryChips.size(); ++i)
        setChipOn (*countryChips[i], editing.countries.count (countryChipNames[i]) > 0);
    const auto& decs = df::decades();
    for (size_t i = 0; i < decadeChips.size(); ++i)
        setChipOn (*decadeChips[i], editing.yearFrom == 0 && editing.decades.count (decs[i].from) > 0);
    setChipOn (anyYear, editing.decades.empty() && editing.yearFrom == 0);
    const auto span = df::yearSpan (editing);
    yearSlider.setSpan (span.first, span.second);
    const auto& pops = df::popularities();
    for (size_t i = 0; i < popChips.size(); ++i)
        setChipOn (*popChips[i], editing.popularity == pops[i].value);
    const auto& sts = df::styles();
    for (size_t i = 0; i < styleChips.size(); ++i)
        setChipOn (*styleChips[i], editing.styles.count (sts[i].id) > 0);
    setChipOn (anyStyle, editing.styles.empty());
    const int extra = (int) editing.countries.size()
                      - (int) std::count_if (df::quickCountries().begin(), df::quickCountries().end(),
                                             [this] (const std::string& q) { return editing.countries.count (q) > 0; });
    setChipOn (moreButton, false);
    moreButton.setButtonText ("+" + juce::String ((int) df::countries().size() - (int) df::quickCountries().size()) + " more");
    juce::ignoreUnused (extra);
    repaint();
}

juce::String FilterSheet::getPopularityLine() const
{
    for (const auto& p : df::popularities())
        if (p.value == editing.popularity)
            return u8 (p.label) + text (" · ") + u8 (p.explanation);
    return text ("Any popularity · famous or unknown");
}

juce::TextButton* FilterSheet::findChip (const juce::String& label)
{
    for (auto* list : { &countryChips, &decadeChips, &popChips, &styleChips })
        for (auto& b : *list)
            if (b->getButtonText() == label)
                return b.get();
    for (auto* b : { &anyCountry, &anyYear, &anyStyle, &moreButton })
        if (b->getButtonText() == label)
            return b;
    return nullptr;
}

int FilterSheet::layoutChips (std::vector<juce::TextButton*> chips, juce::Rectangle<int> area, bool place) const
{
    int x = area.getX(), y = area.getY();
    const auto f = dig::theme::label (11.0f);
    for (auto* c : chips)
    {
        const int w = juce::jmax (44, juce::GlyphArrangement::getStringWidthInt (f, c->getButtonText().toUpperCase()) + 22);
        if (x > area.getX() && x + w > area.getRight())
        {
            x = area.getX();
            y += kChipHeight + kChipGap;
        }
        if (place)
            c->setBounds (x, y, w, kChipHeight);
        x += w + kChipGap;
    }
    return chips.empty() ? 0 : y + kChipHeight - area.getY();
}

FilterSheet::Areas FilterSheet::areas() const
{
    Areas a;
    a.panel = getLocalBounds().reduced (14, 12);
    auto r = a.panel.reduced (18, 14);
    a.header = r.removeFromTop (34);
    r.removeFromTop (14);
    a.digButton = r.removeFromBottom (44);
    r.removeFromBottom (10);
    a.countLine = r.removeFromBottom (24);
    r.removeFromBottom (12);
    if (countryPage)
    {
        a.listHeader = r.removeFromTop (30);
        r.removeFromTop (12);
        a.list = r;
        return a;
    }
    const auto chipsOf = [] (const std::vector<std::unique_ptr<juce::TextButton>>& v)
    {
        std::vector<juce::TextButton*> out;
        for (const auto& b : v)
            out.push_back (b.get());
        return out;
    };
    auto countries = chipsOf (countryChips);
    countries.insert (countries.begin(), const_cast<juce::TextButton*> (&anyCountry));
    countries.push_back (const_cast<juce::TextButton*> (&moreButton));
    auto styleList = chipsOf (styleChips);
    styleList.insert (styleList.begin(), const_cast<juce::TextButton*> (&anyStyle));

    a.countryLabel = r.removeFromTop (22);
    a.countryChips = r.removeFromTop (layoutChips (countries, r, false));
    r.removeFromTop (16);
    a.yearLabel = r.removeFromTop (22);
    a.yearChips = r.removeFromTop (kChipHeight);
    r.removeFromTop (8);
    auto sliderRow = r.removeFromTop (34);
    a.yearText = sliderRow.removeFromLeft (150).withSizeKeepingCentre (150, 20);
    sliderRow.removeFromLeft (16);
    a.yearSlider = sliderRow;
    r.removeFromTop (12);
    a.popLabel = r.removeFromTop (22);
    a.popChips = r.removeFromTop (kChipHeight);
    r.removeFromTop (8);
    a.popLine = r.removeFromTop (20);
    r.removeFromTop (16);
    a.styleLabel = r.removeFromTop (22);
    a.styleChips = r.removeFromTop (layoutChips (styleList, r, false));
    return a;
}

void FilterSheet::resized()
{
    const auto a = areas();
    {
        auto h = a.header;
        h.removeFromLeft (120);
        dice[0]->setBounds (h.removeFromLeft (30).withSizeKeepingCentre (30, 28));
        doneButton.setBounds (h.removeFromRight (80).withSizeKeepingCentre (80, 28));
        h.removeFromRight (8);
        resetButton.setBounds (h.removeFromRight (80).withSizeKeepingCentre (80, 28));
    }
    digButton.setBounds (a.digButton);
    if (countryPage)
    {
        auto h = a.listHeader;
        backButton.setBounds (h.removeFromRight (80).withSizeKeepingCentre (80, 28));
        h.removeFromRight (12);
        h.removeFromLeft (140);
        search.setBounds (h.removeFromLeft (juce::jmin (280, h.getWidth())).withSizeKeepingCentre (juce::jmin (280, h.getWidth()), 28));
        listViewport.setBounds (a.list);
        countryList.setSize (a.list.getWidth() - 10, countryList.getHeight());
        countryList.setSelection (&editing.countries, search.getText());
        return;
    }
    const auto sectionDice = [] (DiceButton& d, juce::Rectangle<int> label, int textWidth)
    {
        d.setBounds (label.getX() + textWidth + 8, label.getY() - 1, 26, 22);
    };
    const auto f = dig::theme::label (11.0f);
    const auto width = [&f] (const char* s) { return juce::GlyphArrangement::getStringWidthInt (f, s); };
    sectionDice (*dice[1], a.countryLabel, width ("COUNTRY"));
    sectionDice (*dice[2], a.yearLabel, width ("YEARS"));
    sectionDice (*dice[3], a.popLabel, width ("POPULARITY"));
    sectionDice (*dice[4], a.styleLabel, width ("STYLE"));

    std::vector<juce::TextButton*> countries { &anyCountry };
    for (auto& b : countryChips)
        countries.push_back (b.get());
    countries.push_back (&moreButton);
    layoutChips (countries, a.countryChips, true);

    std::vector<juce::TextButton*> years { &anyYear };
    for (auto& b : decadeChips)
        years.push_back (b.get());
    layoutChips (years, a.yearChips, true);
    yearSlider.setBounds (a.yearSlider);

    // Beliebtheit: 5 gleich breite Stufen
    {
        auto row = a.popChips;
        const int w = (row.getWidth() - 4 * kChipGap) / 5;
        for (size_t i = 0; i < popChips.size(); ++i)
        {
            popChips[i]->setBounds (i + 1 == popChips.size() ? row : row.removeFromLeft (w));
            row.removeFromLeft (kChipGap);
        }
    }

    std::vector<juce::TextButton*> styleList { &anyStyle };
    for (auto& b : styleChips)
        styleList.push_back (b.get());
    layoutChips (styleList, a.styleChips, true);
}

void FilterSheet::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    // Gehäuse wie das Hauptfenster (deckt alles ab)
    g.setGradientFill (juce::ColourGradient (body.brighter (0.05f), 0.0f, 0.0f, body.darker (0.12f), 0.0f, (float) getHeight(), false));
    g.fillAll();
    const auto a = areas();
    drawModule (g, a.panel, text ("Filter · Choose where to dig"));

    g.setColour (print);
    g.setFont (digits (30.0f));
    g.drawText ("FILTERS", a.header.withWidth (116), juce::Justification::centredLeft, false);

    if (countryPage)
    {
        paintCountLine (g, a.countLine);
        printText (g, "Country", a.listHeader.withWidth (130), 11.0f, print);
        const int n = (int) editing.countries.size();
        printText (g, n == 0 ? text ("Anywhere – nothing chosen") : juce::String (n) + (n == 1 ? text (" country chosen") : text (" countries chosen")),
                   a.listHeader.withTrimmedLeft (440).withTrimmedRight (100), 9.5f, print2);
        return;
    }

    printText (g, "Country", a.countryLabel, 11.0f, print);
    printText (g, "Years", a.yearLabel, 11.0f, print);
    printText (g, "Popularity", a.popLabel, 11.0f, print);
    printText (g, "Style", a.styleLabel, 11.0f, print);
    printText (g, text ("pick several"), a.countryLabel, 9.5f, print2, juce::Justification::centredRight);
    printText (g, text ("decades or a free range"), a.yearLabel, 9.5f, print2, juce::Justification::centredRight);
    printText (g, text ("Discogs collectors who own the record"), a.popLabel, 9.5f, print2, juce::Justification::centredRight);
    printText (g, text ("pick several"), a.styleLabel, 9.5f, print2, juce::Justification::centredRight);

    // Jahresspanne als kleine Anzeige links vom Regler
    {
        const auto in = drawScreen (g, a.yearText, 4).reduced (8, 0);
        const auto span = df::yearSpan (editing);
        drawPixelText (g, span.first == 0 ? text ("ANY YEAR") : juce::String (span.first) + text (" – ") + juce::String (span.second),
                       in, 1, span.first == 0 ? pixDim : amber);
    }
    {
        const auto in = drawScreen (g, a.popLine, 4).reduced (8, 0);
        drawPixelText (g, getPopularityLine(), in, 1, editing.popularity == dig::discogs::Popularity::any ? pixDim : amber);
    }
    paintCountLine (g, a.countLine);
}

bool FilterSheet::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        if (countryPage)
            showCountryList (false);
        else
            doneButton.onClick();
        return true;
    }
    // ⌘/Strg/Alt-Kombinationen (⌘S …) und die Leertaste (Transport) gehören dem Host bzw. dem Editor
    const auto mods = key.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown() || key == juce::KeyPress::spaceKey)
        return false;
    return true;   // Pads spielen nicht, solange das Sheet offen ist
}
