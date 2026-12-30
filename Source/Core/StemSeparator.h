#pragma once

#include "Record.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Stem-Trennung: eine Platte in VOX / DRUMS / BASS / MUSIC zerlegen.
// Läuft im Hintergrund (nie im Audio-Thread). Das eigentliche Netz (HTDemucs) steckt hinter StemModel,
// damit die Abschnitts-Logik auch ohne Modell testbar ist.
namespace dig
{
    enum StemIndex { kStemVox = 0, kStemDrums, kStemBass, kStemMusic, kNumStems };
    const char* stemName (int stem) noexcept;   // "VOX", "DRUMS", "BASS", "MUSIC"

    // Ein Stem im Speicher: 16 bit je Sample, mit eigener Skala je Block von 32768 Frames und Kanal –
    // halb so viel Platz wie float, und auch leise Stellen/Stems nutzen die vollen 16 bit (Rundungsrauschen ≈ 96 dB unter
    // der Spitze des Blocks). Lesen ist allokationsfrei (Audio-Thread).
    struct StemAudio
    {
        static constexpr int kScaleShift = 15;
        static constexpr int64_t kScaleBlock = (int64_t) 1 << kScaleShift;

        double sampleRate = 44100.0;
        int64_t numFrames = 0;
        std::vector<int16_t> left;
        std::vector<int16_t> right;              // leer = Mono
        std::vector<float> leftScale, rightScale;   // je Block: Wert = Sample · Skala

        bool isStereo() const noexcept { return ! right.empty(); }
        static int64_t numScaleBlocks (int64_t frames) noexcept { return (frames + kScaleBlock - 1) >> kScaleShift; }
        // Kanal 1 bei Mono = links. Kein Bereichs-Check (Aufrufer prüft numFrames).
        float sample (int channel, int64_t i) const noexcept
        {
            return channel == 1 && isStereo() ? (float) right[(size_t) i] * rightScale[(size_t) (i >> kScaleShift)]
                                              : (float) left[(size_t) i] * leftScale[(size_t) (i >> kScaleShift)];
        }
        // Speicher anlegen (Stille). Allokiert.
        void allocate (double rate, int64_t frames, bool stereo);
        // Block `block` eines Kanals aus float schreiben (count = Frames des Blocks): Skala aus seiner Spitze, dann runden
        void setBlock (int channel, int64_t block, const float* values, int64_t count) noexcept;
        // Allokieren: Frames [from, to) als float (für Analyse/Export; nie im Audio-Thread). to < 0 = bis zum Ende.
        AudioData toFloat (int64_t from = 0, int64_t to = -1) const;
        static StemAudio fromFloat (const AudioData& audio);
        size_t bytes() const noexcept
        {
            return (left.size() + right.size()) * sizeof (int16_t) + (leftScale.size() + rightScale.size()) * sizeof (float);
        }
    };

    // Ergebnis: vier Spuren mit Samplerate, Länge und Kanalzahl der Platte.
    // Seit 4.3 wird es blockweise gefüllt, während der Audio-Thread schon liest: Ein Block wird nur einmal geschrieben
    // und erst danach als fertig markiert (release); gelesen werden nur fertige Blöcke (acquire). Fertig bleibt fertig.
    // numBlocks == 0 heißt „alles fertig“ (z. B. in Tests direkt gebaute Stems).
    struct StemSet
    {
        std::array<StemAudio, kNumStems> stems;
        uint64_t recordId = 0;
        double secondsTaken = 0.0;   // Rechenzeit (für Anzeige/Messung)
        double mixPower = 0.0;       // mittlere Leistung des Mono-Mixes der Platte (Bezug für den vox-Tag; 0 = unbekannt)

        StemSet() = default;
        StemSet (const StemSet&) = delete;
        StemSet& operator= (const StemSet&) = delete;

        void initBlocks (int64_t framesPerBlock);                    // nach dem Anlegen der Spuren (allokiert)
        void markBlockReady (int block) noexcept;
        bool isRangeReady (int64_t fromFrame, int64_t toFrame) const noexcept;   // [from, to) in Frames der Platte
        bool isComplete() const noexcept;
        double readyFraction() const noexcept;
        int getNumBlocks() const noexcept { return numBlocks; }
        int64_t getBlockFrames() const noexcept { return blockFrames; }

    private:
        int64_t blockFrames = 0;
        int numBlocks = 0;
        std::unique_ptr<std::atomic<uint8_t>[]> blockReady;
        std::atomic<int> readyBlocks { 0 };
    };

    // Ein Abschnitt durch das Netz: Eingänge/Ausgänge im Format des exportierten HTDemucs-Kerns
    //   mix [2][kSegment] (normiert) · mag [4][kBins][kFrames] (Re0, Im0, Re1, Im1)
    //   specOut [4 Quellen][4][kBins][kFrames] · timeOut [4 Quellen][2][kSegment]   (Quellen: drums, bass, other, vocals)
    class StemModel
    {
    public:
        virtual ~StemModel() = default;
        virtual bool run (const float* mix, const float* mag, float* specOut, float* timeOut, std::string& error) = 0;
        // Eine Trennung ist vorbei (fertig, abgebrochen oder Fehler) – Zwischenspeicher fürs Rechnen freigeben.
        virtual void releaseScratch() {}
    };

    struct StemCallbacks
    {
        std::function<bool()> shouldCancel;               // true -> abbrechen (Ergebnis leer)
        std::function<void (double fraction)> progress;   // 0 … 1
        // Stellen, die zuerst getrennt werden (Chops in Frames der Platte, Pad 1 zuerst). Wird vor jedem Abschnitt
        // neu gefragt – geänderte Chops (PICK, Würfel) kommen also sofort dran.
        std::function<ChopSet()> priority;
        // Speicher für das Ergebnis steht (noch leer) – ab jetzt kann der Audio-Thread fertige Blöcke lesen
        std::function<void (std::shared_ptr<const StemSet>)> started;
        std::function<void()> blockReady;                 // nach jedem neu fertigen Block
        uint64_t recordId = 0;                            // wird ins Ergebnis geschrieben (vor started)
    };

    // Zerlegt die ganze Platte. Andere Samplerates werden für das Netz auf 44,1 kHz umgerechnet und zurück.
    // Rückgabe: fertiges (vollständiges) Ergebnis; nullptr bei Abbruch oder Fehler (error sagt warum; bei Abbruch leer).
    std::shared_ptr<StemSet> separateStems (const AudioData& audio, StemModel& model, const StemCallbacks& callbacks,
                                            std::string& error);

    // So viel Rand (Sekunden) um jeden Chop wird mit getrennt (Vorlauf des Time-Stretchers, Ausklang)
    constexpr double kStemChopMarginSeconds = 0.5;
    // Ist der Bereich jedes Chops (mit Rand) fertig?
    bool stemsReadyForChops (const StemSet& set, const ChopSet& chops, double sampleRate) noexcept;

    // vox-Tag eines Chops: VOX hat mind. 10 % der Energie aller Stems im Chop und ist nicht leiser als −15 dB unter dem
    // Pegel der ganzen Platte (sonst zählen leise Intros mit Melodie-Instrument). Gemessen an 3 Songs + Instrumental-Versionen.
    constexpr double kVoxTagShare = 0.10;
    constexpr double kVoxTagLevelDb = -15.0;
    // −1 = Stelle noch nicht getrennt, 0 = kein Gesang, 1 = Gesang
    int chopHasVocals (const StemSet& set, const ChopRegion& chop) noexcept;

    // Bezugspegel für den vox-Tag: Varianz des Mono-Mixes der Platte (StemSet::mixPower). Frisch getrennt und aus dem
    // Cache geladen wird gleich gerechnet.
    double mixPowerOf (const AudioData& audio) noexcept;

    // Anteil eines Stems an der Energie aller 4 über die ganze Platte (0 … 1; nur für vollständige Stems sinnvoll)
    double stemShare (const StemSet& set, int stem) noexcept;
    // „VOX leer“: unter 2 % der ganzen Platte – Instrumental-Versionen 0,1–0,2 %, Songs mit Gesang 20–66 % (gemessen)
    constexpr double kVoxEmptyShare = 0.02;

    // Abtastraten-Wandlung (gefensterter Sinc, 64 Stützstellen) – öffentlich für Tests
    std::vector<float> resample (const std::vector<float>& input, double fromRate, double toRate, int64_t outputLength);
    // Nur die Ausgabe-Samples [outFrom, outTo) berechnen (nach out[0 …]); liest dafür nur den nötigen Teil des Eingangs
    void resampleRange (const float* input, int64_t inputLength, double fromRate, double toRate,
                        float* out, int64_t outFrom, int64_t outTo);
    // Wie resampleRange, der Eingang liegt aber nur als Fenster [windowStart, windowStart + windowLength) eines Signals der
    // Länge inputLength vor (muss alles Nötige enthalten; Ergebnis dann bitgleich zu resampleRange)
    void resampleRangeWindow (const float* window, int64_t windowStart, int64_t windowLength, int64_t inputLength,
                              double fromRate, double toRate, float* out, int64_t outFrom, int64_t outTo);
    // Wie viele Eingangs-Samples links/rechts eines Ausgabe-Samples resampleRange braucht
    double resampleReach (double fromRate, double toRate) noexcept;
}
