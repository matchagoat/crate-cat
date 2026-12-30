#!/usr/bin/env bash
# EIN Befehl für alles: bauen, testen, installieren, AU prüfen.
# Danach nur noch die DAW neu starten.
set -euo pipefail
cd "$(dirname "$0")/.."

./Tools/test.sh "$@"

ART="build/DIG_artefacts/Release"
VST3_DIR="$HOME/Library/Audio/Plug-Ins/VST3"
AU_DIR="$HOME/Library/Audio/Plug-Ins/Components"

echo "== Installieren"
mkdir -p "$VST3_DIR" "$AU_DIR"
rm -rf "$VST3_DIR/Crate Cat.vst3" "$AU_DIR/Crate Cat.component"
cp -R "$ART/VST3/Crate Cat.vst3" "$VST3_DIR/"
cp -R "$ART/AU/Crate Cat.component" "$AU_DIR/"
echo "  $VST3_DIR/Crate Cat.vst3"
echo "  $AU_DIR/Crate Cat.component"

# macOS merkt sich AUs – Cache leeren, damit die neue Version gefunden wird.
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true

echo "== auval (Audio Unit wie Logic/GarageBand sie prüfen)"
if auval -v aumu Dig1 DgLb > build/auval.log 2>&1 && grep -q "AU VALIDATION SUCCEEDED" build/auval.log; then
    echo "✔ auval bestanden (Log: build/auval.log)"
else
    tail -30 build/auval.log
    echo "✘ auval FEHLGESCHLAGEN (Log: build/auval.log)"
    exit 1
fi

# Ableton: prüfen, ob der letzte Plugin-Scan unseren Ordner überhaupt durchsucht hat.
# (Bei abgeschaltetem „VST3-Plug-In-Systemordner verwenden“ sieht Live Crate Cat nie.)
SCANLOG=$(ls -t "$HOME"/Library/Preferences/Ableton/Live*/PluginScanner.txt 2>/dev/null | head -1 || true)
if [[ -n "$SCANLOG" ]]; then
    LAST_SCAN=$(awk '/VST3: start scanning/{buf=""} {buf=buf $0 "\n"} END{printf "%s", buf}' "$SCANLOG")
    if ! grep -q "$HOME/Library/Audio/Plug-Ins/VST3" <<< "$LAST_SCAN"; then
        echo
        echo "⚠ Ableton durchsucht deinen Plug-In-Ordner nicht – Crate Cat taucht dort sonst nicht auf."
        echo "  Einmalig in Ableton: Einstellungen (⌘,) → Plug-Ins → „VST3-Plug-In-Systemordner verwenden“ = An."
    fi
fi

echo
echo "✔ Build $(cat build/.build_number) installiert."
echo "  → DAW neu starten, Crate Cat laden, Build-Nummer oben rechts prüfen."
echo "  → Schnelltest ohne DAW: open \"$ART/Standalone/Crate Cat.app\""
