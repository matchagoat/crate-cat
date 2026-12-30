#!/usr/bin/env bash
# DigTests unter einem Sanitizer laufen lassen (Linux-CI).
#   Tools/ci-sanitizer-run.sh <DigTests> "<Gruppe1,Gruppe2,…>"
# Rot bei jedem Sanitizer-Bericht, bei Absturz/Abbruch und bei fehlgeschlagenen Prüfungen. Zeit-Grenzen der Tests
# skaliert DIG_TEST_TIMEOUT_SCALE (Tests/TestHelpers.h: scaledTimeoutMs) – unter ASan/TSan z. B. 5.
set -uo pipefail
exe="$1"; groups="$2"
log="$(mktemp)"
trap 'rm -f "$log"' EXIT
echo "Testgruppen: $groups (DIG_TEST_TIMEOUT_SCALE=${DIG_TEST_TIMEOUT_SCALE:-1})"
xvfb-run -a "$exe" --only "$groups" 2>&1 | tee "$log"
rc=${PIPESTATUS[0]}

if grep -qE 'ERROR: (Address|Leak)Sanitizer|WARNING: ThreadSanitizer|ThreadSanitizer: reported|runtime error:' "$log"; then
    echo "::error::Sanitizer-Bericht gefunden (siehe Log oben)"
    exit 1
fi
if [ "$rc" -ne 0 ]; then
    if grep -q '^Ergebnis: ' "$log"; then
        echo "::error::$(grep '^Ergebnis: ' "$log" | tail -1)"
        grep -E '^!!! Test' "$log" | sed 's/^/::error::/'
    else
        echo "::error::DigTests ist abgebrochen (Exit-Code $rc), ohne Ergebnis"
    fi
    exit "$rc"
fi
echo "Keine Sanitizer-Berichte, alle Prüfungen bestanden."
