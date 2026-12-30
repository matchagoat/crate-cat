#pragma once

#include "Record.h"
#include "StemSeparator.h"

#include <array>
#include <memory>

// Die Pad-Engine: spielt die Chops einer Platte, monophon (ein neues Pad übernimmt).
//
// Spielmodi („Pads, Chops & Spielmodi“):
//                 GATE an                               GATE aus
//   LOOP   läuft, solange gehalten; Loslassen stoppt   Antippen startet, läuft weiter; nochmal tippen stoppt
//   TRIG   spielt einmal, Loslassen bricht ab          spielt bei jedem Anschlag einmal komplett durch
//
// Gegen Klicks: Jeder Einsatz blendet kurz ein, jedes Ende kurz aus. Bei Pad-Wechsel, Neuanschlag und
// am Loop-Punkt läuft die alte Stimme als "Ausklang" weiter (liest einfach weiter in der Datei) und
// wird ausgeblendet, während die neue einblendet – das ergibt automatisch eine Überblendung.
//
// Transpose (Pitch ohne TAPE): jede Stimme läuft dann durch einen eigenen Time-Stretcher (Signalsmith Stretch),
// der die Tonhöhe ändert, das Tempo aber nicht. Weil die ganze Platte im Speicher liegt, wird der Stretcher beim
// Start mit dem Chop-Anfang „vorgefüttert“ (outputSeek) – das Pad klingt sofort, ohne die ~120 ms Verzögerung.
//
// Stems: Sind alle vier Stems hörbar, spielt das Original (beste Qualität, bitgleich wie vorher). Ist einer
// stumm oder auf Solo, liest jede Stimme stattdessen die Summe der hörbaren Stems. Der Wechsel ist eine kurze
// Überblendung (kStemFadeSeconds) – auch wenn die Stems erst fertig werden, während schon etwas stumm geschaltet ist.
namespace dig
{
    struct StretchBank;   // Stretcher + Puffer, vorab angelegt (Audio-Thread allokiert nie)

    enum class PlayMode { loop, trig };

    class SamplePlayer
    {
    public:
        static constexpr double kFadeInSeconds = 0.002;
        static constexpr double kFadeOutSeconds = 0.005;
        static constexpr int kMaxTails = 3;
        static constexpr double kStemFadeSeconds = 0.02;

        SamplePlayer();
        ~SamplePlayer();
        SamplePlayer (SamplePlayer&&) noexcept;
        SamplePlayer& operator= (SamplePlayer&&) noexcept;

        // Legt auch die Stretcher an (allokiert) – nicht im Audio-Thread aufrufen.
        // cheaperStretch (Settings „Pad engine: Echtzeit“): kürzere FFT-Blöcke, seltener gerechnet – weniger Rechenlast.
        void prepare (double hostSampleRate, bool cheaperStretch = false);

        // Nur aufrufen, wenn isSilent() (sonst bricht der Klang hart ab). nullptr = keine Platte.
        // Übernimmt die Chops der Platte.
        void setRecord (const Record* newRecord) noexcept;
        const Record* getRecord() const noexcept { return record; }

        // Neue Chops (PICK, Würfel, ½/2x) – jederzeit, auch während ein Pad spielt: hat sich der Chop des
        // spielenden Pads geändert, blendet es weich auf den neuen Chop über (vom Anfang).
        void setChops (const ChopSet& newChops) noexcept;
        const ChopSet& getChops() const noexcept { return chops; }

        // Stems der Platte (nur Zeiger, gehört dem Aufrufer und muss leben, solange er gesetzt ist).
        // Passt er nicht zur Platte (andere ID oder Länge), gilt er als nullptr. Jederzeit aufrufbar, allokiert nicht.
        void setStems (const StemSet* newStems) noexcept;
        bool hasStems() const noexcept { return stems != nullptr; }
        // Stems werden blockweise fertig. Jede Stimme liest sie nur, wenn ihre Stelle (Chop mit Rand bzw. Lesebereich)
        // fertig ist – sonst das Original. Geprüft bei jedem render(); wird eine Stelle fertig, blendet sie weich über,
        // eine offene Stelle (PICK) schaltet sofort aufs Original (dort stehen noch unfertige Werte).
        bool isMainVoiceOnStems() const noexcept { return main.active && main.stemsReady; }
        // Hörbar je Stem (Reihenfolge StemIndex: VOX, DRUMS, BASS, MUSIC): 1 = an, 0 = stumm.
        void setStemMix (const std::array<float, kNumStems>& audible) noexcept;
        // Spielt (bzw. blendet gerade zu) die Stem-Mischung statt des Originals?
        bool isPlayingStems() const noexcept { return mixTarget[0] < 0.5f; }
        // Pegel je Stem (Spitze an der hörbaren Stelle des spielenden Pads, vor Stumm/Solo) seit der letzten Abfrage.
        std::array<float, kNumStems> takeStemPeaks() noexcept;

        void setMode (PlayMode newMode, bool newGate) noexcept { mode = newMode; gate = newGate; }

        // Varispeed (TAPE): 1 = normal, 2 = doppelt so schnell und eine Oktave höher, 0,5 = halb so schnell.
        // Wirkt sofort, auch auf eine klingende Stimme (wie ein Plattenspieler, der schneller dreht). Begrenzt auf 0,25…4.
        void setVarispeed (double factor) noexcept;
        double getVarispeed() const noexcept { return varispeed; }

        // Transpose ohne Tempo-Änderung, −24…+24 Halbtöne (0 = aus, dann kein Stretcher im Signalweg).
        // Wechsel 0 ↔ nicht 0 während ein Pad spielt: weiche Überblendung an derselben Stelle.
        // Wirkt erst nach prepare() (vorher gibt es keine Stretcher).
        void setTranspose (double semitones) noexcept;
        double getTranspose() const noexcept { return transpose; }
        bool isTransposing() const noexcept { return transpose > 1.0e-9 || transpose < -1.0e-9; }

        // Tempo ohne Tonhöhe (SYNC): 1 = Original, 1,25 = 25 % schneller, Tonhöhe bleibt (Time-Stretch). 0,25…4.
        // Wirkt sofort auf klingende Stimmen; Wechsel 1 ↔ nicht 1 beim Spielen = weiche Überblendung an derselben Stelle.
        void setTimeRatio (double ratio) noexcept;
        double getTimeRatio() const noexcept { return timeRatio; }
        // Läuft gerade ein Stretcher mit (Transpose oder Tempo ≠ 1)?
        bool needsStretch() const noexcept { return isTransposing() || timeRatio > 1.0 + 1.0e-9 || timeRatio < 1.0 - 1.0e-9; }
        PlayMode getMode() const noexcept { return mode; }
        bool isGate() const noexcept { return gate; }

        void padDown (int pad) noexcept;
        void padUp (int pad) noexcept;
        void allOff() noexcept;      // alles weich ausblenden

        // Addiert das Signal in [startSample, startSample + numSamples) aller Kanäle.
        void render (float* const* channels, int numChannels, int startSample, int numSamples) noexcept;

        // Pad, das gerade spielt (nicht ausklingend), sonst −1.
        int activePad() const noexcept;
        // Position im Chop des aktiven Pads, 0…1 (0 wenn keins spielt).
        float progress() const noexcept;
        // Keine Stimme mehr hörbar (auch kein Ausklang).
        bool isSilent() const noexcept;

    private:
        struct Voice
        {
            bool active = false;
            bool releasing = false;
            int pad = -1;
            double pos = 0.0;        // Position in Frames der Datei
            float gain = 0.0f;
            float gainStep = 0.0f;   // pro Ausgabe-Sample
            float fadeOutStep = 0.0f;
            int slot = -1;           // Stretcher-Platz, −1 = direkt lesen (kein Transpose)
            double readPos = 0.0;    // Lese-Position des Stretcher-Eingangs (läuft der Ausgabe voraus)
            bool stemsReady = false; // Stems an der Lesestelle fertig getrennt?
            float stemBlend = 0.0f;  // 0 = Original, 1 = Stem-Mischung (weich bei später fertigen Stems)
        };

        void startMain (int pad, double startPos) noexcept;
        void retireMain() noexcept;          // Hauptstimme -> Ausklang
        void release (Voice& v) noexcept;
        bool chopIsPlayable (int pad) const noexcept;
        float readSample (const std::vector<float>& data, double pos) const noexcept;
        float readSample (const std::vector<int16_t>& data, const std::vector<float>& scales, double pos) const noexcept;   // Stems (16 bit)
        void readFrame (double pos, float blend, float& left, float& right) const noexcept;   // Original bzw. Stem-Mischung
        bool voiceStemsReady (const Voice& v, int numSamples, bool wholeChop) const noexcept;
        void updateVoiceStems (Voice& v, int numSamples, bool wholeChop) noexcept;
        void updateMixTargets (bool jump) noexcept;
        void addVoice (Voice& v, float& left, float& right) noexcept;
        int freeSlot() const noexcept;
        void startStretch (Voice& v) noexcept;
        void refill (Voice& v) noexcept;

        double hostRate = 44100.0;
        double baseSpeed = 1.0;              // Datei-Frames pro Ausgabe-Sample bei normalem Tempo (Samplerate Datei / DAW)
        double varispeed = 1.0;              // TAPE-Faktor
        double speed = 1.0;                  // = baseSpeed * varispeed
        double transpose = 0.0;
        double timeRatio = 1.0;
        double outSpeed = 1.0;               // Datei-Frames pro Ausgabe-Sample an der hörbaren Stelle = speed * timeRatio
        std::unique_ptr<StretchBank> bank;
        void stretchNeedChanged (bool wasNeeded) noexcept;
        const Record* record = nullptr;
        const StemSet* stems = nullptr;
        std::array<float, kNumStems> stemAudible { 1.0f, 1.0f, 1.0f, 1.0f };
        std::array<float, kNumStems + 1> mixGain { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };     // [0] = Original, [1 + s] = Stem s
        std::array<float, kNumStems + 1> mixTarget { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        bool mixMoving = false;
        float mixStep = 0.001f;   // Überblend-Schritt je Ausgabe-Sample (aus kStemFadeSeconds)
        std::array<float, kNumStems> stemPeaks {};
        ChopSet chops {};
        PlayMode mode = PlayMode::loop;
        bool gate = true;

        Voice main;
        std::array<Voice, kMaxTails> tails {};
    };
}
