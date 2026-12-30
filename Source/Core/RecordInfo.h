#pragma once

#include <JuceHeader.h>
#include "Discogs.h"

#include <array>
#include <optional>

// Platten-Info: was das Display über eine geholte Platte zeigt – Artist – Titel, Jahr, Land, Style und das
// Cover als Pixelbild. Liegt als „record.json“ neben der Datei im Cache-Ordner, damit Verlauf, Crate und ein wieder
// geöffnetes Projekt die Info ohne Netz haben.
namespace dig
{
    constexpr int kCoverCells = 25;    // Pixelbild 25 × 25 (so hoch wie Titel + Infozeile im Display)
    constexpr int kCoverLevels = 5;    // Helligkeit 0 (aus) … 4 (voll)
    using PixelCover = std::array<uint8_t, (size_t) (kCoverCells * kCoverCells)>;

    struct RecordInfo
    {
        int64_t discogsId = 0;
        std::string artist, title, country, webUrl, coverUrl;
        int year = 0;                                // 0 = unbekannt
        std::vector<std::string> genres, styles;
        std::string videoTitle;
        bool hasCover = false;
        PixelCover cover {};                         // Zeile für Zeile, Werte 0 … kCoverLevels − 1

        juce::String headline() const;               // „Bob James – Heads“
        juce::String details() const;                // „1977 · US · Jazz-Funk“ (fehlendes fällt weg)
    };

    RecordInfo infoFromRelease (const discogs::Release& release);

    juce::String toJson (const RecordInfo& info);
    bool fromJson (const juce::String& json, RecordInfo& out);   // false = unbrauchbar

    constexpr const char* kRecordInfoFileName = "record.json";
    juce::File recordInfoFileFor (const juce::File& audioFile);  // neben der Audiodatei
    bool writeRecordInfo (const juce::File& audioFile, const RecordInfo& info);
    std::optional<RecordInfo> readRecordInfo (const juce::File& audioFile);   // keine / kaputte Datei -> leer

    // Cover -> Pixelbild: mittiges Quadrat, Helligkeit je Zelle gemittelt, Kontrast gestreckt, geordnet gerastert
    PixelCover makePixelCover (const juce::Image& image);
}
