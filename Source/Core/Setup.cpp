#include "Setup.h"
#include "Paths.h"
#include "Installer.h"
#include "RecordFetcher.h"
#include "OnnxStemModel.h"

#if JUCE_MAC || JUCE_LINUX
 #include <sys/stat.h>
#endif

namespace dig::setup
{
namespace df = dig::fetch;

juce::File discogsTokenFile()
{
    return df::RecordFetcher::tokenFile != juce::File()
               ? df::RecordFetcher::tokenFile
               : dig::paths::appData().getChildFile ("discogs-token");
}

bool hasDiscogsToken()
{
    return df::loadDiscogsToken().isNotEmpty();
}

SaveResult saveDiscogsToken (const juce::String& raw)
{
    // Discogs-Tokens sind 40 Zeichen ohne Leerzeichen; beim Einfügen rutschen oft Leerzeichen/Zeilenumbrüche mit
    juce::String token;
    for (auto c : raw)
        if (! juce::CharacterFunctions::isWhitespace (c))
            token << juce::String::charToString (c);
    if (token.length() < 20)
        return SaveResult::tooShort;

    const auto file = discogsTokenFile();
    if (! file.getParentDirectory().createDirectory())
        return SaveResult::writeFailed;
    const auto temp = file.getSiblingFile (file.getFileName() + ".tmp");
    temp.deleteFile();
    if (! temp.create())
        return SaveResult::writeFailed;
   #if JUCE_MAC || JUCE_LINUX
    ::chmod (temp.getFullPathName().toRawUTF8(), 0600);   // nur für dich lesbar, schon bevor der Token drinsteht
   #endif
    // direkt in die schon geschützte Temp-Datei schreiben. replaceWithText legt selbst noch eine eigene
    // Temp-Datei mit Standardrechten (0644) an – dort stünde der Token kurz für alle lesbar.
    bool written = false;
    {
        juce::FileOutputStream out (temp);
        written = out.openedOk() && out.setPosition (0) && out.truncate().wasOk() && out.writeText (token, false, false, nullptr);
        out.flush();
        written = written && out.getStatus().wasOk();
    }
    if (! written || ! temp.moveFileTo (file))
    {
        temp.deleteFile();
        return SaveResult::writeFailed;
    }
   #if JUCE_MAC || JUCE_LINUX
    ::chmod (file.getFullPathName().toRawUTF8(), 0600);
   #endif
    return SaveResult::saved;
}

bool removeDiscogsToken()
{
    const auto file = discogsTokenFile();
    return ! file.exists() || file.deleteFile();
}

TokenCheck checkDiscogsToken (const juce::String& token, df::HttpCanceller* canceller)
{
    TokenCheck check;
    if (token.isEmpty())
        return check;   // none
    const auto r = df::discogsGet ("/oauth/identity", token, canceller);
    check.status = r.status;
    if (r.status == 200)
    {
        check.result = TokenCheck::Result::ok;
        check.username = juce::JSON::parse (r.body)["username"].toString();
    }
    else if (r.status == 401 || r.status == 403)
        check.result = TokenCheck::Result::rejected;
    else if (r.status == 0)
        check.result = TokenCheck::Result::offline;
    else
        check.result = TokenCheck::Result::error;
    return check;
}

juce::String describe (const TokenCheck& c)
{
    switch (c.result)
    {
        case TokenCheck::Result::none:     return "No token yet";
        case TokenCheck::Result::checking: return juce::String::fromUTF8 ("Checking with Discogs …");
        case TokenCheck::Result::ok:       return c.username.isNotEmpty() ? "Connected as " + c.username : "Connected";
        case TokenCheck::Result::rejected: return "Discogs rejected this token";
        case TokenCheck::Result::offline:  return "Saved – can't reach Discogs right now";
        case TokenCheck::Result::error:    return "Saved – Discogs answered " + juce::String (c.status);
    }
    return {};
}

Tool findYtDlp()
{
    Tool t;
    // Tests mit eigenem CrateCat-Ordner sehen nur diesen – sonst fände der Test das yt-dlp dieses Rechners
    t.path = df::findTool ("yt-dlp", dig::install::testRoot != juce::File()
                                         ? juce::StringArray { dig::install::toolsDirectory().getFullPathName(),
                                                               dig::install::sharedToolsDirectory().getFullPathName() }
                                         : df::defaultToolDirs());
    t.found = t.path.existsAsFile();
    return t;
}

Tool findFfmpeg()
{
    Tool t;
    // wie yt-dlp: Tests mit eigenem CrateCat-Ordner sehen nur diesen. Der Windows-Installer legt ffmpeg.exe in den
    // gemeinsamen Ordner (sharedToolsDirectory, %ProgramData%\Crate Cat\tools) – dort sucht defaultToolDirs() mit.
    t.path = df::findTool ("ffmpeg", dig::install::testRoot != juce::File()
                                         ? juce::StringArray { dig::install::toolsDirectory().getFullPathName(),
                                                               dig::install::sharedToolsDirectory().getFullPathName() }
                                         : df::defaultToolDirs());
    t.found = t.path.existsAsFile();
    return t;
}

bool isStemEngineInstalled()
{
    if (dig::install::testRoot != juce::File())
        return dig::install::isStemEngineComplete (dig::install::activeStemsDirectory());
    return dig::OnnxStemModel::isInstalled();
}

juce::String stemEngineDirectory()
{
    return dig::install::activeStemsDirectory().getFullPathName();
}

bool readyToDig()
{
    const bool token = df::RecordFetcher::testHttp.load (std::memory_order_acquire) != nullptr || hasDiscogsToken();
    const bool ytDlp = df::RecordFetcher::testDownload.load (std::memory_order_acquire) != nullptr || findYtDlp().found;
    return token && ytDlp;
}

bool readyToRedig()
{
    return df::RecordFetcher::testDownload.load (std::memory_order_acquire) != nullptr || findYtDlp().found;
}

//==============================================================================
TokenChecker::TokenChecker() : juce::Thread ("Crate Cat token check") {}

TokenChecker::~TokenChecker()
{
    // laufende Abfrage abbrechen statt bis zum Timeout zu warten, dann warten, bis der Thread
    // wirklich fertig ist – nie killThread (er benutzt Member)
    signalThreadShouldExit();
    httpCanceller.cancel();
    stopThread();
}

void TokenChecker::start()
{
    bool needThread = false;
    {
        const std::lock_guard<std::mutex> g (lock);
        ++started;
        current = {};
        current.result = TokenCheck::Result::checking;
        needThread = ! running;
        running = true;
    }
    if (needThread)
    {
        // der alte Lauf hat running = false schon gesetzt und kehrt nur noch zurück – ohne Frist warten,
        // sonst täte startThread() nichts und die Anzeige bliebe auf „Checking…“
        waitForThreadToExit();
        startThread();
    }
}

TokenCheck TokenChecker::get() const
{
    const std::lock_guard<std::mutex> g (lock);
    return current;
}

int TokenChecker::getGeneration() const
{
    const std::lock_guard<std::mutex> g (lock);
    return generation;
}

void TokenChecker::run()
{
    while (! threadShouldExit())
    {
        int gen = 0;
        {
            const std::lock_guard<std::mutex> g (lock);
            gen = started;
        }
        const auto result = checkDiscogsToken (df::loadDiscogsToken(), &httpCanceller);
        const std::lock_guard<std::mutex> g (lock);
        if (gen == started)
        {
            current = result;
            generation = gen;
            running = false;
            return;
        }
        // während der Abfrage neu gestartet: nochmal mit dem neuen Token
    }
    const std::lock_guard<std::mutex> g (lock);
    running = false;
}
}
