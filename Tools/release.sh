#!/usr/bin/env bash
# Release-Build für den Mac – nur Apple Silicon (keine Intel-Macs), Mindestversion macOS 14.
# Eigener, frischer Build-Ordner (unabhängig vom Entwicklungs-Build). Prüft: nur arm64 drin, Mindest-macOS 14.0,
# alle Unit-Tests, pluginval. Installiert nichts. Ergebnis: ~/Library/Developer/DIG-Build-Release/DIG_artefacts/Release/…
# Option: --no-tests (nur bauen + prüfen)
set -euo pipefail
cd "$(dirname "$0")/.."

RUN_TESTS=1
for arg in "$@"; do
    case "$arg" in
        --no-tests) RUN_TESTS=0 ;;
    esac
done

BUILD="${DIG_RELEASE_DIR:-$HOME/Library/Developer/DIG-Build-Release}"
DEV_BUILD="${DIG_BUILD_DIR:-$HOME/Library/Developer/DIG-Build}"
mkdir -p "$BUILD"

./Tools/stem-deps.sh >/dev/null   # Header von ONNX Runtime (zum Kompilieren; die Laufzeit wird erst zur Laufzeit geladen)

source Tools/build-dir.sh
fresh_build_dir "$BUILD"
if [ ! -f "$BUILD/build.ninja" ]; then
    echo "== Release-Projekt einrichten (einmalig)"
    cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64" \
          -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
fi

# Gleiche Build-Nummer wie der letzte Entwicklungs-Build (zählt nicht hoch), Zusatz „R“ in der Zeit
N=$(cat "$DEV_BUILD/.build_number" 2>/dev/null || echo 0)
mkdir -p "$BUILD/generated"
printf '#pragma once\n#define DIG_BUILD_NUMBER %d\n#define DIG_BUILD_TIME "%s"\n' "$N" "$(date '+%d.%m. %H:%M') R" \
    > "$BUILD/generated/BuildStamp.h"

echo "== Bauen (Release, Apple Silicon, Build $N)"
cmake --build "$BUILD" --parallel

ART="$BUILD/DIG_artefacts/Release"
BINARIES=(
    "$ART/VST3/Crate Cat.vst3/Contents/MacOS/Crate Cat"
    "$ART/AU/Crate Cat.component/Contents/MacOS/Crate Cat"
    "$ART/Standalone/Crate Cat.app/Contents/MacOS/Crate Cat"
    "$BUILD/DigTests_artefacts/Release/DigTests"
)

echo "== Architekturen + Mindest-macOS"
for bin in "${BINARIES[@]}"; do
    archs=$(lipo -archs "$bin")
    if [ "$archs" != "arm64" ]; then
        echo "✘ erwartet nur arm64, gefunden: $archs ($bin)"
        exit 1
    fi
    minos=$(vtool -show-build "$bin" | awk '/minos/ {print $2; exit}')
    if [ "$minos" != "14.0" ]; then
        echo "✘ Mindest-macOS $minos statt 14.0: $bin"
        exit 1
    fi
    echo "  $(basename "$(dirname "$(dirname "$(dirname "$bin")")")")/$(basename "$bin"): $archs · macOS ≥ 14.0"
done

for bundle in "$ART/VST3/Crate Cat.vst3" "$ART/AU/Crate Cat.component" "$ART/Standalone/Crate Cat.app"; do
    xattr -cr "$bundle"
    codesign --force --deep --sign - "$bundle" 2> "$BUILD/codesign.log" || { cat "$BUILD/codesign.log"; echo "✘ Signieren: $bundle"; exit 1; }
done
echo "✔ Release-Build $N: Apple Silicon, macOS ≥ 14.0, signiert (ad hoc)"

[ "$RUN_TESTS" = 1 ] || exit 0

TESTS="$BUILD/DigTests_artefacts/Release/DigTests"
PLUGINVAL="libs/pluginval/pluginval.app/Contents/MacOS/pluginval"
# pluginval fehlt (frische Kopie, libs/ ist nicht im Repo) -> einmal holen
if [ ! -x "$PLUGINVAL" ] && [ "$(uname)" = Darwin ]; then
    echo "== pluginval fehlt – lade v1.0.4 von github.com/Tracktion/pluginval"
    mkdir -p libs/pluginval
    curl -fsSL -o /tmp/pluginval_macOS.zip https://github.com/Tracktion/pluginval/releases/download/v1.0.4/pluginval_macOS.zip \
        && unzip -qo /tmp/pluginval_macOS.zip -d libs/pluginval && rm -f /tmp/pluginval_macOS.zip
fi

echo "== Unit-Tests (alle – vor einer Veröffentlichung einmal die ganze Reihe)"
"$TESTS" > "$BUILD/tests.log" 2>&1 || true
grep -E "^Ergebnis|!!!" "$BUILD/tests.log" | head -20
grep -q "^Ergebnis: .* 0 fehlgeschlagen" "$BUILD/tests.log" || { echo "✘ Tests (Log: $BUILD/tests.log)"; exit 1; }

echo "== pluginval (VST3, Strenge 5)"
if "$PLUGINVAL" --strictness-level 5 --validate "$ART/VST3/Crate Cat.vst3" > "$BUILD/pluginval.log" 2>&1; then
    echo "✔ pluginval"
else
    tail -30 "$BUILD/pluginval.log"
    echo "✘ pluginval (Log: $BUILD/pluginval.log)"
    exit 1
fi
echo "✔ Release-Build $N geprüft"
