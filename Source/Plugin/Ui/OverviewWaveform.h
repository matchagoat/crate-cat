#pragma once

#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"

#include <array>
#include <memory>
#include <optional>

// Übersichts-Wellenform „TAP A PAD“: ganze Datei, farbige Fähnchen 1–7 an den Chop-Stellen.
class OverviewWaveform final : public juce::Component, public juce::SettableTooltipClient
{
public:
    void setRecordView (const RecordStatus& status);
    void setPlayState (int newActivePad, float newProgress);
    // NEXT RECORD gräbt (nur sichtbar, solange noch keine Platte da ist); frame bewegt die Schaufel
    void setDigging (bool busy, const juce::String& step, int frame);
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override { setMouseCursor (juce::MouseCursor::NormalCursor); }

    // Fähnchen ziehen. preview: wohin der Chop käme (rastet auf Beats); move: beim Loslassen übernehmen
    std::function<std::optional<dig::ChopRegion> (int pad, int64_t wantedStart)> previewMove;
    std::function<void (int pad, int64_t wantedStart)> move;
    int flagAt (juce::Point<int> p) const;            // Pad unter dem Punkt (Fähnchen), sonst −1
    static constexpr int kFlagHit = 16;               // Trefferfläche eines Fähnchens (16 × 16)
    int getDraggedPad() const noexcept { return dragPad; }
    std::optional<dig::ChopRegion> getDragPreview() const { return dragPreview; }

    // Schaufel zu sehen? (nur ohne Platte – mit Platte zeigt die Statuszeile das Graben)
    bool isDigging() const noexcept { return digging && (peaks == nullptr || peaks->getNumFrames() <= 0); }
    void paint (juce::Graphics&) override;

    bool hasWaveform() const noexcept { return peaks != nullptr; }
    // x-Position (in Komponenten-Pixeln) des Fähnchens von Pad pad – für Tests
    int markerX (int pad) const;

private:
    juce::Rectangle<int> waveArea() const;
    int64_t frameAt (int x) const;

    int dragPad = -1;
    int dragGrabOffset = 0;                        // Abstand Maus ↔ Fähnchen beim Greifen
    int64_t dragWanted = 0;
    std::optional<dig::ChopRegion> dragPreview;

    std::shared_ptr<const dig::PeakMap> peaks;
    std::array<int64_t, dig::kNumPads> starts {}, ends {};
    double lengthSeconds = 0.0;
    int activePad = -1;
    float progress = 0.0f;
    bool digging = false;
    juce::String digStep;
    int digFrame = 0;
};
