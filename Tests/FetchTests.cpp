#include <JuceHeader.h>
#include "Core/Paths.h"
#include "Core/RecordFetcher.h"
#include "Core/RecordLoader.h"
#include "Plugin/PluginProcessor.h"
#include "Core/CatalogCounter.h"
#include "Plugin/PluginEditor.h"
#include "Plugin/Ui/EditorLayout.h"
#include "TestHelpers.h"

#include <atomic>
#include <mutex>
#include <algorithm>

using testing::u8;
using testing::scaledTimeoutMs;
namespace dc = dig::discogs;
namespace df = dig::fetch;

namespace
{
    // Mini-Discogs: jede Suche liefert 3 Treffer (IDs 501–503), jedes Release zwei YouTube-Videos
    df::HttpResult fakeDiscogs (const juce::String& path)
    {
        if (path.startsWith ("/database/search"))
            return { 200, R"({"pagination":{"items":3},"results":[{"id":501,"community":{"have":10,"want":1}},)"
                          R"({"id":502,"community":{"have":10,"want":1}},{"id":503,"community":{"have":10,"want":1}}]})" };
        const auto id = path.fromLastOccurrenceOf ("/", false, false);
        return { 200, "{\"id\":" + id + ",\"title\":\"Heads / Live\",\"year\":1977,\"country\":\"US\",\"styles\":[\"Jazz-Funk\"],"
                      "\"artists\":[{\"name\":\"Bob James\"}],"
                      "\"images\":[{\"type\":\"primary\",\"uri\":\"https://i.discogs.com/fake-" + id + ".jpg\"}],"
                      "\"videos\":[{\"uri\":\"https://www.youtube.com/watch?v=aaaaaaa" + id + "\",\"duration\":200},"
                      "{\"uri\":\"https://www.youtube.com/watch?v=bbbbbbb" + id + "\",\"duration\":220}]}" };
    }

    // Schreibt eine kurze WAV nach outBase.wav (wie yt-dlp nach outBase.m4a)
    juce::File writeTestWav (const juce::File& outBase)
    {
        const auto file = outBase.withFileExtension ("wav");
        testing::writeWav (file, 44100.0, 44100, 2, [] (int i, int) { return 0.3f * std::sin ((float) i * 0.05f); });
        return file;
    }

    // Wie yt-dlp mit ffmpeg unter Windows: kurze 16-Bit-FLAC nach outBase.flac
    juce::File writeTestFlac (const juce::File& outBase)
    {
        const auto file = outBase.withFileExtension ("flac");
        file.deleteFile();
        juce::AudioBuffer<float> buffer (2, 44100);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                buffer.setSample (ch, i, 0.3f * std::sin ((float) i * 0.05f));
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        juce::FlacAudioFormat flac;
        auto writer = flac.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                        .withSampleRate (44100.0)
                                                        .withNumChannels (2)
                                                        .withBitsPerSample (16));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()))
            return {};
        return file;
    }

    struct Probe
    {
        std::atomic<int> readyCalls { 0 };
        juce::File readyFile;
        dc::Release readyRelease;
    };

    // Cover-Bilder ohne Netz: helles Quadrat auf Schwarz; zählt die Abrufe
    std::atomic<int> coverLoads { 0 };
    juce::Image fakeCover (const juce::String&)
    {
        ++coverLoads;
        juce::Image img (juce::Image::RGB, 60, 60, true);
        juce::Graphics g (img);
        g.setColour (juce::Colours::white);
        g.fillRect (20, 20, 20, 20);
        return img;
    }

    struct ScopedFetchHooks
    {
        juce::TemporaryFile tempDir;
        ScopedFetchHooks()
        {
            coverLoads = 0;
            testing::setHook (df::RecordFetcher::testImage, fakeCover);
            tempDir.getFile().createDirectory();
            df::RecordFetcher::cacheDirectory = tempDir.getFile().getChildFile ("Records");
            df::RecordFetcher::minRequestGapMs = 0;
            df::RecordFetcher::retryPauseMs = 1;
            testing::setHook (df::RecordFetcher::testHttp, fakeDiscogs);
        }
        ~ScopedFetchHooks()
        {
            df::RecordFetcher::cacheDirectory = juce::File();
            df::RecordFetcher::minRequestGapMs = 1100;
            df::RecordFetcher::retryPauseMs = 1500;
            testing::clearHook (df::RecordFetcher::testHttp);
            testing::clearHook (df::RecordFetcher::testHttpAbort);
            testing::clearHook (df::RecordFetcher::testDownload);
            testing::clearHook (df::RecordFetcher::testImage);
            df::RecordFetcher::tokenFile = juce::File();
            df::RecordFetcher::testBeforeIdleWait = nullptr;
            tempDir.getFile().deleteRecursively();
        }
    };
}

class FetchTests final : public juce::UnitTest
{
public:
    FetchTests() : juce::UnitTest ("Fetch", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("yt-dlp finden, Befehlszeile, Fortschritt lesen"));
        {
            juce::TemporaryFile tmp;
            const auto dir = tmp.getFile();
            dir.createDirectory();
            expect (! df::findTool ("yt-dlp", { dir.getFullPathName() }).existsAsFile());
            dir.getChildFile (dig::paths::executable ("yt-dlp")).replaceWithText ("#!/bin/sh\n");
            expect (df::findTool ("yt-dlp", { "/gibt/es/nicht", dir.getFullPathName() }) == dir.getChildFile (dig::paths::executable ("yt-dlp")));
            dir.deleteRecursively();

            const auto cmd = df::ytDlpCommand (juce::File ("/opt/homebrew/bin/yt-dlp"), "https://www.youtube.com/watch?v=abcdefghijk",
                                               juce::File (u8 ("/tmp/c/abc/Bob James – Heads")), juce::File ("/gibt/es/nicht/ffmpeg"), true);
           #if JUCE_WINDOWS
            expectEquals (cmd[0], juce::File ("/opt/homebrew/bin/yt-dlp").getFullPathName(), u8 ("Windows: yt-dlp.exe direkt"));
           #else
            expectEquals (cmd[0], juce::String ("/usr/bin/env"));
            expectEquals (cmd[1], juce::String ("PYTHONUNBUFFERED=1"), u8 ("Fortschritt kommt laufend, nicht erst am Ende"));
            expectEquals (cmd[2], juce::String ("/opt/homebrew/bin/yt-dlp"));
           #endif
            expectEquals (cmd[cmd.indexOf ("--match-filter") + 1], juce::String ("duration >= 60 & duration <= 900"));
            expect (cmd.contains ("bestaudio[ext=m4a]/bestaudio") && cmd.contains ("--no-playlist") && cmd.contains ("--newline")
                    && cmd.contains ("--no-js-runtimes"));
            expectEquals (cmd[cmd.indexOf ("-o") + 1], juce::File (u8 ("/tmp/c/abc/Bob James – Heads")).getFullPathName() + ".%(ext)s");
            expect (! cmd.contains ("--ffmpeg-location"), u8 ("fehlendes ffmpeg wird nicht übergeben"));
            expect (! cmd.contains ("-x") && ! cmd.contains ("--audio-format"), u8 ("ohne ffmpeg kein Umwandeln"));
            expectEquals (cmd[cmd.size() - 2], juce::String ("--"), u8 ("Adresse nach „--“ (kann nie als Option gelesen werden)"));
            expectEquals (cmd[cmd.size() - 1], juce::String ("https://www.youtube.com/watch?v=abcdefghijk"));

            expectWithinAbsoluteError (df::parseProgress ("DIGPROG  42.5%"), 0.425, 1e-9);
            expectWithinAbsoluteError (df::parseProgress ("DIGPROG 100.0%"), 1.0, 1e-9);
            expectWithinAbsoluteError (df::parseProgress ("[download]  12.0% of    5.43MiB at  1.2MiB/s"), 0.12, 1e-9);
            expectEquals (df::parseProgress ("[download] Destination: x.m4a"), -1.0);
            expectEquals (df::parseProgress ("DIGPROG    N/A%"), -1.0);
            expectEquals (df::parseProgress ("/tmp/x.m4a"), -1.0);
        }

        beginTest (u8 ("mit ffmpeg wandelt yt-dlp in FLAC um (nur ohne M4A-Leser), ohne ffmpeg klare Meldung"));
        {
            testing::TempDir tmp;
            const auto ffmpeg = tmp.dir.getChildFile (dig::paths::executable ("ffmpeg"));
            ffmpeg.replaceWithText ("#!/bin/sh\n");
            const auto ytDlp = tmp.dir.getChildFile (dig::paths::executable ("yt-dlp"));
            ytDlp.replaceWithText ("#!/bin/sh\n");
            const juce::String url ("https://www.youtube.com/watch?v=abcdefghijk");
            const juce::File outBase ("/tmp/c/abc/x");

            // Windows/Linux (kein M4A-Leser in JUCE): ffmpeg übergeben + nach FLAC 16 Bit umwandeln, Adresse bleibt am Ende
            const auto conv = df::ytDlpCommand (ytDlp, url, outBase, ffmpeg, true);
            expectEquals (conv[conv.indexOf ("--ffmpeg-location") + 1], ffmpeg.getFullPathName());
            const int x = conv.indexOf ("-x");
            expect (x >= 0 && x < conv.indexOf ("--"), u8 ("-x vor „--“"));
            expectEquals (conv[conv.indexOf ("--audio-format") + 1], juce::String ("flac"));
            expectEquals (conv[conv.indexOf ("--postprocessor-args") + 1], juce::String ("ExtractAudio:-sample_fmt s16"));
            expectEquals (conv[conv.indexOf ("--print") + 1], juce::String ("after_move:filepath"),
                          u8 ("Pfad erst nach dem Umwandeln (die .flac)"));
            expectEquals (conv[conv.size() - 1], url);

            // Mac (M4A lesbar): wie bisher – ffmpeg nur übergeben, nichts umwandeln (gleiche Datei, gleiche Ladezeit)
            const auto mac = df::ytDlpCommand (ytDlp, url, outBase, ffmpeg, false);
            expect (mac.contains ("--ffmpeg-location"));
            expect (! mac.contains ("-x") && ! mac.contains ("--audio-format") && ! mac.contains ("--postprocessor-args"));
            expectEquals (mac.size() + 5, conv.size(), u8 ("sonst gleiche Befehlszeile"));

           #if JUCE_MAC
            expect (! df::kConvertDownloads, u8 ("Mac liest M4A selbst"));
           #else
            expect (df::kConvertDownloads, u8 ("Windows/Linux: JUCE liest kein M4A"));
           #endif
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            expect (formats.findFormatForFileExtension (".flac") != nullptr, u8 ("FLAC liest JUCE auf jedem System"));
            expect (df::kConvertDownloads == (formats.findFormatForFileExtension (".m4a") == nullptr),
                    u8 ("umgewandelt wird genau dort, wo JUCE kein M4A liest"));

            // Werkzeuge fehlen
            const juce::File none ("/gibt/es/nicht/ffmpeg");
            expect (df::missingToolError (ytDlp, ffmpeg, true).isEmpty());
            expect (df::missingToolError (ytDlp, none, false).isEmpty(), u8 ("Mac: ffmpeg bleibt optional"));
            const auto noFfmpeg = df::missingToolError (ytDlp, none, true);
            expect (noFfmpeg.startsWith ("ffmpeg is missing") && noFfmpeg.contains ("Setup"), noFfmpeg);
            expect (df::missingToolError (juce::File ("/gibt/es/nicht/yt-dlp"), ffmpeg, true).startsWith ("yt-dlp is missing"));

            // Umgewandelte Datei wird erkannt: gedruckter Pfad und Ordner-Rückfall (.m4a-Original hat yt-dlp gelöscht)
            const auto dir = tmp.dir.getChildFile ("abcdefghijk");
            dir.createDirectory();
            const auto flac = dir.getChildFile (u8 ("Bob James – Heads.flac"));
            flac.replaceWithText ("audio");
            dir.getChildFile (u8 ("Bob James – Heads.m4a.part")).replaceWithText ("halb");
            expectEquals (df::pickDownloadedFile (flac.getFullPathName(), dir).getFullPathName(), flac.getFullPathName());
            expectEquals (df::pickDownloadedFile ({}, dir).getFullPathName(), flac.getFullPathName());
            expectEquals (df::pickDownloadedFile ("[ExtractAudio] Destination: x.flac", dir).getFullPathName(), flac.getFullPathName());
            // auch eine .wav (falls jemand --audio-format wav nimmt)
            flac.deleteFile();
            const auto wav = dir.getChildFile ("x.wav");
            wav.replaceWithText ("audio");
            expectEquals (df::pickDownloadedFile ({}, dir).getFullPathName(), wav.getFullPathName());
        }

        beginTest (u8 ("yt-dlp-Ausgabe – ganze Zeilen UTF-8, Windows-Pfad, fremde Codepage, Ordner als Rückfall"));
        {
            const auto cmd = df::ytDlpCommand (juce::File ("/opt/homebrew/bin/yt-dlp"), "https://www.youtube.com/watch?v=abcdefghijk",
                                               juce::File ("/tmp/c/abc/x"), juce::File(), df::kConvertDownloads);
            expectEquals (cmd[cmd.indexOf ("--encoding") + 1], juce::String ("utf-8"), u8 ("Ausgabe immer UTF-8 (Windows-Pipe)"));

            // „–“ (3 Bytes) genau über die Grenze zweier Stücke
            juce::StringArray lines;
            const auto collect = [&lines] (const juce::String& l) { lines.add (l); };
            const std::string text = "DIGPROG 5.0%\r\n/tmp/Bob James \xe2\x80\x93 Heads.m4a\nRest";
            const auto dash = text.find ("\xe2\x80\x93");
            df::LineSplitter splitter;
            splitter.feed (text.data(), (int) dash + 1, collect);
            splitter.feed (text.data() + dash + 1, (int) (text.size() - dash - 1), collect);
            expectEquals (lines.size(), 2);
            expectEquals (lines[0], juce::String ("DIGPROG 5.0%"), u8 ("\\r\\n (Windows) abgeschnitten"));
            expectEquals (lines[1], u8 ("/tmp/Bob James – Heads.m4a"));
            splitter.finish (collect);
            expectEquals (lines[2], juce::String ("Rest"));
            // in vielen 1-Byte-Stücken: gleiches Ergebnis
            lines.clear();
            df::LineSplitter bytewise;
            for (char c : text)
                bytewise.feed (&c, 1, collect);
            bytewise.finish (collect);
            expectEquals (lines.size(), 3);
            expectEquals (lines[1], u8 ("/tmp/Bob James – Heads.m4a"));

            testing::TempDir tmp;
            const auto dir = tmp.dir.getChildFile ("abcdefghijk");
            dir.createDirectory();
            const auto file = dir.getChildFile (u8 ("Bob James – Heads.m4a"));
            file.replaceWithText ("audio");
            dir.getChildFile (u8 ("Bob James – Heads.webm.part")).replaceWithText ("halb");

            // gedruckter Pfad stimmt
            expectEquals (df::pickDownloadedFile (file.getFullPathName(), dir).getFullPathName(), file.getFullPathName());
            // nichts gedruckt / Pfad in fremder Codepage (cp1252: „–“ = 0x96) / Windows-Pfad auf anderem System -> Ordner
            expectEquals (df::pickDownloadedFile ({}, dir).getFullPathName(), file.getFullPathName());
            const std::string cp1252 = (dir.getFullPathName() + "/Bob James \x96 Heads.m4a").toStdString();
            expectEquals (df::pickDownloadedFile (juce::String::fromUTF8 (cp1252.data(), (int) cp1252.size()), dir).getFullPathName(), file.getFullPathName());
            expectEquals (df::pickDownloadedFile ("C:\\Users\\x\\AppData\\Crate Cat\\Bob James - Heads.m4a", dir).getFullPathName(), file.getFullPathName());
            expectEquals (df::pickDownloadedFile ("[youtube] abcdefghijk: Downloading webpage", dir).getFullPathName(), file.getFullPathName());
            // Zeile mit „:“ an 2. Stelle (unter Windows „absolut“), aber ohne Audio-Endung: kein Pfad, Ordner-Rückfall
            expectEquals (df::pickDownloadedFile ("C: nicht ein Pfad", dir).getFullPathName(), file.getFullPathName());
           #if JUCE_WINDOWS
            expect (juce::File::isAbsolutePath (file.getFullPathName()), u8 ("Windows-Pfad „C:\\…“ zählt als Pfad"));
           #endif
            // leerer Ordner (nur .part) -> nichts
            file.deleteFile();
            expect (df::pickDownloadedFile ({}, dir) == juce::File());
            expect (df::pickDownloadedFile ({}, juce::File()) == juce::File());
        }

        beginTest (u8 ("yt-dlp-Fehler verständlich; nicht verfügbare Videos überspringbar"));
        {
            bool skip = false;
            expect (df::explainYtDlpError ("ERROR: [youtube] xx: This video is unavailable", skip).contains (u8 ("not available")) && skip);
            expect (df::explainYtDlpError ("ERROR: [youtube] xx: Private video. Sign in", skip).contains (u8 ("not available")) && skip);
            expect (df::explainYtDlpError ("ERROR: Sign in to confirm your age", skip).contains (u8 ("not available")) && skip);
            expect (df::explainYtDlpError ("ERROR: Sign in to confirm you're not a bot", skip).contains ("bot") && ! skip);
            expect (df::explainYtDlpError ("ERROR: unable to download video data: HTTP Error 403: Forbidden", skip).contains ("brew upgrade"));
            expect (df::explainYtDlpError ("ERROR: Unable to download webpage: <urlopen error timed out>", skip).contains ("No connection") && ! skip);
            expect (df::explainYtDlpError ("WARNING: x\nERROR: something odd happened", skip).contains ("something odd"));
            expect (df::explainYtDlpError ("[download] Album Live does not pass filter (duration <= 900), skipping ..", skip)
                        .contains ("too long") && skip);
        }

        beginTest (u8 ("Dateiname aus Artist – Titel; Cache räumt die ältesten Platten weg"));
        {
            dc::Release r;
            r.id = 7;
            r.artist = "Bob James";
            r.title = "Heads / Live: 1977";
            const auto stem = df::recordFileStem (r);
            expect (stem.startsWith (u8 ("Bob James – Heads")) && ! stem.containsAnyOf ("/:\\"), stem);
            dc::Release unnamed;
            unnamed.id = 7;
            expectEquals (df::recordFileStem (unnamed), juce::String ("Record 7"));
            r.title = std::string (300, 'x');
            expect (df::recordFileStem (r).length() <= 100);

            juce::TemporaryFile tmp;
            const auto cache = tmp.getFile();
            cache.createDirectory();
            for (int i = 0; i < 4; ++i)
            {
                const auto d = cache.getChildFile ("vid" + juce::String (i));
                d.createDirectory();
                juce::MemoryBlock mb (1000, true);
                d.getChildFile ("a.m4a").replaceWithData (mb.getData(), mb.getSize());
                d.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::hours (10 - i));   // vid0 = ältestes
            }
            const auto keep = cache.getChildFile ("vid0/a.m4a");
            expectEquals (df::trimCache (cache, 2500, keep), 2);
            expect (cache.getChildFile ("vid0").isDirectory(), u8 ("gerade geladene Platte bleibt, auch wenn sie die älteste ist"));
            expect (! cache.getChildFile ("vid1").exists() && ! cache.getChildFile ("vid2").exists());
            expect (cache.getChildFile ("vid3").isDirectory());
            expectEquals (df::trimCache (cache, 1 << 20, {}), 0);
            cache.deleteRecursively();
        }

        beginTest (u8 ("YouTube-ID aus dem Platten-Pfad; gleiche Platte = gleicher Ordner"));
        {
            const juce::File root ("/tmp/x/Records");
            expectEquals (df::videoIdOfRecordFile (root.getChildFile ("iEYFVWqG0a1/Bob James – Heads.m4a")), juce::String ("iEYFVWqG0a1"));
            expectEquals (df::videoIdOfRecordFile (root.getChildFile ("a_b-c1/x.flac")), juce::String ("a_b-c1"));
            expect (df::videoIdOfRecordFile (juce::File ("/tmp/x/Music/iEYFVWqG0a1/a.wav")).isEmpty(), u8 ("nicht im Cache"));
            expect (df::videoIdOfRecordFile (root.getChildFile ("kurz/a.wav")).isEmpty());
            expect (df::videoIdOfRecordFile (root.getChildFile ("a b.c d e/a.wav")).isEmpty());
            expect (df::videoIdOfRecordFile (root.getChildFile ("a.wav")).isEmpty());
            expect (! df::isSameCachedRecord (juce::File ("/tmp/m/a.wav"), juce::File ("/tmp/m/b.wav")), u8 ("eigene Dateien nie"));
        }

        beginTest (u8 ("RE-DIG nur für Crate Cats Cache; Ziel immer im eigenen Cache; gleiche Platte = gleiche ID"));
        {
            ScopedFetchHooks hooks;
            const auto cache = df::RecordFetcher::getCacheDirectory();
            const auto own = cache.getChildFile (u8 ("iEYFVWqG0a1/Bob James – Heads.m4a"));
            const juce::File mac (u8 ("/Users/anderer/Library/Caches/Crate Cat/Records/iEYFVWqG0a1/Bob James – Heads.m4a"));
            const juce::File win ("/c/Users/x/AppData/Local/Crate Cat/Cache/Records/iEYFVWqG0a1/a.m4a");
            const juce::File music ("/tmp/x/Music/Records/Madlib/Track.wav");
            expectEquals (df::redigVideoId (own), juce::String ("iEYFVWqG0a1"));
            expectEquals (df::redigVideoId (mac), juce::String ("iEYFVWqG0a1"), u8 ("anderer Rechner"));
            expectEquals (df::redigVideoId (win), juce::String ("iEYFVWqG0a1"));
            expect (df::redigVideoId (music).isEmpty(), u8 ("eigener Ordner „Records“ zählt nicht"));
            expect (df::redigTarget (music) == juce::File());
            expectEquals (df::redigTarget (own).getFullPathName(), own.getFullPathName());
            expectEquals (df::redigTarget (mac).getFullPathName(), own.getFullPathName(), u8 ("in den eigenen Cache"));
            const auto odd = df::redigTarget (juce::File (u8 ("/a/Crate Cat/Records/iEYFVWqG0a1/%(title)s *?.m4a")));
            expect (odd.getParentDirectory() == cache.getChildFile ("iEYFVWqG0a1") && ! odd.getFileName().containsAnyOf ("%*?"),
                    odd.getFullPathName());
            expect (df::isSameCachedRecord (own, own.withFileExtension ("flac")));
            expect (df::isSameCachedRecord (mac, own.withFileExtension ("flac")), u8 ("Projekt vom anderen Rechner"));
            expect (! df::isSameCachedRecord (own, cache.getChildFile ("iEYFVWqG0a2/a.m4a")));
            expect (! df::isSameCachedRecord (music, music.withFileExtension ("flac")));
            expect (! df::isSameCachedRecord (mac, mac.withFileExtension ("flac")), u8 ("fremder Ordner ist nie das Ziel"));

            // Pfad-Text in beide Richtungen (Windows-Pfad auf dem Mac, Mac-Pfad unter Windows) – ohne juce::File
            const juce::String winText ("C:\\Users\\x\\AppData\\Local\\Crate Cat\\Cache\\Records\\iEYFVWqG0a1\\Heads.m4a");
            const auto macText = u8 ("/Users/anderer/Library/Caches/Crate Cat/Records/iEYFVWqG0a1/Bob James – Heads.m4a");
            const auto ownText = own.getFullPathName();
            expectEquals (df::redigVideoIdOfPath (winText, cache), juce::String ("iEYFVWqG0a1"), u8 ("Windows-Pfad"));
            expectEquals (df::redigVideoIdOfPath (macText, cache), juce::String ("iEYFVWqG0a1"), u8 ("Mac-Pfad"));
            expectEquals (df::redigVideoIdOfPath (ownText, cache), juce::String ("iEYFVWqG0a1"));
            expect (df::redigVideoIdOfPath ("C:\\Music\\Records\\iEYFVWqG0a1\\a.wav", cache).isEmpty(), u8 ("eigener Ordner (Windows)"));
            expect (df::redigVideoIdOfPath ("C:\\Crate Cat\\Records\\iEYFVWqG0a1\\", cache).isEmpty(), u8 ("ohne Datei"));
            expect (df::isSameCachedRecordPath (winText, ownText, cache), u8 ("Windows-Projekt, eigener Cache"));
            expect (df::isSameCachedRecordPath (macText, ownText, cache), u8 ("Mac-Projekt, eigener Cache"));
            expect (! df::isSameCachedRecordPath (winText, macText, cache), u8 ("fremd gegen fremd: nie"));
            expect (! df::isSameCachedRecordPath (winText, cache.getChildFile ("iEYFVWqG0a2/a.m4a").getFullPathName(), cache));
            expect (DigAudioProcessor::isSameCrateRecord (winText.toStdString(), ownText.toStdString()), u8 ("Crate: Windows -> hier"));
            expect (DigAudioProcessor::isSameCrateRecord (ownText.toStdString(), macText.toStdString()), u8 ("Crate: beide Richtungen"));

            // Fetcher selbst: Ziel außerhalb des Caches -> Fehler, nichts gelöscht, nichts angelegt
            juce::TemporaryFile tmp;
            const auto dir = tmp.getFile().getChildFile ("Music/Records/Madlib");
            dir.createDirectory();
            const auto flac = dir.getChildFile ("Track.flac");
            flac.replaceWithText ("meins");
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&) { return writeTestWav (outBase); });
            df::RecordFetcher fetcher (nullptr);
            fetcher.startRedownload ("Madlib", dir.getChildFile ("Track.wav"));
            expect (fetcher.waitUntilIdle (10000));
            expect (fetcher.getStatus().state == df::Status::State::error, fetcher.getStatus().message);
            expect (flac.existsAsFile() && ! dir.getChildFile ("Track.wav").exists(), u8 ("fremder Ordner bleibt unberührt"));
            tmp.getFile().deleteRecursively();

            // Im Cache: nur Audio + .part dieses Namens weg, andere Dateien (auch „Name.txt“) bleiben
            const auto rdir = cache.getChildFile ("iEYFVWqG0a1");
            rdir.createDirectory();
            rdir.getChildFile ("a.m4a.part").replaceWithText ("x");
            rdir.getChildFile ("a.txt").replaceWithText ("x");
            rdir.getChildFile ("record.json").replaceWithText ("{}");
            fetcher.startRedownload ("iEYFVWqG0a1", rdir.getChildFile ("a.m4a"));
            expect (fetcher.waitUntilIdle (10000));
            expect (fetcher.getStatus().state == df::Status::State::done, fetcher.getStatus().message);
            expect (! rdir.getChildFile ("a.m4a.part").exists() && rdir.getChildFile ("a.txt").existsAsFile()
                    && rdir.getChildFile ("record.json").existsAsFile());
        }

        beginTest (u8 ("RE-DIG lädt genau dieses Video an dieselbe Stelle, ohne Discogs; Fehler lässt nichts liegen"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testHttp, [] (const juce::String&) { return df::HttpResult { 500, {} }; });   // darf nicht gefragt werden
            const auto target = df::RecordFetcher::getCacheDirectory().getChildFile (u8 ("iEYFVWqG0a1/Bob James – Heads.wav"));
            juce::String askedUrl;
            juce::File askedBase;
            testing::setHook (df::RecordFetcher::testDownload, [&] (const juce::String& url, const juce::File& outBase, const std::function<void (double)>& progress,
                                                   const std::function<bool()>&, juce::String&, bool&)
            {
                askedUrl = url;
                askedBase = outBase;
                progress (0.5);
                return writeTestWav (outBase);
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            fetcher.startRedownload ("iEYFVWqG0a1", target);
            expect (fetcher.getStatus().redownload && fetcher.getStatus().isBusy(), u8 ("sofort als RE-DIG sichtbar"));
            expect (fetcher.waitUntilIdle (10000));
            auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::done && st.redownload, st.message);
            expectEquals (st.file.getFullPathName(), target.getFullPathName());
            expect (target.existsAsFile());
            expectEquals (askedUrl, juce::String ("https://www.youtube.com/watch?v=iEYFVWqG0a1"));
            expectEquals (askedBase.getFullPathName(), target.withFileExtension ({}).getFullPathName());
            expectEquals (probe.readyCalls.load(), 1);
            expect (fetcher.getSeen().empty(), u8 ("keine Discogs-Suche"));

            // Fehlschlag (z. B. ohne yt-dlp): Meldung, keine Reste
            target.deleteFile();
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String& error, bool&)
            {
                outBase.withFileExtension ("wav.part").replaceWithText ("halb");
                error = df::missingToolError ({}, {}, false);
                return juce::File();
            });
            fetcher.startRedownload ("iEYFVWqG0a1", target);
            expect (fetcher.waitUntilIdle (10000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("Setup"), st.message);
            expect (target.getParentDirectory().findChildFiles (juce::File::findFiles, false).isEmpty(), u8 ("keine halben Reste"));
            expectEquals (probe.readyCalls.load(), 1);
        }

        beginTest (u8 ("Holen: Discogs → Download → Cache → onReady; zweites Mal aus dem Cache"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> downloads { 0 };
            testing::setHook (df::RecordFetcher::testDownload, [&] (const juce::String&, const juce::File& outBase, const std::function<void (double)>& progress,
                                                   const std::function<bool()>&, juce::String&, bool&)
            {
                ++downloads;
                for (int i = 0; i <= 4; ++i)
                    progress (i / 4.0);
                return writeTestWav (outBase);
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File& f, const dc::Release& rel)
                                       { probe.readyFile = f; probe.readyRelease = rel; ++probe.readyCalls; });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (10000));
            auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::done, st.message);
            expectEquals (probe.readyCalls.load(), 1);
            expect (probe.readyFile.existsAsFile() && probe.readyFile == st.file);
            expect (probe.readyFile.isAChildOf (df::RecordFetcher::getCacheDirectory()));
            expectEquals (probe.readyFile.getParentDirectory().getFileName(), juce::String (dc::youtubeId (st.release.chosen.url)));
            expect (probe.readyFile.getFileName().startsWith (u8 ("Bob James – Heads")), probe.readyFile.getFileName());
            expectEquals (st.progress, 1.0);
            expect (! st.fromCache && downloads == 1);
            expectEquals ((int) fetcher.getSeen().size(), 1);
            // Platten-Info mit Pixel-Cover liegt neben der Datei
            {
                const auto info = dig::readRecordInfo (probe.readyFile);
                expect (info.has_value(), u8 ("record.json fehlt"));
                if (info.has_value())
                {
                    expect (info->headline() == u8 ("Bob James – Heads / Live"), info->headline());
                    expect (info->details() == u8 ("1977 · US · Jazz-Funk"), info->details());
                    expect (info->discogsId == st.release.id && info->hasCover);
                    expectEquals ((int) info->cover[(size_t) (12 * dig::kCoverCells + 12)], dig::kCoverLevels - 1);
                    expectEquals ((int) info->cover[0], 0);
                }
                expectEquals (coverLoads.load(), 1);
            }

            // Gleiches Video liegt schon im Cache: kein Download (alle Videos der Fake-Platten vorab „geladen“,
            // mit Info + Cover von früher -> Cover wird nicht nochmal geladen, die Info aber aufgefrischt)
            for (const auto& id : { "501", "502", "503" })
                for (const auto& p : { "aaaaaaa", "bbbbbbb" })
                {
                    const auto d = df::RecordFetcher::getCacheDirectory().getChildFile (juce::String (p) + id);
                    if (! d.isDirectory())
                    {
                        d.createDirectory();
                        const auto wav = writeTestWav (d.getChildFile ("Cached"));
                        dig::RecordInfo old;
                        old.artist = "Alt";
                        old.title = "Alt";
                        old.coverUrl = (juce::String ("https://i.discogs.com/fake-") + id + ".jpg").toStdString();
                        old.hasCover = true;
                        old.cover.fill (2);
                        dig::writeRecordInfo (wav, old);
                    }
                }
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (10000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::done && st.fromCache, st.message);
            expect (downloads == 1 && probe.readyCalls == 2);
            expectEquals ((int) fetcher.getSeen().size(), 2, u8 ("zweite Platte ist eine andere"));
            expectEquals (st.generation, 2);
            {
                const auto info = dig::readRecordInfo (st.file);
                expect (info.has_value() && info->artist == "Bob James" && info->hasCover && info->cover[0] == 2);
                expectEquals (coverLoads.load(), 1, u8 ("Cover schon da: nicht nochmal laden"));
            }
        }

        beginTest (u8 ("Cover lässt sich nicht laden: Platte kommt trotzdem, Info ohne Cover"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testImage, [] (const juce::String&) { return juce::Image(); });
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            { return writeTestWav (outBase); });
            df::RecordFetcher fetcher (nullptr);
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (10000));
            const auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::done, st.message);
            const auto info = dig::readRecordInfo (st.file);
            expect (info.has_value() && ! info->hasCover && info->year == 1977);
        }

        beginTest (u8 ("geholte Datei nicht abspielbar -> nächstes Video; keins geht -> klare Meldung, nichts geliefert"));
        {
            ScopedFetchHooks hooks;
            // aaaaaaa-Videos liefern eine „.webm“, die niemand öffnen kann; bbbbbbb eine WAV
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String& url, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            {
                if (url.contains ("aaaaaaa"))
                {
                    const auto f = outBase.withFileExtension ("webm");
                    f.replaceWithText ("kein Audio");
                    return f;
                }
                return writeTestWav (outBase);
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            fetcher.setFileCheck ([&formats] (const juce::File& f)
            {
                return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (f)) != nullptr;
            });
            for (int run = 0; run < 2; ++run)
            {
                fetcher.start ({});
                expect (fetcher.waitUntilIdle (10000));
                const auto st = fetcher.getStatus();
                expect (st.state == df::Status::State::done, st.message);
                expect (st.file.hasFileExtension ("wav"), st.file.getFullPathName());
            }
            expectEquals (probe.readyCalls.load(), 2);
            for (const auto& d : df::RecordFetcher::getCacheDirectory().findChildFiles (juce::File::findDirectories, false))
                expect (! d.getFileName().startsWith ("aaaaaaa"), u8 ("unbrauchbare Datei bleibt nicht im Cache: ") + d.getFileName());

            // Nichts ist abspielbar: Fehler mit Grund, onReady nie (neuer Holer: alle drei Platten noch ungehört)
            df::RecordFetcher none ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            none.setFileCheck ([] (const juce::File&) { return false; });
            none.start ({});
            expect (none.waitUntilIdle (10000));
            const auto st = none.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("format not supported"), st.message);
            expectEquals (probe.readyCalls.load(), 2);
        }

        beginTest (u8 (".m4a nicht lesbar -> sofort Fehler nach genau einem Download"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> downloads { 0 };
            testing::setHook (df::RecordFetcher::testDownload, [&downloads] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                            const std::function<bool()>&, juce::String&, bool&)
            {
                ++downloads;
                const auto f = outBase.withFileExtension ("m4a");
                f.replaceWithText ("kein lesbares Audio");
                return f;
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            fetcher.setFileCheck ([] (const juce::File&) { return false; });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (10000));
            const auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("format not supported (.m4a)"), st.message);
            expectEquals (downloads.load(), 1);
            expectEquals (probe.readyCalls.load(), 0);
            expect (df::RecordFetcher::getCacheDirectory().findChildFiles (juce::File::findFiles, true).isEmpty(),
                    u8 ("abgelehnte Datei bleibt nicht im Cache"));
        }

        beginTest (u8 ("mit ffmpeg kommt FLAC statt .m4a – kein Abbruch; alte .m4a im Cache wird neu geladen"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> downloads { 0 };
            testing::setHook (df::RecordFetcher::testDownload, [&downloads] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                            const std::function<bool()>&, juce::String&, bool&)
            {
                ++downloads;
                return writeTestFlac (outBase);
            });
            // Alte, nicht lesbare .m4a (von vor ffmpeg) in jedem möglichen Platten-Ordner
            for (const auto* prefix : { "aaaaaaa", "bbbbbbb" })
                for (int id = 501; id <= 503; ++id)
                {
                    const auto d = df::RecordFetcher::getCacheDirectory().getChildFile (prefix + juce::String (id));
                    d.createDirectory();
                    d.getChildFile (u8 ("Bob James – Heads.m4a")).replaceWithText ("kein lesbares Audio");
                }
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::atomic<int> rejectedM4a { 0 };
            fetcher.setFileCheck ([&] (const juce::File& f)
            {
                if (f.hasFileExtension ("m4a"))
                {
                    ++rejectedM4a;
                    return false;   // wie Windows: kein M4A-Leser
                }
                return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (f)) != nullptr;
            });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (scaledTimeoutMs (10000)));
            auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::done, st.message);
            expect (st.file.hasFileExtension ("flac"), st.file.getFullPathName());
            expect (! st.fromCache);
            expectEquals (downloads.load(), 1);
            expectEquals (rejectedM4a.load(), 1, u8 ("die alte .m4a wurde geprüft und verworfen"));
            expectEquals (probe.readyCalls.load(), 1);
            expect (st.file.getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.m4a").isEmpty(),
                    u8 ("alte .m4a ist weg"));
        }

        beginTest (u8 ("Ordner mit .m4a + halber .flac ist kein Cache-Treffer; Prüfung verlangt Samples"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> downloads { 0 };
            testing::setHook (df::RecordFetcher::testDownload, [&downloads] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                            const std::function<bool()>&, juce::String&, bool&)
            {
                ++downloads;
                return writeTestFlac (outBase);
            });
            // Rest einer abgebrochenen Umwandlung: .m4a + (lesbare) .flac in jedem möglichen Platten-Ordner
            for (const auto* prefix : { "aaaaaaa", "bbbbbbb" })
                for (int id = 501; id <= 503; ++id)
                {
                    const auto d = df::RecordFetcher::getCacheDirectory().getChildFile (prefix + juce::String (id));
                    d.createDirectory();
                    d.getChildFile (u8 ("Bob James – Heads.m4a")).replaceWithText ("Original");
                    writeTestFlac (d.getChildFile (u8 ("Bob James – Heads")));
                }
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            fetcher.setFileCheck ([&formats] (const juce::File& f) { return dig::canOpenAudio (f, formats); });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (scaledTimeoutMs (10000)));
            const auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::done, st.message);
            expect (! st.fromCache, u8 ("halbe Umwandlung zählt nicht als Cache-Treffer"));
            expectEquals (downloads.load(), 1);
            const auto left = st.file.getParentDirectory().findChildFiles (juce::File::findFiles, false, "*.m4a;*.flac");
            expect (left.size() == 1 && left[0] == st.file, u8 ("nur noch die frische Datei im Ordner"));

            // fileCheck: lesbar, aber ohne Samples (STREAMINFO einer abgebrochenen FLAC) → nein
            testing::TempDir tmp;
            const auto empty = tmp.dir.getChildFile ("leer.wav");
            testing::writeWav (empty, 44100.0, 0, 2, [] (int, int) { return 0.0f; });
            expect (! dig::canOpenAudio (empty, formats), u8 ("0 Samples gelten nicht als abspielbar"));
            expect (dig::canOpenAudio (writeTestFlac (tmp.dir.getChildFile ("voll")), formats));
            expect (! dig::canOpenAudio (tmp.dir.getChildFile ("gibtsnicht.flac"), formats));
        }

        beginTest (u8 ("Video nicht verfügbar: nächstes Video; Bot-Schutz: Fehler ohne Laden"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String& url, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String& error, bool& skippable)
            {
                if (url.contains ("aaaaaaa"))
                {
                    error = u8 ("Video nicht verfügbar");
                    skippable = true;
                    return juce::File();
                }
                return writeTestWav (outBase);
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            for (int run = 0; run < 2; ++run)   // Startvideo ist zufällig: zweimal, damit „aaaaaaa zuerst“ sicher vorkommt
            {
                fetcher.start ({});
                expect (fetcher.waitUntilIdle (10000));
                const auto st = fetcher.getStatus();
                expect (st.state == df::Status::State::done, st.message);
                expect (st.release.chosen.url.find ("bbbbbbb") != std::string::npos);
            }
            expectEquals (probe.readyCalls.load(), 2);
            for (const auto& d : df::RecordFetcher::getCacheDirectory().findChildFiles (juce::File::findDirectories, false))
                expect (! d.getFileName().startsWith ("aaaaaaa"), u8 ("kein Rest vom gescheiterten Download: ") + d.getFileName());

            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String& error, bool& skippable)
            {
                error = "Bot-Schutz";
                skippable = false;
                return juce::File();
            });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (10000));
            const auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message == "Bot-Schutz", st.message);
            expectEquals (probe.readyCalls.load(), 2);
        }

        beginTest (u8 ("Abbruch mitten im Download: sofort, kein Laden, keine Reste; Neustart zählt weiter"));
        {
            ScopedFetchHooks hooks;
            std::atomic<bool> inDownload { false };
            testing::setHook (df::RecordFetcher::testDownload, [&] (const juce::String&, const juce::File& outBase, const std::function<void (double)>& progress,
                                                   const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                outBase.getSiblingFile ("teil.part").replaceWithText ("halb");
                inDownload = true;
                progress (0.3);
                while (! shouldStop())
                    juce::Thread::sleep (2);
                return juce::File();
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            fetcher.start ({});
            for (int i = 0; i < 2000 && ! inDownload; ++i)
                juce::Thread::sleep (2);
            expect (inDownload.load());
            auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::downloading && std::abs (st.progress - 0.3) < 1e-9);
            expectEquals (juce::String (st.release.artist), juce::String ("Bob James"), u8 ("Platte schon während des Downloads bekannt"));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            fetcher.cancel();
            expect (fetcher.waitUntilIdle (2000));
            expect (juce::Time::getMillisecondCounterHiRes() - t0 < scaledTimeoutMs (500), u8 ("Abbruch dauert nicht"));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::cancelled);
            expectEquals (probe.readyCalls.load(), 0);
            expectEquals ((int) df::RecordFetcher::getCacheDirectory().findChildFiles (juce::File::findFilesAndDirectories, true).size(), 0);

            inDownload = false;
            fetcher.start ({});
            for (int i = 0; i < 2000 && ! inDownload; ++i)
                juce::Thread::sleep (2);
            expectEquals (fetcher.getStatus().generation, 2);
            fetcher.start ({});   // Neustart während des Downloads
            expectEquals (fetcher.getStatus().generation, 3);
            fetcher.cancel();
            expect (fetcher.waitUntilIdle (2000));
        }

        beginTest (u8 ("Ohne Token: klare Meldung; Discogs-Fehler kommt durch; Server-Schluckauf wird wiederholt"));
        {
            ScopedFetchHooks hooks;
            testing::clearHook (df::RecordFetcher::testHttp);
            df::RecordFetcher::tokenFile = hooks.tempDir.getFile().getChildFile ("kein-token");
            df::RecordFetcher fetcher ([] (const juce::File&, const dc::Release&) {});
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (5000));
            auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("Setup"), st.message);

            testing::setHook (df::RecordFetcher::testHttp, [] (const juce::String&) { return df::HttpResult { 401, "{}" }; });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (5000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("token"), st.message);

            // Server-Schluckauf: zweimal 500, dann klappt es -> geholt; dauerhaft 500 -> nach 3 Versuchen Fehler
            std::atomic<int> calls { 0 };
            testing::setHook (df::RecordFetcher::testHttp, [&calls] (const juce::String& path)
            {
                return ++calls <= 2 ? df::HttpResult { 500, "" } : fakeDiscogs (path);
            });
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&) { return writeTestWav (outBase); });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (5000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::done, st.message);

            calls = 0;
            testing::setHook (df::RecordFetcher::testHttp, [&calls] (const juce::String&) { ++calls; return df::HttpResult { 503, "" }; });
            fetcher.start ({});
            expect (fetcher.waitUntilIdle (5000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("503"), st.message);
            expectEquals (calls.load(), 3);
        }

        beginTest (u8 ("Kombination ohne Treffer: bei mehreren Ländern/Styles noch zwei andere Versuche, sonst sofort Meldung"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> searches { 0 };
            testing::setHook (df::RecordFetcher::testHttp, [&searches] (const juce::String& path)
            {
                if (path.startsWith ("/database/search"))
                {
                    ++searches;
                    return df::HttpResult { 200, R"({"pagination":{"items":0},"results":[]})" };
                }
                return fakeDiscogs (path);
            });
            df::RecordFetcher fetcher ([] (const juce::File&, const dc::Release&) {});
            dc::Filter one;
            one.countries = { "Ethiopia" };
            one.yearFrom = one.yearTo = 1972;
            fetcher.start (one);
            expect (fetcher.waitUntilIdle (5000));
            auto st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("No record fits"), st.message);
            expectEquals (searches.load(), 1, u8 ("eine Kombination: kein zweiter Versuch"));

            searches = 0;
            dc::Filter two = one;
            two.countries = { "Ethiopia", "Ghana" };
            fetcher.start (two);
            expect (fetcher.waitUntilIdle (5000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::error && st.message.contains ("No record fits"), st.message);
            expectEquals (searches.load(), 3, u8 ("drei Kombinationen probiert"));

            // Netzfehler werden nicht als „nichts gefunden“ wiederholt
            searches = 0;
            testing::setHook (df::RecordFetcher::testHttp, [&searches] (const juce::String&) { ++searches; return df::HttpResult { 401, "{}" }; });
            fetcher.start (two);
            expect (fetcher.waitUntilIdle (5000));
            expectEquals (searches.load(), 1);
        }

        beginTest (u8 ("Katalog zählen (6.7): wartet kurz, zählt je Kombination, merkt sich Gezähltes, Obergrenze, Fehler"));
        {
            ScopedFetchHooks hooks;
            const int oldDebounce = df::CatalogCounter::debounceMs, oldGap = df::CatalogCounter::requestGapMs,
                      oldMax = df::CatalogCounter::maxRequests;
            df::CatalogCounter::debounceMs = 60;
            df::CatalogCounter::requestGapMs = 0;
            std::atomic<int> status { 200 };
            testing::setHook (df::RecordFetcher::testHttp, [&status] (const juce::String& path)
            {
                // Trefferzahl = Jahr / 10 (oder 5 ohne Jahr); „Nowhere“ = 0
                const juce::URL url ("https://api.discogs.com" + path);
                const auto names = url.getParameterNames();
                const auto values = url.getParameterValues();
                const auto get = [&] (const char* k) { const int i = names.indexOf (k); return i >= 0 ? values[i] : juce::String(); };
                int n = get ("year").isEmpty() ? 5 : get ("year").getIntValue() / 10;
                if (get ("country") == "Nowhere")
                    n = 0;
                return df::HttpResult { status.load(), "{\"pagination\":{\"items\":" + juce::String (n) + "},\"results\":[]}" };
            });
            {
                df::CatalogCounter counter;
                std::vector<dc::CountQuery> queries {
                    { dc::countPath ("Vinyl", "Japan", { "Jazz", "", "" }, { 1970, 1979 }), 0, true },
                    { dc::countPath ("Vinyl", "Japan", { "Funk / Soul", "", "" }, { 1970, 1979 }), 1, true },
                    { dc::countPath ("Vinyl", "Brazil", { "Jazz", "", "" }, { 1980, 1989 }), 2, true } };
                const int gen = counter.request (queries);
                expect (counter.getResult().state == df::CountResult::State::counting);
                expect (counter.waitUntilIdle (5000));
                auto r = counter.getResult();
                expect (r.state == df::CountResult::State::done && r.generation == gen);
                expectEquals ((int) r.total, 197 + 197 + 198);
                expect (! r.partial);
                expectEquals (counter.getRequestsSent(), 3);

                // gleiche Kombinationen nochmal: aus dem Gedächtnis, keine Abfrage
                counter.request (queries);
                expect (counter.waitUntilIdle (5000));
                expectEquals (counter.getRequestsSent(), 3);
                expectEquals ((int) counter.getResult().total, 592);

                // schnell hintereinander: nur die letzte Auswahl wird gezählt (wartet, bis es stillsteht)
                std::vector<dc::CountQuery> a { { dc::countPath ("Vinyl", "Ghana", {}, {}), 0, true } };
                std::vector<dc::CountQuery> b { { dc::countPath ("Vinyl", "Peru", {}, {}), 0, true } };
                counter.request (a);
                counter.request (b);
                const int last = counter.request (b);
                expect (counter.waitUntilIdle (5000));
                expectEquals (counter.getResult().generation, last);
                expectEquals (counter.getRequestsSent(), 4, u8 ("Ghana nie gefragt"));

                // keine passende Platte
                counter.request ({ { dc::countPath ("Vinyl", "Nowhere", {}, {}), 0, true } });
                expect (counter.waitUntilIdle (5000));
                r = counter.getResult();
                expect (r.state == df::CountResult::State::done && r.total == 0 && ! r.partial);

                // Obergrenze: mehr neue Kombinationen als erlaubt -> Untergrenze
                df::CatalogCounter::maxRequests = 2;
                std::vector<dc::CountQuery> many;
                for (int y = 1950; y < 1955; ++y)
                    many.push_back ({ dc::countPath ("Vinyl", "Chile", {}, { y, y }), y, true });
                counter.request (many);
                expect (counter.waitUntilIdle (5000));
                r = counter.getResult();
                expect (r.state == df::CountResult::State::done && r.partial);
                expectEquals ((int) r.total, 195 + 195);
                df::CatalogCounter::maxRequests = oldMax;

                // Fehler (Token abgelehnt): klare Meldung, nichts gemerkt
                status = 401;
                counter.request ({ { dc::countPath ("Vinyl", "Mali", {}, {}), 0, true } });
                expect (counter.waitUntilIdle (5000));
                r = counter.getResult();
                expect (r.state == df::CountResult::State::error && r.message.isNotEmpty(), r.message);
                status = 200;
                counter.request ({ { dc::countPath ("Vinyl", "Mali", {}, {}), 0, true } });
                expect (counter.waitUntilIdle (5000));
                expect (counter.getResult().state == df::CountResult::State::done && counter.getResult().total == 5);
            }
            df::CatalogCounter::debounceMs = oldDebounce;
            df::CatalogCounter::requestGapMs = oldGap;
            df::CatalogCounter::maxRequests = oldMax;
        }

        beginTest (u8 ("start() während einer hängenden Discogs-Abfrage kehrt sofort zurück, "
                       "Ergebnis gehört zum neuen Start"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> calls { 0 };
            std::atomic<bool> blocking { false };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String& path)
            {
                if (++calls == 1)
                {
                    blocking = true;
                    juce::Thread::sleep (1500);   // nicht unterbrechbar (wie eine echte HTTP-Abfrage)
                }
                return fakeDiscogs (path);
            });
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            {
                return writeTestWav (outBase);
            });
            Probe probe;
            df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            fetcher.start ({});
            for (int i = 0; i < 2000 && ! blocking; ++i)
                juce::Thread::sleep (2);
            expect (blocking.load());

            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            fetcher.start ({});
            const auto took = juce::Time::getMillisecondCounterHiRes() - t0;
            expect (took < scaledTimeoutMs (50), u8 ("start blockiert ") + juce::String (took, 1) + " ms");
            auto st = fetcher.getStatus();
            expectEquals (st.generation, 2);
            expect (st.state == df::Status::State::searching, u8 ("zeigt sofort den neuen Start"));

            expect (fetcher.waitUntilIdle (20000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::done, st.message);
            expectEquals (st.generation, 2, u8 ("der alte Lauf überschreibt den neuen Status nicht"));
            expectEquals (probe.readyCalls.load(), 1, u8 ("nur der neue Lauf liefert"));

            // Dreimal kurz hintereinander: alle kehren sofort zurück, nur der letzte liefert
            calls = 0;
            blocking = false;
            fetcher.start ({});
            for (int i = 0; i < 2000 && ! blocking; ++i)
                juce::Thread::sleep (2);
            const auto t1 = juce::Time::getMillisecondCounterHiRes();
            fetcher.start ({});
            fetcher.start ({});
            expect (juce::Time::getMillisecondCounterHiRes() - t1 < scaledTimeoutMs (50));
            expect (fetcher.waitUntilIdle (20000));
            st = fetcher.getStatus();
            expect (st.state == df::Status::State::done && st.generation == 5, st.message);
            expectEquals (probe.readyCalls.load(), 2);

            // Abbruch nach dem Neustart: der neueste Lauf hört auf
            calls = 0;
            blocking = false;
            fetcher.start ({});
            for (int i = 0; i < 2000 && ! blocking; ++i)
                juce::Thread::sleep (2);
            fetcher.cancel();
            expect (fetcher.waitUntilIdle (20000));
            expect (fetcher.getStatus().state == df::Status::State::cancelled);
            expectEquals (probe.readyCalls.load(), 2);
        }

        beginTest (u8 ("Schließen während einer hängenden Discogs-Abfrage bricht sie ab, statt zu warten"));
        {
            ScopedFetchHooks hooks;
            juce::WaitableEvent inRequest, aborted;
            std::atomic<int> aborts { 0 };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String& path)
            {
                inRequest.signal();
                if (! aborted.wait (scaledTimeoutMs (30000)))   // hängt wie eine echte Abfrage ohne Antwort
                    return fakeDiscogs (path);
                return df::HttpResult {};                        // abgebrochen: wie „keine Verbindung“
            });
            testing::setHook (df::RecordFetcher::testHttpAbort, [&] { ++aborts; aborted.signal(); });
            Probe probe;
            auto fetcher = std::make_unique<df::RecordFetcher> ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
            fetcher->start ({});
            expect (inRequest.wait (scaledTimeoutMs (10000)), u8 ("Abfrage läuft"));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            fetcher.reset();   // Hol-Thread ist danach sicher beendet (stopThread ohne Zeitgrenze, nie killThread)
            const auto took = juce::Time::getMillisecondCounterHiRes() - t0;
            expect (took < scaledTimeoutMs (1000), u8 ("Destruktor wartet ") + juce::String (took, 1) + " ms");
            expectEquals (aborts.load(), 1, u8 ("laufende Abfrage abgebrochen"));
            expectEquals (probe.readyCalls.load(), 0);

            // Ohne laufende Abfrage: kein Abbruch-Aufruf, Destruktor ebenfalls sofort
            aborts = 0;
            fetcher = std::make_unique<df::RecordFetcher> (nullptr);
            fetcher.reset();
            expectEquals (aborts.load(), 0);

            // Canceller allein: nach cancel() kehrt jede neue Abfrage sofort zurück, ohne testHttp zu rufen
            df::HttpCanceller canceller;
            canceller.cancel();
            std::atomic<int> httpCalls { 0 };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String& path) { ++httpCalls; return fakeDiscogs (path); });
            const auto r = df::discogsGet ("/database/search", "t", &canceller);
            expectEquals (r.status, 0);
            expectEquals (httpCalls.load(), 0);
        }

        beginTest (u8 ("Schließen während einer hängenden Katalog-Zählung bricht sie ab, statt zu warten"));
        {
            ScopedFetchHooks hooks;
            const int oldDebounce = df::CatalogCounter::debounceMs;
            df::CatalogCounter::debounceMs = 0;
            juce::WaitableEvent inRequest, aborted;
            std::atomic<int> aborts { 0 };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String&)
            {
                inRequest.signal();
                if (! aborted.wait (scaledTimeoutMs (30000)))   // hängt wie eine echte Abfrage ohne Antwort
                    return df::HttpResult { 200, "{\"pagination\":{\"items\":5},\"results\":[]}" };
                return df::HttpResult {};                        // abgebrochen: wie „keine Verbindung“
            });
            testing::setHook (df::RecordFetcher::testHttpAbort, [&] { ++aborts; aborted.signal(); });
            auto counter = std::make_unique<df::CatalogCounter>();
            counter->request ({ { dc::countPath ("Vinyl", "Japan", {}, {}), 0, true } });
            expect (inRequest.wait (scaledTimeoutMs (10000)), u8 ("Zählung läuft"));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            counter.reset();   // Zähl-Thread ist danach sicher beendet (stopThread ohne Zeitgrenze, nie killThread)
            const auto took = juce::Time::getMillisecondCounterHiRes() - t0;
            expect (took < scaledTimeoutMs (1000), u8 ("Destruktor wartet ") + juce::String (took, 1) + " ms");
            expectEquals (aborts.load(), 1, u8 ("laufende Abfrage abgebrochen"));

            // Ohne laufende Abfrage: kein Abbruch-Aufruf
            aborts = 0;
            counter = std::make_unique<df::CatalogCounter>();
            counter.reset();
            expectEquals (aborts.load(), 0);
            df::CatalogCounter::debounceMs = oldDebounce;
        }

        beginTest (u8 ("start() genau dann, wenn der Hol-Thread „nichts Neues“ festgestellt hat – "
                       "der Auftrag geht nicht verloren"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            {
                return writeTestWav (outBase);
            });
            // Der Hook hält den Hol-Thread genau im Fenster zwischen „nichts Neues“ und dem Einschlafen fest
            std::atomic<bool> armed { true };
            juce::WaitableEvent reached, proceed;
            const std::function<void()> beforeIdleWait = [&]
            {
                if (armed.exchange (false))
                {
                    reached.signal();
                    proceed.wait (scaledTimeoutMs (10000));
                }
            };
            df::RecordFetcher::testBeforeIdleWait = &beforeIdleWait;
            Probe probe;
            {
                df::RecordFetcher fetcher ([&] (const juce::File&, const dc::Release&) { ++probe.readyCalls; });
                fetcher.start ({});
                expect (reached.wait (scaledTimeoutMs (10000)), u8 ("Hol-Thread erreicht das Fenster"));
                expect (fetcher.getStatus().state == df::Status::State::done);
                fetcher.start ({});   // genau jetzt: der Hol-Thread hat „nichts Neues“ gesehen, schläft aber noch nicht
                proceed.signal();
                expect (fetcher.waitUntilIdle (scaledTimeoutMs (10000)));
                const auto st = fetcher.getStatus();
                expect (st.state == df::Status::State::done, u8 ("Status: ") + juce::String ((int) st.state) + " " + st.message);
                expectEquals (st.generation, 2);
                expectEquals (probe.readyCalls.load(), 2, u8 ("der zweite Auftrag wurde bearbeitet"));
            }
            df::RecordFetcher::testBeforeIdleWait = nullptr;
        }

        beginTest (u8 ("viele start() in schneller Folge – am Ende immer ein Ergebnis, nie „searching“"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            {
                return writeTestWav (outBase);
            });
            df::RecordFetcher fetcher (nullptr);
            int stuck = 0, wrongGeneration = 0;
            // a) start() direkt, nachdem ein Lauf fertig ist (das Fenster aus F1), 60 Mal
            for (int i = 0; i < 60; ++i)
            {
                fetcher.start ({});
                for (int t = 0; t < scaledTimeoutMs (5000) && fetcher.getStatus().isBusy(); ++t)
                    juce::Thread::sleep (1);
                if (fetcher.getStatus().isBusy())
                    ++stuck;
            }
            // b) Salven ohne Pause, jeweils danach warten
            for (int burst = 0; burst < 20; ++burst)
            {
                for (int i = 0; i < 10; ++i)
                    fetcher.start ({});
                const auto gen = fetcher.getStatus().generation;
                if (! fetcher.waitUntilIdle (scaledTimeoutMs (10000)))
                    ++stuck;
                const auto st = fetcher.getStatus();
                if (st.isBusy())
                    ++stuck;
                if (st.generation != gen)
                    ++wrongGeneration;
            }
            expectEquals (stuck, 0, u8 ("kein Auftrag bleibt in „searching“ hängen"));
            expectEquals (wrongGeneration, 0);
            expectEquals (fetcher.getStatus().generation, 60 + 20 * 10);
        }

        beginTest (u8 ("Wiederholungspause nach 5xx wird durch ein früheres notify() nicht verkürzt"));
        {
            ScopedFetchHooks hooks;
            df::RecordFetcher::retryPauseMs = 150;
            std::atomic<int> calls { 0 };
            std::atomic<double> firstAt { 0.0 }, secondAt { 0.0 };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String& path) -> df::HttpResult
            {
                const auto n = ++calls;
                if (n == 1)
                {
                    firstAt = juce::Time::getMillisecondCounterHiRes();
                    return { 503, {} };
                }
                if (n == 2)
                    secondAt = juce::Time::getMillisecondCounterHiRes();
                return fakeDiscogs (path);
            });
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            {
                return writeTestWav (outBase);
            });
            df::RecordFetcher fetcher (nullptr);
            fetcher.start ({});   // start() signalisiert den Hol-Thread – das Signal steht noch, wenn die Pause beginnt
            expect (fetcher.waitUntilIdle (scaledTimeoutMs (10000)));
            expect (fetcher.getStatus().state == df::Status::State::done, fetcher.getStatus().message);
            const auto pause = secondAt.load() - firstAt.load();
            expect (pause >= 140.0, u8 ("Pause nur ") + juce::String (pause, 1) + " ms");
        }

        beginTest (u8 ("Zerstören mitten im Holen hängt nicht"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                while (! shouldStop())
                    juce::Thread::sleep (2);
                return juce::File();
            });
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            {
                df::RecordFetcher fetcher ([] (const juce::File&, const dc::Release&) {});
                fetcher.start ({});
                juce::Thread::sleep (30);
            }
            expect (juce::Time::getMillisecondCounterHiRes() - t0 < scaledTimeoutMs (1000));
        }
    }
};

static FetchTests fetchTests;

// NEXT RECORD im Plugin: Prozessor lädt die geholte Platte, Oberfläche zeigt Graben / STOP / Fehler
class FetchPluginTests final : public juce::UnitTest
{
public:
    FetchPluginTests() : juce::UnitTest ("Fetch im Plugin", "DIG") {}

    // pollDig wie der Timer, bis die geholte Platte geladen wird
    static bool pollUntilLoading (DigAudioProcessor& p, int timeoutMs)
    {
        for (int i = 0; i < timeoutMs / 2; ++i)
        {
            if (p.pollDig())
                return true;
            juce::Thread::sleep (2);
        }
        return false;
    }

    // Bis das stille Vorladen fertig ist (oder gescheitert); pollDig nimmt das Ergebnis wie der Timer an
    static bool waitForPreload (DigAudioProcessor& p)
    {
        for (int i = 0; i < 5000; ++i)
        {
            if (! p.isPreloading())
            {
                p.pollDig();
                return true;
            }
            juce::Thread::sleep (2);
        }
        return false;
    }

    static void waitFor (DigAudioProcessor& p, df::Status::State state)
    {
        for (int i = 0; i < 3000 && p.getDigStatus().state != state; ++i)
            juce::Thread::sleep (2);
    }

    void runTest() override
    {
        beginTest (u8 ("NEXT RECORD lädt die geholte Platte; alte spielt weiter, bis sie da ist"));
        {
            ScopedFetchHooks hooks;
            std::atomic<bool> release { false };
            testing::setHook (df::RecordFetcher::testDownload, [&release] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                          const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                while (! release && ! shouldStop())
                    juce::Thread::sleep (2);
                return writeTestWav (outBase);
            });
            testing::TempDir tmp;
            const auto old = tmp.file ("alt.wav");
            testing::writeLevelWav (old, 44100.0, 22050);

            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.prepareToPlay (44100.0, 512);
            processor.loadFile (old);
            expect (processor.waitForLoadToFinish (10000));
            expect (processor.getDigStatus().state == df::Status::State::idle);
            expect (! processor.pollDig());

            processor.digNextRecord();
            waitFor (processor, df::Status::State::downloading);
            expect (processor.getDigStatus().state == df::Status::State::downloading);
            expect (! processor.pollDig());
            expectEquals (processor.getRecordStatus().path, old.getFullPathName(), u8 ("alte Platte bleibt, solange geholt wird"));
            {
                std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
                auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
                expect (editor != nullptr);
                if (editor != nullptr)
                {
                    editor->refreshFromProcessor();
                    expect (! editor->getOverview().isDigging(), u8 ("mit Platte: Wellenform bleibt, keine Schaufel"));
                    expect (editor->getDigStatusText().contains (u8 ("Downloading from YouTube")), editor->getDigStatusText());
                }
            }

            release = true;
            expect (pollUntilLoading (processor, 10000));
            expect (! processor.pollDig(), u8 ("dieselbe Platte wird nur einmal geladen"));
            expect (processor.waitForLoadToFinish (10000));
            const auto st = processor.getRecordStatus();
            expect (st.state == RecordStatus::State::ready, st.error);
            expect (st.fileName.startsWith (u8 ("Bob James – Heads")), st.fileName);
            expect (juce::File (st.path).isAChildOf (df::RecordFetcher::getCacheDirectory()));
        }

        beginTest (u8 ("STOP bricht ab: nichts wird geladen; Oberfläche zeigt GRABE / STOP / Fehler"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>& progress,
                                                  const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                progress (0.5);
                while (! shouldStop())
                    juce::Thread::sleep (2);
                return juce::File();
            });
            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            auto& next = editor->getNextButton();
            expectEquals (next.getButtonText(), juce::String ("NEXT RECORD"));
            expect (next.isEnabled() && next.isVisible() && next.getWidth() >= 100, juce::String (next.getWidth()));
            expect (! next.getBounds().intersects (editor->getKeepButton().getBounds()));

            next.onClick();   // NEXT RECORD
            waitFor (processor, df::Status::State::downloading);
            editor->refreshFromProcessor();
            expectEquals (next.getButtonText(), juce::String ("STOP"));
            expect (editor->getDigStatusText().contains (u8 ("Downloading from YouTube · Bob James – Heads")), editor->getDigStatusText());
            expect (editor->getOverview().isDigging(), u8 ("leeres Display zeigt die grabende Schaufel"));

            next.onClick();   // STOP
            waitFor (processor, df::Status::State::cancelled);
            editor->refreshFromProcessor();
            expectEquals (next.getButtonText(), juce::String ("NEXT RECORD"));
            expect (editor->getDigStatusText().isEmpty());
            expect (! editor->getOverview().isDigging());
            expect (! processor.pollDig());
            expect (processor.getRecordStatus().state == RecordStatus::State::empty);

            // Fehler bleibt stehen, bis eine andere Platte geladen ist
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String& error, bool& skippable)
            {
                error = df::explainYtDlpError ("ERROR: Sign in to confirm you're not a bot", skippable);
                return juce::File();
            });
            next.onClick();
            waitFor (processor, df::Status::State::error);
            editor->refreshFromProcessor();
            expect (editor->getDigStatusText().contains ("bot protection"), editor->getDigStatusText());
            editor->refreshFromProcessor();
            expect (editor->getDigStatusText().contains ("bot protection"));
            testing::TempDir tmp;
            const auto other = tmp.file ("andere.wav");
            testing::writeLevelWav (other, 44100.0, 22050);
            processor.loadFile (other);
            expect (processor.waitForLoadToFinish (10000));
            editor->refreshFromProcessor();
            expect (editor->getDigStatusText().isEmpty(), editor->getDigStatusText());
        }

        beginTest (u8 ("Verlauf: ◀ lädt sofort die vorige, NEXT RECORD erst vorwärts, dann graben; Info + Cover"));
        {
            ScopedFetchHooks hooks;
            // 20 verschiedene Platten (IDs 601–620), jede mit eigenem Titel
            testing::setHook (df::RecordFetcher::testHttp, [] (const juce::String& path)
            {
                if (path.startsWith ("/database/search"))
                {
                    juce::String hits;
                    for (int id = 601; id <= 620; ++id)
                        hits << (hits.isEmpty() ? "" : ",") << "{\"id\":" << id << ",\"community\":{\"have\":10,\"want\":1}}";
                    return df::HttpResult { 200, "{\"pagination\":{\"items\":20},\"results\":[" + hits + "]}" };
                }
                const auto id = path.fromLastOccurrenceOf ("/", false, false);
                return df::HttpResult { 200, "{\"id\":" + id + ",\"title\":\"Platte " + id + "\",\"year\":1975,\"country\":\"Japan\","
                                             "\"uri\":\"https://www.discogs.com/release/" + id + "-Band-Platte\","
                                             "\"genres\":[\"Jazz\"],\"artists\":[{\"name\":\"Band\"}],"
                                             "\"images\":[{\"type\":\"primary\",\"uri\":\"https://i.discogs.com/p" + id + ".jpg\"}],"
                                             "\"videos\":[{\"uri\":\"https://www.youtube.com/watch?v=vvvvvvv" + id + "\",\"duration\":200}]}" };
            });
            std::atomic<int> downloads { 0 };
            std::atomic<bool> hang { false };
            testing::setHook (df::RecordFetcher::testDownload, [&] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                   const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                ++downloads;
                while (hang && ! shouldStop())
                    juce::Thread::sleep (2);
                return shouldStop() ? juce::File() : writeTestWav (outBase);
            });

            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.setDigPreloadEnabled (false);   // Verlauf allein; Vorladen prüft der nächste Test
            processor.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            // Laden fertig + Audio-Thread übernimmt (sonst läuft die Übergabe-Warteschlange nach 7 Platten voll)
            const auto finish = [&processor]
            {
                const bool ok = processor.waitForLoadToFinish (10000);
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                processor.processBlock (buffer, midi);
                processor.collectGarbage();
                return ok;
            };
            auto& back = editor->getBackButton();
            editor->refreshFromProcessor();
            // ohne Discogs-Platte keine Links
            expect (! editor->getRecordLink().isVisible() && ! editor->getDiscogsCredit().isVisible());
            auto& forward = editor->getForwardButton();
            expect (back.isVisible() && ! back.isEnabled(), u8 ("ohne Verlauf: ◀ aus"));
            expect (forward.isVisible() && ! forward.isEnabled(), u8 ("ohne Verlauf: ▶ aus"));
            expect (! back.getBounds().intersects (forward.getBounds()) && back.getX() < forward.getX());
            expect (back.getWidth() >= 20 && back.getHeight() >= 20, u8 ("Klickfläche groß genug"));
            // ◀ ▶ sitzen im Display (Board 03 Nr. 7: bei der Platten-Info), nicht bei den Tasten der Holen-Zeile
            const auto layout = dig::ui::computeLayout (editor->getContentPane().getLocalBounds());
            for (auto* b : { &back, &forward })
            {
                expect (! b->getBounds().intersects (editor->getKeepButton().getBounds())
                        && ! b->getBounds().intersects (editor->getNextButton().getBounds()));
                expect (layout.display.contains (b->getBounds()), u8 ("◀ ▶ im Display"));
            }
            // U2a: NEXT RECORD in der Kopfzeile direkt rechts neben der Filterleiste: ☆ · NEXT RECORD · LOAD …
            {
                const auto& next = editor->getNextButton();
                const auto& filter = editor->getFilterBar();
                const auto nextBody = next.getBounds().withTrimmedTop (DigLookAndFeel::kLedSpace);
                expect (next.getBottom() <= layout.display.getY() && layout.top.contains (next.getBounds()), u8 ("NEXT in der Kopfzeile"));
                expect (next.getX() > filter.getRight() && next.getX() - filter.getRight() <= 60, u8 ("NEXT gleich neben dem Filter"));
                expectEquals (nextBody.getCentreY(), filter.getBounds().getCentreY(), u8 ("gleiche Mitte wie die Filterleiste"));
                expect (nextBody.getWidth() >= 180 && nextBody.getHeight() >= 32, nextBody.toString());
                const auto keep = editor->getKeepButton().getBounds();
                auto& load = editor->getLoadButton();
                expect (keep.getRight() <= next.getX() && filter.getRight() <= keep.getX(), u8 ("☆ zwischen Filter und NEXT"));
                expect (load.getX() >= next.getRight() && load.getRight() <= editor->getCrateButton().getX(), u8 ("LOAD rechts von NEXT"));
                for (auto* c : std::initializer_list<const juce::Component*> { &filter, &editor->getKeepButton(), &load,
                                                                             &editor->getCrateButton() })
                    expect (! next.getBounds().intersects (c->getBounds()));
                expect (! keep.intersects (load.getBounds()) && ! keep.intersects (filter.getBounds()));
            }
            expect (! processor.digForward());
            expect (! processor.digBack());

            const auto digOne = [&]
            {
                processor.digNextRecord();
                const bool started = pollUntilLoading (processor, 10000);
                const bool loaded = finish();
                editor->refreshFromProcessor();
                return started && loaded;
            };
            std::vector<juce::String> paths;
            for (int i = 0; i < 3; ++i)
            {
                expect (digOne());
                paths.push_back (processor.getRecordStatus().path);
            }
            expectEquals (downloads.load(), 3);
            expect (paths[0] != paths[1] && paths[1] != paths[2]);
            expectEquals (processor.getHistoryPosition(), juce::String ("3/3"));
            expect (processor.canDigBack() && ! processor.hasDigForward());

            // Info + Cover der geholten Platte
            {
                const auto st = processor.getRecordStatus();
                expect (st.info != nullptr && st.info->hasCover);
                expect (editor->getTitleLine().startsWith (u8 ("Band – Platte 6")), editor->getTitleLine());
                expect (editor->getTitleArea().getTooltip().isEmpty());   // Headline unverändert, kein Datei-Tooltip
                expect (editor->getInfoLine().startsWith (u8 ("1975 · Japan · Jazz · 0:01")), editor->getInfoLine());
                expect (editor->isCoverShown());
                expectEquals (editor->getHistoryText(), juce::String ("3/3"));
                expect (back.isEnabled());
            }

            // Titel/Cover und „Data provided by Discogs“ öffnen die Discogs-Seite dieser Platte
            {
                const auto st = processor.getRecordStatus();
                const auto url = juce::String (st.info->webUrl);
                expect (url.startsWith ("https://www.discogs.com/release/6"), url);
                juce::URL opened;
                testing::setHook (dig::web::testOpen, [&opened] (const juce::URL& u) { opened = u; });
                auto& link = editor->getRecordLink();
                auto& credit = editor->getDiscogsCredit();
                expect (link.isVisible() && credit.isVisible());
                expectEquals (credit.getPixelText(), juce::String ("DATA PROVIDED BY DISCOGS"));
                link.onClick();
                expectEquals (opened.toString (false), url);
                opened = juce::URL();
                credit.onClick();
                expectEquals (opened.toString (false), url);
                testing::clearHook (dig::web::testOpen);
                const auto display = editor->getContentPane().getLocalBounds();   // Grundgröße
                for (auto* c : { (juce::Component*) &link, (juce::Component*) &credit })
                {
                    auto* tip = dynamic_cast<juce::TooltipClient*> (c);
                    expect (tip != nullptr && tip->getTooltip().contains ("discogs.com"));
                    expect (! c->getBounds().isEmpty() && display.contains (c->getBounds()));
                    expect (c->getRight() < back.getX(), u8 ("links von ◀ ▶"));
                    expect (! c->getBounds().intersects (back.getBounds()) && layout.display.contains (c->getBounds()),
                            u8 ("Titel-Link und Discogs-Hinweis im Display"));
                }
                expect (! link.getBounds().intersects (credit.getBounds()), u8 ("Titel und Hinweis überlappen nicht"));
                expect (credit.getY() > link.getY(), u8 ("Hinweis in der Infozeile unter dem Titel"));
                expect (link.getWidth() < 520, u8 ("Titel-Link nur so breit wie der Titel"));
            }

            // ◀ ◀: sofort aus dem Cache, kein Graben
            back.onClick();
            expect (finish());
            editor->refreshFromProcessor();
            expectEquals (processor.getRecordStatus().path, paths[1]);
            expectEquals (editor->getHistoryText(), juce::String ("2/3"));
            expect (editor->keyPressed (juce::KeyPress (juce::KeyPress::leftKey)) && finish(), u8 ("Taste ←"));
            editor->refreshFromProcessor();
            expectEquals (processor.getRecordStatus().path, paths[0]);
            expect (editor->keyPressed (juce::KeyPress (juce::KeyPress::leftKey)), u8 ("← gehalten: Wiederholung verbraucht"));
            editor->keyStateChanged (false);   // losgelassen (im Test ist keine Taste wirklich unten)
            expect (! editor->keyPressed (juce::KeyPress (juce::KeyPress::leftKey)), u8 ("am Anfang: ← geht an den Host"));
            expect (! processor.canDigBack() && ! back.isEnabled(), u8 ("am Anfang: ◀ aus"));
            expect (! processor.digBack());
            expect (processor.hasDigForward() && forward.isEnabled());
            expect (editor->isCoverShown() && editor->getTitleLine().startsWith (u8 ("Band – Platte")));

            // ▶: nur im Verlauf vor, gräbt nie
            {
                const int gen = processor.getDigStatus().generation;
                forward.onClick();
                expect (finish());
                editor->refreshFromProcessor();
                expectEquals (processor.getRecordStatus().path, paths[1]);
                expectEquals (editor->getHistoryText(), juce::String ("2/3"));
                expect (editor->keyPressed (juce::KeyPress (juce::KeyPress::rightKey)) && finish(), u8 ("Taste →"));
                editor->refreshFromProcessor();
                expectEquals (processor.getRecordStatus().path, paths[2]);
                expect (! forward.isEnabled() && back.isEnabled(), u8 ("am Ende: ▶ aus"));
                expect (! processor.digForward());
                expectEquals (processor.getDigStatus().generation, gen, u8 ("▶ gräbt nicht"));
                expectEquals (downloads.load(), 3);
                expect (processor.digBack() && finish() && processor.digBack() && finish());   // zurück an den Anfang
                editor->refreshFromProcessor();
                expectEquals (processor.getRecordStatus().path, paths[0]);
            }

            // NEXT RECORD: erst vorwärts durch den Verlauf (ohne Graben), am Ende eine neue
            const int generation = processor.getDigStatus().generation;
            editor->getNextButton().onClick();
            expect (finish());
            expectEquals (processor.getRecordStatus().path, paths[1]);
            processor.digNextRecord();
            expect (finish());
            expectEquals (processor.getRecordStatus().path, paths[2]);
            expectEquals (processor.getDigStatus().generation, generation, u8 ("vorwärts im Verlauf gräbt nicht"));
            expectEquals (downloads.load(), 3);
            // Taste N gräbt wirklich (am Ende des Verlaufs). Gehalten (Tasten-Wiederholung) oder nochmal gedrückt
            // bricht sie das Graben nie ab.
            {
                hang = true;
                const juce::KeyPress n ('n', {}, 'n');
                expect (editor->keyPressed (n), u8 ("N gräbt"));
                expect (processor.getDigStatus().isBusy() && processor.getDigStatus().generation != generation);
                editor->refreshFromProcessor();
                expect (! editor->statusShowsMode() && editor->getStatusArea().getTooltip().isEmpty(),
                        u8 ("beim Graben keine Modus-Erklärung"));
                expect (editor->keyPressed (n) && editor->keyPressed (n), u8 ("Wiederholung: verbraucht, löst nicht erneut aus"));
                expect (processor.getDigStatus().isBusy(), u8 ("Wiederholung bricht nicht ab"));
                editor->keyStateChanged (false);   // losgelassen
                expect (! editor->keyPressed (n), u8 ("N während des Grabens: tut nichts, geht an den Host"));
                waitFor (processor, df::Status::State::downloading);
                expect (processor.getDigStatus().isBusy(), u8 ("N bricht nicht ab"));
                editor->keyStateChanged (false);
                hang = false;
                expect (pollUntilLoading (processor, 10000) && finish());
                editor->refreshFromProcessor();
                expect (editor->statusShowsMode() && editor->getStatusArea().getTooltip().isNotEmpty(), u8 ("danach wieder"));
            }
            expectEquals (downloads.load(), 4);
            expectEquals (processor.getHistoryPosition(), juce::String ("4/4"));
            paths.push_back (processor.getRecordStatus().path);

            // Eigene Datei dazwischen: keine Info, kein Cover; ◀ führt zurück zur letzten geholten Platte
            testing::TempDir tmp;
            const auto own = tmp.file ("eigene.wav");
            testing::writeLevelWav (own, 44100.0, 22050);
            processor.loadFile (own);
            expect (finish());
            editor->refreshFromProcessor();
            expect (processor.getRecordStatus().info == nullptr && ! editor->isCoverShown(),
                    processor.getRecordStatus().path + " | " + processor.getRecordStatus().error);
            expectEquals (editor->getTitleLine(), juce::String ("eigene"));
            expectEquals (editor->getTitleArea().getTooltip(), juce::String ("eigene.wav"));
            expect (editor->getHistoryText().isEmpty() && ! editor->getInfoLine().contains ("Japan"));
            expect (back.isEnabled());
            expect (processor.digBack() && finish());
            expectEquals (processor.getRecordStatus().path, paths[3]);

            // Cache hat eine Platte aufgeräumt: ◀ springt drüber, Verlauf wird kürzer
            juce::File (paths[2]).getParentDirectory().deleteRecursively();
            expect (processor.digBack() && finish());
            expectEquals (processor.getRecordStatus().path, paths[1]);
            expectEquals (processor.getHistoryPosition(), juce::String ("2/3"));

            // Gleiche Datei direkt geladen (Crate / Projekt): Info kommt aus record.json
            {
                DigAudioProcessor other;
                other.setStemsEnabled (false);
                other.loadFile (juce::File (paths[0]));
                expect (other.waitForLoadToFinish (10000));
                const auto st = other.getRecordStatus();
                expect (st.info != nullptr && st.info->hasCover && st.info->year == 1975);
            }

            // ◀ während des Grabens: vorige Platte kommt sofort, das Graben läuft still weiter –
            // nichts springt nach vorn; am Ende des Verlaufs ist die gegrabene Platte sofort da
            expect (processor.digBack() && finish());   // jetzt 1/3
            hang = true;
            processor.digNextRecord();   // vorwärts im Verlauf (2/3) – kein Graben
            expect (finish());
            processor.digNextRecord();   // 3/3
            expect (finish());
            const int downloadsBefore = downloads.load();
            processor.digNextRecord();   // Ende: gräbt (hängt)
            waitFor (processor, df::Status::State::downloading);
            expect (processor.getDigStatus().isBusy());
            const auto before = processor.getRecordStatus().path;
            expect (processor.digBack());
            expect (finish());
            expect (processor.getRecordStatus().path != before);
            expect (! processor.getDigStatus().isBusy() && processor.isPreloading(), u8 ("Graben läuft still weiter"));
            hang = false;
            expect (waitForPreload (processor));
            expect (! processor.pollDig());
            expectEquals (processor.getHistoryPosition(), juce::String ("2/3"), u8 ("nichts springt nach vorn"));
            processor.digNextRecord();   // 3/3
            expect (finish());
            processor.digNextRecord();   // die still fertig gegrabene Platte – sofort, ohne neuen Download
            expect (finish());
            expectEquals (processor.getHistoryPosition(), juce::String ("4/4"));
            expectEquals (downloads.load(), downloadsBefore + 1);
            expect (! processor.isPreloading(), u8 ("Vorladen aus: holt nichts nach"));
        }

        beginTest (u8 ("Vorladen: nächste Platte still im Hintergrund, NEXT RECORD sofort; LED; Fehler unsichtbar"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> downloads { 0 };
            std::atomic<int> failFrom { 1000 };   // ab diesem Download: Bot-Schutz
            std::atomic<int> hangFrom { 1000 };   // ab diesem Download: hängt bis zum Abbruch oder Freigeben
            testing::setHook (df::RecordFetcher::testHttp, [] (const juce::String& path)
            {
                if (path.startsWith ("/database/search"))
                {
                    juce::String hits;
                    for (int id = 701; id <= 730; ++id)
                        hits << (hits.isEmpty() ? "" : ",") << "{\"id\":" << id << ",\"community\":{\"have\":10,\"want\":1}}";
                    return df::HttpResult { 200, "{\"pagination\":{\"items\":30},\"results\":[" + hits + "]}" };
                }
                const auto id = path.fromLastOccurrenceOf ("/", false, false);
                return df::HttpResult { 200, "{\"id\":" + id + ",\"title\":\"Platte " + id + "\",\"year\":1972,\"artists\":[{\"name\":\"Band\"}],"
                                             "\"videos\":[{\"uri\":\"https://www.youtube.com/watch?v=ppppppp" + id + "\",\"duration\":200}]}" };
            });
            testing::setHook (df::RecordFetcher::testDownload, [&] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                   const std::function<bool()>& shouldStop, juce::String& error, bool& skippable)
            {
                const int n = ++downloads;
                if (n >= failFrom)
                {
                    error = df::explainYtDlpError ("ERROR: Sign in to confirm you're not a bot", skippable);
                    return juce::File();
                }
                while (n >= hangFrom && ! shouldStop())
                    juce::Thread::sleep (2);
                return shouldStop() ? juce::File() : writeTestWav (outBase);
            });

            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto finish = [&processor]
            {
                const bool ok = processor.waitForLoadToFinish (10000);
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                processor.processBlock (buffer, midi);
                processor.collectGarbage();
                return ok;
            };
            auto& next = editor->getNextButton();

            // Ohne NEXT RECORD holt Crate Cat nichts (auch nicht beim Laden einer eigenen Datei)
            testing::TempDir tmp;
            const auto own = tmp.file ("eigene.wav");
            testing::writeLevelWav (own, 44100.0, 22050);
            processor.loadFile (own);
            expect (finish());
            editor->refreshFromProcessor();
            expect (! processor.isPreloading() && downloads == 0 && ! processor.isNextRecordReady());
            expect (! next.getToggleState(), u8 ("LED aus"));
            expect (! next.getBounds().intersects (editor->getKeepButton().getBounds())
                    && ! next.getBounds().intersects (editor->getBackButton().getBounds()));

            // 1. NEXT RECORD gräbt (sichtbar); danach lädt Crate Cat still die nächste vor
            hangFrom = 2;   // das Vorladen hält an, damit es sich prüfen lässt
            next.onClick();
            expect (processor.getDigStatus().isBusy());
            expect (pollUntilLoading (processor, 10000) && finish());
            const auto first = processor.getRecordStatus().path;
            expect (processor.isPreloading(), u8 ("Vorladen startet nach der gegrabenen Platte"));
            editor->refreshFromProcessor();
            expect (! processor.getDigStatus().isBusy(), u8 ("Vorladen ist unsichtbar"));
            expectEquals (next.getButtonText(), juce::String ("NEXT RECORD"));
            expect (editor->getDigStatusText().isEmpty() && ! editor->getOverview().isDigging());
            expect (! next.getToggleState());
            hangFrom = 1000;
            expect (waitForPreload (processor));
            expect (! processor.pollDig(), u8 ("vorgeladene Platte wird nicht von selbst geladen"));
            expectEquals (downloads.load(), 2);
            expectEquals (processor.getRecordStatus().path, first);
            expectEquals (processor.getHistoryPosition(), juce::String ("1/1"));
            expect (processor.isNextRecordReady());
            editor->refreshFromProcessor();
            expect (next.getToggleState(), u8 ("LED an: nächste liegt bereit"));
            expect (next.getTooltip().contains ("ready"), next.getTooltip());

            // 2. NEXT RECORD: vorgeladene Platte sofort (ohne pollDig); gleich startet das nächste Vorladen (hängt hier)
            hangFrom = 3;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            next.onClick();
            expect (finish());
            expect (juce::Time::getMillisecondCounterHiRes() - t0 < scaledTimeoutMs (3000));
            const auto second = processor.getRecordStatus().path;
            expect (second != first && juce::File (second).isAChildOf (df::RecordFetcher::getCacheDirectory()), second);
            expectEquals (processor.getHistoryPosition(), juce::String ("2/2"));
            expect (processor.isPreloading());
            editor->refreshFromProcessor();
            expect (! next.getToggleState(), u8 ("LED aus, solange vorgeladen wird"));

            // 3. NEXT RECORD während des Vorladens: übernimmt es (kein Neustart), Anzeige wie beim Graben
            for (int i = 0; i < 3000 && downloads < 3; ++i)
                juce::Thread::sleep (2);
            expectEquals (downloads.load(), 3);
            const int generation = processor.getDigStatus().generation;
            next.onClick();
            const auto dig = processor.getDigStatus();
            expect (dig.isBusy() && dig.state == df::Status::State::downloading);
            expectEquals (dig.generation, generation, u8 ("kein Neustart"));
            editor->refreshFromProcessor();
            expectEquals (next.getButtonText(), juce::String ("STOP"));
            expect (editor->getDigStatusText().contains (u8 ("Downloading from YouTube · Band – Platte 7")), editor->getDigStatusText());
            hangFrom = 1000;
            expect (pollUntilLoading (processor, 10000) && finish());
            expectEquals (processor.getHistoryPosition(), juce::String ("3/3"));
            expect (downloads.load() >= 3 && downloads.load() <= 4, juce::String (downloads.load()));

            // 4. ◀ und zurück: Verlauf vorwärts, am Ende die vorgeladene Platte
            expect (waitForPreload (processor));
            expectEquals (downloads.load(), 4);
            expect (processor.digBack() && finish());
            expectEquals (processor.getHistoryPosition(), juce::String ("2/3"));
            processor.digNextRecord();
            expect (finish());
            expectEquals (processor.getHistoryPosition(), juce::String ("3/3"));
            processor.digNextRecord();
            expect (finish());
            expectEquals (processor.getHistoryPosition(), juce::String ("4/4"));
            expect (downloads.load() >= 4 && downloads.load() <= 5, juce::String (downloads.load()));

            // 5. Vorgeladene Platte aus dem Cache verschwunden: NEXT RECORD gräbt neu (sichtbar, mit Fehler)
            expect (waitForPreload (processor));
            expectEquals (downloads.load(), 5);
            expect (processor.isNextRecordReady());
            for (const auto& d : df::RecordFetcher::getCacheDirectory().findChildFiles (juce::File::findDirectories, false))
                if (! juce::File (processor.getRecordStatus().path).isAChildOf (d))
                    d.deleteRecursively();   // auch die vorgeladene (der Verlauf davor fehlt dann ebenso)
            expect (! processor.isNextRecordReady(), u8 ("fehlende Datei zählt nicht als bereit"));
            failFrom = downloads + 1;
            next.onClick();
            waitFor (processor, df::Status::State::error);
            expect (processor.getDigStatus().state == df::Status::State::error);
            editor->refreshFromProcessor();
            expect (editor->getDigStatusText().contains ("bot protection"), editor->getDigStatusText());
            expect (! processor.isPreloading(), u8 ("nach einem Fehler wird nicht vorgeladen"));

            // 6. Fehler beim stillen Vorladen bleibt unsichtbar; NEXT RECORD gräbt dann ganz normal
            failFrom = downloads + 2;   // der nächste Download klappt, der vorgeladene nicht
            next.onClick();
            expect (pollUntilLoading (processor, 10000) && finish());
            expectEquals (processor.getHistoryPosition(), juce::String ("5/5"));
            expect (waitForPreload (processor));
            editor->refreshFromProcessor();
            expect (processor.getDigStatus().state != df::Status::State::error && editor->getDigStatusText().isEmpty(),
                    editor->getDigStatusText());
            expect (! processor.isNextRecordReady() && ! next.getToggleState());
            const int downloadsNow = downloads.load();
            failFrom = 1000;
            next.onClick();
            expect (processor.getDigStatus().isBusy());
            expect (pollUntilLoading (processor, 10000) && finish());
            expect (downloads.load() >= downloadsNow + 1 && downloads.load() <= downloadsNow + 2,   // + gleich das nächste Vorladen
                    juce::String (downloads.load()));
            expectEquals (processor.getHistoryPosition(), juce::String ("6/6"));
        }

        beginTest (u8 ("Filter (6.6): Suche nach Auswahl, Änderung verwirft Vorgeladenes, „dig“ gräbt neu, im Projekt"));
        {
            ScopedFetchHooks hooks;
            juce::StringArray searches;
            std::mutex searchLock;
            std::atomic<int> nextId { 801 };
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String& path)
            {
                if (path.startsWith ("/database/search"))
                {
                    {
                        const std::lock_guard<std::mutex> g (searchLock);
                        searches.add (path);
                    }
                    const int id = nextId++;
                    return df::HttpResult { 200, "{\"pagination\":{\"items\":1},\"results\":[{\"id\":" + juce::String (id)
                                                     + ",\"community\":{\"have\":10,\"want\":1}}]}" };
                }
                const auto id = path.fromLastOccurrenceOf ("/", false, false);
                return df::HttpResult { 200, "{\"id\":" + id + ",\"title\":\"Platte " + id + "\",\"artists\":[{\"name\":\"Band\"}],"
                                             "\"videos\":[{\"uri\":\"https://www.youtube.com/watch?v=fffffff" + id + "\",\"duration\":200}]}" };
            });
            std::atomic<bool> hang { false };
            testing::setHook (df::RecordFetcher::testDownload, [&hang] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                       const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                while (hang && ! shouldStop())
                    juce::Thread::sleep (2);
                return shouldStop() ? juce::File() : writeTestWav (outBase);
            });
            const auto lastSearch = [&]
            {
                const std::lock_guard<std::mutex> g (searchLock);
                return searches.isEmpty() ? juce::String() : searches[searches.size() - 1];
            };
            const auto param = [] (const juce::String& path, const juce::String& key)
            {
                const juce::URL url ("https://api.discogs.com" + path);
                const int i = url.getParameterNames().indexOf (key);
                return i >= 0 ? url.getParameterValues()[i] : juce::String();
            };

            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.prepareToPlay (44100.0, 512);
            const auto finish = [&processor]
            {
                const bool ok = processor.waitForLoadToFinish (10000);
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                processor.processBlock (buffer, midi);
                processor.collectGarbage();
                return ok;
            };
            expect (processor.getDigSelection() == dig::filter::defaultSelection());

            // Graben mit der Startauswahl: Genre aus Soul · Funk / Jazz / Latin, Jahr aus den 60ern–80ern
            processor.digNextRecord();
            expect (pollUntilLoading (processor, 10000) && finish());
            {
                const auto first = [&] { const std::lock_guard<std::mutex> g (searchLock); return searches[0]; }();
                const auto genre = param (first, "genre");
                expect (genre == "Funk / Soul" || genre == "Jazz" || genre == "Latin", first);
                const int year = param (first, "year").getIntValue();
                expect (year >= 1960 && year <= 1989, first);
            }
            expect (waitForPreload (processor) && processor.isNextRecordReady());

            // Filter ändern: Vorgeladenes zählt nicht mehr, neues Vorladen mit Japan / MPB
            auto japan = dig::filter::anySelection();
            japan.countries = { "Japan" };
            japan.styles = { "mpb" };
            const int version = processor.getDigSelectionVersion();
            processor.setDigSelection (japan);
            expectEquals (processor.getDigSelectionVersion(), version + 1);
            processor.setDigSelection (japan);
            expectEquals (processor.getDigSelectionVersion(), version + 1, u8 ("gleiche Auswahl zählt nicht"));
            expect (! processor.isNextRecordReady(), u8 ("vorgeladene Platte passt nicht mehr"));
            expect (processor.isPreloading(), u8 ("lädt mit dem neuen Filter vor"));
            expect (waitForPreload (processor));
            expect (param (lastSearch(), "country") == "Japan" && param (lastSearch(), "style") == "MPB", lastSearch());
            expect (processor.isNextRecordReady());
            const auto before = processor.getRecordStatus().path;
            hang = true;   // das nächste Vorladen hängt im Download
            processor.digNextRecord();
            expect (finish());
            expect (processor.getRecordStatus().path != before);
            const auto second = processor.getRecordStatus().path;

            // Filter ändern, während still vorgeladen wird: altes Vorladen bricht ab, neues startet mit Brazil
            for (int i = 0; i < 2000 && processor.getDigStatus().generation == 0; ++i)
                juce::Thread::sleep (2);
            expect (processor.isPreloading());
            auto brazil = japan;
            brazil.countries = { "Brazil" };
            hang = false;
            processor.setDigSelection (brazil);
            for (int i = 0; i < 200 && ! processor.isNextRecordReady(); ++i)
            {
                waitForPreload (processor);   // nimmt das Ergebnis wie der Timer an (oder startet neu)
                juce::Thread::sleep (2);
            }
            expect (processor.isNextRecordReady());
            expect (param (lastSearch(), "country") == "Brazil", lastSearch());

            // „dig“ im Sheet: auch mitten im Verlauf eine neue Platte (nicht vorwärts im Verlauf)
            expect (processor.digBack() && finish());   // 1/2
            expect (processor.hasDigForward());
            processor.digNextRecord (false);
            expect (finish());
            expect (processor.getRecordStatus().path != second, u8 ("nicht vorwärts im Verlauf"));
            expectEquals (processor.getHistoryPosition(), juce::String ("3/3"));

            // Im Projekt: speichern und wieder öffnen; ältere Projekte ohne Filter -> Startauswahl
            juce::MemoryBlock state;
            processor.getStateInformation (state);
            {
                DigAudioProcessor other;
                other.setStemsEnabled (false);
                other.setStateInformation (state.getData(), (int) state.getSize());
                expect (other.getDigSelection() == brazil);
                auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
                expect (xml != nullptr);
                if (xml != nullptr)
                {
                    xml->removeAttribute ("digFilter");
                    xml->removeAttribute ("filePath");
                    juce::MemoryBlock old;
                    juce::AudioProcessor::copyXmlToBinary (*xml, old);
                    other.setStateInformation (old.getData(), (int) old.getSize());
                    expect (other.getDigSelection() == dig::filter::defaultSelection());
                }
            }
        }

        beginTest (u8 ("Filter-Sheet (6.6): Leiste öffnet, Chips/Würfel/Regler/Suche, Esc = done, reset, „dig“ gräbt"));
        {
            ScopedFetchHooks hooks;
            std::atomic<int> nextId { 901 };
            juce::StringArray searches;
            std::mutex searchLock;
            testing::setHook (df::RecordFetcher::testHttp, [&] (const juce::String& path)
            {
                if (path.startsWith ("/database/search") && path.contains ("per_page=1&"))   // Zählen
                {
                    const int n = path.contains ("country=Iceland") ? 0 : 12437;
                    return df::HttpResult { 200, "{\"pagination\":{\"items\":" + juce::String (n) + "},\"results\":[]}" };
                }
                if (path.startsWith ("/database/search"))
                {
                    {
                        const std::lock_guard<std::mutex> g (searchLock);
                        searches.add (path);
                    }
                    return df::HttpResult { 200, "{\"pagination\":{\"items\":1},\"results\":[{\"id\":" + juce::String (nextId++)
                                                     + ",\"community\":{\"have\":20,\"want\":1}}]}" };
                }
                const auto id = path.fromLastOccurrenceOf ("/", false, false);
                return df::HttpResult { 200, "{\"id\":" + id + ",\"title\":\"Platte " + id + "\",\"artists\":[{\"name\":\"Band\"}],"
                                             "\"videos\":[{\"uri\":\"https://www.youtube.com/watch?v=ggggggg" + id + "\",\"duration\":200}]}" };
            });
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&) { return writeTestWav (outBase); });
            struct FastCount
            {
                int debounce = df::CatalogCounter::debounceMs, gap = df::CatalogCounter::requestGapMs;
                FastCount() { df::CatalogCounter::debounceMs = 20; df::CatalogCounter::requestGapMs = 0; }
                ~FastCount() { df::CatalogCounter::debounceMs = debounce; df::CatalogCounter::requestGapMs = gap; }
            } fastCount;

            DigAudioProcessor processor;
            processor.setStemsEnabled (false);
            processor.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor != nullptr)
            {
                auto& bar = editor->getFilterBar();
                auto& sheet = editor->getFilterSheet();
                editor->refreshFromProcessor();
                expectEquals (bar.getText(), FilterBar::textFor (dig::filter::defaultSelection()));
                expect (bar.getText().contains (u8 ("60s–80s")) && bar.getText().startsWith ("Anywhere"), bar.getText());
                expect (! bar.getText().contains ("popularity"), u8 ("„Any popularity“ fehlt in der Leiste"));
                expect (! sheet.isVisible());

                // Leiste klicken -> Sheet mit der aktuellen Auswahl
                bar.onClick();
                expect (sheet.isVisible());
                expect (sheet.getSelection() == processor.getDigSelection());
                const auto chipOn = [&sheet] (const juce::String& label)
                {
                    auto* c = sheet.findChip (label);
                    return c != nullptr && (bool) c->getProperties()["signalColour"];
                };
                expect (chipOn ("Anywhere") && chipOn ("60s") && chipOn ("80s") && ! chipOn ("90s") && chipOn (u8 ("Soul · Funk")));
                expect (! chipOn ("Hits") && ! chipOn ("Obscure"));
                expectEquals (sheet.getPopularityLine().upToFirstOccurrenceOf (" ", false, false), juce::String ("Any"));

                // Chips: Japan an, Obscure an (nochmal = aus, dann wieder an), MPB dazu, 90s dazu
                for (auto* label : { "Japan", "Obscure", "Obscure", "Obscure", "MPB", "90s" })
                {
                    auto* c = sheet.findChip (label);
                    expect (c != nullptr, label);
                    if (c != nullptr)
                        c->onClick();
                }
                expect (chipOn ("Japan") && ! chipOn ("Anywhere") && chipOn ("Obscure") && chipOn ("MPB") && chipOn ("90s"));
                expect (sheet.getPopularityLine().startsWith ("Obscure"), sheet.getPopularityLine());
                expect (processor.getDigSelection() == dig::filter::defaultSelection(), u8 ("erst bei done übernommen"));

                // Regler: freie Spanne ersetzt die Jahrzehnte
                sheet.getYearSlider().dragHandleTo (0, 1972);
                sheet.getYearSlider().dragHandleTo (1, 1978);
                expect (! chipOn ("60s") && ! chipOn ("90s") && ! chipOn ("Any year"));
                expectEquals (sheet.getSelection().yearFrom, 1972);
                expectEquals (sheet.getSelection().yearTo, 1978);
                sheet.getYearSlider().dragHandleTo (1, 1960);   // rechter Griff nicht unter den linken
                expectEquals (sheet.getSelection().yearTo, 1972);
                sheet.getYearSlider().dragHandleTo (1, 1978);

                // Länderliste: Suche (ohne Akzente/Groß-klein), Enter wählt das einzige Ergebnis, back zeigt es als Chip
                expect (sheet.findChip ("Iceland") == nullptr);
                sheet.getMoreButton().onClick();
                expect (sheet.isCountryListShown());
                sheet.getSearchField().setText ("ICEL", false);
                sheet.getSearchField().onTextChange();
                expectEquals ((int) sheet.getCountryList().getShown().size(), 1);
                sheet.getSearchField().onReturnKey();
                expect (sheet.getSelection().countries.count ("Iceland") == 1);
                sheet.getSearchField().setText ("zzz", false);
                sheet.getSearchField().onTextChange();
                expect (sheet.getCountryList().getShown().empty());
                sheet.getSearchField().setText ({}, false);
                sheet.getSearchField().onTextChange();
                expectEquals ((int) sheet.getCountryList().getShown().size(), (int) dig::filter::countries().size());
                // Klick in die Liste: Brazil (Zelle suchen) an
                {
                    auto& list = sheet.getCountryList();
                    const auto& shown = list.getShown();
                    const auto it = std::find (shown.begin(), shown.end(), std::string ("Brazil"));
                    expect (it != shown.end());
                    if (it != shown.end() && list.onToggle)
                        list.onToggle (*it);
                    expect (sheet.getSelection().countries.count ("Brazil") == 1);
                }
                // Esc auf der Liste: zurück zu den Filtern (Sheet bleibt offen)
                expect (sheet.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
                expect (sheet.isVisible() && ! sheet.isCountryListShown());
                expect (chipOn ("Iceland") && chipOn ("Brazil") && chipOn ("Japan"));

                // Zählzeile: Japan + Brazil + Iceland × 3 Styles … zählt, zeigt ≈, „before popularity“ (Obscure gewählt)
                const auto countSettled = [&]
                {
                    for (int i = 0; i < 500; ++i)
                    {
                        editor->refreshFromProcessor();
                        if (! sheet.getCountLine().startsWith ("Counting"))
                            return true;
                        juce::Thread::sleep (5);
                    }
                    return false;
                };
                expect (countSettled());
                expect (sheet.getCountLine().startsWith (u8 ("≈ ")) && sheet.getCountLine().contains ("records in the whole catalog fit")
                            && sheet.getCountLine().endsWith ("before popularity"), sheet.getCountLine());
                expect (sheet.getDigButton().isEnabled());
                // nur Iceland: nichts passt -> Meldung, „dig“ gesperrt; wieder Brazil dazu -> frei
                for (auto* label : { "Japan", "Brazil" })
                    sheet.findChip (label)->onClick();
                expect (sheet.getCountLine().startsWith ("Counting"), u8 ("Änderung zählt neu"));
                expect (countSettled());
                expectEquals (sheet.getCountLine(), juce::String ("No record in the whole catalog fits these filters."));
                expect (! sheet.getDigButton().isEnabled());
                sheet.findChip ("Brazil")->onClick();
                expect (countSettled());
                expect (sheet.getDigButton().isEnabled() && sheet.getCountLine().startsWith (u8 ("≈ ")), sheet.getCountLine());
                sheet.findChip ("Japan")->onClick();
                expect (countSettled());

                // Pad-Taste bei offenem Sheet: verbraucht, spielt nichts
                expect (editor->keyPressed (juce::KeyPress ('a', 0, 'a')));
                expect (! editor->keyStateChanged (true));

                // Esc = done: übernommen, Leiste zeigt es
                const auto chosen = sheet.getSelection();
                expect (sheet.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
                expect (! sheet.isVisible());
                expect (processor.getDigSelection() == chosen);
                expectEquals (bar.getText(), FilterBar::textFor (chosen));
                expect (bar.getText().contains ("Obscure") && bar.getText().contains (u8 ("1972–1978")), bar.getText());

                // Würfel: alle Kategorien würfeln (irgendwann anders), einzelne Würfel ändern nur ihre Kategorie
                bar.onClick();
                bool changedByDice = false;
                for (int i = 0; i < 20 && ! changedByDice; ++i)
                {
                    sheet.getDice (0).onClick();
                    changedByDice = ! (sheet.getSelection() == chosen);
                }
                expect (changedByDice);
                {
                    const auto beforeStyle = sheet.getSelection();
                    sheet.getDice (4).onClick();
                    const auto& after = sheet.getSelection();
                    expect (after.countries == beforeStyle.countries && after.popularity == beforeStyle.popularity
                            && after.decades == beforeStyle.decades && after.yearFrom == beforeStyle.yearFrom);
                    expectEquals ((int) after.styles.size(), 1, u8 ("Style-Würfel: genau ein Style"));
                }

                // reset -> alles Any; done übernimmt
                sheet.getResetButton().onClick();
                expect (sheet.getSelection() == dig::filter::anySelection());
                expect (chipOn ("Anywhere") && chipOn ("Any year") && chipOn ("Any"));
                sheet.getDoneButton().onClick();
                expect (processor.getDigSelection() == dig::filter::anySelection());
                expect (bar.getText().startsWith ("Anywhere") && bar.getText().contains ("Any year"), bar.getText());

                // „dig“: übernimmt Ethiopia und gräbt sofort danach
                bar.onClick();
                sheet.findChip ("Ethiopia")->onClick();
                sheet.getDigButton().onClick();
                expect (! sheet.isVisible());
                expect (processor.getDigSelection().countries.count ("Ethiopia") == 1);
                expect (processor.getDigStatus().isBusy(), u8 ("gräbt"));
                expect (pollUntilLoading (processor, 10000) && processor.waitForLoadToFinish (10000));
                {
                    const std::lock_guard<std::mutex> g (searchLock);
                    expect (! searches.isEmpty() && searches[0].contains ("country=Ethiopia"), searches.joinIntoString (" "));
                }
                processor.cancelDig();
            }
        }

        beginTest (u8 ("Projekt-Platte fehlt (Cache geräumt) -> RE-DIG holt sie an dieselbe Stelle, Projekt-Chops gelten; "
                       "Fehlschlag lässt den Zustand"));
        {
            ScopedFetchHooks hooks;
            const auto target = df::RecordFetcher::getCacheDirectory().getChildFile (u8 ("iEYFVWqG0a1/Bob James – Heads.wav"));
            target.getParentDirectory().createDirectory();
            writeTestWav (target.withFileExtension ({}));
            const auto chopsOf = [] (const juce::MemoryBlock& block) -> std::unique_ptr<juce::XmlElement>
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                if (xml == nullptr || xml->getChildByName ("CHOPS") == nullptr)
                    return nullptr;
                return std::make_unique<juce::XmlElement> (*xml->getChildByName ("CHOPS"));
            };
            const auto sameChops = [&] (const juce::MemoryBlock& a, const juce::MemoryBlock& b)
            {
                const auto ca = chopsOf (a), cb = chopsOf (b);
                return ca != nullptr && cb != nullptr && ca->isEquivalentTo (cb.get(), false);
            };
            juce::MemoryBlock project, fresh;
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (44100.0, 512);
                p.loadFile (target);
                expect (p.waitForLoadToFinish (10000));
                p.getStateInformation (fresh);
                p.pickAllChops();
                p.getStateInformation (project);
            }
            expect (! sameChops (project, fresh), u8 ("Testvoraussetzung: gewürfelte Chops"));
            target.getParentDirectory().deleteRecursively();   // Cache geräumt

            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.setStateInformation (project.getData(), (int) project.getSize());
            expect (p.waitForLoadToFinish (10000));
            auto st = p.getRecordStatus();
            expect (st.state == RecordStatus::State::error);
            expectEquals (st.missingPath, target.getFullPathName());

            // Oberfläche: klarer Zustand mit RE-DIG im Display
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            auto& redig = editor->getRedigButton();
            expect (editor->getInfoLine().contains ("Record missing"), editor->getInfoLine());
            expect (redig.isVisible() && redig.getWidth() > 20);
            const auto screen = dig::ui::computeLayout (redig.getParentComponent()->getLocalBounds()).screen;
            expect (screen.contains (redig.getBounds()), u8 ("RE-DIG liegt im Display"));
            expect (! redig.getBounds().intersects (editor->getForwardButton().getBounds()));

            // Fehlschlag (ohne yt-dlp): Meldung mit Verweis auf Setup, Platte fehlt weiter, Chops bleiben im Projekt
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String& error, bool&)
            {
                error = df::missingToolError ({}, {}, false);
                return juce::File();
            });
            redig.onClick();
            waitFor (p, df::Status::State::error);
            editor->refreshFromProcessor();
            expect (editor->getDigStatusText().contains ("Setup"), editor->getDigStatusText());
            expect (redig.isVisible(), u8 ("nach Fehlschlag wieder anbieten"));
            expect (p.getDigStatus().redownload && p.getDigStatus().message.contains ("Setup"), p.getDigStatus().message);
            expect (! pollUntilLoading (p, 100));
            st = p.getRecordStatus();
            expect (st.state == RecordStatus::State::error && st.missingPath == target.getFullPathName());
            juce::MemoryBlock afterFail;
            p.getStateInformation (afterFail);
            expect (sameChops (afterFail, project), u8 ("Chops aus dem Projekt bleiben"));

            // Erfolg – yt-dlp liefert FLAC statt WAV (andere Endung, gleicher Ordner): Chops aus dem Projekt gelten
            juce::String askedUrl;
            std::atomic<bool> release { false };
            testing::setHook (df::RecordFetcher::testDownload, [&askedUrl, &release] (const juce::String& url, const juce::File& outBase,
                                                                     const std::function<void (double)>&,
                                                                     const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                askedUrl = url;
                while (! release && ! shouldStop())
                    juce::Thread::sleep (2);
                return writeTestFlac (outBase);
            });
            redig.onClick();
            editor->refreshFromProcessor();
            expect (! redig.isVisible(), u8 ("während des Holens kein zweiter Klick"));
            expect (editor->getDigStatusText().contains ("Re-digging"), editor->getDigStatusText());
            release = true;
            expect (pollUntilLoading (p, 10000));
            expect (p.waitForLoadToFinish (10000));
            st = p.getRecordStatus();
            expect (st.state == RecordStatus::State::ready, st.error);
            expect (st.missingPath.isEmpty());
            expectEquals (st.path, target.withFileExtension ("flac").getFullPathName());
            expect (askedUrl.endsWith ("v=iEYFVWqG0a1"), askedUrl);
            juce::MemoryBlock after;
            p.getStateInformation (after);
            expect (sameChops (after, project), u8 ("RE-DIG: Chops aus dem Projekt passen wieder"));
            expect (! p.canDigBack() && p.getHistoryPosition().isEmpty(), u8 ("RE-DIG schreibt nichts in den Verlauf"));
            expect (! p.redigMissingRecord(), u8 ("nichts mehr zu holen"));
            editor->refreshFromProcessor();
            expect (! redig.isVisible() && ! editor->getInfoLine().contains ("missing"), editor->getInfoLine());
        }

        beginTest (u8 ("eigene Datei in …/Records/<Name>/ bekommt kein RE-DIG; Projekt vom anderen Rechner lädt in den "
                       "eigenen Cache, Chops passen"));
        {
            ScopedFetchHooks hooks;
            const auto chopsOf = [] (const juce::MemoryBlock& block) -> std::unique_ptr<juce::XmlElement>
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                if (xml == nullptr || xml->getChildByName ("CHOPS") == nullptr)
                    return nullptr;
                return std::make_unique<juce::XmlElement> (*xml->getChildByName ("CHOPS"));
            };
            const auto sameChops = [&] (const juce::MemoryBlock& a, const juce::MemoryBlock& b)
            {
                const auto ca = chopsOf (a), cb = chopsOf (b);
                return ca != nullptr && cb != nullptr && ca->isEquivalentTo (cb.get(), false);
            };
            const auto withPath = [] (const juce::MemoryBlock& block, const juce::String& path)
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                xml->setAttribute ("filePath", path);
                juce::MemoryBlock out;
                juce::AudioProcessor::copyXmlToBinary (*xml, out);
                return out;
            };
            juce::MemoryBlock project;
            const auto own = hooks.tempDir.getFile().getChildFile ("Music/Records/Madlib/Track.wav");
            own.getParentDirectory().createDirectory();
            writeTestWav (own.withFileExtension ({}));
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (44100.0, 512);
                p.loadFile (own);
                expect (p.waitForLoadToFinish (10000));
                p.pickAllChops();
                p.getStateInformation (project);
            }
            // Nutzer wandelt Track.wav in Track.flac um: kein RE-DIG, Track.flac bleibt
            own.deleteFile();
            const auto flac = own.withFileExtension ("flac");
            flac.replaceWithText ("meins");
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (44100.0, 512);
                p.setStateInformation (project.getData(), (int) project.getSize());
                expect (p.waitForLoadToFinish (10000));
                expect (p.getRecordStatus().missingPath.isEmpty(), u8 ("eigene Datei: kein RE-DIG"));
                expect (! p.redigMissingRecord());
                expect (flac.existsAsFile() && ! df::RecordFetcher::getCacheDirectory().exists());
            }

            // Projekt vom anderen Rechner: …/Crate Cat/Records/<ID>/… -> RE-DIG lädt in den eigenen Cache
            const juce::File foreign (u8 ("/Users/anderer-rechner-dig/Library/Caches/Crate Cat/Records/iEYFVWqG0a1/Bob James – Heads.wav"));
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                  const std::function<bool()>&, juce::String&, bool&)
            {
                return writeTestWav (outBase);   // gleiche Platte wie im Projekt (gleiche Länge)
            });
            const auto foreignProject = withPath (project, foreign.getFullPathName());
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.setStateInformation (foreignProject.getData(), (int) foreignProject.getSize());
            expect (p.waitForLoadToFinish (10000));
            expectEquals (p.getRecordStatus().missingPath, foreign.getFullPathName());
            expect (p.redigMissingRecord());
            expect (pollUntilLoading (p, 10000));
            expect (p.waitForLoadToFinish (10000));
            const auto st = p.getRecordStatus();
            const auto mine = df::RecordFetcher::getCacheDirectory().getChildFile (u8 ("iEYFVWqG0a1/Bob James – Heads.wav"));
            expect (st.state == RecordStatus::State::ready, st.error);
            expectEquals (st.path, mine.getFullPathName());
            expect (! foreign.getParentDirectory().exists(), u8 ("am fremden Pfad nichts angelegt"));
            juce::MemoryBlock after;
            p.getStateInformation (after);
            expect (sameChops (after, project), u8 ("Chops aus dem fremden Projekt passen"));
        }

        beginTest (u8 ("RE-DIG überschreibt keine inzwischen geladene Platte (NEXT mit Vorladen, LOAD)"));
        {
            ScopedFetchHooks hooks;
            std::atomic<bool> releaseRedig { false };
            testing::setHook (df::RecordFetcher::testDownload, [&releaseRedig] (const juce::String& url, const juce::File& outBase,
                                                               const std::function<void (double)>&,
                                                               const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                if (url.endsWith ("v=zzRedigTest1"))
                    while (! releaseRedig && ! shouldStop())
                        juce::Thread::sleep (2);
                return writeTestWav (outBase);
            });
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            const auto missing = df::RecordFetcher::getCacheDirectory().getChildFile ("zzRedigTest1/Alt.wav");
            const auto openMissingProject = [&]
            {
                juce::MemoryBlock block;
                p.getStateInformation (block);
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                xml->setAttribute ("filePath", missing.getFullPathName());
                juce::AudioProcessor::copyXmlToBinary (*xml, block);
                p.setStateInformation (block.getData(), (int) block.getSize());
                expect (p.waitForLoadToFinish (10000));
                expectEquals (p.getRecordStatus().missingPath, missing.getFullPathName());
            };

            // NEXT RECORD gräbt, danach liegt die nächste vorgeladen bereit
            p.digNextRecord();
            expect (pollUntilLoading (p, 10000) && p.waitForLoadToFinish (10000));
            expect (waitForPreload (p) && p.isNextRecordReady());

            // 1. RE-DIG läuft, NEXT nimmt die vorgeladene Platte: sie bleibt, das RE-DIG ist abgebrochen
            openMissingProject();
            expect (p.isNextRecordReady());
            expect (p.redigMissingRecord());
            expect (p.getDigStatus().redownload && p.getDigStatus().isBusy());
            p.digNextRecord();
            expect (p.waitForLoadToFinish (10000));
            const auto next = p.getRecordStatus().path;
            expect (p.getRecordStatus().state == RecordStatus::State::ready && next != missing.getFullPathName());
            releaseRedig = true;
            expect (! pollUntilLoading (p, 300), u8 ("altes RE-DIG lädt nichts nach"));
            expectEquals (p.getRecordStatus().path, next);
            expect (! (p.getDigStatus().redownload && p.getDigStatus().isBusy()), u8 ("Statuszeile zeigt kein RE-DIG mehr"));

            // 2. RE-DIG läuft, Nutzer lädt eine eigene Datei (LOAD / Drop / Projekt): sie bleibt
            releaseRedig = false;
            openMissingProject();
            expect (p.redigMissingRecord());
            testing::TempDir tmp;
            const auto own = tmp.file ("eigene.wav");
            testing::writeLevelWav (own, 44100.0, 22050);
            p.loadFile (own);
            expect (p.waitForLoadToFinish (10000));
            releaseRedig = true;
            expect (! pollUntilLoading (p, 300));
            expectEquals (p.getRecordStatus().path, own.getFullPathName());
            p.cancelDig();
        }

        beginTest (u8 ("Projekt-Chops passen nicht (Platte anders lang) -> Hinweis bis zur nächsten Chop-Änderung"));
        {
            testing::TempDir tmp;
            const auto file = tmp.file ("platte.wav");
            testing::writeLevelWav (file, 44100.0, 44100 * 4);
            juce::MemoryBlock project;
            {
                DigAudioProcessor p;
                p.setStemsEnabled (false);
                p.prepareToPlay (44100.0, 512);
                p.loadFile (file);
                expect (p.waitForLoadToFinish (10000));
                p.pickAllChops();
                p.getStateInformation (project);
            }
            testing::writeLevelWav (file, 44100.0, 44100 * 4 + 300);   // andere Fassung, 300 Frames länger
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            p.setStateInformation (project.getData(), (int) project.getSize());
            expect (p.waitForLoadToFinish (10000));
            auto st = p.getRecordStatus();
            expect (st.state == RecordStatus::State::ready && st.chopsDroppedVersion == st.chopVersion && st.chopVersion != 0);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            expect (editor->getInfoLine().contains ("different length"), editor->getInfoLine());
            p.pickAllChops();
            editor->refreshFromProcessor();
            expect (! editor->getInfoLine().contains ("different length"), editor->getInfoLine());
        }

        beginTest (u8 ("Plugin schließen mitten im Holen hängt nicht"));
        {
            ScopedFetchHooks hooks;
            testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                                  const std::function<bool()>& shouldStop, juce::String&, bool&)
            {
                while (! shouldStop())
                    juce::Thread::sleep (2);
                return juce::File();
            });
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            {
                DigAudioProcessor processor;
                processor.setStemsEnabled (false);
                processor.digNextRecord();
                waitFor (processor, df::Status::State::downloading);
            }
            expect (juce::Time::getMillisecondCounterHiRes() - t0 < scaledTimeoutMs (2000));
        }
    }
};

static FetchPluginTests fetchPluginTests;
