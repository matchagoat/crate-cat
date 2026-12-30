#include "CatalogCounter.h"
#include "RecordFetcher.h"

namespace dig::fetch
{
namespace dc = dig::discogs;

CatalogCounter::CatalogCounter() : juce::Thread ("Crate Cat catalog count")
{
    startThread();
}

CatalogCounter::~CatalogCounter()
{
    // laufende Abfrage abbrechen statt bis zum Timeout zu warten, dann warten, bis der Thread
    // wirklich fertig ist – nie killThread (er benutzt Member)
    signalThreadShouldExit();
    httpCanceller.cancel();
    stopThread();
}

int CatalogCounter::request (std::vector<dc::CountQuery> queries)
{
    int gen = 0;
    {
        const std::lock_guard<std::mutex> g (lock);
        pending = std::move (queries);
        gen = ++pendingGeneration;
        pendingSince = juce::Time::getMillisecondCounterHiRes();
        result.state = CountResult::State::counting;
        result.generation = gen;
        working = true;
    }
    notify();
    return gen;
}

CountResult CatalogCounter::getResult() const
{
    const std::lock_guard<std::mutex> g (lock);
    return result;
}

bool CatalogCounter::waitUntilIdle (int timeoutMs) const
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    while (working.load())
    {
        if (juce::Time::getMillisecondCounterHiRes() > end)
            return false;
        juce::Thread::sleep (2);
    }
    return true;
}

void CatalogCounter::publish (const std::function<void (CountResult&)>& change)
{
    const std::lock_guard<std::mutex> g (lock);
    change (result);
}

void CatalogCounter::run()
{
    juce::String token;
    int lastDone = 0;
    while (! threadShouldExit())
    {
        std::vector<dc::CountQuery> queries;
        int gen = 0;
        double since = 0.0;
        {
            const std::lock_guard<std::mutex> g (lock);
            gen = pendingGeneration;
            queries = pending;
            since = pendingSince;
            if (gen == lastDone)
                working = false;
        }
        if (gen == lastDone)
        {
            wait (-1);
            continue;
        }
        // Erst zählen, wenn die Auswahl kurz stillsteht (Klicken auf mehrere Chips = eine Zählung)
        const auto rest = debounceMs - (juce::Time::getMillisecondCounterHiRes() - since);
        if (rest > 0)
        {
            wait ((int) rest);
            continue;
        }
        const auto stale = [this, gen]
        {
            const std::lock_guard<std::mutex> g (lock);
            return threadShouldExit() || pendingGeneration != gen;
        };

        const bool fakeHttp = RecordFetcher::testHttp.load (std::memory_order_acquire) != nullptr;
        if (token.isEmpty() && ! fakeHttp)
            token = loadDiscogsToken();
        if (token.isEmpty() && ! fakeHttp)
        {
            publish ([gen] (CountResult& r) { if (r.generation == gen) { r.state = CountResult::State::error;
                                                                          r.message = juce::String::fromUTF8 ("no Discogs token"); } });
            lastDone = gen;
            continue;
        }

        std::vector<int> totals;
        bool partial = false, failed = false;
        juce::String error;
        int sent = 0;
        for (const auto& q : queries)
        {
            if (stale())
                break;
            if (const auto it = cache.find (q.path); it != cache.end())
            {
                totals.push_back (it->second);
                continue;
            }
            if (sent >= maxRequests)
            {
                partial = true;
                break;
            }
            if (sent > 0 && requestGapMs > 0)
                wait (requestGapMs);
            if (stale())
                break;
            HttpResult r;
            for (int retry = 0;; ++retry)
            {
                r = discogsGet (q.path, token, &httpCanceller);
                ++requestsSent;
                if (r.status != 429 || retry >= 1 || stale())
                    break;
                wait (1500);   // gebremst: kurz warten, einmal nochmal
            }
            ++sent;
            dc::SearchPage page;
            if (r.status != 200 || ! dc::parseSearch (r.body, page))
            {
                failed = true;
                error = r.status == 200 ? juce::String::fromUTF8 ("Unreadable answer from Discogs") : dc::errorForStatus (r.status);
                break;
            }
            cache[q.path] = page.totalItems;
            totals.push_back (page.totalItems);
        }
        if (stale())
            continue;   // neue Auswahl: gleich neu zählen (Gezähltes liegt im Cache)

        const auto total = dc::combineCounts (queries, totals);
        publish ([&] (CountResult& res)
        {
            res.generation = gen;
            res.total = total;
            res.partial = partial;
            res.state = failed ? CountResult::State::error : CountResult::State::done;
            res.message = error;
        });
        lastDone = gen;
    }
    working = false;
}
}
