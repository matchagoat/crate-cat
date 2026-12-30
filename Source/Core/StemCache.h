#pragma once

#include "StemSeparator.h"

#include <JuceHeader.h>

#include <cstdint>
#include <memory>

namespace dig
{
    // Fingerabdruck einer Platte (Samples, Länge, Samplerate): gleiche Datei = gleicher Wert, auch umbenannt/verschoben
    uint64_t audioFingerprint (const AudioData& audio) noexcept;

    // Festplatten-Cache für getrennte Platten (bestätigt: ~/Library/Caches/Crate Cat/Stems, höchstens 2 GB).
    // Je Platte eine Datei „<schlüssel>.digstems“: 16 bit je Sample mit eigener Skalierung je Block und Kanal (≈ 96 dB Abstand,
    // genau wie im Speicher),
    // ein 3-min-Song ≈ 130 MB. Älteste (zuletzt benutzte) fliegen raus, wenn die Grenze überschritten ist.
    // Nur aus Hintergrund-Threads benutzen (Datei-I/O).
    class StemCache
    {
    public:
        StemCache (juce::File directory, int64_t maxBytes);

        static juce::File defaultDirectory();
        static constexpr int64_t kDefaultMaxBytes = (int64_t) 2 * 1024 * 1024 * 1024;

        // nullptr, wenn nichts da ist oder die Datei nicht zur Platte passt (Länge, Samplerate, Kanäle) oder kaputt ist.
        // Treffer zählen als „benutzt“ (bleiben beim Aufräumen länger).
        std::shared_ptr<StemSet> load (uint64_t key, const AudioData& audio) const;
        bool store (uint64_t key, const StemSet& set) const;   // schreibt erst in eine Temp-Datei, dann umbenennen; räumt auf
        void trim() const;                                     // älteste löschen, bis die Grenze passt
        juce::File fileFor (uint64_t key) const;
        int64_t totalBytes() const;

    private:
        juce::File dir;
        int64_t maxBytes;
    };
}
