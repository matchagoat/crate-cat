#!/usr/bin/env bash
# Baut und testet alles, was ohne DAW geht:
#   Unit-Tests, UI-Snapshots (PNG), pluginval (VST3 wie ein echter Host).
# Optionen: --no-build (nur testen), --quick (ohne pluginval),
#           --only="Gruppe1,Gruppe2" (nur diese Unit-Test-Gruppen – die, die geändert wurden)
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD_FIRST=1; QUICK=0; ONLY=""
for arg in "$@"; do
    case "$arg" in
        --no-build) BUILD_FIRST=0 ;;
        --quick)    QUICK=1 ;;
        --only=*)   ONLY="${arg#--only=}" ;;
    esac
done

[ "$BUILD_FIRST" = 1 ] && ./Tools/build.sh

TESTS="build/DigTests_artefacts/Release/DigTests"
VST3="build/DIG_artefacts/Release/VST3/Crate Cat.vst3"
PLUGINVAL="libs/pluginval/pluginval.app/Contents/MacOS/pluginval"
# pluginval fehlt (frische Kopie, libs/ ist nicht im Repo) -> einmal holen
if [ ! -x "$PLUGINVAL" ] && [ "$(uname)" = Darwin ]; then
    echo "== pluginval fehlt – lade v1.0.4 von github.com/Tracktion/pluginval"
    mkdir -p libs/pluginval
    curl -fsSL -o /tmp/pluginval_macOS.zip https://github.com/Tracktion/pluginval/releases/download/v1.0.4/pluginval_macOS.zip \
        && unzip -qo /tmp/pluginval_macOS.zip -d libs/pluginval && rm -f /tmp/pluginval_macOS.zip
fi

# Welcher Stand wird getestet? Steht am Ende noch einmal bei den Fehlern, damit ein alter Stand sofort auffällt.
STATE="$(git log -1 --format='%h vom %cd' --date=format:'%d.%m.%Y %H:%M' 2>/dev/null || echo unbekannt)"
echo "== Stand: $STATE"
trap 'rc=$?; [ $rc -eq 0 ] || echo "✘ Abgebrochen. Stand: $STATE. Protokoll: build/test.log"' EXIT

if [ -n "$ONLY" ]; then
    echo "== Unit-Tests (nur: $ONLY)"
    "$TESTS" --only "$ONLY" 2>&1 | tee build/test.log
else
    echo "== Unit-Tests (Protokoll: build/test.log, Fehler stehen gesammelt am Ende)"
    "$TESTS" 2>&1 | tee build/test.log
fi

echo "== UI-Snapshots"
"$TESTS" --snapshot build/snapshots

if [ "$QUICK" = 0 ]; then
    echo "== pluginval (VST3, Strenge 5)"
    if "$PLUGINVAL" --strictness-level 5 --validate "$VST3" > build/pluginval.log 2>&1; then
        echo "✔ pluginval bestanden (Log: build/pluginval.log)"
    else
        tail -40 build/pluginval.log
        echo "✘ pluginval FEHLGESCHLAGEN (Log: build/pluginval.log)"
        exit 1
    fi
fi

echo "✔ Alle Tests grün"
