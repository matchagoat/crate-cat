#include "RecordFetcher.h"
#include "Paths.h"
#include "Installer.h"
#include "Setup.h"

#include <algorithm>
#include <cmath>

namespace dig::fetch
{
namespace dc = dig::discogs;

namespace
{
    // .flac: umgewandelte Downloads (Windows)
    const char* const kAudioExtensions[] = { ".m4a", ".webm", ".opus", ".mp3", ".ogg", ".wav", ".flac" };

    bool isAudioFile (const juce::File& f)
    {
        for (auto* ext : kAudioExtensions)
            if (f.hasFileExtension (ext))
                return true;
        return false;
    }

    bool hasAudioExtension (const juce::String& path)
    {
        for (auto* ext : kAudioExtensions)
            if (path.endsWithIgnoreCase (ext))
                return true;
        return false;
    }

    // Fertige Datei im Platten-Ordner (kein .part). Mehr als eine Audio-Datei = unfertig (abgebrochene
    // Umwandlung lässt .m4a + halbe .flac zurück) → leer, der Ordner wird neu geladen.
    juce::File finishedFileIn (const juce::File& dir)
    {
        juce::File found;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false))
            if (isAudioFile (f))
            {
                if (found != juce::File())
                    return {};
                found = f;
            }
        return found.getSize() > 0 ? found : juce::File();
    }

    int64_t folderBytes (const juce::File& dir)
    {
        int64_t total = 0;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, true))
            total += f.getSize();
        return total;
    }
}

juce::StringArray defaultToolDirs()
{
    // Crate Cats eigener Ordner zuerst (dort installiert die Einrichtung yt-dlp)
   #if JUCE_WINDOWS
    return { dig::install::toolsDirectory().getFullPathName(), dig::install::sharedToolsDirectory().getFullPathName() };
   #else
    return { dig::install::toolsDirectory().getFullPathName(), dig::install::sharedToolsDirectory().getFullPathName(),
             "/opt/homebrew/bin", "/usr/local/bin",
             juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".local/bin").getFullPathName() };
   #endif
}

juce::File findTool (const juce::String& name, const juce::StringArray& dirs)
{
    for (const auto& d : dirs)
    {
        const auto f = juce::File (d).getChildFile (dig::paths::executable (name));
        if (f.existsAsFile() && f.hasReadAccess())
            return f;
    }
    return {};
}

juce::StringArray ytDlpCommand (const juce::File& ytDlp, const juce::String& url, const juce::File& outBase,
                                const juce::File& ffmpeg, bool convertToFlac)
{
    // /usr/bin/env: Python soll ungepuffert schreiben, sonst kommt der Fortschritt erst am Ende an
    juce::StringArray cmd { "/usr/bin/env", "PYTHONUNBUFFERED=1", ytDlp.getFullPathName(),
                            "-f", "bestaudio[ext=m4a]/bestaudio",
                            "--match-filter", "duration >= " + juce::String ((int) kMinSeconds) + " & duration <= "
                                                  + juce::String ((int) kMaxSeconds),
                            "--no-playlist", "--no-colors", "--newline", "--progress",
                            // Ausgabe immer UTF-8 (Windows schreibt in eine Pipe sonst in der System-Codepage, z. B. cp1252)
                            "--encoding", "utf-8",
                            // ohne JS-Löser: in der DAW fehlt deno ohnehin im Suchpfad, und er scheitert gerade
                            // an YouTube – so ist es überall gleich und 1,7 s schneller
                            "--no-js-runtimes",
                            "--progress-template", "download:DIGPROG %(progress._percent_str)s",
                            "--print", "after_move:filepath",
                            "--max-filesize", "80M",
                            "--socket-timeout", "20",
                            "-o", outBase.getFullPathName() + ".%(ext)s" };
    if (ffmpeg.existsAsFile())
    {
        cmd.addArray (juce::StringArray { "--ffmpeg-location", ffmpeg.getFullPathName() });
        // in FLAC umwandeln (JUCE liest es überall). 16 Bit statt ffmpegs Standard 24 Bit: halb so groß im
        // Cache, für einen verlustbehaftet geladenen Ton reicht es. ffprobe braucht yt-dlp dafür nicht (nimmt „ffmpeg -i“).
        // --print after_move:filepath meldet danach die .flac, das Original löscht yt-dlp selbst.
        if (convertToFlac)
            cmd.addArray (juce::StringArray { "-x", "--audio-format", "flac",
                                              "--postprocessor-args", "ExtractAudio:-sample_fmt s16" });
    }
    cmd.add ("--");
    cmd.add (url);
   #if JUCE_WINDOWS
    cmd.removeRange (0, 2);   // kein /usr/bin/env: yt-dlp.exe direkt starten
   #endif
    return cmd;
}

juce::String missingToolError (const juce::File& ytDlp, const juce::File& ffmpeg, bool convertToFlac)
{
    if (! ytDlp.existsAsFile())
        return juce::String::fromUTF8 ("yt-dlp is missing – gear ▸ Setup");
    // Ohne ffmpeg käme hier eine Datei an, die Crate Cat nicht öffnen kann – gar nicht erst laden
    if (convertToFlac && ! ffmpeg.existsAsFile())
        return juce::String::fromUTF8 ("ffmpeg is missing – it converts the audio for Crate Cat – gear ▸ Setup");
    return {};
}

double parseProgress (const juce::String& line)
{
    const auto t = line.trim();
    juce::String number;
    if (t.startsWith ("DIGPROG"))
        number = t.fromFirstOccurrenceOf ("DIGPROG", false, false).trim();
    else if (t.startsWith ("[download]") && t.containsChar ('%'))
        number = t.fromFirstOccurrenceOf ("[download]", false, false).trim();
    else
        return -1.0;
    number = number.upToFirstOccurrenceOf ("%", false, false).trim();
    if (number.isEmpty() || ! number.containsOnly ("0123456789."))
        return -1.0;
    return juce::jlimit (0.0, 1.0, number.getDoubleValue() / 100.0);
}

void LineSplitter::feed (const char* data, int numBytes, const std::function<void (const juce::String&)>& onLine)
{
    if (data == nullptr || numBytes <= 0)
        return;
    pending.append (data, (size_t) numBytes);
    size_t start = 0;
    for (auto nl = pending.find ('\n'); nl != std::string::npos; nl = pending.find ('\n', start))
    {
        onLine (juce::String::fromUTF8 (pending.data() + start, (int) (nl - start)).trimEnd());
        start = nl + 1;
    }
    pending.erase (0, start);
}

void LineSplitter::finish (const std::function<void (const juce::String&)>& onLine)
{
    if (! pending.empty())
        onLine (juce::String::fromUTF8 (pending.data(), (int) pending.size()).trimEnd());
    pending.clear();
}

juce::File pickDownloadedFile (const juce::String& printedPath, const juce::File& dir)
{
    const auto path = printedPath.trim();
    if (hasAudioExtension (path) && juce::File::isAbsolutePath (path))
        if (const juce::File f (path); f.existsAsFile())
            return f;
    return dir != juce::File() ? finishedFileIn (dir) : juce::File();
}

juce::String explainYtDlpError (const juce::String& output, bool& skippable)
{
    const auto has = [&output] (const char* s) { return output.containsIgnoreCase (s); };
    skippable = true;
    if (has ("not a bot") || has ("confirm you're not") || has ("confirm you\xe2\x80\x99re not"))
    {
        skippable = false;
        return juce::String::fromUTF8 ("YouTube wants a sign-in (bot protection) – try again later");
    }
    if (has ("does not pass filter"))
        return juce::String::fromUTF8 ("Track too long or too short");
    if (has ("unavailable") || has ("private video") || has ("been removed") || has ("terminated")
        || has ("in your country") || has ("confirm your age") || has ("members-only") || has ("members only")
        || has ("requested format is not available") || has ("max-filesize") || has ("larger than max-filesize"))
        return juce::String::fromUTF8 ("Video not available");
    if (has ("HTTP Error 403") || has ("Signature") || has ("nsig"))
        return juce::String::fromUTF8 ("YouTube blocks the download – update yt-dlp (Terminal: brew upgrade yt-dlp)");
    if (has ("timed out") || has ("Name or service not known") || has ("nodename nor servname") || has ("Network is unreachable")
        || has ("Connection refused") || has ("Unable to download webpage"))
    {
        skippable = false;
        return juce::String::fromUTF8 ("No connection to YouTube – check your internet");
    }
    // Letzte ERROR-Zeile zeigen
    juce::StringArray lines;
    lines.addLines (output);
    for (int i = lines.size(); --i >= 0;)
        if (lines[i].startsWith ("ERROR:"))
            return "yt-dlp: " + lines[i].fromFirstOccurrenceOf ("ERROR:", false, false).trim().substring (0, 110);
    return juce::String::fromUTF8 ("yt-dlp finished without a result");
}

juce::String recordFileStem (const dc::Release& r)
{
    juce::String name = juce::String::fromUTF8 (r.artist.c_str()).trim();
    const auto title = juce::String::fromUTF8 (r.title.c_str()).trim();
    if (name.isNotEmpty() && title.isNotEmpty())
        name << juce::String::fromUTF8 (" – ") << title;
    else
        name << title;
    name = juce::File::createLegalFileName (name.replaceCharacters ("/:\\", "--- ")).trim();
    while (name.startsWithChar ('.'))
        name = name.substring (1);
    if (name.length() > 100)
        name = name.substring (0, 100).trimEnd();
    return name.isNotEmpty() ? name : "Record " + juce::String (r.id);
}

int trimCache (const juce::File& cacheDir, int64_t maxBytes, const juce::File& keep)
{
    struct Entry { juce::File dir; int64_t bytes; juce::Time used; };
    std::vector<Entry> entries;
    int64_t total = 0;
    for (const auto& d : cacheDir.findChildFiles (juce::File::findDirectories, false))
    {
        const auto bytes = folderBytes (d);
        total += bytes;
        entries.push_back ({ d, bytes, d.getLastModificationTime() });
    }
    std::sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b) { return a.used < b.used; });
    int deleted = 0;
    for (const auto& e : entries)
    {
        if (total <= maxBytes)
            break;
        if (keep == e.dir || keep.isAChildOf (e.dir))
            continue;
        if (e.dir.deleteRecursively())
        {
            total -= e.bytes;
            ++deleted;
        }
    }
    return deleted;
}

//==============================================================================
juce::String videoIdOfRecordFile (const juce::File& file)
{
    // Ordner wie beim Holen: dc::youtubeId (nur Buchstaben, Ziffern, _ und -; mindestens 6 Zeichen)
    const auto dir = file.getParentDirectory();
    const auto id = dir.getFileName();
    if (! dir.getParentDirectory().getFileName().equalsIgnoreCase ("Records") || id.length() < 6 || id.length() > 32
        || ! id.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"))
        return {};
    return id;
}

juce::String redigVideoId (const juce::File& file)
{
    return redigVideoId (file, RecordFetcher::getCacheDirectory());
}

juce::String redigVideoId (const juce::File& file, const juce::File& cacheDir)
{
    return redigVideoIdOfPath (file.getFullPathName(), cacheDir);
}

namespace
{
    juce::String slashed (const juce::String& path) { return path.replaceCharacter ('\\', '/'); }

    bool samePathText (const juce::String& a, const juce::String& b)
    {
       #if JUCE_WINDOWS || JUCE_MAC
        return slashed (a).trimCharactersAtEnd ("/").equalsIgnoreCase (slashed (b).trimCharactersAtEnd ("/"));
       #else
        return slashed (a).trimCharactersAtEnd ("/") == slashed (b).trimCharactersAtEnd ("/");
       #endif
    }

    // <…>/Records/<ID>/<Datei>: ID (leer = keine Cache-Form); records = Pfadtext bis einschließlich „Records“
    juce::String idOfPathText (const juce::String& path, juce::String& records, juce::StringArray& parts)
    {
        parts.addTokens (slashed (path), "/", "");
        if (parts.size() < 3)
            return {};
        const auto& id = parts[parts.size() - 2];
        if (! parts[parts.size() - 3].equalsIgnoreCase ("Records") || parts[parts.size() - 1].isEmpty()
            || id.length() < 6 || id.length() > 32
            || ! id.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"))
            return {};
        records = parts.joinIntoString ("/", 0, parts.size() - 2);
        return id;
    }
}

juce::String redigVideoIdOfPath (const juce::String& path, const juce::File& cacheDir)
{
    // nur Crate Cats eigener Cache (<cache>/<ID>/<Datei>) – oder derselbe Cache auf einem anderen Rechner
    // (…/Crate Cat/Records/<ID>/ bzw. Windows …\Crate Cat\Cache\Records\<ID>\). Ein beliebiger Ordner „Records“ zählt nie.
    // nur Text zerlegen (/ und \) – kein juce::File aus einem Pfad eines anderen Betriebssystems.
    juce::String records;
    juce::StringArray parts;
    const auto id = idOfPathText (path, records, parts);
    if (id.isEmpty())
        return {};
    if (samePathText (records, cacheDir.getFullPathName()))
        return id;
    const int n = parts.size();
    if (n >= 4 && parts[n - 4] == "Crate Cat")
        return id;
    if (n >= 5 && parts[n - 4] == "Cache" && parts[n - 5] == "Crate Cat")
        return id;
    return {};
}

bool isSameCachedRecordPath (const juce::String& a, const juce::String& b, const juce::File& cacheDir)
{
    const auto id = redigVideoIdOfPath (a, cacheDir);
    if (id.isEmpty())
        return false;
    juce::String records;
    juce::StringArray parts;
    return idOfPathText (b, records, parts) == id && samePathText (records, cacheDir.getFullPathName());
}

juce::File redigTarget (const juce::File& missingFile)
{
    const auto id = redigVideoId (missingFile);
    if (id.isEmpty())
        return {};
    // Ziel immer selbst bauen: eigener Cache, aus dem Projekt nur die ID und ein bereinigter Name (kein %, keine Wildcards)
    auto stem = juce::File::createLegalFileName (missingFile.getFileNameWithoutExtension()
                                                     .removeCharacters ("%*?[]{}/\\:").trim());
    while (stem.startsWithChar ('.'))
        stem = stem.substring (1);
    if (stem.length() > 100)
        stem = stem.substring (0, 100).trimEnd();
    if (stem.isEmpty())
        stem = "Record";
    const auto ext = missingFile.getFileExtension();
    const bool plainExt = ext.length() <= 6 && ext.substring (1).containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
    return RecordFetcher::getCacheDirectory().getChildFile (id).getChildFile (stem + (plainExt ? ext : juce::String (".m4a")));
}

bool isSameCachedRecord (const juce::File& a, const juce::File& b)
{
    return isSameCachedRecord (a, b, RecordFetcher::getCacheDirectory());
}

bool isSameCachedRecord (const juce::File& a, const juce::File& b, const juce::File& cacheDir)
{
    // gleiche ID – a darf aus dem Projekt (auch von einem anderen Rechner) stammen, b liegt im eigenen Cache
    return isSameCachedRecordPath (a.getFullPathName(), b.getFullPathName(), cacheDir);
}

juce::File RecordFetcher::getCacheDirectory()
{
    if (cacheDirectory != juce::File())
        return cacheDirectory;
    return dig::paths::caches().getChildFile ("Records");
}

RecordFetcher::RecordFetcher (ReadyCallback callback)
    : juce::Thread ("Crate Cat record fetcher"), onReady (std::move (callback))
{
}

RecordFetcher::~RecordFetcher()
{
    // nicht bis zu 20 s auf eine hängende HTTP-Abfrage warten, sondern sie abbrechen (yt-dlp beendet
    // cancel()). Dann warten, bis der Hol-Thread wirklich fertig ist – nie killThread: er benutzt Member.
    signalThreadShouldExit();
    cancel();
    httpCanceller.cancel();
    stopThread();
}

void RecordFetcher::setStatus (const std::function<void (Status&)>& change)
{
    std::lock_guard<std::mutex> g (lock);
    if (status.generation == runningGeneration.load())   // ein überholter Lauf schreibt nie in den Status eines neuen
        change (status);
}

bool RecordFetcher::stopRequested() const
{
    return threadShouldExit() || cancelledGeneration.load() >= runningGeneration.load();
}

Status RecordFetcher::getStatus() const
{
    std::lock_guard<std::mutex> g (lock);
    return status;
}

std::set<int64_t> RecordFetcher::getSeen() const
{
    std::lock_guard<std::mutex> g (lock);
    return seen;
}

bool RecordFetcher::waitUntilIdle (int timeoutMs) const
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    while (juce::Time::getMillisecondCounterHiRes() < end)
    {
        {
            std::lock_guard<std::mutex> g (lock);
            if (! workerBusy && ! status.isBusy())
                return true;
        }
        juce::Thread::sleep (5);
    }
    return false;
}

void RecordFetcher::cancelUpTo (int generation)
{
    for (int c = cancelledGeneration.load(); c < generation && ! cancelledGeneration.compare_exchange_weak (c, generation);) {}
    notify();   // weckt wait() (Pause zwischen Abfragen)
    std::lock_guard<std::mutex> g (processLock);
    if (runningProcess != nullptr && runningGeneration.load() <= generation)   // nie den yt-dlp eines neueren Laufs
        runningProcess->kill();
}

void RecordFetcher::cancel()
{
    int gen = 0;
    {
        std::lock_guard<std::mutex> g (lock);
        gen = status.generation;
    }
    cancelUpTo (gen);
}

void RecordFetcher::start (const dc::Filter& filter)
{
    startJob (filter, {}, {});
}

void RecordFetcher::startRedownload (const juce::String& videoId, const juce::File& target)
{
    startJob ({}, videoId, target);
}

void RecordFetcher::startJob (const dc::Filter& filter, const juce::String& videoId, const juce::File& target)
{
    // nie auf den alten Lauf warten (eine laufende HTTP-Abfrage lässt sich nicht unterbrechen – bis zu 20 s).
    // Der alte Lauf wird als überholt markiert; der Hol-Thread nimmt danach von selbst den neuesten Auftrag.
    // Der Hol-Thread läuft dauerhaft und wartet auf Aufträge (wait/notify). Es gibt kein
    // erneutes startThread – also auch kein Fenster, in dem ein Auftrag verloren geht.
    bool launch = false;
    int gen = 0;
    {
        std::lock_guard<std::mutex> g (lock);
        pendingFilter = filter;
        pendingVideoId = videoId;
        pendingTarget = target;
        gen = status.generation + 1;
        status = {};
        status.generation = gen;
        status.redownload = videoId.isNotEmpty();
        status.state = status.redownload ? Status::State::downloading : Status::State::searching;
        status.step = juce::String::fromUTF8 (status.redownload ? "Re-digging from YouTube" : "Searching Discogs");
        // F3: überholte Läufe noch unter der Sperre als abgebrochen markieren – ab hier ruft keiner mehr onReady
        for (int c = cancelledGeneration.load(); c < gen - 1 && ! cancelledGeneration.compare_exchange_weak (c, gen - 1);) {}
        launch = ! threadLaunched;
        threadLaunched = true;
    }
    cancelUpTo (gen - 1);   // weckt den Hol-Thread (neuer Auftrag) und beendet einen laufenden yt-dlp
    if (launch && ! startThread())
    {
        std::lock_guard<std::mutex> g (lock);
        threadLaunched = false;   // beim nächsten start erneut versuchen
        if (status.generation == gen)
        {
            status.state = Status::State::error;
            status.step = {};
            status.message = juce::String::fromUTF8 ("Could not start the fetch thread");
        }
    }
}

HttpResult RecordFetcher::httpGet (const juce::String& path, const juce::String& token)
{
    return discogsGet (path, token, &httpCanceller);
}

void HttpCanceller::cancel()
{
    std::lock_guard<std::mutex> g (lock);
    isCancelled = true;
    if (abortActive)
        abortActive();
}

HttpCanceller::Scope::Scope (HttpCanceller* c, std::function<void()> abort) : owner (c)
{
    if (owner == nullptr)
        return;
    std::lock_guard<std::mutex> g (owner->lock);
    wasCancelled = owner->isCancelled;
    jassert (! owner->abortActive);   // nur ein Slot: zwei gleichzeitige Abfragen über denselben Canceller
    if (! wasCancelled)
        owner->abortActive = std::move (abort);
}

HttpCanceller::Scope::~Scope()
{
    if (owner == nullptr)
        return;
    std::lock_guard<std::mutex> g (owner->lock);
    owner->abortActive = nullptr;
}

juce::String loadDiscogsToken()
{
    return dig::setup::discogsTokenFile().loadFileAsString().trim();
}

HttpResult discogsGet (const juce::String& path, const juce::String& token, HttpCanceller* canceller)
{
    if (const auto* http = RecordFetcher::testHttp.load (std::memory_order_acquire))
    {
        const auto* abort = RecordFetcher::testHttpAbort.load (std::memory_order_acquire);
        const HttpCanceller::Scope scope (canceller, abort != nullptr ? *abort : std::function<void()>());
        if (scope.cancelled())
            return {};
        return (*http) (path);
    }
    // Wie URL::createInputStream, aber mit eigenem Stream, damit HttpCanceller ihn abbrechen kann
    juce::WebInputStream stream (juce::URL ("https://api.discogs.com" + path), false);
    stream.withExtraHeaders ("User-Agent: CrateCat/0.2 +https://github.com/matchagoat/crate-cat\r\nAuthorization: Discogs token=" + token)
          .withConnectionTimeout (12000);
    const HttpCanceller::Scope scope (canceller, [&stream] { stream.cancel(); });
    if (scope.cancelled())
        return {};
    HttpResult r;
    const bool connected = stream.connect (nullptr);
    r.status = stream.getStatusCode();
    if (! connected || stream.isError())
    {
        r.status = 0;
        return r;
    }
    r.body = stream.readEntireStreamAsString();
    return r;
}

juce::Image RecordFetcher::loadCoverImage (const juce::String& url)
{
    if (const auto* hook = testImage.load (std::memory_order_acquire))
        return (*hook) (url);
    if (! url.startsWithIgnoreCase ("https://"))
        return {};
    // Bilder liegen auf dem Discogs-Bildserver: ohne Token. Abbrechbar wie discogsGet.
    juce::WebInputStream stream (juce::URL (url), false);
    stream.withExtraHeaders ("User-Agent: CrateCat/0.2 +https://github.com/matchagoat/crate-cat").withConnectionTimeout (8000);
    const HttpCanceller::Scope scope (&httpCanceller, [&stream] { stream.cancel(); });
    if (scope.cancelled() || ! stream.connect (nullptr) || stream.isError() || stream.getStatusCode() != 200)
        return {};
    juce::MemoryBlock bytes;
    stream.readIntoMemoryBlock (bytes, 8 * 1024 * 1024);
    return juce::ImageFileFormat::loadFrom (bytes.getData(), bytes.getSize());
}

void RecordFetcher::writeInfoFor (const juce::File& file, const dc::Release& release)
{
    auto info = dig::infoFromRelease (release);
    if (const auto old = dig::readRecordInfo (file); old.has_value() && old->hasCover && old->coverUrl == info.coverUrl)
    {
        info.hasCover = true;
        info.cover = old->cover;
    }
    else if (! info.coverUrl.empty())
    {
        setStatus ([] (Status& s) { s.step = juce::String::fromUTF8 ("Loading cover"); });
        const auto image = loadCoverImage (juce::String::fromUTF8 (info.coverUrl.c_str()));
        if (image.isValid())
        {
            info.cover = dig::makePixelCover (image);
            info.hasCover = true;
        }
    }
    dig::writeRecordInfo (file, info);   // klappt das nicht, fehlt nur die Info im Display
}

juce::File RecordFetcher::downloadWithYtDlp (const juce::String& url, const juce::File& outBase,
                                             const std::function<void (double)>& progress, juce::String& error,
                                             bool& skippable)
{
    if (const auto* hook = testDownload.load (std::memory_order_acquire))
        return (*hook) (url, outBase, progress, [this] { return stopRequested(); }, error, skippable);

    skippable = false;
    const auto ytDlp = findTool ("yt-dlp", defaultToolDirs());
    const auto ffmpeg = findTool ("ffmpeg", defaultToolDirs());
    error = missingToolError (ytDlp, ffmpeg, kConvertDownloads);
    if (error.isNotEmpty())
        return {};
    juce::ChildProcess process;
    if (! process.start (ytDlpCommand (ytDlp, url, outBase, ffmpeg, kConvertDownloads),
                         juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
    {
        error = juce::String::fromUTF8 ("Could not start yt-dlp");
        return {};
    }
    {
        std::lock_guard<std::mutex> g (processLock);
        runningProcess = &process;
    }
    if (stopRequested())
        process.kill();

    juce::String output, finalPath;
    LineSplitter splitter;
    const auto onLine = [&] (const juce::String& line)
    {
        const double p = parseProgress (line);
        if (p >= 0.0)
            progress (p);
        else
        {
            if (output.length() < 64000)
                output << line << "\n";
            // Nur Zeilen mit Audio-Endung als Pfad werten: unter Windows gilt sonst jede Zeile mit „:“ an 2. Stelle
            // als absolut, und juce::File mit so einer Nicht-Pfad-Zeile löst in Debug-Builds ein jassert aus
            if (const auto path = line.trim(); hasAudioExtension (path) && juce::File::isAbsolutePath (path)
                                                   && juce::File (path).existsAsFile())
                finalPath = path;
        }
    };
    char buffer[1024];
    for (;;)
    {
        const int n = process.readProcessOutput (buffer, (int) sizeof (buffer));
        if (n <= 0)
            break;
        splitter.feed (buffer, n, onLine);
    }
    splitter.finish (onLine);
    process.waitForProcessToFinish (5000);
    const auto exitCode = process.getExitCode();
    {
        std::lock_guard<std::mutex> g (processLock);
        runningProcess = nullptr;
    }
    if (stopRequested())
        return {};
    if (exitCode == 0)
        if (auto file = pickDownloadedFile (finalPath, outBase.getParentDirectory()); file.existsAsFile())
            return file;
    error = explainYtDlpError (output, skippable);
    return {};
}

void RecordFetcher::run()
{
    // Dauerläufer: nimmt den neuesten Auftrag, sonst schläft er bis zum nächsten notify() aus start()/cancel().
    // „Nichts Neues“ und workerBusy = false stehen im selben Sperrbereich. Ein start() danach
    // signalisiert das Ereignis; wait() kehrt dann sofort zurück (das Signal bleibt bis zum nächsten wait() stehen).
    while (! threadShouldExit())
    {
        dc::Filter filter;
        juce::String videoId;
        juce::File target;
        bool haveJob = false;
        {
            std::lock_guard<std::mutex> g (lock);
            if (status.generation != runningGeneration.load())
            {
                runningGeneration = status.generation;
                filter = pendingFilter;
                videoId = pendingVideoId;
                target = pendingTarget;
                haveJob = true;
            }
            workerBusy = haveJob;
        }
        if (! haveJob)
        {
            if (const auto* hook = testBeforeIdleWait.load (std::memory_order_acquire))
                (*hook)();
            wait (-1);
            continue;
        }
        if (videoId.isNotEmpty())
            redownloadOnce (videoId, target);
        else
            fetchOnce (filter);
    }
    std::lock_guard<std::mutex> g (lock);
    workerBusy = false;
}

void RecordFetcher::fetchOnce (const dc::Filter& filter)
{
    const auto failWith = [this] (const juce::String& message)
    {
        setStatus ([&] (Status& s) { s.state = Status::State::error; s.message = message; });
    };
    const auto cancelled = [this]
    {
        setStatus ([] (Status& s) { s.state = Status::State::cancelled; });
    };

    juce::String token;
    if (testHttp.load (std::memory_order_acquire) == nullptr)
    {
        token = loadDiscogsToken();
        if (token.isEmpty())
            return failWith (juce::String::fromUTF8 ("No Discogs token yet – gear ▸ Setup"));
    }

    const auto cacheDir = getCacheDirectory();
    juce::String lastVideoError;
    juce::StringArray rejectedExtensions;   // Endungen, die die Format-Prüfung schon abgelehnt hat

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        // 1. Discogs: Platte suchen
        setStatus ([] (Status& s) { s.state = Status::State::searching; s.step = juce::String::fromUTF8 ("Searching Discogs"); s.progress = 0.0; });
        dc::Digger digger (filter, (uint32_t) juce::Random::getSystemRandom().nextInt(), getSeen());
        while (! digger.isDone())
        {
            // Pause zwischen Abfragen; wacht bei cancel()/start() sofort auf (ein früheres notify() kürzt sie nicht ab)
            for (auto gap = minRequestGapMs - (juce::Time::getMillisecondCounterHiRes() - lastRequestMs);
                 gap > 0 && gap <= minRequestGapMs && ! stopRequested();
                 gap = minRequestGapMs - (juce::Time::getMillisecondCounterHiRes() - lastRequestMs))
                wait ((int) gap);
            if (stopRequested())
                return cancelled();
            // Vorübergehende Fehler (Server 5xx, gebremst, keine Verbindung) bis zu zweimal mit Pause wiederholen
            HttpResult r;
            for (int retry = 0;; ++retry)
            {
                lastRequestMs = juce::Time::getMillisecondCounterHiRes();
                r = httpGet (digger.nextRequest(), token);
                if (stopRequested())
                    return cancelled();
                const bool transient = r.status == 0 || r.status == 429 || r.status >= 500;
                if (! transient || retry >= 2)
                    break;
                // Pause bis zur vollen Restzeit: ein früheres notify() (z. B. aus start()) kürzt sie nicht ab
                const auto pauseEnd = juce::Time::getMillisecondCounterHiRes() + retryPauseMs * (retry + 1);
                for (auto left = pauseEnd - juce::Time::getMillisecondCounterHiRes(); left > 0.0 && ! stopRequested();
                     left = pauseEnd - juce::Time::getMillisecondCounterHiRes())
                    wait (std::ceil (left));
                if (stopRequested())
                    return cancelled();
            }
            digger.feed (r.status, r.body);
        }
        if (! digger.succeeded())
        {
            // Diese Kombination (z. B. Land × Style) gibt nichts her: bei mehreren eine andere probieren
            if (digger.failedForNoMatch() && dc::hasAlternatives (filter) && attempt < 2)
                continue;
            return failWith (digger.getError());
        }

        auto release = digger.getRelease();
        {
            std::lock_guard<std::mutex> g (lock);
            seen.insert (release.id);
        }

        // 2. YouTube: gewähltes Video zuerst, dann die anderen passenden (höchstens 3 Versuche je Platte)
        std::vector<dc::Video> order { release.chosen };
        for (const auto& v : release.videos)
            if (v.url != release.chosen.url
                && (v.seconds <= 0.0 || (v.seconds >= dc::kMinVideoSeconds && v.seconds <= dc::kMaxVideoSeconds)))
                order.push_back (v);
        if (order.size() > 3)
            order.resize (3);

        for (const auto& video : order)
        {
            release.chosen = video;
            const auto id = juce::String (dc::youtubeId (video.url));
            const auto dir = cacheDir.getChildFile (id);
            setStatus ([&] (Status& s)
            {
                s.state = Status::State::downloading;
                s.step = juce::String::fromUTF8 ("Downloading from YouTube");
                s.progress = 0.0;
                s.release = release;
            });

            auto file = finishedFileIn (dir);
            // Ein Cache-Eintrag, den Crate Cat nicht öffnen kann (z. B. .m4a von vor ffmpeg, Rest einer abgebrochenen
            // Umwandlung): neu laden statt abzubrechen – die Format-Regel unten gilt nur für frische Downloads
            if (file.existsAsFile() && fileCheck && ! fileCheck (file))
                file = juce::File();
            const bool cached = file.existsAsFile();
            if (! cached)
            {
                dir.deleteRecursively();   // halbe Reste eines abgebrochenen Downloads
                if (! dir.createDirectory())
                    return failWith (juce::String::fromUTF8 ("Cannot create the cache folder: ") + dir.getFullPathName());
                juce::String error;
                bool skippable = false;
                file = downloadWithYtDlp (video.url, dir.getChildFile (recordFileStem (release)),
                                          [this] (double p) { setStatus ([p] (Status& s) { s.progress = p; }); },
                                          error, skippable);
                if (stopRequested())
                {
                    dir.deleteRecursively();
                    return cancelled();
                }
                if (! file.existsAsFile())
                {
                    dir.deleteRecursively();
                    if (! skippable)
                        return failWith (error);
                    lastVideoError = error;
                    continue;
                }
            }
            if (! cached && fileCheck && ! fileCheck (file))
            {
                // Geladen, aber nicht abspielbar (Format) – wie „Video nicht verfügbar“: nächstes Video, nichts liefern
                dir.deleteRecursively();
                const auto ext = file.getFileExtension().toLowerCase();
                lastVideoError = juce::String::fromUTF8 ("Audio format not supported (") + ext + ")";
                if (stopRequested())
                    return cancelled();
                // Systematisch nicht lesbar (bevorzugtes .m4a, oder dieselbe Endung zum zweiten Mal): sofort aufhören,
                // statt bis zu 9 Videos zu laden (unnötiger Traffic, Bot-Sperre). Einzelne Ausreißer (.webm) überspringen.
                if (ext == ".m4a" || rejectedExtensions.contains (ext))
                    return failWith (lastVideoError + juce::String::fromUTF8 (" – this system cannot open it"));
                rejectedExtensions.add (ext);
                continue;
            }
            writeInfoFor (file, release);
            if (stopRequested())
                return cancelled();
            dir.setLastModificationTime (juce::Time::getCurrentTime());   // zuletzt benutzt (für das Aufräumen)
            trimCache (cacheDir, cacheMaxBytes, dir);
            setStatus ([&] (Status& s)
            {
                s.state = Status::State::done;
                s.progress = 1.0;
                s.release = release;
                s.file = file;
                s.fromCache = cached;
                s.step = {};
            });
            if (onReady && ! stopRequested())
                onReady (file, release);
            return;
        }
        // keines der Videos ging: nächste Platte
    }
    failWith (lastVideoError.isNotEmpty() ? lastVideoError + juce::String::fromUTF8 (" (tried 3 records)")
                                          : juce::String::fromUTF8 ("No loadable record found"));
}

void RecordFetcher::redownloadOnce (const juce::String& videoId, const juce::File& target)
{
    // V4 (RE-DIG): dasselbe Video an dieselbe Stelle – die Chops im Projekt passen dann wieder (numFrames-Prüfung).
    // record.json (falls noch da) bleibt; Fehler lassen alles, wie es war.
    const auto failWith = [this] (const juce::String& message)
    {
        setStatus ([&] (Status& s) { s.state = Status::State::error; s.message = message; s.step = {}; });
    };
    const auto dir = target.getParentDirectory();
    setStatus ([] (Status& s)
    {
        s.state = Status::State::downloading;
        s.step = juce::String::fromUTF8 ("Re-digging from YouTube");
        s.progress = 0.0;
    });
    // nur in <cache>/<ID>/ – nie in einen Ordner, den ein Projekt vorgibt; kein % im yt-dlp-Namen (-o-Vorlage)
    if (dir != getCacheDirectory().getChildFile (videoId) || target.getFileName().containsAnyOf ("%*?"))
        return failWith (juce::String::fromUTF8 ("Not in Crate Cat's cache: ") + target.getFullPathName());
    if (! dir.isDirectory() && ! dir.createDirectory())
        return failWith (juce::String::fromUTF8 ("Cannot create the cache folder: ") + dir.getFullPathName());

    const auto outBase = dir.getChildFile (target.getFileNameWithoutExtension());
    const auto removePartials = [&outBase, &dir]
    {
        // nur im eigenen Cache, nur Audio-Endungen und .part dieses Namens (kein Muster aus dem Dateinamen)
        static const juce::StringArray audio { ".m4a", ".mp4", ".webm", ".opus", ".ogg", ".mp3", ".aac", ".flac", ".wav", ".aif", ".aiff" };
        if (! dir.isAChildOf (getCacheDirectory()))
            return;
        const auto stem = outBase.getFileName();
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false))
        {
            const auto name = f.getFileName();
            if ((f.getFileNameWithoutExtension() == stem && audio.contains (f.getFileExtension(), true))
                || (name.startsWith (stem + ".") && name.endsWith (".part")))
                f.deleteFile();
        }
    };
    removePartials();   // halbe Reste eines früheren Versuchs (yt-dlp setzt sonst dort an)
    juce::String error;
    bool skippable = false;
    auto file = downloadWithYtDlp ("https://www.youtube.com/watch?v=" + videoId, outBase,
                                   [this] (double p) { setStatus ([p] (Status& s) { s.progress = p; }); }, error, skippable);
    if (stopRequested())
    {
        removePartials();
        return setStatus ([] (Status& s) { s.state = Status::State::cancelled; });
    }
    if (! file.existsAsFile())
    {
        removePartials();
        return failWith (error.isNotEmpty() ? error : juce::String::fromUTF8 ("Download failed"));
    }
    if (fileCheck && ! fileCheck (file))
    {
        const auto ext = file.getFileExtension().toLowerCase();
        file.deleteFile();
        return failWith (juce::String::fromUTF8 ("Audio format not supported (") + ext + ")");
    }
    dir.setLastModificationTime (juce::Time::getCurrentTime());
    trimCache (getCacheDirectory(), cacheMaxBytes, dir);
    setStatus ([&] (Status& s)
    {
        s.state = Status::State::done;
        s.progress = 1.0;
        s.file = file;
        s.step = {};
    });
    if (onReady && ! stopRequested())
        onReady (file, {});
}
}
