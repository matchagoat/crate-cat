#pragma once

#include "Record.h"

#include <cstdint>
#include <vector>

// Verkleinerte Wellenform einer Platte für die Anzeige: pro Block von framesPerBucket Frames
// das Minimum und Maximum (über beide Kanäle). 5 min bei 44,1 kHz ≈ 52 000 Blöcke ≈ 400 kB.
// Wird einmal beim Laden gebaut (Hintergrund-Thread) und danach nur gelesen (Oberfläche).
namespace dig
{
    class PeakMap
    {
    public:
        static constexpr int kDefaultFramesPerBucket = 256;

        struct MinMax
        {
            float min = 0.0f;
            float max = 0.0f;
        };

        static PeakMap build (const AudioData& audio, int framesPerBucket = kDefaultFramesPerBucket);

        bool isEmpty() const noexcept { return buckets.empty(); }
        int64_t getNumFrames() const noexcept { return numFrames; }
        float getOverallPeak() const noexcept { return overallPeak; }   // größter Betrag, 0…

        // Teilt [startFrame, endFrame) in numColumns gleich breite Spalten und liefert je Spalte Min/Max.
        // Bereiche außerhalb der Datei zählen als Stille.
        std::vector<MinMax> columns (int64_t startFrame, int64_t endFrame, int numColumns) const;

    private:
        int framesPerBucket = kDefaultFramesPerBucket;
        int64_t numFrames = 0;
        float overallPeak = 0.0f;
        std::vector<MinMax> buckets;
    };
}
