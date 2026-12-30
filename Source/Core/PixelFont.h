#pragma once

#include <string>

// Eigene Pixelschrift für das Display (Designsprache F „Crate Cat Bauweise“): 7 Pixel hoch, Großbuchstaben,
// Ziffern, Umlaute und die Zeichen, die Crate Cat anzeigt. Keine Schriftdatei nötig – das Plugin zeichnet
// jeden Pixel als Rechteck. Kleinbuchstaben werden als Großbuchstaben gezeigt, é/à/ç … als Grundbuchstabe.
namespace dig::pixelfont
{
    constexpr int kRows = 7;      // Glyphenhöhe in Pixeln
    constexpr int kSpacing = 1;   // Abstand zwischen zwei Zeichen

    struct Glyph
    {
        char32_t code;
        int width;
        const char* rows[kRows];   // '#' = Pixel an
    };

    // Großschreibung + Akzente weg (ä -> Ä, é -> E, ß bleibt ß). Andere Zeichen unverändert.
    char32_t normalise (char32_t c) noexcept;

    // Glyphe für das (normalisierte) Zeichen, nullptr = nicht darstellbar
    const Glyph* find (char32_t c) noexcept;

    // „½“ -> „1/2“, „…“ bleibt; danach normalisiert
    std::u32string prepare (const std::u32string& text);

    // Alle Zeichen darstellbar? (Sonst nimmt das Plugin eine normale Schrift, z. B. für japanische Dateinamen.)
    bool supports (const std::u32string& text);

    // Breite in Pixeln (ohne Abstand nach dem letzten Zeichen); unbekannte Zeichen zählen wie „?“
    int measure (const std::u32string& text);

    // Kürzt auf maxWidth Pixel und hängt „…“ an, wenn nötig
    std::u32string fit (const std::u32string& text, int maxWidth);
}
