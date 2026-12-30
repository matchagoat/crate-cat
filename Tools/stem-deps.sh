#!/usr/bin/env bash
# Stem-Trennung: ONNX Runtime + HTDemucs-Modell bereitstellen.
#   Ablage (außerhalb von iCloud):  ~/Library/Developer/DIG-Deps        (zum Bauen: Header; Quelle fürs Installieren)
#   Laufzeit (lädt das Plugin):     ~/Library/Application Support/Crate Cat/stems
# Ohne Argument: prüfen + installieren. Fehlt etwas, wird es geholt (mit Prüfsumme). Ist das
# Modell-Release nicht erreichbar, erzeugt Tools/stems/export_htdemucs.py es aus den offiziellen Meta-Gewichten.
# DIG_SKIP_STEM_TESTDATA=1: Referenzdaten für die Stem-Tests auslassen (CI).
set -euo pipefail
cd "$(dirname "$0")/.."

ORT_VERSION="1.32.0"
ORT_SHA256="8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043"
DEPS="$HOME/Library/Developer/DIG-Deps"
ORT_DIR="$DEPS/onnxruntime-osx-arm64-$ORT_VERSION"
MODEL="$DEPS/models/htdemucs.onnx"
RUNTIME="$HOME/Library/Application Support/Crate Cat/stems"

mkdir -p "$DEPS/models"

if [ ! -f "$ORT_DIR/lib/libonnxruntime.$ORT_VERSION.dylib" ]; then
    echo "== ONNX Runtime $ORT_VERSION holen"
    TMP=$(mktemp -d)
    curl -sL -o "$TMP/ort.tgz" "https://github.com/microsoft/onnxruntime/releases/download/v$ORT_VERSION/onnxruntime-osx-arm64-$ORT_VERSION.tgz"
    echo "$ORT_SHA256  $TMP/ort.tgz" | shasum -a 256 -c - >/dev/null || { echo "✘ Prüfsumme ONNX Runtime falsch"; exit 1; }
    tar xzf "$TMP/ort.tgz" -C "$DEPS"
    rm -rf "$TMP" "$ORT_DIR/lib/"*.dSYM "$ORT_DIR/testdata"
fi

# Python + PyTorch + Demucs (nur zum Erzeugen von Modell und Test-Referenzen, ~1 GB in $DEPS/venv)
ensure_venv() {
    if [ ! -x "$DEPS/venv/bin/python" ]; then
        echo "== Python-Umgebung für Demucs einrichten (einmalig)"
        /usr/bin/python3 -m venv "$DEPS/venv"
        "$DEPS/venv/bin/python" -m pip install -q --upgrade pip
        "$DEPS/venv/bin/python" -m pip install -q "torch==2.8.0" "torchaudio==2.8.0" demucs==4.0.1 onnx
    fi
}

# Fertiges Modell aus dem Release holen (Adresse + Prüfsumme wie im Plugin, Source/Core/Installer.h)
if [ ! -f "$MODEL" ]; then
    MODEL_URL=$(sed -n 's/.*kModelUrl = "\([^"]*\)".*/\1/p' Source/Core/Installer.h)
    MODEL_SHA=$(sed -n 's/.*kModelSha256 = "\([0-9a-f]*\)".*/\1/p' Source/Core/Installer.h)
    echo "== HTDemucs-Modell holen"
    if curl -fsSL -o "$MODEL.part" "$MODEL_URL" && echo "$MODEL_SHA  $MODEL.part" | shasum -a 256 -c - >/dev/null 2>&1; then
        mv "$MODEL.part" "$MODEL"
    else
        rm -f "$MODEL.part"
        echo "  nicht erreichbar oder falsche Prüfsumme – wird selbst erzeugt"
    fi
fi

if [ ! -f "$MODEL" ]; then
    echo "== HTDemucs-Modell erzeugen (einmalig)"
    ensure_venv
    TORCH_HOME="$DEPS/torch" "$DEPS/venv/bin/python" Tools/stems/export_htdemucs.py "$MODEL"
fi

# Referenzdaten für die C++-Tests (aus dem Original-Demucs)
if [ "${DIG_SKIP_STEM_TESTDATA:-0}" != 1 ] && [ ! -f "$DEPS/testdata/stems_4x2x882000.f32" ]; then
    echo "== Referenzdaten für die Stem-Tests erzeugen"
    ensure_venv
    TORCH_HOME="$DEPS/torch" "$DEPS/venv/bin/python" Tools/stems/make_testdata.py "$DEPS/testdata"
fi

mkdir -p "$RUNTIME"
for f in "$ORT_DIR/lib/libonnxruntime.$ORT_VERSION.dylib:libonnxruntime.dylib" "$MODEL:htdemucs.onnx"; do
    src="${f%%:*}"; dst="$RUNTIME/${f##*:}"
    if [ ! -f "$dst" ] || ! cmp -s "$src" "$dst"; then
        cp "$src" "$dst"
        echo "  installiert: $dst"
    fi
done
echo "✔ Stem-Engine bereit ($RUNTIME)"
