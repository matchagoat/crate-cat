#pragma once

#include <functional>
#include <mutex>

namespace dig::fetch
{
    // bricht eine laufende HTTP-Abfrage von einem anderen Thread ab (der Destruktor des Fetchers wartet so
    // nicht bis zum Timeout). Nach cancel() kehren auch alle späteren Abfragen sofort zurück (Status 0).
    // Nur eine Abfrage zur Zeit je Canceller (ein Slot): Nutzer fragen nacheinander aus einem Thread.
    class HttpCanceller
    {
    public:
        void cancel();
        // Abfrage-Seite: solange der Scope lebt, ruft cancel() abort (von dem anderen Thread, unter der Sperre).
        // Den Scope nach dem Stream anlegen, damit er vor ihm endet (abort trifft nie einen zerstörten Stream).
        class Scope
        {
        public:
            Scope (HttpCanceller* owner, std::function<void()> abort);
            ~Scope();
            bool cancelled() const noexcept { return wasCancelled; }
            Scope (const Scope&) = delete;
            Scope& operator= (const Scope&) = delete;
        private:
            HttpCanceller* owner;
            bool wasCancelled = false;
        };
    private:
        std::mutex lock;
        std::function<void()> abortActive;   // unter lock
        bool isCancelled = false;            // unter lock
    };
}
