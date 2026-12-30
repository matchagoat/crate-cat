#!/usr/bin/env bash
# Speichert deinen persönlichen Discogs-Token für Crate Cat – verdeckt eingeben, landet nur auf diesem Mac:
#   ~/Library/Application Support/Crate Cat/discogs-token  (nur für dich lesbar)
# Token holen: discogs.com → Einstellungen → Developers → „Generate new token“.
set -euo pipefail

DIR="$HOME/Library/Application Support/Crate Cat"
FILE="$DIR/discogs-token"
mkdir -p "$DIR"

printf "Discogs-Token einfügen (wird nicht angezeigt), dann Enter: "
read -rs TOKEN
echo
TOKEN="$(printf "%s" "$TOKEN" | tr -d '[:space:]')"
if [ ${#TOKEN} -lt 20 ]; then
    echo "✘ Das sieht nicht nach einem Token aus (zu kurz) – nichts gespeichert."
    exit 1
fi

umask 077
printf "%s" "$TOKEN" > "$FILE"
chmod 600 "$FILE"

# Kurz prüfen, ob Discogs den Token annimmt (ohne ihn anzuzeigen)
CODE=$(curl -s -o /dev/null -w "%{http_code}" -A "CrateCat/0.2 +https://github.com/matchagoat/crate-cat" \
       -H "Authorization: Discogs token=$TOKEN" "https://api.discogs.com/oauth/identity")
if [ "$CODE" = "200" ]; then
    echo "✔ Token gespeichert und von Discogs angenommen."
else
    echo "⚠ Token gespeichert, aber Discogs antwortet mit $CODE – bitte Token prüfen und das Skript nochmal starten."
    exit 1
fi
