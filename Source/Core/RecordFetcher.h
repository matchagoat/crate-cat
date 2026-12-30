#pragma once

#include <JuceHeader.h>
#include "Discogs.h"
#include "RecordInfo.h"
#include "HttpCanceller.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <set>
#include <string>

// Platte holen: Discogs sucht (Digger), yt-dlp lädt den Ton von YouTube in den Cache, dazu kommt die
// Platten-Info mit Pixel-Cover als record.json, dann wird die Datei geladen. Läuft in einem eigenen Thread; Abbruch jederzeit (auch mitten im Download – yt-dlp wird beendet).
// Netz und yt-dlp sind austauschbar (Hooks), damit alles offline testbar ist.
namespace dig::fetch
{
    // ---- reine Hilfen (getestet) -------------------------------------------------------------------
    // Erstes ausführbares Programm name in dirs (DAWs geben Homebrew nicht im Suchpfad mit)
    juce::File findTool (const juce::String& name, const juce::StringArray& dirs);
    juce::StringArray defaultToolDirs();   // /opt/homebrew/bin, /usr/local/bin, ~/.local/bin

    // Länge, die yt-dlp akzeptiert (Discogs kennt sie nicht immer; ganze Live-Platten > 20 min lädt Crate Cat nicht)
    constexpr double kMinSeconds = 60.0, kMaxSeconds = 900.0;
    // JUCE liest M4A (AAC) nur auf dem Mac (CoreAudio). Unter Windows (und Linux) wandelt yt-dlp den Ton
    // deshalb mit ffmpeg in FLAC um (liest JUCE überall). Auf dem Mac bleibt es beim M4A ohne Umwandeln.
   #if JUCE_MAC
    constexpr bool kConvertDownloads = false;
   #else
    constexpr bool kConvertDownloads = true;
   #endif
    // Befehlszeile für yt-dlp: bestes Audio (M4A bevorzugt), Fortschritt als „DIGPROG 42.0%“, am Ende der Dateipfad.
    // outBase = Pfad ohne Endung. convertToFlac + ffmpeg vorhanden: nach dem Laden in 16-Bit-FLAC umwandeln
    // (-x --audio-format flac). Ohne convertToFlac ist ffmpeg optional (repariert nur den Container).
    juce::StringArray ytDlpCommand (const juce::File& ytDlp, const juce::String& url, const juce::File& outBase,
                                    const juce::File& ffmpeg, bool convertToFlac);
    // Fehlt ein Werkzeug, das der Download braucht? Fehlertext (zeigt auf die Einrichtung) oder leer = alles da.
    juce::String missingToolError (const juce::File& ytDlp, const juce::File& ffmpeg, bool convertToFlac);
    // Fortschritt 0 … 1 aus einer Ausgabezeile, −1 = keine Fortschrittszeile
    double parseProgress (const juce::String& line);
    // Ausgabe von yt-dlp zeilenweise: sammelt Rohbytes und dekodiert erst ganze Zeilen als UTF-8 (ein Mehrbyte-Zeichen
    // wie „–“ kann über die Grenze zweier gelesener Stücke gehen). finish() liefert den Rest ohne Zeilenende.
    class LineSplitter
    {
    public:
        void feed (const char* data, int numBytes, const std::function<void (const juce::String&)>& onLine);
        void finish (const std::function<void (const juce::String&)>& onLine);
    private:
        std::string pending;
    };
    // Fertige Datei nach erfolgreichem yt-dlp: der gedruckte Pfad, wenn er absolut ist und existiert (Unix „/…“ wie
    // Windows „C:\…“); sonst die Audio-Datei im frisch angelegten Platten-Ordner dir (z. B. wenn die Ausgabe in einer
    // anderen Codepage kam). Leer = nichts gefunden.
    juce::File pickDownloadedFile (const juce::String& printedPath, const juce::File& dir);
    // Verständlicher Fehler aus der yt-dlp-Ausgabe; skippable = dieses Video geht nicht, ein anderes vielleicht schon
    juce::String explainYtDlpError (const juce::String& output, bool& skippable);

    // Cache-Ordner der Platte: <cache>/<YouTube-ID>/Artist – Titel.m4a (Name = Anzeige im Display)
    juce::String recordFileStem (const dig::discogs::Release& release);
    // Hält den Cache unter maxBytes: löscht die ältesten Platten-Ordner, nie keep
    int trimCache (const juce::File& cacheDir, int64_t maxBytes, const juce::File& keep);
    // V4: YouTube-ID aus der Ordner-Struktur <…>/Records/<ID>/<Datei> (nur Form; ob es Crate Cats Cache ist: redigVideoId)
    juce::String videoIdOfRecordFile (const juce::File& file);
    // ID nur, wenn die Datei in Crate Cats eigenem Cache lag (<cache>/<ID>/) oder im Crate-Cat-Cache eines anderen
    // Rechners (…/Crate Cat/Records/<ID>/, Windows …/Crate Cat/Cache/Records/<ID>/). Eigene Ordner wie ~/Music/Records/X/ nie.
    juce::String redigVideoId (const juce::File& file);
    juce::String redigVideoId (const juce::File& file, const juce::File& cacheDir);   // Cache-Ordner einmal holen
    // Ziel für RE-DIG immer im eigenen Cache: <cache>/<ID>/<bereinigter Name>; leer = kein RE-DIG
    juce::File redigTarget (const juce::File& missingFile);
    // V4/RD1: gleiche Platte = gleiche ID (a aus dem Projekt, auch von einem anderen Rechner; b im eigenen Cache)
    bool isSameCachedRecord (const juce::File& a, const juce::File& b);
    bool isSameCachedRecord (const juce::File& a, const juce::File& b, const juce::File& cacheDir);
    // dasselbe auf Pfad-Text (/ und \\, Mac- und Windows-Pfade auf jedem System, ohne juce::File)
    juce::String redigVideoIdOfPath (const juce::String& path, const juce::File& cacheDir);
    bool isSameCachedRecordPath (const juce::String& a, const juce::String& b, const juce::File& cacheDir);

    // ---- Holen im Hintergrund ----------------------------------------------------------------------
    struct Status
    {
        enum class State { idle, searching, downloading, done, error, cancelled };
        State state = State::idle;
        double progress = 0.0;         // Download 0 … 1
        juce::String step;             // „Discogs sucht“, „YouTube lädt“ …
        juce::String message;          // Fehlertext
        dig::discogs::Release release; // gefundene Platte (ab downloading)
        juce::File file;               // fertige Datei (bei done)
        int generation = 0;            // zählt jeden Start
        bool fromCache = false;
        bool redownload = false;       // V4: Auftrag holt ein bekanntes Video neu (RE-DIG), kein Graben
        bool isBusy() const noexcept { return state == State::searching || state == State::downloading; }
    };

    struct HttpResult { int status = 0; juce::String body; };

    // Discogs-Abfrage mit Token im Header (nie in der Adresse); RecordFetcher::testHttp ersetzt sie in Tests.
    // canceller (optional): bricht die Abfrage ab (dann Status 0).
    HttpResult discogsGet (const juce::String& path, const juce::String& token, HttpCanceller* canceller = nullptr);
    // Token aus ~/Library/Application Support/Crate Cat/discogs-token (oder RecordFetcher::tokenFile); leer = keiner
    juce::String loadDiscogsToken();

    class RecordFetcher final : private juce::Thread
    {
    public:
        // onReady: Datei ist da (läuft im Hol-Thread) – der Besitzer lädt sie
        using ReadyCallback = std::function<void (const juce::File&, const dig::discogs::Release&)>;
        explicit RecordFetcher (ReadyCallback onReady);
        ~RecordFetcher() override;

        // Kann der Besitzer die geholte Datei öffnen? (z. B. M4A unter Windows nicht.) Nein = dieses Video
        // gilt als nicht verfügbar, das nächste wird probiert. Leer = alles annehmen. Nur vor dem ersten start setzen.
        using FileCheck = std::function<bool (const juce::File&)>;
        void setFileCheck (FileCheck check) { fileCheck = std::move (check); }

        // Bricht ein laufendes Holen ab und beginnt neu. Kehrt sofort zurück: wartet nie auf eine laufende
        // HTTP-Abfrage; der Hol-Thread nimmt danach den neuesten Auftrag. Status zeigt sofort die neue Generation.
        void start (const dig::discogs::Filter& filter);
        // V4 (RE-DIG): genau dieses Video neu laden, in den Ordner von target (gleicher Dateiname ohne Endung), ohne
        // Discogs. Wie start(): bricht Laufendes ab, kehrt sofort zurück; Ergebnis im Status (redownload = true).
        void startRedownload (const juce::String& videoId, const juce::File& target);
        void cancel();
        Status getStatus() const;
        bool waitUntilIdle (int timeoutMs) const;          // für Tests: kein Auftrag offen, Hol-Thread schläft

        // Austauschbar für Tests (vor start setzen). Leer = echtes Discogs / echtes yt-dlp.
        // download: lädt url nach outBase.<endung>, meldet Fortschritt, gibt Datei zurück (leer + error bei Fehler)
        using Http = std::function<HttpResult (const juce::String& path)>;
        using Download = std::function<juce::File (const juce::String& url, const juce::File& outBase,
                                                   const std::function<void (double)>& progress,
                                                   const std::function<bool()>& shouldStop, juce::String& error,
                                                   bool& skippable)>;
        // Alle Test-Hooks: atomare Zeiger (Hol-/Zähl-Threads lesen sie ohne Sperre, TSan); die Funktion muss leben und
        // der Zeiger gesetzt bleiben, bis kein Fetcher/Zähler mehr läuft (Tests: testing::ScopedHook / setHook + clearHook).
        template <typename Fn> using TestHook = std::atomic<const Fn*>;
        static inline TestHook<Http> testHttp { nullptr };
        // Nur Tests: wird bei einem Abbruch (HttpCanceller) einer laufenden testHttp-Abfrage gerufen
        static inline TestHook<std::function<void()>> testHttpAbort { nullptr };
        static inline TestHook<Download> testDownload { nullptr };
        // Cover-Bild laden; ungültiges Bild = kein Cover (kein Fehler)
        using ImageLoader = std::function<juce::Image (const juce::String& url)>;
        static inline TestHook<ImageLoader> testImage { nullptr };
        static inline juce::File cacheDirectory;   // leer = ~/Library/Caches/Crate Cat/Records
        static inline juce::File tokenFile;        // leer = ~/Library/Application Support/Crate Cat/discogs-token
        static inline int64_t cacheMaxBytes = (int64_t) 1024 * 1024 * 1024;
        static inline int minRequestGapMs = 1100;  // Discogs: 60 Abfragen/Minute
        static inline int retryPauseMs = 1500;     // Pause vor Wiederholung nach 5xx / 429 / keine Verbindung
        // Nur Tests: läuft im Hol-Thread, nachdem er „nichts Neues“ festgestellt hat und bevor er schläft.
        // Atomarer Zeiger (der Hol-Thread liest ihn ohne Sperre); die Funktion muss leben, bis der Fetcher weg ist.
        static inline TestHook<std::function<void()>> testBeforeIdleWait { nullptr };
        static juce::File getCacheDirectory();

        std::set<int64_t> getSeen() const;         // schon gehörte Platten (diese Sitzung)

    private:
        void run() override;
        void startJob (const dig::discogs::Filter& filter, const juce::String& videoId, const juce::File& target);
        void fetchOnce (const dig::discogs::Filter& filter);   // ein Auftrag (Generation runningGeneration)
        void redownloadOnce (const juce::String& videoId, const juce::File& target);   // V4
        void cancelUpTo (int generation);                      // alle Läufe bis einschließlich generation abbrechen
        bool stopRequested() const;                            // Hol-Thread: Lauf überholt / abgebrochen / Ende
        void setStatus (const std::function<void (Status&)>& change);
        HttpResult httpGet (const juce::String& path, const juce::String& token);
        // record.json neben die Datei: Info vom Release + Pixel-Cover (Cover nur laden, wenn noch keins da ist)
        void writeInfoFor (const juce::File& file, const dig::discogs::Release& release);
        juce::Image loadCoverImage (const juce::String& url);
        juce::File downloadWithYtDlp (const juce::String& url, const juce::File& outBase,
                                      const std::function<void (double)>& progress, juce::String& error, bool& skippable);

        ReadyCallback onReady;
        FileCheck fileCheck;
        mutable std::mutex lock;
        Status status;
        dig::discogs::Filter pendingFilter;
        juce::String pendingVideoId;                    // unter lock: nicht leer = RE-DIG-Auftrag (V4)
        juce::File pendingTarget;
        bool threadLaunched = false;                    // unter lock: Hol-Thread gestartet (läuft bis zum Destruktor)
        bool workerBusy = false;                        // unter lock: Hol-Thread arbeitet an einem Auftrag
        std::atomic<int> runningGeneration { 0 };       // Auftrag, an dem der Hol-Thread arbeitet
        std::atomic<int> cancelledGeneration { 0 };     // alle Läufe bis hierhin sollen aufhören
        std::set<int64_t> seen;
        double lastRequestMs = 0.0;
        std::mutex processLock;
        juce::ChildProcess* runningProcess = nullptr;   // unter processLock (für Abbruch)
        HttpCanceller httpCanceller;                    // nur beim Beenden: laufende HTTP-Abfrage abbrechen (F5)
    };
}
