#!/usr/bin/env bash
# Knapper Testlauf: baut, testet, Snapshots – Ausgabe nur Zusammenfassung + Fehler. Logs in build/t-*.log.
# Überspringt alles, wenn sich seit dem letzten grünen Lauf nichts geändert hat (Cache build/t-green).
#   Tools/t.sh                 alle Gruppen (Linux: Tools/ci-test-groups.txt, Mac: alle)
#   Tools/t.sh G1,G2           nur diese Gruppen (kein Cache)
#   Tools/t.sh -f              Cache ignorieren
set -uo pipefail
cd "$(dirname "$0")/.."
B=build; FORCE=0; ONLY=""
for a in "$@"; do case "$a" in -f) FORCE=1 ;; *) ONLY="$a" ;; esac; done
FULL=0; [ -z "$ONLY" ] && FULL=1

key=$( { git ls-files -s Source Tests CMakeLists.txt Tools/ci-test-groups.txt; git diff HEAD -- Source Tests CMakeLists.txt Tools/ci-test-groups.txt
         git ls-files -o --exclude-standard Source Tests -z | xargs -0 cat 2>/dev/null; } | cksum | cut -d" " -f1)
if [ -z "$ONLY" ] && [ "$FORCE" = 0 ] && [ -f $B/t-green ] && [ "$(head -1 $B/t-green)" = "$key" ]; then
    echo "OK (Cache $key, nichts geändert): $(tail -1 $B/t-green)"; exit 0
fi

if ! cmake --build $B > $B/t-build.log 2>&1; then
    echo "BUILD ROT:"; grep -E "error|Error" $B/t-build.log | grep -v "^ninja: build stopped" | head -15; exit 1
fi
W=$(grep "warning:" $B/t-build.log | grep -v "lto-wrapper\|/_deps/\|/libs/" | sort -u)
[ -n "$W" ] && { echo "WARNUNGEN ($(echo "$W" | wc -l)):"; echo "$W" | head -8; }

T=$B/DigTests_artefacts/Release/DigTests
RUN=""; [ "$(uname)" = Linux ] && [ -z "${DISPLAY:-}" ] && RUN="xvfb-run -a"
[ -z "$ONLY" ] && [ "$(uname)" = Linux ] && ONLY=$(grep -v '^#' Tools/ci-test-groups.txt | paste -sd, -)
$RUN "$T" ${ONLY:+--only "$ONLY"} > $B/t-test.log 2>&1; rc=$?
R=$(grep '^Ergebnis: ' $B/t-test.log | tail -1)
[ -z "$R" ] && { echo "TESTS ABGEBROCHEN (rc $rc):"; tail -15 $B/t-test.log; exit 1; }
if [ $rc -ne 0 ]; then echo "TESTS ROT – $R"; sed -n '/^========== FEHLER/,/^Ergebnis/p' $B/t-test.log | head -60; exit 1; fi

# Snapshots: nur Namen der geänderten Bilder melden (zum Ansehen)
S=$B/snapshots; mkdir -p $S; old=$(cd $S && cksum *.png 2>/dev/null)
$RUN "$T" --snapshot $S > $B/t-snap.log 2>&1 || { echo "SNAPSHOTS ROT:"; tail -10 $B/t-snap.log; exit 1; }
chg=$(diff <(echo "$old") <(cd $S && cksum *.png) | grep '^>' | awk '{print $3}' | paste -sd' ' -)

echo "GRÜN – $R${chg:+ | Snapshots geändert: $chg}"
[ $FULL = 1 ] && printf '%s\n%s\n' "$key" "$R" > $B/t-green
exit 0
