#pragma once

#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"

#include <cmath>

// Stand der Stem-Trennung rechts in der Statuszeile des Displays: „STEMS ▮▮▮▯ 45 %“ -> „STEMS fertig · 27 s“
class StemBadge final : public juce::Component, public juce::SettableTooltipClient
{
public:
    void setStatus (const StemStatus& s);
    const juce::String& getText() const noexcept { return shownText; }   // für Tests
    bool isLedOn() const noexcept { return state == StemStatus::State::ready || padsReady; }
    void paint (juce::Graphics&) override;

private:
    StemStatus::State state = StemStatus::State::none;
    bool padsReady = false;   // LED leuchtet schon, sobald die Pad-Stellen getrennt sind
    int percent = -1;
    juce::String shownText;
};

// LOCK („keeps mutes“, 4.4) links in der Stem-Zeile: LED + „LOCK“, darunter klein „keeps mutes“.
class StemLockButton final : public juce::Component, public juce::SettableTooltipClient
{
public:
    void setLocked (bool shouldBeLocked);
    bool isLocked() const noexcept { return locked; }
    std::function<void()> onClick;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    bool locked = false;
};

// Ein Stem-Kanal der Mixer-Zeile: „▪ VOX“ (an/aus) + „S“ (Solo), darunter der Pegel.
class StemChannel final : public juce::Component, public juce::SettableTooltipClient
{
public:
    struct View
    {
        bool on = true, solo = false, audible = true;
        bool ready = false;   // Stems fertig getrennt? Sonst wirken die Knöpfe erst später
        bool empty = false;   // Stem ist leer (VOX ohne Gesang) -> Hinweis im Kanal
        float level = 0.0f;   // 0 … 1 (linear)

        bool operator== (const View& o) const noexcept
        {
            return on == o.on && solo == o.solo && audible == o.audible && ready == o.ready && empty == o.empty
                   && std::abs (level - o.level) < 1.0e-4f;
        }
    };

    explicit StemChannel (int stemIndex) : stem (stemIndex) {}
    void setView (const View& v);
    const View& getView() const noexcept { return view; }
    juce::Rectangle<int> getOnArea() const noexcept;     // für Tests: wohin klicken
    juce::Rectangle<int> getSoloArea() const noexcept;
    static float meterFraction (float level) noexcept;   // −48 … 0 dB -> 0 … 1

    std::function<void()> onToggle, onSolo;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    int stem = 0;
    View view;
};
