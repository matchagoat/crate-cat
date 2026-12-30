#!/usr/bin/env bash
# Baut ein minimales LGPL-ffmpeg (nur ffmpeg, keine externen Bibliotheken) aus dem in VERSION gepinnten Quell-Tarball.
#   Tools/ffmpeg/build.sh <win64|linux> <arbeitsordner>
# Ergebnis: <arbeitsordner>/out/ffmpeg(.exe), <arbeitsordner>/out/configure-line.txt und der Quell-Tarball
# <arbeitsordner>/out/ffmpeg-<tag>-src.tar.gz (LGPL-Quellpflicht: wird an das Release gehängt).
# Gebraucht wird nur, was Crate Cat braucht: yt-dlp lädt m4a (AAC) / webm (Opus) / ogg (Vorbis) / mp3 und lässt ffmpeg daraus
# 16-Bit-FLAC machen (RecordFetcher.cpp, ytDlpCommand). win64 = Cross-Compile mit mingw-w64 (apt: mingw-w64 nasm).
set -euo pipefail
target="${1:?Ziel: win64 oder linux}"
work="$(mkdir -p "${2:?Arbeitsordner}" && cd "$2" && pwd)"
here="$(cd "$(dirname "$0")" && pwd)"
# shellcheck disable=SC1091
source <(grep -E '^[A-Z0-9_]+=' "$here/VERSION")

out="$work/out"; mkdir -p "$out"
tarball="$out/ffmpeg-$FFMPEG_TAG-src.tar.gz"
[ -f "$tarball" ] || curl -fsSL --retry 3 -o "$tarball" "$SOURCE_URL"
have="$(gzip -dc "$tarball" | sha256sum | cut -d' ' -f1)"
if [ "$have" != "$SOURCE_TAR_SHA256" ]; then
    echo "ffmpeg source checksum mismatch: $have (expected $SOURCE_TAR_SHA256)" >&2; exit 1
fi

src="$work/src"; rm -rf "$src"; mkdir -p "$src"
tar xzf "$tarball" -C "$src" --strip-components=1

flags=(
    --disable-everything --disable-autodetect --disable-network --disable-doc --disable-debug
    --disable-ffplay --disable-ffprobe --disable-avdevice --disable-swscale --enable-small
    --enable-protocol=file,pipe
    --enable-demuxer=mov,matroska,ogg,mp3,aac
    --enable-decoder=aac,opus,vorbis,mp3,mp3float
    --enable-parser=aac,opus,vorbis,mpegaudio
    # mp4-Muxer ist Pflicht, obwohl wir nur FLAC schreiben: yt-dlp hängt an jede Ausgabe „-movflags +faststart“
    # (ohne mov-Muxer: „Unrecognized option 'movflags'“) und repariert YouTube-DASH-m4a vorher mit „-c copy -f mp4“.
    --enable-encoder=flac --enable-muxer=flac,mp4
    --enable-filter=aresample,aformat,anull
    # liefert yt-dlp einmal HLS-AAC (ADTS), repariert es mit „-bsf:a aac_adtstoasc“ (kostet fast nichts).
    # hls/mpegts-Demuxer erst nachrüsten, wenn das in der Praxis auftritt.
    --enable-bsf=aac_adtstoasc
)
case "$target" in
    win64) flags+=(--enable-w32threads --enable-cross-compile --target-os=mingw32 --arch=x86_64
                   --cross-prefix=x86_64-w64-mingw32- --pkg-config=false
                   "--extra-ldflags=-static -static-libgcc") ;;
    linux) flags+=(--enable-pthreads --pkg-config=false) ;;
    *) echo "unknown target $target" >&2; exit 1 ;;
esac

cd "$src"
./configure "${flags[@]}" > "$work/configure.log" || { tail -30 "$work/configure.log"; cat ffbuild/config.log | tail -30; exit 1; }
exe=ffmpeg; [ "$target" = win64 ] && exe=ffmpeg.exe
make -j"$(nproc)" "$exe" > "$work/make.log" 2>&1 || { tail -40 "$work/make.log"; exit 1; }

strip_tool=strip; [ "$target" = win64 ] && strip_tool=x86_64-w64-mingw32-strip
"$strip_tool" -o "$out/$exe" "$exe"
{ printf './configure'; printf ' %q' "${flags[@]}"; echo; } > "$out/configure-line.txt"
cp COPYING.LGPLv2.1 "$out/ffmpeg-LICENSE.txt"

# Sicherung: niemals gpl/nonfree/version3 im Ergebnis (die NOTICE sagt LGPL-2.1-or-later)
if grep -Eq -- '--enable-(gpl|nonfree|version3)' "$out/configure-line.txt" \
   || grep -Eq '^#define CONFIG_(GPL|NONFREE|VERSION3) 1' config.h; then
    echo "ffmpeg configuration is not LGPL-2.1-or-later" >&2; exit 1
fi
ls -l "$out"
