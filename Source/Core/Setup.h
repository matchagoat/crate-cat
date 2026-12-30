#pragma once

#include <JuceHeader.h>
#include "HttpCanceller.h"

#include <mutex>

// Einrichtung: was Crate Cat zum Graben braucht – Discogs-Token, yt-dlp, ffmpeg, Stem-Engine.
// Ohne Terminal: Token im Programm speichern und bei Discogs prüfen, Werkzeuge suchen. Netz austauschbar (RecordFetcher::testHttp).
namespace dig::setup
{
    // Token-Datei: ~/Library/Application Support/Crate Cat/discogs-token (oder RecordFetcher::tokenFile in Tests)
    juce::File discogsTokenFile();
    bool hasDiscogsToken();

    // Speichert den Token (Leerzeichen/Zeilenumbrüche fallen weg), Datei nur für dich lesbar.
    enum class SaveResult { saved, tooShort, writeFailed };
    SaveResult saveDiscogsToken (const juce::String& raw);
    bool removeDiscogsToken();

    // Fragt Discogs „wer bin ich?“ (/oauth/identity) – blockiert, nie auf dem Message-Thread aufrufen
    struct TokenCheck
    {
        enum class Result { none, checking, ok, rejected, offline, error };
        Result result = Result::none;
        juce::String username;   // bei ok
        int status = 0;          // HTTP-Status
    };
    // canceller (optional): bricht die Abfrage ab (dann offline)
    TokenCheck checkDiscogsToken (const juce::String& token, dig::fetch::HttpCanceller* canceller = nullptr);
    juce::String describe (const TokenCheck&);   // eine Zeile für die Anzeige

    // Werkzeuge (gleiche Suche wie beim Graben)
    struct Tool
    {
        bool found = false;
        juce::File path;
    };
    Tool findYtDlp();
    Tool findFfmpeg();
    bool isStemEngineInstalled();
    juce::String stemEngineDirectory();

    // Kann NEXT RECORD loslegen? Token + yt-dlp (in Tests: Hooks zählen als vorhanden)
    bool readyToDig();
    // V4 RE-DIG (bekanntes Video neu laden) braucht nur yt-dlp, keinen Token
    bool readyToRedig();

    // Prüft den Token im Hintergrund; das Fenster fragt per get() ab (kein Warten auf dem Message-Thread)
    class TokenChecker final : private juce::Thread
    {
    public:
        TokenChecker();
        ~TokenChecker() override;
        void start();             // liest den gespeicherten Token und prüft ihn (laufende Prüfung wird ersetzt)
        TokenCheck get() const;
        int getGeneration() const;

    private:
        void run() override;
        mutable std::mutex lock;
        TokenCheck current;
        int generation = 0;
        int started = 0;
        bool running = false;   // Thread arbeitet (oder endet gerade)
        dig::fetch::HttpCanceller httpCanceller;   // nur beim Beenden: laufende Abfrage abbrechen
    };
}
