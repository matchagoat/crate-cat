#!/usr/bin/env bash
# Mac-Installer (.pkg) mit allem: VST3 + AU (/Library/Audio/Plug-Ins), App (/Applications), yt-dlp und Stem-Engine
# (/Library/Application Support/Crate Cat/{tools,stems}, Crate Cat sucht dort, wenn im eigenen Ordner nichts liegt), Lizenzen.
# Ohne Apple-Developer-Signatur: macOS fragt beim ersten Öffnen nach (Systemeinstellungen → Datenschutz → „Trotzdem öffnen“).
# Option: --skip-build (Release-Build von Tools/release.sh wiederverwenden)
# Ergebnis: ~/Library/Developer/DIG-Build-Release/dist/CrateCat-<version>-mac.pkg
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=$(sed -n 's/^project(DIG VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
BUILD="${DIG_RELEASE_DIR:-$HOME/Library/Developer/DIG-Build-Release}"
ART="$BUILD/DIG_artefacts/Release"
DEPS="$HOME/Library/Developer/DIG-Deps"
ORT_DIR="$DEPS/onnxruntime-osx-arm64-1.32.0"
CACHE="$DEPS/installer"
MODEL="${DIG_MODEL:-$DEPS/models/htdemucs.onnx}"
MODEL_SHA=$(sed -n 's/.*kModelSha256 = "\([0-9a-f]*\)".*/\1/p' Source/Core/Installer.h)
WORK="$BUILD/pkg"
OUT="$BUILD/dist"

[ "${1:-}" = "--skip-build" ] || ./Tools/release.sh --no-tests

echo "== Zutaten prüfen"
for b in "$ART/VST3/Crate Cat.vst3" "$ART/AU/Crate Cat.component" "$ART/Standalone/Crate Cat.app"; do
    [ -d "$b" ] || { echo "✘ fehlt: $b (erst Tools/release.sh)"; exit 1; }
done
[ -f "$ORT_DIR/lib/libonnxruntime.1.32.0.dylib" ] || { echo "✘ ONNX Runtime fehlt (Tools/stem-deps.sh)"; exit 1; }
[ -f "$MODEL" ] || { echo "✘ Modell fehlt: $MODEL"; exit 1; }
[ "$(shasum -a 256 "$MODEL" | awk '{print $1}')" = "$MODEL_SHA" ] || { echo "✘ Modell: falsche Prüfsumme"; exit 1; }

# yt-dlp: offizieller Mac-Build, geprüft gegen SHA2-256SUMS (DIG_UPDATE_YTDLP=1 holt die neueste Version)
mkdir -p "$CACHE"
YT="$CACHE/yt-dlp_macos"
if [ ! -f "$YT" ] || [ "${DIG_UPDATE_YTDLP:-0}" = 1 ]; then
    echo "== yt-dlp holen (github.com/yt-dlp/yt-dlp, neueste Version)"
    curl -fsSL -o "$CACHE/SHA2-256SUMS" https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS
    curl -fsSL -o "$YT.part" https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp_macos
    mv "$YT.part" "$YT"
fi
want=$(awk '$2=="yt-dlp_macos" || $2=="*yt-dlp_macos" {print $1}' "$CACHE/SHA2-256SUMS")
have=$(shasum -a 256 "$YT" | awk '{print $1}')
[ -n "$want" ] && [ "$want" = "$have" ] || { echo "✘ yt-dlp: Prüfsumme stimmt nicht"; rm -f "$YT"; exit 1; }
echo "  yt-dlp ✔ · Modell ✔ · ONNX Runtime 1.32.0 ✔"

echo "== Inhalt zusammenstellen"
rm -rf "$WORK"
ROOT="$WORK/root"
SHARED="$ROOT/Library/Application Support/Crate Cat"
mkdir -p "$ROOT/Library/Audio/Plug-Ins/VST3" "$ROOT/Library/Audio/Plug-Ins/Components" "$ROOT/Applications" \
         "$SHARED/tools" "$SHARED/stems" "$SHARED/licenses" "$WORK/scripts" "$WORK/resources" "$OUT"
ditto "$ART/VST3/Crate Cat.vst3" "$ROOT/Library/Audio/Plug-Ins/VST3/Crate Cat.vst3"
ditto "$ART/AU/Crate Cat.component" "$ROOT/Library/Audio/Plug-Ins/Components/Crate Cat.component"
ditto "$ART/Standalone/Crate Cat.app" "$ROOT/Applications/Crate Cat.app"
install -m 755 "$YT" "$SHARED/tools/yt-dlp"
install -m 755 "$ORT_DIR/lib/libonnxruntime.1.32.0.dylib" "$SHARED/stems/libonnxruntime.dylib"
install -m 644 "$MODEL" "$SHARED/stems/htdemucs.onnx"
L="$SHARED/licenses"
cp LICENSE.md "$L/CrateCat-LICENSE.txt"
cp "$ORT_DIR/LICENSE" "$L/onnxruntime-LICENSE.txt"
cp "$ORT_DIR/ThirdPartyNotices.txt" "$L/onnxruntime-ThirdPartyNotices.txt"
cp libs/signalsmith-stretch-1.4.0/LICENSE.txt "$L/signalsmith-stretch-LICENSE.txt"
cp libs/signalsmith-linear-0.6.4/LICENSE.txt "$L/signalsmith-linear-LICENSE.txt"
cp libs/JUCE/modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt "$L/vst3sdk-LICENSE.txt"
# ffmpeg liegt nur im Windows-Installer – dessen Hinweis gehört nicht ins Mac-Paket
for f in Tools/installer/licenses/*; do
    [[ "$(basename "$f")" == ffmpeg-* ]] || cp "$f" "$L/"
done
xattr -cr "$ROOT"   # keine Quarantäne-/Herkunfts-Stempel im Paket
cp Tools/installer/postinstall "$WORK/scripts/postinstall"
cp Tools/installer/welcome.html "$WORK/resources/welcome.html"
cp LICENSE.md "$WORK/resources/license.txt"

echo "== Paket bauen"
# Bundles nicht „verschiebbar“: sonst installiert macOS in eine verschobene alte Kopie statt nach /Library
pkgbuild --analyze --root "$ROOT" "$WORK/components.plist" >/dev/null
i=0
while plutil -extract "$i" xml1 -o /dev/null "$WORK/components.plist" 2>/dev/null; do
    plutil -replace "$i.BundleIsRelocatable" -bool NO "$WORK/components.plist"
    i=$((i + 1))
done
pkgbuild --root "$ROOT" --component-plist "$WORK/components.plist" --identifier com.cratecat.cratecat --version "$VERSION" \
         --install-location / --scripts "$WORK/scripts" "$WORK/CrateCat-raw.pkg" >/dev/null
# pkgbuild legt für das Attribut com.apple.provenance (lässt sich nicht löschen) zu jeder Datei eine ._-Datei an – in
# den Bundles würde das die Signatur brechen. Deshalb Inhalt (cpio) und Liste (Bom) selbst neu schreiben: root:wheel.
EXP="$WORK/expanded"
pkgutil --expand "$WORK/CrateCat-raw.pkg" "$EXP"
(cd "$ROOT" && find . | COPYFILE_DISABLE=1 cpio -o --format odc -R 0:0 2>/dev/null | gzip -9 -c) > "$EXP/Payload"
mkbom "$ROOT" "$WORK/raw.bom"
lsbom "$WORK/raw.bom" | awk 'BEGIN { FS = OFS = "\t" } { $3 = "0/0"; print }' > "$WORK/bom.txt"
rm "$EXP/Bom"
mkbom -i "$WORK/bom.txt" "$EXP/Bom"
FILES=$(wc -l < "$WORK/bom.txt" | tr -d ' ')
sed -i '' "s/numberOfFiles=\"[0-9]*\"/numberOfFiles=\"$FILES\"/" "$EXP/PackageInfo"
pkgutil --flatten "$EXP" "$WORK/CrateCat-component.pkg"
rm -f "$WORK/CrateCat-raw.pkg"

cat > "$WORK/distribution.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>Crate Cat $VERSION</title>
    <welcome file="welcome.html" mime-type="text/html"/>
    <license file="license.txt"/>
    <options customize="never" require-scripts="false" hostArchitectures="arm64"/>
    <domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>
    <volume-check><allowed-os-versions><os-version min="14.0"/></allowed-os-versions></volume-check>
    <choices-outline><line choice="cratecat"/></choices-outline>
    <choice id="cratecat" visible="false" title="Crate Cat"><pkg-ref id="com.cratecat.cratecat"/></choice>
    <pkg-ref id="com.cratecat.cratecat" version="$VERSION" onConclusion="none">CrateCat-component.pkg</pkg-ref>
</installer-gui-script>
XML
PKG="$OUT/CrateCat-$VERSION-mac.pkg"
productbuild --distribution "$WORK/distribution.xml" --resources "$WORK/resources" --package-path "$WORK" "$PKG" >/dev/null

echo "== Prüfen"
pkgutil --payload-files "$PKG" | grep -E '^\./(Library/Audio/Plug-Ins/(VST3/Crate Cat.vst3|Components/Crate Cat.component)|Applications/Crate Cat.app|Library/Application Support/Crate Cat/(tools/yt-dlp|stems/htdemucs.onnx|stems/libonnxruntime.dylib))$' | sort
n=$(pkgutil --payload-files "$PKG" | grep -cE '^\./(Library/Audio/Plug-Ins/(VST3/Crate Cat.vst3|Components/Crate Cat.component)|Applications/Crate Cat.app|Library/Application Support/Crate Cat/(tools/yt-dlp|stems/htdemucs.onnx|stems/libonnxruntime.dylib))$')
[ "$n" = 6 ] || { echo "✘ Paket unvollständig ($n/6)"; exit 1; }
if pkgutil --payload-files "$PKG" | grep -q '/\._'; then echo "✘ ._-Dateien im Paket"; exit 1; fi
echo "✔ $PKG ($(du -h "$PKG" | awk '{print $1}'))"
