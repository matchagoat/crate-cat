#pragma once

#include "PadMap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// Eine geladene Platte: dekodierte Audiodaten + die 7 Chops (Ausschnitte für die Pads).
// Wird im Hintergrund gebaut und danach NIE mehr verändert (der Audio-Thread liest nur).
namespace dig
{
    // brauchbare Abtastrate (endlich, mind. 8 kHz – darunter wird z. B. der K-Filter der Lautheit instabil)
    inline bool isUsableSampleRate (double fs) noexcept { return std::isfinite (fs) && fs >= 8000.0; }

    struct AudioData
    {
        double sampleRate = 44100.0;
        int64_t numFrames = 0;
        std::vector<float> left;
        std::vector<float> right;   // leer = Mono

        bool isStereo() const noexcept { return ! right.empty(); }
        double lengthSeconds() const noexcept { return sampleRate > 0.0 ? (double) numFrames / sampleRate : 0.0; }
    };

    // Ein Chop in Frames der Datei.
    struct ChopRegion
    {
        int64_t start = 0;
        int64_t length = 0;
        int bars = 0;          // Länge in Takten (1, 2, 4); 0 = kein Takt bekannt (gleich lange Platzhalter)

        int64_t end() const noexcept { return start + length; }
    };

    using ChopSet = std::array<ChopRegion, kNumPads>;

    // 7 gleich lange, lückenlose Abschnitte (Platzhalter bis zur Analyse).
    // Der Rest einer ungeraden Teilung landet im letzten Chop.
    inline ChopSet makeEqualChops (int64_t numFrames) noexcept
    {
        ChopSet chops {};
        if (numFrames <= 0)
            return chops;

        const int64_t base = numFrames / kNumPads;
        for (int i = 0; i < kNumPads; ++i)
        {
            chops[(size_t) i].start = base * i;
            chops[(size_t) i].length = (i == kNumPads - 1) ? numFrames - base * i : base;
        }
        return chops;
    }

    inline bool operator== (const ChopRegion& a, const ChopRegion& b) noexcept
    {
        return a.start == b.start && a.length == b.length && a.bars == b.bars;
    }
    inline bool operator!= (const ChopRegion& a, const ChopRegion& b) noexcept { return ! (a == b); }

    // Frames der Datei ↔ Frames im Speicher: Platten über 48 kHz werden beim Laden auf 48 kHz umgerechnet.
    // Im Projekt stehen Chop-Positionen weiter in Frames der Datei (Format v0.1.0), im Speicher in Frames der Platte.
    // toRecord (fileFrames) == recordFrames (gleiche Formel wie RateConverter::outputLength). Stabil ist Platte → Datei → Platte
    // (exakt). Datei → Platte → Datei dagegen nicht immer: ungerade Positionen bei 96 kHz bzw. allgemein bei 88,2 kHz rutschen
    // beim ersten Speichern um ±1 Datei-Frame (≈ 10–20 µs, unhörbar), danach bleibt es gleich.
    struct FrameMap
    {
        double fileRate = 0.0, recordRate = 0.0;   // 0 oder gleich = nichts umzurechnen
        int64_t fileFrames = 0, recordFrames = 0;

        bool isIdentity() const noexcept
        {
            return ! (fileRate > 0.0) || ! (recordRate > 0.0) || std::abs (fileRate - recordRate) < 1.0e-9;
        }
        int64_t toRecord (int64_t fileFrame) const noexcept
        {
            return isIdentity() ? fileFrame : (int64_t) std::llround ((double) fileFrame * recordRate / fileRate);
        }
        int64_t toFile (int64_t recordFrame) const noexcept
        {
            return isIdentity() ? recordFrame : (int64_t) std::llround ((double) recordFrame * fileRate / recordRate);
        }
        // Anfang und Ende einzeln umrechnen (aneinanderliegende Chops bleiben lückenlos)
        ChopSet toRecord (const ChopSet& fileChops) const noexcept { return convert (fileChops, true); }
        ChopSet toFile (const ChopSet& recordChops) const noexcept { return convert (recordChops, false); }

    private:
        ChopSet convert (const ChopSet& in, bool toRec) const noexcept
        {
            if (isIdentity())
                return in;
            ChopSet out = in;
            const int64_t limit = toRec ? recordFrames : fileFrames;
            for (auto& c : out)
            {
                if (c.length <= 0)
                    continue;
                const int64_t s = std::clamp<int64_t> (toRec ? toRecord (c.start) : toFile (c.start), 0, limit);
                const int64_t e = std::clamp<int64_t> (toRec ? toRecord (c.end()) : toFile (c.end()), s, limit);
                c.start = s;
                c.length = e - s;
            }
            return out;
        }
    };

    struct Record
    {
        AudioData audio;
        // Datei, wie sie auf der Platte liegt: > 48 kHz wird audio umgerechnet; 0 = wie audio
        double fileSampleRate = 0.0;
        int64_t fileNumFrames = 0;
        FrameMap frameMap() const noexcept
        {
            return fileSampleRate > 0.0 ? FrameMap { fileSampleRate, audio.sampleRate, fileNumFrames, audio.numFrames }
                                        : FrameMap { audio.sampleRate, audio.sampleRate, audio.numFrames, audio.numFrames };
        }
        ChopSet chops {};     // Chops beim Laden (später geänderte Chops kommen getrennt, siehe SamplePlayer::setChops)
        uint64_t id = 0;      // eindeutig je Platte im Prozess (P2: geteilte Platte = gleiche ID), damit Chop-Änderungen zur richtigen Platte finden
        double bpm = 0.0;     // erkanntes Tempo (0 = keins) – Grundlage für SYNC
        int keyTonic = -1;    // erkannte Tonart 0 = C … 11 = B (-1 = keine) – Grundlage für Key-Lock
        bool keyMinor = false;
        double tuningCents = 0.0;   // Stimmung der Platte gegenüber 440 Hz
        float loudnessGain = 1.0f;  // Faktor auf die Ziel-Lautheit (wirkt am Ausgang, Audiodaten bleiben roh)
    };
}
