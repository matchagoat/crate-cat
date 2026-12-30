#pragma once

#include <JuceHeader.h>
#include "Core/PixelFont.h"
#include "DigFonts.h"
#include "Core/PadMap.h"

// Zentrale Farben, Schriften und Zeichen-Bausteine – Designsprache F „Crate Cat Bauweise“, Farbwelt „Graphit“:
// Crate Cat ist ein Gerät (Gehäuse, Tasten mit LED, Gummi-Pads, Drehregler), im Display lebt die Pixelwelt.
// Regeln: jede Farbe hat eine Aufgabe · Gedrucktes nennt Namen, das Display zeigt den Zustand ·
// Zahlen sind Helden · Licht nur, wo Klang ist · Module mit Haarlinie und Nummer.
namespace dig::theme
{
    // --- Gehäuse ---------------------------------------------------------------
    inline const juce::Colour body       { 0xff2A2B2E };  // Graphit
    inline const juce::Colour bodyHi     { 0xff3B3C40 };  // Lichtkante oben
    inline const juce::Colour bodyLo     { 0xff1A1B1D };  // Schattenkante unten
    inline const juce::Colour hair       { 0xff6A6B71 };  // Haarlinien der Module (2,67 : 1 auf Graphit)
    // --- Gedrucktes ------------------------------------------------------------
    inline const juce::Colour print      { 0xffECE9E2 };  // Beschriftung, Ziffern
    inline const juce::Colour print2     { 0xffB3AFA6 };  // leisere Beschriftung (Q1: 5,04 : 1 auch auf Gummi)
    inline const juce::Colour printFaint { 0xff6E6C68 };  // Tasten-Plaketten ohne Tastaturfokus: da, aber aus
    // --- Tasten / Regler -------------------------------------------------------
    inline const juce::Colour key        { 0xff151517 };
    inline const juce::Colour keyHi      { 0xff232326 };  // gedrückt / Viertel im Raster
    inline const juce::Colour keyHover   { 0xff1F1F22 };  // Taste unter der Maus
    inline const juce::Colour keyShadow  { 0xff0B0B0C };
    inline const juce::Colour keyText    { 0xffECE9E2 };
    inline const juce::Colour disabledText { 0xff6E6C68 };  // gesperrte Taste (Körper × 0,6): klar anders als „aus“
    inline constexpr float disabledBody = 0.6f;
    inline const juce::Colour signalColour     { 0xffFF6A2B };  // „das änderst du gerade“ (eine Signalfarbe)
    inline const juce::Colour signalText { 0xff151517 };
    // --- Gummi-Pads -------------------------------------------------------------
    inline const juce::Colour rubber     { 0xff3B3C40 };
    inline const juce::Colour rubberLo   { 0xff4A4B50 };  // Unterkante
    inline const juce::Colour rubberShadow { 0xff1D1E21 };
    inline const juce::Colour selectRing { 0xffECE9E2 };  // gewähltes Pad (2 px, = print; Pad-Farbe heißt „klingt“)
    // --- LEDs ------------------------------------------------------------------
    inline const juce::Colour ledOff     { 0xff5E5F66 };  // Q1: aus-LED als Form erkennbar, bleibt dunkel
    inline const juce::Colour ledAmber   { 0xffFFB000 };
    inline const juce::Colour ledGreen   { 0xff3FD06A };
    inline const juce::Colour ledRed     { 0xffFF4A3D };
    // --- Display (Pixelwelt) ---------------------------------------------------
    inline const juce::Colour screen     { 0xff08080A };
    inline const juce::Colour bezel      { 0xff151517 };
    inline const juce::Colour amber      { 0xffFFB000 };  // Leuchtschrift
    inline const juce::Colour pixDim     { 0xff8C88A6 };  // leise Leuchtschrift (Q1: 5,90 : 1 auf screen)
    inline const juce::Colour pixGrid    { 0xff2A2838 };
    inline const juce::Colour pixWave    { 0xff7A5A16 };  // Wellenform im Display
    inline const juce::Colour pixError   { 0xffFF6A2B };

    // Pad-Licht 1–7: nur als LED / Leuchtrand / Fähnchen, nie als Fläche
    inline juce::Colour padLight (int pad)
    {
        static const juce::uint32 c[dig::kNumPads] = { 0xffFF4A3D, 0xff3D86FF, 0xff3FD06A, 0xffB36BFF,
                                                        0xff22C7BC, 0xffFF9A2E, 0xffFF5FB0 };
        return juce::Colour (c[juce::jlimit (0, dig::kNumPads - 1, pad)]);
    }

    // ALLE Texte mit Umlauten/Sonderzeichen (ä ö ü ß · –) über text() erzeugen!
    // juce::String ("…") liest Bytes als Latin-1 -> "TesttÃ¶ne" (vom Snapshot-Test entdeckt).
    inline juce::String text (const char* utf8) { return juce::String::fromUTF8 (utf8); }

    // --- Schriften (eingebettet, SIL OFL 1.1 – überall gleich, auch in den Snapshots) ----------------
    // Ersatz für DIN Alternate Bold → Barlow Bold (DIN-artige Grotesk), für Avenir Next → Nunito Sans (SemiBold/Regular).
    namespace fonts
    {
        // Einmal erzeugt, danach geteilt; wird mit JUCE beim Beenden aufgeräumt (DeletedAtShutdown, nicht als static –
        // sonst überlebt die Schrift die Font-Bibliothek). Nur im Message-Thread benutzt.
        struct Faces final : private juce::DeletedAtShutdown
        {
            Faces()
                : digits (load (DigFonts::BarlowBold_ttf, DigFonts::BarlowBold_ttfSize)),
                  label (load (DigFonts::NunitoSansSemiBold_ttf, DigFonts::NunitoSansSemiBold_ttfSize)),
                  text (load (DigFonts::NunitoSansRegular_ttf, DigFonts::NunitoSansRegular_ttfSize)) {}
            ~Faces() override { clearSingletonInstance(); }
            static juce::Typeface::Ptr load (const char* data, int size)
            {
                return juce::Typeface::createSystemTypefaceFor (data, (size_t) size);
            }
            const juce::Typeface::Ptr digits, label, text;
            JUCE_DECLARE_SINGLETON_INLINE (Faces, false)
        };
    }

    // Ziffern: Barlow Bold – ruhig, technisch, normale Breite
    inline juce::Font digits (float height)
    {
        return juce::Font (juce::FontOptions (fonts::Faces::getInstance()->digits).withHeight (height));
    }

    // Gedruckte Beschriftung auf dem Gehäuse: Nunito Sans SemiBold, Großbuchstaben, gesperrt
    inline juce::Font label (float height)
    {
        return juce::Font (juce::FontOptions (fonts::Faces::getInstance()->label).withHeight (height)).withExtraKerningFactor (0.08f);
    }

    // Fließtext (Hinweise, Menüs)
    inline juce::Font font (float height, bool bold = false)
    {
        return juce::Font (juce::FontOptions (bold ? fonts::Faces::getInstance()->label : fonts::Faces::getInstance()->text).withHeight (height));
    }

    // --- Pixelschrift ------------------------------------------------------------
    inline std::u32string toU32 (const juce::String& s)
    {
        std::u32string out;
        for (auto p = s.getCharPointer(); ! p.isEmpty();)
            out.push_back ((char32_t) p.getAndAdvance());
        return out;
    }

    inline int pixelWidth (const juce::String& s, int scale) { return dig::pixelfont::measure (toU32 (s)) * scale; }
    inline int pixelHeight (int scale) { return dig::pixelfont::kRows * scale; }

    // ein „Pixel“ der Pixelwelt auf ganze Gerätepixel runden. Das Fenster wird stufenlos skaliert
    // (75 … 200 %, dazu Retina); ohne Runden werden die Pixelkanten bei 125 % / 175 % geglättet (verwaschen).
    // Jedes Pixel bleibt mindestens ein Gerätepixel groß (bei kleinen Faktoren dürfen Nachbarn sich überlappen).
    // Bei krummen Faktoren ist ein Pixel abwechselnd 1 oder 2 Gerätepixel breit (die Gesamtbreite bleibt) – aber scharf.
    inline float physicalScale (juce::Graphics& g) { return g.getInternalContext().getPhysicalPixelScaleFactor(); }

    // Kind-Komponenten liegen bei 125 % fast nie auf einem ganzen Gerätepixel (x = 37 -> 46,25). Gerundet wird
    // deshalb relativ zum Gerätepixel-Raster: `o` = Nachkommateil (in Gerätepixeln) des Ursprungs der zeichnenden
    // Komponente (−0,5 … 0,5). Ihn setzt PixelGrid (unten) für die Dauer eines paint(); ohne PixelGrid gilt 0 (Ursprung auf dem Raster).
    namespace detail { inline thread_local juce::Point<float> pixelOrigin; }

    // Nachkommateil des Komponenten-Ursprungs in Gerätepixeln: Lage in der obersten Komponente (mit allen Transformationen,
    // z. B. dem skalierten Fenster-Inhalt) × Bildschirm-Faktor. Die oberste Komponente liegt auf ganzen Gerätepixeln.
    inline juce::Point<float> devicePixelOffset (const juce::Component& c, float physScale)
    {
        const auto* root = c.getTopLevelComponent();
        if (root == nullptr || root == &c || ! (physScale > 0.0f))
            return {};
        const auto o = root->getLocalPoint (&c, juce::Point<float>());
        const float s = o.getDistanceFrom (root->getLocalPoint (&c, juce::Point<float> (1.0f, 0.0f)));   // c -> root
        if (! (s > 0.0f))
            return {};
        const auto d = o * (physScale / s);   // root -> Gerät
        return { d.x - std::round (d.x), d.y - std::round (d.y) };   // -0,5 … 0,5 (Rechenrauschen um 0 bleibt 0)
    }

    // Für die Dauer eines paint(): Pixel dieser Komponente auf das Gerätepixel-Raster legen (danach gilt das vorige)
    class PixelGrid
    {
    public:
        PixelGrid (juce::Graphics& g, const juce::Component& c) : PixelGrid (devicePixelOffset (c, physicalScale (g))) {}
        explicit PixelGrid (juce::Point<float> deviceOffset) : previous (detail::pixelOrigin) { detail::pixelOrigin = deviceOffset; }
        ~PixelGrid() { detail::pixelOrigin = previous; }
        PixelGrid (const PixelGrid&) = delete;
        PixelGrid& operator= (const PixelGrid&) = delete;

    private:
        juce::Point<float> previous;
    };

    inline void fillPixel (juce::Graphics& g, float physScale, juce::Point<float> origin, int x, int y, int w, int h)
    {
        const float f = physScale;
        const bool onGrid = std::abs (origin.x) < 1.0e-3f && std::abs (origin.y) < 1.0e-3f;
        if (! (f > 0.0f) || (onGrid && std::abs (f - std::round (f)) < 1.0e-3f))
        {
            g.fillRect (x, y, w, h);   // ganzzahliger Faktor, Ursprung auf dem Raster: liegt schon richtig
            return;
        }
        const auto snap = [f] (int v, float o) { return (std::round ((float) v * f + o) - o) / f; };
        const float x0 = snap (x, origin.x), y0 = snap (y, origin.y);
        const float x1 = juce::jmax (snap (x + w, origin.x), x0 + 1.0f / f), y1 = juce::jmax (snap (y + h, origin.y), y0 + 1.0f / f);
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x0, y0, x1, y1));
    }

    inline void fillPixel (juce::Graphics& g, float physScale, int x, int y, int w, int h)
    {
        fillPixel (g, physScale, detail::pixelOrigin, x, y, w, h);
    }

    // Zeichnet Pixeltext (gekürzt mit „…“, wenn er nicht passt). Unbekannte Zeichen (z. B. japanische Dateinamen):
    // dann normale Schrift in derselben Farbe. Liefert die gezeichnete Breite.
    inline int drawPixelText (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> area, int scale,
                              juce::Colour colour, juce::Justification just = juce::Justification::centredLeft)
    {
        namespace pf = dig::pixelfont;
        g.setColour (colour);
        const auto u = toU32 (s);
        if (! pf::supports (u))
        {
            g.setFont (font ((float) pf::kRows * (float) scale * 1.5f, true));
            g.drawFittedText (s, area, just, 1, 0.8f);
            return area.getWidth();
        }
        const auto shown = pf::fit (u, area.getWidth() / juce::jmax (1, scale));
        const int w = pf::measure (shown) * scale, h = pf::kRows * scale;
        const auto box = just.appliedToRectangle (juce::Rectangle<int> (w, h), area);
        int x = box.getX();
        const float phys = physicalScale (g);
        const auto origin = detail::pixelOrigin;
        for (const char32_t c : shown)
        {
            const auto* glyph = pf::find (c);
            if (glyph == nullptr)
                glyph = pf::find (U'?');
            for (int row = 0; row < pf::kRows; ++row)
                for (int col = 0; col < glyph->width; ++col)
                    if (glyph->rows[row][col] == '#')
                        fillPixel (g, phys, origin, x + col * scale, box.getY() + row * scale, scale, scale);
            x += (glyph->width + pf::kSpacing) * scale;
        }
        return w;
    }

    // Pixelbild aus Textzeilen ('#' = an), z. B. Schaufel, Würfel, Platte
    inline void drawPixelIcon (juce::Graphics& g, std::initializer_list<const char*> rows, int x, int y, int scale, juce::Colour colour)
    {
        g.setColour (colour);
        const float phys = physicalScale (g);
        const auto origin = detail::pixelOrigin;
        int r = 0;
        for (const char* row : rows)
        {
            for (int c = 0; row[c] != 0; ++c)
                if (row[c] == '#')
                    fillPixel (g, phys, origin, x + c * scale, y + r * scale, scale, scale);
            ++r;
        }
    }

    // --- Bausteine ---------------------------------------------------------------
    // Modul: Haarlinie mit gedruckter Nummer auf der Linie („01 ANZEIGE“)
    inline void drawModule (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& title)
    {
        g.setColour (hair);
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 6.0f, 1.0f);
        if (title.isEmpty())
            return;
        g.setFont (label (10.0f));
        const auto upper = title.toUpperCase();
        const int w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), upper) + 10;
        const juce::Rectangle<int> tag (r.getX() + 10, r.getY() - 7, w, 14);
        g.setColour (body);
        g.fillRect (tag);
        g.setColour (print2);
        g.drawText (upper, tag, juce::Justification::centred, false);
    }

    // Display: Graphit-Rahmen + schwarzes Fenster; liefert die Innenfläche
    inline juce::Rectangle<int> drawScreen (juce::Graphics& g, juce::Rectangle<int> r, int bezelWidth = 6)
    {
        g.setColour (bezel);
        g.fillRoundedRectangle (r.toFloat(), 5.0f);
        const auto inner = r.reduced (bezelWidth);
        g.setColour (screen);
        g.fillRoundedRectangle (inner.toFloat(), 2.5f);
        return inner;
    }

    // Kleine rechteckige LED (6 × 4 über Tasten)
    inline void drawLed (juce::Graphics& g, juce::Rectangle<int> r, bool on, juce::Colour colour = ledAmber)
    {
        if (on)
        {
            g.setColour (colour.withAlpha (0.28f));
            g.fillRect (r.expanded (2));
        }
        g.setColour (on ? colour : ledOff);
        g.fillRect (r);
    }

    // Tastenkörper (ohne LED): dunkel, Schattenkante unten; gedrückt = 1 px tiefer; Maus darüber = heller (keyHover)
    inline juce::Rectangle<float> drawKeyBody (juce::Graphics& g, juce::Rectangle<float> r, bool down,
                                              juce::Colour fill = key, float alpha = 1.0f, bool hover = false)
    {
        g.setColour (keyShadow.withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (r.withTrimmedTop (2.0f), 4.0f);
        const auto face = r.withTrimmedBottom (2.0f).translated (0.0f, down ? 1.5f : 0.0f);
        const auto hoverFill = fill == key ? keyHover : fill.brighter (0.08f);
        g.setColour ((down ? fill.brighter (0.12f) : (hover ? hoverFill : fill)).withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (face, 4.0f);
        g.setColour (juce::Colours::white.withAlpha ((hover && ! down ? 0.12f : 0.08f) * alpha));
        g.drawLine (face.getX() + 4.0f, face.getY() + 0.75f, face.getRight() - 4.0f, face.getY() + 0.75f, 1.0f);
        return face;
    }

    // LED-Kette (Pegel, Pad-Fortschritt)
    inline void drawLedBar (juce::Graphics& g, juce::Rectangle<int> r, int segments, float fraction,
                            std::function<juce::Colour (int)> colourFor)
    {
        const int gap = 2;
        const float segW = (float) (r.getWidth() - (segments - 1) * gap) / (float) segments;
        const int lit = juce::roundToInt (juce::jlimit (0.0f, 1.0f, fraction) * (float) segments);
        for (int i = 0; i < segments; ++i)
        {
            const juce::Rectangle<float> s ((float) r.getX() + (float) i * (segW + (float) gap), (float) r.getY(), segW, (float) r.getHeight());
            if (i < lit)
            {
                const auto c = colourFor (i);
                g.setColour (c.withAlpha (0.25f));
                g.fillRect (s.expanded (1.5f));
                g.setColour (c);
            }
            else
                g.setColour (ledOff);
            g.fillRect (s);
        }
    }
}
