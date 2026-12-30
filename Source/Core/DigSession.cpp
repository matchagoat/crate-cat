#include "DigSession.h"

#include <utility>

namespace dig
{
    namespace
    {
        bool historyFileExists (const std::string& path)
        {
            return juce::File (juce::String::fromUTF8 (path.c_str())).existsAsFile();
        }
    }

    DigSession::DigSession (Host h) : host (std::move (h)) {}

    DigSession::~DigSession()
    {
        shutdown();
    }

    void DigSession::shutdown()
    {
        fetcher.reset();   // Holen abbrechen (beendet auch yt-dlp)
    }

    filter::Selection DigSession::getSelection() const
    {
        const std::lock_guard<std::mutex> g (filterMutex);
        return selection;
    }

    void DigSession::setSelection (const filter::Selection& newSelection)
    {
        {
            const std::lock_guard<std::mutex> g (filterMutex);
            if (newSelection == selection)
                return;
            selection = newSelection;
        }
        ++filterVersion;
        if (juce::MessageManager::existsAndIsCurrentThread())
            refreshPreload();   // sonst beim nächsten Timer-Aufruf (poll)
    }

    discogs::Filter DigSession::currentFilter()
    {
        return filter::toDiscogs (getSelection(), filterRng);
    }

    void DigSession::ensureFetcher()
    {
        if (fetcher == nullptr)
        {
            fetcher = std::make_unique<fetch::RecordFetcher> (nullptr);
            // Nur Dateien liefern, die Crate Cat auch öffnen kann – sonst nächstes Video statt Fehler beim Laden
            fetcher->setFileCheck (host.fileCheck);
        }
    }

    bool DigSession::redig (const juce::File& missingFile)
    {
        // Ziel immer im eigenen Cache; aus dem Projekt zählt nur die ID
        const auto id = fetch::redigVideoId (missingFile);
        const auto target = fetch::redigTarget (missingFile);
        if (id.isEmpty() || target == juce::File())
            return false;
        ensureFetcher();
        digWanted = true;            // Fortschritt sichtbar; das Ergebnis lädt poll()
        fetchFilterVersion = -1;     // kein Graben: NEXT RECORD übernimmt diesen Auftrag nie, sondern gräbt neu
        redigFile = target;
        fetcher->startRedownload (id, target);
        return true;
    }

    void DigSession::cancelRedig()
    {
        if (redigFile == juce::File())
            return;
        redigFile = juce::File();
        if (fetcher != nullptr && fetcher->getStatus().redownload)
        {
            digWanted = false;
            fetcher->cancel();
        }
    }

    bool DigSession::redigStillWanted (const juce::File& file) const
    {
        return ! host.stillMissing || host.stillMissing (file);
    }

    void DigSession::startDig (bool wanted)
    {
        ensureFetcher();
        redigFile = juce::File();   // ein neuer Auftrag ersetzt ein RE-DIG
        digWanted = wanted;
        fetchFilterVersion = filterVersion.load();
        if (! wanted)
            preloadAttemptVersion = fetchFilterVersion;
        fetcher->start (currentFilter());
    }

    void DigSession::refreshPreload()
    {
        const int v = filterVersion.load();
        if (preloadedFile != juce::File() && preloadedVersion != v)
            preloadedFile = juce::File();   // passt nicht mehr zum Filter (bleibt im Cache)
        if (fetcher != nullptr && ! digWanted && fetcher->getStatus().isBusy() && fetchFilterVersion != v)
            fetcher->cancel();               // stilles Vorladen mit altem Filter
        if (digStarted && ! digWanted && preloadAttemptVersion != v && (fetcher == nullptr || ! fetcher->getStatus().isBusy()))
            startPreload();
    }

    bool DigSession::forward()
    {
        std::string target;
        {
            const std::lock_guard<std::mutex> g (historyMutex);
            target = history.goForward (host.currentPath().toStdString(), historyFileExists);
        }
        if (target.empty())
            return false;
        digWanted = false;   // ein laufendes Holen läuft still als Vorladen weiter
        host.loadFile (juce::File (juce::String::fromUTF8 (target.c_str())));
        return true;
    }

    void DigSession::next (bool forwardInHistory)
    {
        // Erst im Verlauf vorwärts (sofort da), am Ende die vorgeladene Platte, sonst eine neue graben
        std::string target;
        if (forwardInHistory)
        {
            const std::lock_guard<std::mutex> g (historyMutex);
            target = history.goForward (host.currentPath().toStdString(), historyFileExists);
        }
        if (! target.empty())
        {
            digWanted = false;   // ein laufendes Holen läuft still als Vorladen weiter
            host.loadFile (juce::File (juce::String::fromUTF8 (target.c_str())));
            return;
        }
        digStarted = true;
        const int v = filterVersion.load();
        if (preloadedFile != juce::File())
        {
            const auto file = std::exchange (preloadedFile, juce::File());
            if (file.existsAsFile() && preloadedVersion == v)
            {
                cancelRedig();   // RD2: sonst ersetzt die alte Projekt-Platte gleich die neue
                loadDugRecord (file);
                startPreload();
                return;
            }
        }
        if (fetcher != nullptr && fetcher->getStatus().isBusy() && fetchFilterVersion == v)
        {
            digWanted = true;    // Vorladen (oder Graben) mit diesem Filter läuft schon: übernehmen statt neu anfangen
            return;
        }
        startDig (true);
    }

    void DigSession::startPreload()
    {
        if (! preloadEnabled || ! digStarted || preloadedFile != juce::File())
            return;
        if (fetcher != nullptr && fetcher->getStatus().isBusy())
            return;
        startDig (false);
    }

    void DigSession::loadDugRecord (const juce::File& file)
    {
        {
            const std::lock_guard<std::mutex> g (historyMutex);
            history.add (file.getFullPathName().toStdString());
        }
        host.loadFile (file);
    }

    void DigSession::cancel()
    {
        if (fetcher != nullptr)
            fetcher->cancel();
    }

    fetch::Status DigSession::getStatus() const
    {
        if (fetcher == nullptr)
            return {};
        auto st = fetcher->getStatus();
        if (digWanted)
            return st;
        fetch::Status hidden;   // stilles Vorladen: nach außen ruhig
        hidden.generation = st.generation;
        return hidden;
    }

    bool DigSession::isPreloading() const
    {
        return fetcher != nullptr && ! digWanted && fetcher->getStatus().isBusy();
    }

    bool DigSession::isNextRecordReady() const
    {
        return hasForward()
               || (preloadedFile != juce::File() && preloadedVersion == filterVersion.load() && preloadedFile.existsAsFile());
    }

    bool DigSession::poll()
    {
        if (fetcher == nullptr)
            return false;
        // RD2: Während RE-DIG wurde etwas anderes geladen (LOAD, Drop, anderes Projekt, Verlauf) -> RE-DIG verwerfen
        if (redigFile != juce::File() && ! redigStillWanted (redigFile))
            cancelRedig();
        refreshPreload();
        const auto st = fetcher->getStatus();
        if (st.state != fetch::Status::State::done || st.generation == loadedDigGeneration)
            return false;
        loadedDigGeneration = st.generation;
        if (st.redownload)
        {
            redigFile = juce::File();
            if (! digWanted || ! redigStillWanted (st.file))
                return false;          // inzwischen andere Platte (◀ / ▶ / LOAD …): liegt im Cache, wird nicht geladen
            host.loadFile (st.file);   // V4: an alter Stelle, ohne Verlauf; danach gilt wieder das Vorladen
            digWanted = false;
            return true;
        }
        if (! digWanted)
        {
            if (fetchFilterVersion == filterVersion.load())
            {
                preloadedFile = st.file;   // still vorgeladen: wartet auf NEXT RECORD
                preloadedVersion = fetchFilterVersion;
            }
            else
                refreshPreload();          // Filter hat sich inzwischen geändert: mit dem neuen vorladen
            return false;
        }
        loadDugRecord (st.file);
        startPreload();
        return true;
    }

    bool DigSession::back()
    {
        std::string target;
        {
            const std::lock_guard<std::mutex> g (historyMutex);
            target = history.goBack (host.currentPath().toStdString(), historyFileExists);
        }
        if (target.empty())
            return false;
        // Ein laufendes Holen springt später nicht nach vorn: es läuft still als Vorladen weiter
        digWanted = false;
        host.loadFile (juce::File (juce::String::fromUTF8 (target.c_str())));
        return true;
    }

    bool DigSession::canGoBack() const
    {
        const std::lock_guard<std::mutex> g (historyMutex);
        return ! history.peekBack (host.currentPath().toStdString(), historyFileExists).empty();
    }

    bool DigSession::hasForward() const
    {
        const std::lock_guard<std::mutex> g (historyMutex);
        return ! history.peekForward (host.currentPath().toStdString(), historyFileExists).empty();
    }

    juce::String DigSession::getHistoryPosition() const
    {
        const std::lock_guard<std::mutex> g (historyMutex);
        const int pos = history.positionOf (host.currentPath().toStdString());
        return pos > 0 ? juce::String (pos) + "/" + juce::String ((int) history.size()) : juce::String();
    }
}
