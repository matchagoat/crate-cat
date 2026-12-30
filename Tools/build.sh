#!/usr/bin/env bash
# Baut Crate Cat (VST3, AU, Standalone) und DigTests. Zählt die Build-Nummer hoch.
set -euo pipefail
cd "$(dirname "$0")/.."

# Build-Ausgabe liegt AUSSERHALB des Projekts: Der Schreibtisch wird per iCloud
# synchronisiert, und von dort lädt macOS keine Plugin-Binärdateien
# ("Unable to load VST-3 plug-in file"). Im Projekt liegt nur der Verweis "build".
REAL_BUILD="${DIG_BUILD_DIR:-$HOME/Library/Developer/DIG-Build}"
mkdir -p "$REAL_BUILD"
if [ -d build ] && [ ! -L build ]; then
    rm -rf build   # alter Build-Ordner im Projekt (vor dieser Änderung)
fi
ln -sfn "$REAL_BUILD" build

# Stem-Engine (ONNX Runtime + Modell) bereitstellen – prüft nur, wenn schon alles da ist
./Tools/stem-deps.sh >/dev/null

BUILD="$REAL_BUILD"
source Tools/build-dir.sh
fresh_build_dir "$BUILD"
if [ ! -f "$BUILD/build.ninja" ]; then
    echo "== Projekt einrichten (einmalig, dauert ~1 Minute)"
    cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release
fi

# Build-Stempel: Nummer + Zeit (wird im Plugin-Fenster angezeigt)
mkdir -p "$BUILD/generated"
N=$(( $(cat "$BUILD/.build_number" 2>/dev/null || echo 0) + 1 ))
echo "$N" > "$BUILD/.build_number"
printf '#pragma once\n#define DIG_BUILD_NUMBER %d\n#define DIG_BUILD_TIME "%s"\n' "$N" "$(date '+%d.%m. %H:%M')" \
    > "$BUILD/generated/BuildStamp.h"

echo "== Bauen (Build $N)"
cmake --build "$BUILD" --parallel

# Ad-hoc signieren, sonst verweigern DAWs auf Apple Silicon das Laden.
# Vorher Finder-/iCloud-Attribute entfernen, sonst bricht codesign mit
# "resource fork ... detritus not allowed" ab.
ART="$BUILD/DIG_artefacts/Release"
for bundle in "$ART/VST3/Crate Cat.vst3" "$ART/AU/Crate Cat.component" "$ART/Standalone/Crate Cat.app"; do
    xattr -cr "$bundle"
    if ! codesign --force --deep --sign - "$bundle" 2> "$BUILD/codesign.log"; then
        cat "$BUILD/codesign.log"
        echo "✘ Signieren fehlgeschlagen: $bundle"
        exit 1
    fi
done

echo "✔ Build $N fertig"
