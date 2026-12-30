#pragma once

#include <JuceHeader.h>

#include <array>

// Settings: gelten für alle Projekte (nicht im Projekt gespeichert), Datei
// ~/Library/Application Support/Crate Cat/Settings.xml. Nur im Message-Thread benutzen.
struct AppSettings
{
    enum class SpaceBar { stop = 0, lastPad = 1, daw = 2 };   // Leertaste: stoppt / spielt gewähltes Pad / an die DAW
    enum class PadEngine { high = 0, realtime = 1 };          // Time-Stretch: beste Qualität / weniger Rechenlast

    SpaceBar spaceBar = SpaceBar::stop;
    PadEngine padEngine = PadEngine::high;
    bool samplesHintSeen = false;                              // Hinweis „Samples nicht geklärt“ schon gezeigt
    float windowScale = 1.0f;                                  // Fenstergröße (1 = 880 × 704), an der Ecke ziehbar
    // U3: feste Stufen 100 / 150 / 200 % – der Ecken-Griff rastet ein, ein alter Wert wird beim Laden gerundet
    static constexpr float kMinScale = 1.0f, kMaxScale = 2.0f;
    static constexpr std::array<float, 3> kScaleSteps { 1.0f, 1.5f, 2.0f };
    // nächste Stufe; genau dazwischen die kleinere (passt sicher in den Platz, den ein Host anbietet)
    static float nearestScaleStep (float scale) noexcept;

    // Tests/Snapshots: eigene Datei statt der des Nutzers (vor dem Erzeugen der Instanzen setzen)
    static inline juce::File fileOverride;
    static juce::File file();

    static AppSettings load();   // fehlt die Datei oder ist sie kaputt: Voreinstellungen
    bool save() const;
};
