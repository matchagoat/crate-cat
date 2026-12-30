#include "Plugin/Ui/Drawing.h"
#include "Plugin/Theme.h"

#include <algorithm>

namespace dig::ui
{
    namespace
    {
    constexpr int kBarPitch = 3;   // Wellenform als Pixel-Balken: 2 px Balken, 1 px Lücke
    }

    // Taste: LED darüber (an = Schaltzustand), optional Signalfarbe
    void styleButton (juce::TextButton& b, bool withLed, bool signalKey)
    {
        b.getProperties().set ("led", withLed);
        b.getProperties().set ("signalColour", signalKey);
        b.setWantsKeyboardFocus (false);   // Tastatur bleibt bei den Pads
        b.setMouseClickGrabsKeyboardFocus (false);
    }

    // Wellenform als senkrechte Pixel-Balken (symmetrisch, Pixelwelt im Display).
    // Balken links von playedUntilX bekommen playedColour.
    void drawWaveBars (juce::Graphics& g, juce::Rectangle<int> area, const dig::PeakMap& peaks,
                       int64_t startFrame, int64_t endFrame, juce::Colour colour,
                       juce::Colour playedColour, int playedUntilX)
    {
        const int numBars = area.getWidth() / kBarPitch;
        if (numBars <= 0 || area.getHeight() <= 0)
            return;

        const auto cols = peaks.columns (startFrame, endFrame, numBars);
        const float scale = 0.95f / std::max (peaks.getOverallPeak(), 0.05f);   // leise Dateien trotzdem sichtbar
        const float half = (float) area.getHeight() * 0.5f;
        const float mid = (float) area.getY() + half;

        for (int i = 0; i < numBars; ++i)
        {
            const auto& c = cols[(size_t) i];
            const float amp = std::min (1.0f, std::max (std::abs (c.min), std::abs (c.max)) * scale);
            const float h = std::max (1.0f, std::round (amp * half));
            const int x = area.getX() + i * kBarPitch;
            g.setColour (x < playedUntilX ? playedColour : colour);
            g.fillRect ((float) x, mid - h, (float) (kBarPitch - 1), 2.0f * h);
        }
    }

    // Pixelbilder (Pixelwelt aus A)
    void drawPixelDie (juce::Graphics& g, int x, int y, int scale, juce::Colour c)
    {
        dig::theme::drawPixelIcon (g, { "##....##", "##....##", "........", "...##...", "...##...", "........", "##....##", "##....##" },
                                   x, y, scale, c);
    }

    void drawPixelShovel (juce::Graphics& g, int x, int y, int scale, juce::Colour c)
    {
        dig::theme::drawPixelIcon (g, { ".........##", "........###", ".......###.", "......##...", ".....##....", "..#.##.....",
                                        "..###......", ".####......", "#####......", "####.......", ".##........" }, x, y, scale, c);
    }

    void drawPixelGear (juce::Graphics& g, int x, int y, int scale, juce::Colour c)
    {
        dig::theme::drawPixelIcon (g, { "...##...", ".#.##.#.", "..####..", "###..###", "###..###", "..####..", ".#.##.#.", "...##..." },
                                   x, y, scale, c);
    }

    // Plattenkiste, 40 × 32 Kunst-Pixel. step < 0: Ruhe, eine Platte schaut heraus; sonst gräbt sie: eine Platte nach der
    // anderen fährt aus der Kiste und sinkt zurück (kDigSteps Schritte je Platte).
    void drawPixelCrate (juce::Graphics& g, int x, int y, int scale, int step)
    {
        using namespace dig::theme;
        const float phys = physicalScale (g);
        const auto origin = detail::pixelOrigin;
        const auto px = [&] (int c, int r, int w, int h, juce::Colour colour)
        {
            g.setColour (colour);
            fillPixel (g, phys, origin, x + c * scale, y + r * scale, w * scale, h * scale);
        };

        // Hüllen hinter der gezogenen Platte
        for (int i = 0; i < 3; ++i)
        {
            px (3 + (i % 2), 13 + i * 2, 34 - (i % 2) * 2, 1, i == 1 ? pixDim : pixWave);
            px (3 + (i % 2), 14 + i * 2, 34 - (i % 2) * 2, 1, pixGrid);
        }

        // die gezogene Platte: Hülle mit Sonne, Scheibe schaut oben heraus
        static constexpr int kRise[kDigSteps] = { 0, 3, 8, 12, 14, 14, 14, 14, 11, 6, 2, 0 };
        static constexpr int kSlot[3] = { 12, 5, 19 };
        const int rise = step < 0 ? 12 : kRise[step % kDigSteps];
        const int left = step < 0 ? kSlot[0] : kSlot[(step / kDigSteps) % 3];
        if (rise > 0)
        {
            const int top = 18 - rise;
            if (rise >= 12)   // Scheibe
            {
                px (left + 5, top - 3, 6, 1, pixDim);
                px (left + 3, top - 2, 10, 1, pixDim);
                px (left + 2, top - 1, 12, 1, pixDim);
            }
            const int visible = juce::jmin (16, 19 - top);   // der Rest steckt in der Kiste
            px (left, top, 16, visible, amber);
            static constexpr int kSun[10] = { 4, 8, 10, 10, 0, 10, 10, 0, 8, 0 };
            for (int r = 0; r < 10 && r + 2 < visible; ++r)
                if (kSun[r] > 0)
                    px (left + 8 - kSun[r] / 2, top + 2 + r, kSun[r], 1, screen);
        }

        // Kiste davor: drei Latten, Griffloch, Eckpfosten
        for (int i = 0; i < 3; ++i)
            px (1, 19 + i * 4, 38, 3, pixWave);
        px (1, 19, 38, 1, amber);
        px (15, 24, 10, 1, screen);
        px (0, 18, 2, 13, amber);
        px (38, 18, 2, 13, amber);
    }

    void drawPixelCat (juce::Graphics& g, int x, int y, int scale, int step)
    {
        using namespace dig::theme;
        drawPixelIcon (g, { "..#.......#.........", "..##.....##.........", "..###...###.........", "..#########.........", ".###########........",
                            ".###########........", ".###########........", ".###########........", ".###########........", "..#########.........",
                            "...#######..........", "...#######..........", "...#######..........", "..#########.........", "..#########.........",
                            ".###########........", ".###########........", ".###########........", "#############.......", "#############.......",
                            "#############.......", "#############.......", "#############.......", "#############.......", ".###########........",
                            ".####.#.####........" }, x, y, scale, amber);
        // Schwanz: zwei Haltungen
        if (step >= 0 && (step / 4) % 2 == 1)
            drawPixelIcon (g, { "......##", ".......#", "......##", ".....##.", "#######.", "######.." }, x + 12 * scale, y + 19 * scale, scale, amber);
        else
            drawPixelIcon (g, { ".....##.", "#######.", "######.." }, x + 12 * scale, y + 22 * scale, scale, amber);
        // Gesicht: Augen (blinzeln), Nase; Halsband
        const bool blink = step >= 0 && step % 23 < 2;
        if (blink)
            drawPixelIcon (g, { "##...##" }, x + 3 * scale, y + 6 * scale, scale, screen);
        else
            drawPixelIcon (g, { "##...##", "##...##" }, x + 3 * scale, y + 5 * scale, scale, screen);
        drawPixelIcon (g, { "#" }, x + 6 * scale, y + 8 * scale, scale, screen);
        drawPixelIcon (g, { "#######", "...#..." }, x + 3 * scale, y + 11 * scale, scale, signalColour);
    }

    // Kleine Schrift-Hilfen für Gedrucktes
    void printLabel (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r, float size, juce::Colour c,
                     juce::Justification just)
    {
        g.setColour (c);
        g.setFont (dig::theme::label (size));
        g.drawFittedText (s.toUpperCase(), r, just, 1, 0.8f);
    }
}
