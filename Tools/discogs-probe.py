#!/usr/bin/env python3
"""Probe 6.1: Wie gut taugt Discogs + YouTube als Plattenquelle für Crate Cat?

Misst: Trefferzahlen mit Filtern, Jahresbereiche, wie tief man blättern kann, wie viele Releases YouTube-Videos haben,
wie lange yt-dlp für den Ton einer Platte braucht. Nur Standardbibliothek. Token aus
~/Library/Application Support/Crate Cat/discogs-token (siehe discogs-token.sh). Aufruf: ./Tools/discogs-probe.py [ausgabe-ordner]
"""
import json, os, random, subprocess, sys, time, urllib.error, urllib.parse, urllib.request

TOKEN = open(os.path.expanduser("~/Library/Application Support/Crate Cat/discogs-token")).read().strip()
UA = "CrateCat/0.2 +https://github.com/matchagoat/crate-cat"
OUT = sys.argv[1] if len(sys.argv) > 1 else "/tmp/dig-probe"
YTDLP = next((p for p in ("/opt/homebrew/bin/yt-dlp", "/usr/local/bin/yt-dlp") if os.path.exists(p)), "yt-dlp")
os.makedirs(OUT, exist_ok=True)
last_call = [0.0]


def api(path, **params):
    """GET auf die Discogs-API, höchstens 1 Abfrage pro 1,1 s (Limit 60/min)."""
    wait = 1.1 - (time.time() - last_call[0])
    if wait > 0:
        time.sleep(wait)
    url = "https://api.discogs.com" + path + ("?" + urllib.parse.urlencode(params) if params else "")
    req = urllib.request.Request(url, headers={"User-Agent": UA, "Authorization": "Discogs token=" + TOKEN})
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            body = json.load(r)
            status = r.status
    except urllib.error.HTTPError as e:
        body, status = {"error": e.read().decode(errors="replace")[:200]}, e.code
    last_call[0] = time.time()
    return status, body, time.time() - t0


def search(**f):
    return api("/database/search", type="release", per_page=1, **f)


print("== 1. Trefferzahlen (type=release)")
filters = [
    {},
    {"format": "Vinyl"},
    {"format": "Vinyl", "genre": "Funk / Soul"},
    {"format": "Vinyl", "country": "Brazil", "year": "1975"},
    {"format": "Vinyl", "year": "1970-1979"},
    {"format": "Vinyl", "style": "Jazz-Funk", "year": "1970-1979"},
    {"format": "Vinyl", "country": "Japan", "style": "City Pop"},
    {"format": "Vinyl", "country": "Nigeria", "genre": "Funk / Soul"},
]
for f in filters:
    st, b, dt = search(**f)
    items = b.get("pagination", {}).get("items") if st == 200 else None
    print(f"  {json.dumps(f, ensure_ascii=False):70s} HTTP {st}  Treffer {items}  ({dt:.2f} s)")

print("== 2. Wie tief kann man blättern? (format=Vinyl, per_page=1)")
for page in (100, 1000, 5000, 10000, 10001, 50000):
    st, b, dt = api("/database/search", type="release", format="Vinyl", per_page=1, page=page)
    got = len(b.get("results", [])) if st == 200 else 0
    print(f"  Seite {page:6d}: HTTP {st}, Ergebnisse {got}  {b.get('error', '')[:90] if st != 200 else ''}")

print("== 3. Zufällige Releases: Videos, Beliebtheit (format=Vinyl, Funk / Soul, 1965–1985)")
st, b, _ = search(format="Vinyl", genre="Funk / Soul", year="1965-1985")
total = b.get("pagination", {}).get("items", 0)
reachable = min(total, 10000)
print(f"  Treffer {total}, erreichbar {reachable}")
random.seed(7)
stats = {"releases": 0, "mit_video": 0, "videos": 0}
videos = []
for _ in range(15):
    page = random.randint(1, max(1, reachable))
    st, b, _ = search(format="Vinyl", genre="Funk / Soul", year="1965-1985", page=page)
    if st != 200 or not b.get("results"):
        print(f"  Seite {page}: HTTP {st}")
        continue
    hit = b["results"][0]
    st, rel, dt = api(f"/releases/{hit['id']}")
    if st != 200:
        print(f"  Release {hit['id']}: HTTP {st}")
        continue
    vids = [v for v in rel.get("videos", []) if "youtube" in v.get("uri", "")]
    stats["releases"] += 1
    stats["mit_video"] += 1 if vids else 0
    stats["videos"] += len(vids)
    comm = hit.get("community", {})
    print(f"  {hit.get('title', '')[:48]:48s} {hit.get('year', '?'):>4} {hit.get('country', '?')[:10]:10s} "
          f"have {comm.get('have', '?'):>5} want {comm.get('want', '?'):>5}  Videos {len(vids)}  ({dt:.2f} s)")
    if vids:
        videos.append((hit.get("title", ""), vids[0]))
print(f"  → {stats['mit_video']} von {stats['releases']} Releases haben YouTube-Videos ({stats['videos']} insgesamt)")

print("== 4. yt-dlp: Ton als M4A holen (3 Platten)")
for title, v in videos[:3]:
    t0 = time.time()
    r = subprocess.run([YTDLP, "-f", "bestaudio[ext=m4a]/bestaudio", "--no-playlist", "--no-progress", "-q",
                        "-o", os.path.join(OUT, "%(id)s.%(ext)s"), "--print", "after_move:filepath", v["uri"]],
                       capture_output=True, text=True, timeout=180)
    dt = time.time() - t0
    path = r.stdout.strip().splitlines()[-1] if r.stdout.strip() else ""
    size = os.path.getsize(path) / 1e6 if path and os.path.exists(path) else 0
    print(f"  {title[:40]:40s} {v.get('duration', '?')} s Video → {dt:5.1f} s, {size:4.1f} MB, "
          f"{os.path.splitext(path)[1] or '–'}  {'OK' if r.returncode == 0 else 'FEHLER: ' + r.stderr.strip()[:120]}")
