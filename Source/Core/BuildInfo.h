#pragma once

// Versions- und Build-Infos. Die Build-Nummer zählt Tools/build.sh hoch,
// damit man im Plugin-Fenster sofort sieht, ob die neue Version geladen ist.
namespace dig::build
{
    constexpr const char* kProductName = "Crate Cat";
    const char* version();     // z. B. "0.1.0"
    int number();              // fortlaufende Build-Nummer
    const char* time();        // z. B. "10.12. 14:32"
}
