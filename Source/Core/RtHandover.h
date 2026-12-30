#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

// Lock-freie Übergabe großer, unveränderlicher Objekte (z. B. einer geladenen Platte) an den Audio-Thread.
// Besitz: std::shared_ptr<const T>. Es gibt genau EINEN Platz für „das Neueste“:
//
//   Lade-/Message-Thread: prepare()+post() – ersetzt ein noch nicht abgeholtes Objekt (gibt es zurück, nie ein Fehler)
//   Audio-Thread        : hasPending(), acquireLatest(), current()
//   Message-Thread      : collectGarbage() – gibt frei, was der Audio-Thread abgelegt hat
//
// Der Audio-Thread tauscht nur Zeiger: Er allokiert nichts, sperrt nichts, zählt keine Referenzen und gibt nie etwas frei.
// Sein altes Objekt legt er in eine Rückgabe-Warteschlange (SPSC), die der Message-Thread leert.
// Speicher: höchstens das aktuelle + das neueste wartende Objekt (+ Abgelegtes bis zum nächsten collectGarbage).
// Ruft der Host processBlock nie auf, bleibt es bei „aktuell + neuestes“ – post schlägt nie fehl.
namespace dig
{
    namespace detail
    {
        // Single-Producer/Single-Consumer-Ring für Zeiger.
        template <typename T, uint32_t Capacity>
        class SpscPointerRing
        {
            // t % Capacity bleibt beim Überlauf der uint32_t-Zähler nur bei einer Zweierpotenz lückenlos
            static_assert (Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity muss eine Zweierpotenz sein");

        public:
            bool push (T* item) noexcept
            {
                const auto t = tail.load (std::memory_order_relaxed);
                if (t - head.load (std::memory_order_acquire) >= Capacity)
                    return false;
                slots[t % Capacity] = item;
                tail.store (t + 1, std::memory_order_release);
                return true;
            }

            T* pop() noexcept
            {
                const auto h = head.load (std::memory_order_relaxed);
                if (h == tail.load (std::memory_order_acquire))
                    return nullptr;
                T* item = slots[h % Capacity];
                head.store (h + 1, std::memory_order_release);
                return item;
            }

            bool isFull() const noexcept
            {
                return tail.load (std::memory_order_acquire) - head.load (std::memory_order_acquire) >= Capacity;
            }

        private:
            std::array<T*, Capacity> slots {};
            std::atomic<uint32_t> head { 0 }, tail { 0 };
        };
    }

    template <typename T, uint32_t TrashCapacity = 8>
    class RtHandover
    {
    public:
        using Ptr = std::shared_ptr<const T>;

        RtHandover() = default;
        RtHandover (const RtHandover&) = delete;
        RtHandover& operator= (const RtHandover&) = delete;

        // Erst aufrufen, wenn kein anderer Thread mehr zugreift.
        ~RtHandover()
        {
            collectGarbage();
            delete pending.exchange (nullptr);
            delete currentNode;
        }

    private:
        struct Node { Ptr item; };

    public:
        // Vorbereiteter Knoten: prepare() allokiert – außerhalb einer Sperre aufrufen –, post (Prepared&&)
        // reiht ihn danach ohne Allokation und ohne Ausnahme ein. Nicht gepostet, gibt er sein Objekt im Destruktor frei.
        class Prepared
        {
        public:
            Prepared() = default;
            Prepared (Prepared&& other) noexcept : node (std::exchange (other.node, nullptr)) {}
            Prepared& operator= (Prepared&&) = delete;
            ~Prepared() { delete node; }
        private:
            friend class RtHandover;
            explicit Prepared (Node* n) noexcept : node (n) {}
            Node* node = nullptr;
        };

        static Prepared prepare (Ptr item) { return Prepared { new Node { std::move (item) } }; }

        // Lade-/Message-Thread (auch mehrere gleichzeitig): das vorbereitete Objekt wird das Neueste. Ein noch nicht
        // abgeholtes älteres Objekt kommt zurück – der Aufrufer gibt es frei (z. B. erst nach dem Lösen einer Sperre).
        // Das Objekt darf nullptr sein (= „nichts“, z. B. keine Stems). Ein leeres Prepared (schon gepostet) tut nichts.
        Ptr post (Prepared&& prepared) noexcept
        {
            Node* node = std::exchange (prepared.node, nullptr);
            if (node == nullptr)
                return {};
            Ptr displaced;
            if (Node* old = pending.exchange (node, std::memory_order_acq_rel))
            {
                displaced = std::move (old->item);
                delete old;   // item ist leer: gibt nichts Großes frei
            }
            return displaced;
        }

        // Kurzform: prepare + post. Allokiert einen kleinen Knoten, nie im Audio-Thread aufrufen.
        Ptr post (Ptr item) { return post (prepare (std::move (item))); }

        // Audio-Thread.
        bool hasPending() const noexcept { return pending.load (std::memory_order_acquire) != nullptr; }

        // Audio-Thread: übernimmt das neueste gepostete Objekt; das alte wandert in die Rückgabe-Warteschlange.
        // Ist die voll (der Message-Thread hat lange nicht aufgeräumt), bleibt das Neue liegen bis zum nächsten Mal.
        const T* acquireLatest() noexcept
        {
            if (! trash.isFull())
            {
                if (Node* next = pending.exchange (nullptr, std::memory_order_acq_rel))
                {
                    if (currentNode != nullptr)
                        trash.push (currentNode);   // kann nicht scheitern: oben geprüft, nur dieser Thread schiebt
                    currentNode = next;
                    currentItem.store (next->item.get(), std::memory_order_release);
                }
            }
            return currentItem.load (std::memory_order_relaxed);
        }

        // Audio-Thread (oder Message-Thread nur lesend – freigegeben wird ausschließlich in collectGarbage()).
        const T* current() const noexcept { return currentItem.load (std::memory_order_acquire); }

        // Message-Thread (immer derselbe Thread): gibt Abgelegtes frei. Ergebnis = Anzahl freigegebener Knoten.
        int collectGarbage()
        {
            int n = 0;
            while (auto* node = trash.pop())
            {
                delete node;   // letzte Referenz? Dann wird das Objekt hier freigegeben – nie im Audio-Thread
                ++n;
            }
            return n;
        }

    private:
        std::atomic<Node*> pending { nullptr };
        Node* currentNode = nullptr;                    // nur Audio-Thread (und Destruktor)
        std::atomic<const T*> currentItem { nullptr };
        detail::SpscPointerRing<Node, TrashCapacity> trash;
    };
}
