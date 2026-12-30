#pragma once

#include <JuceHeader.h>

// Web-Links: öffnet eine Seite im Browser; Tests setzen testOpen statt den Browser zu starten
namespace dig::web
{
    inline std::atomic<const std::function<void (const juce::URL&)>*> testOpen { nullptr };   // wie alle Test-Hooks atomar
    inline void open (const juce::URL& url)
    {
        if (const auto* hook = testOpen.load (std::memory_order_acquire))
            (*hook) (url);
        else
            url.launchInDefaultBrowser();
    }
}

// Klickfläche im Display: Titel/Cover bzw. „DATA PROVIDED BY DISCOGS“ öffnen die Discogs-Seite der Platte.
// Ohne Text zeichnet sie nichts (der Titel steht schon im Display), beim Drüberfahren nur eine Linie darunter.
class PixelLink final : public juce::Button
{
public:
    explicit PixelLink (const juce::String& pixelText = {}) : juce::Button ("Link"), shown (pixelText) {}
    juce::String url;
    bool accent = false;   // V4 RE-DIG: Leuchtschrift mit Rahmen (Aufforderung statt leiser Link)
    const juce::String& getPixelText() const noexcept { return shown; }

protected:
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String shown;
};

// ◀ / ▶ im Display (Board 03 Nr. 7): Pixel-Pfeil in Leuchtschrift, aus = gedimmt
class ScreenArrowButton final : public juce::Button
{
public:
    explicit ScreenArrowButton (bool pointsForward) : juce::Button (pointsForward ? "Vor" : "Zurueck"), forward (pointsForward) {}

protected:
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    bool forward;
};

// Würfel-Knopf (⚄) – gezeichnet statt Schriftzeichen, damit er auf jedem System gleich aussieht.
// Mit Text (z. B. „PICK“) als großer Knopf, ohne Text als kleiner Würfel auf der Pad-Karte.
class DiceButton final : public juce::Button
{
public:
    explicit DiceButton (const juce::String& label = {});
    // Gefüllt = am Pad liegt gerade die „andere“ Stelle (nochmal klicken = zurück)
    void setFilled (bool shouldBeFilled, juce::Colour fillColour);
    bool isFilled() const noexcept { return filled; }
    // kleiner Würfel – sichtbar kleiner als die Trefferfläche (Rand inset px rundum)
    void setHitInset (int inset) { hitInset = inset; repaint(); }

protected:
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String label;
    bool filled = false;
    int hitInset = 0;
    juce::Colour fill;
};

// Unsichtbare Fläche nur für einen Tooltip (Logo: Version, Build-Zeit, Host). Klick reicht onClick weiter (Tastatur-Fokus).
class TooltipArea final : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void()> onClick;
    void mouseDown (const juce::MouseEvent&) override { if (onClick) onClick(); }
};

// Zahnrad-Knopf für die Settings (gezeichnet, unabhängig von der Schrift)
class GearButton final : public juce::Button
{
public:
    GearButton() : juce::Button ("Settings") {}

protected:
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
};
