#pragma once

#include <JuceHeader.h>
#include "Core/Record.h"
#include "Core/RecordLoader.h"
#include "Core/RtHandover.h"
#include "Core/SamplePlayer.h"
#include "Core/PeakMap.h"
#include "Core/TempoAnalyzer.h"
#include "Core/TempoSync.h"
#include "Core/ChopPicker.h"
#include "Core/KeyAnalyzer.h"
#include "Core/KeyLock.h"
#include "Core/StemSeparator.h"
#include "Core/TiltEq.h"
#include "Core/Crate.h"
#include "Core/RecentExports.h"
#include "Core/Take.h"
#include "Core/RecordFetcher.h"
#include "Core/CatalogCounter.h"
#include "Core/Setup.h"
#include "Core/Installer.h"
#include "Core/DigFilter.h"
#include "Core/RecordHistory.h"
#include "Core/RecordInfo.h"
#include "Core/DigSession.h"
#include "AppSettings.h"
#include "Exporter.h"

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>

// Was die Oberfläche über die geladene Datei wissen muss (Kopie, thread-sicher abholbar).
struct RecordStatus
{
    enum class State { empty, loading, ready, error };

    State state = State::empty;
    juce::String path;        // bleibt auch bei Fehler erhalten, damit das Projekt ihn nicht verliert
    juce::String fileName;
    juce::String error;       // bei state == ready: Meldung zu einem fehlgeschlagenen NEUEN Ladeversuch
    juce::String missingPath; // V4: diese geholte Platte fehlt (Cache geräumt) – RE-DIG kann sie zurückholen
    double lengthSeconds = 0.0;
    double sampleRate = 0.0;
    double fileSampleRate = 0.0;   // Rate der Datei (über 48 kHz: beim Laden umgerechnet)
    bool stereo = false;
    std::array<double, dig::kNumPads> chopStartSeconds {};
    std::array<double, dig::kNumPads> chopEndSeconds {};
    std::array<int64_t, dig::kNumPads> chopStartFrame {};
    std::array<int64_t, dig::kNumPads> chopEndFrame {};
    std::array<int, dig::kNumPads> chopBars {};   // Länge in Takten (0 = ohne Tempo, gleich lange Stücke)
    std::array<bool, dig::kNumPads> chopIsAlternative {};   // Würfel am Pad benutzt (nochmal = zurück)
    int chopVersion = 0;                          // zählt jede Chop-Änderung (für die Anzeige)
    int chopsDroppedVersion = 0;                  // RD3: Projekt-Chops passten nicht (Platte anders lang) – Hinweis, bis sich die Chops ändern
    uint64_t recordId = 0;
    std::shared_ptr<const dig::PeakMap> peaks;   // Wellenform für die Anzeige (geteilt, nie verändert)

    // Tempo (Schritt 2.2). bpm == 0 -> kein Tempo erkannt.
    double bpm = 0.0;
    std::shared_ptr<const std::vector<int64_t>> beats;      // alle Beats in Frames
    std::shared_ptr<const std::vector<int64_t>> barStarts;  // Taktanfänge in Frames

    // Platten-Info aus record.json neben der Datei: nur bei geholten Platten, sonst nullptr
    std::shared_ptr<const dig::RecordInfo> info;

    // Tonart (Schritt 2.4), z. B. "A#" oder "A#m"; leer -> keine Tonart erkannt.
    juce::String key;
    int keyTonic = -1;            // 0 = C … 11 = B (Key-Lock, Schritt 3.5)
    bool keyMinor = false;
    double tuningCents = 0.0;     // Stimmung gegenüber 440 Hz

    // Lautheit: gemessen beim Laden, Faktor auf −16 LUFS (wirkt am Ausgang)
    double loudnessLufs = 0.0;    // dig::loudness::kSilentLufs = still / nicht messbar
    float loudnessGain = 1.0f;
};

// Stand der Stem-Trennung für die Oberfläche
struct StemStatus
{
    enum class State { none, running, ready, unavailable, error };

    State state = State::none;   // none = keine Platte / Trennung aus
    double progress = 0.0;       // 0 … 1
    bool padsReady = false;      // Stellen aller 7 Pads getrennt (bei ready immer true)
    int padsDone = 0;            // so viele Pads haben ihre Stelle schon getrennt (der Mixer wirkt dort schon)
    bool fromCache = false;      // aus dem Festplatten-Cache geladen statt gerechnet
    double voxShare = -1.0;      // VOX-Anteil der ganzen Platte (−1 = noch unbekannt, erst wenn fertig)
    bool accelerated = false;    // rechnet (zuletzt) über Core ML statt nur CPU
    double seconds = 0.0;        // Rechenzeit, wenn fertig
    juce::String message;        // bei unavailable / error: warum
    uint64_t recordId = 0;       // zu welcher Platte
};

class DigAudioProcessor final : public juce::AudioProcessor,
                                private juce::Timer
{
public:
    static inline const juce::String kModeParamId = "mode";   // 0 = LOOP, 1 = TRIG
    static inline const juce::String kGateParamId = "gate";
    static inline const juce::String kOutputParamId = "output";   // −24 … +6 dB Ausgangslautstärke
    static inline const juce::String kTiltParamId = "tilt";   // -1 = dark … 0 = neutral … +1 = bright
    static inline const juce::String kPitchParamId = "pitch"; // -12 … +12 Halbtöne
    static inline const juce::String kTapeParamId = "tape";   // an: Tonhöhe + Tempo zusammen (Varispeed)
    static inline const juce::String kKeyLockParamId = "keylock"; // 0 = aus, 1 = halten, 2 … 13 = Ziel C … B
    static inline const juce::String kStemLockParamId = "stem_lock"; // LOCK („keeps mutes“): Mutes/Solos bleiben bei neuer Platte
    // Stems, Reihenfolge dig::StemIndex: VOX, DRUMS, BASS, MUSIC
    static inline const std::array<juce::String, dig::kNumStems> kStemOnParamIds { "stem_vox", "stem_drums", "stem_bass", "stem_music" };
    static inline const std::array<juce::String, dig::kNumStems> kStemSoloParamIds { "solo_vox", "solo_drums", "solo_bass", "solo_music" };

    DigAudioProcessor();
    ~DigAudioProcessor() override;

    //== Audio ===================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //== Editor ==================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    //== Infos ===================================================================
    const juce::String getName() const override;
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    //== Zustand (wird im DAW-Projekt gespeichert) ==============================
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //== Parameter (automatisierbar) ==============================================
    juce::AudioProcessorValueTreeState parameters;

    dig::PlayMode getPlayMode() const noexcept;
    bool isGateOn() const noexcept;
    void setPlayMode (dig::PlayMode mode);   // aus der Oberfläche (meldet die Änderung an den Host)
    void setGateOn (bool shouldBeOn);
    float getTilt() const noexcept;
    float getOutputDb() const noexcept;
    float currentOutputGain() const noexcept;   // Lautheit der Platte im Player × OUTPUT (nur Audio-Thread / prepare)
    float getPitch() const noexcept;      // Halbtöne
    bool isTapeOn() const noexcept;
    void setTapeOn (bool shouldBeOn);
    // Abspiel-Faktor, den TAPE gerade ergibt (1 = normal); ohne TAPE immer 1 (dann Pitch per Time-Stretch).
    double getTapeSpeed() const noexcept;

    //== Key-Lock (Schritt 3.5) ===================================================
    // Hält die Tonart bei TAPE (dann ändert TAPE nur das Tempo) oder bringt die Platte in eine Ziel-Tonart.
    int getKeyLock() const noexcept;          // dig::kKeyLockOff / kKeyLockHold / kKeyLockFirstTarget + Tonart
    void setKeyLock (int choice);             // aus der Oberfläche (meldet die Änderung an den Host)
    // Was Pitch, TAPE und Key-Lock zusammen gerade ergeben (für die Anzeige; nutzt die Tonart der geladenen Platte)
    dig::PitchPlan getPitchPlan() const;
    // Tonart, die gerade zu hören ist, z. B. "C#m"; leer ohne erkannte Tonart
    juce::String getSoundingKey() const;

    //== Datei laden ===============================================================
    // Startet das Laden im Hintergrund. Der Klang wechselt erst, wenn die Datei fertig ist.
    void loadFile (const juce::File& file);
    bool isSupportedFile (const juce::File& file) const;
    juce::String getSupportedWildcard() const { return formatManager.getWildcardForAllFormats(); }
    RecordStatus getRecordStatus() const;
    // Für Tests: wartet, bis kein Ladevorgang mehr läuft. false bei Zeitüberschreitung.
    bool waitForLoadToFinish (int timeoutMs) const;
    // Für Tests (Lade-Rennen): laufen im Loader-Thread – vor dem Übergeben der fertigen Platte an Engine +
    // Anzeige bzw. vor dem Start der Stem-Trennung.
    // Alle Test-Hooks: atomare Zeiger (der Lade-/Stem-Thread liest sie ohne Sperre, TSan); die Funktion muss leben und
    // der Zeiger gesetzt bleiben, bis kein Job mehr läuft (Tests: testing::ScopedHook / setHook + clearHook).
    using TestHook = std::atomic<const std::function<void()>*>;
    static inline TestHook testBeforePublishRecord { nullptr };
    static inline TestHook testBeforeStemStart { nullptr };
    // Für Tests: läuft im Loader-Thread nach der Analyse, direkt vor dem Übergeben (außerhalb des inneren try)
    static inline TestHook testBeforeHandover { nullptr };
    // Für Tests: läuft am Anfang des Stem-Jobs; gesetzt startet der Job auch ohne Stem-Engine
    static inline TestHook testInStemJob { nullptr };
    // so lange wartet processBlock im Offline-Modus (Bounce/Freeze) höchstens auf Platte und Stems
    static inline double offlineWaitLimitSeconds = 60.0;
    // Für Tests: zählt, wie oft der Offline-Modus die Bereitschaft wirklich prüft
    std::atomic<int> offlineReadyChecksForTests { 0 };
    // Für Tests: die Platte der Anzeige, ohne sie festzuhalten (abgelaufen = Speicher freigegeben)
    std::weak_ptr<const dig::Record> getCurrentRecordForTests() const;

    //== Platten aus Discogs + YouTube ===================================
    // NEXT RECORD: sucht im Hintergrund eine Platte (Discogs), holt den Ton (yt-dlp, Cache) und lädt sie dann wie eine
    // gezogene Datei. Die alte Platte spielt weiter, bis die neue da ist. Nochmal während des Holens = neu anfangen.
    void digNextRecord (bool forwardInHistory = true);   // false = „dig“ im Filter-Sheet: immer eine neue Platte
    void cancelDig();
    // V4 RE-DIG: fehlende Platte (RecordStatus::missingPath) neu herunterladen und mit den Projekt-Chops laden.
    // false = keine fehlende Platte. Fortschritt / Fehler wie beim Graben (getDigStatus, redownload = true).
    bool redigMissingRecord();
    dig::fetch::Status getDigStatus() const;
    // Verlauf: ◀ lädt die vorige geholte Platte sofort aus dem Cache (bricht ein laufendes Holen ab);
    // NEXT RECORD geht erst im Verlauf vorwärts und gräbt erst am Ende eine neue. Fehlende Dateien fallen raus.
    bool digBack();                              // false = keine vorige Platte
    bool canDigBack() const;
    bool hasDigForward() const;                  // NEXT RECORD lädt aus dem Verlauf statt zu graben
    bool digForward();                           // ▶: nur im Verlauf vor (gräbt nie); false = keine nächste
    juce::String getHistoryPosition() const;     // „3/5“; leer, wenn die Platte nicht aus dem Verlauf ist
    // Vorladen: Nach jeder gegrabenen Platte holt Crate Cat still die nächste (ohne Anzeige, ohne Laden). NEXT RECORD am
    // Ende des Verlaufs nimmt sie sofort; läuft das Vorladen noch, übernimmt NEXT RECORD es (Anzeige wie beim Graben).
    // getDigStatus zeigt nur Holen, auf das du wartest – ein stilles Vorladen und seine Fehler bleiben unsichtbar.
    bool isNextRecordReady() const;              // NEXT RECORD lädt sofort (Verlauf vorwärts oder vorgeladen)
    bool isPreloading() const;                   // holt gerade still die nächste Platte
    void setDigPreloadEnabled (bool shouldPreload) noexcept { digSession.setPreloadEnabled (shouldPreload); }   // Tests: aus
    // Fertig geholte Platte laden (Timer im Message-Thread; öffentlich für Tests). true = gerade Laden gestartet.
    bool pollDig();
    // Filter-Sheet: wo gegraben wird. Im Projekt gespeichert (ohne: Soul · Funk, Jazz, Latin · 60s–80s).
    // Ändern verwirft die vorgeladene Platte; ein stilles Vorladen mit dem alten Filter startet mit dem neuen neu.
    // Ein Graben, auf das du wartest, läuft mit dem alten Filter zu Ende. Thread-sicher (Speichern kommt aus der DAW).
    dig::filter::Selection getDigSelection() const;
    void setDigSelection (const dig::filter::Selection&);
    int getDigSelectionVersion() const noexcept { return digSession.getSelectionVersion(); }
    dig::discogs::Filter currentDigFilter();   // Discogs-Suche zur Auswahl (je Style ein zufälliges Tag)
    // Zählen fürs Sheet (Message-Thread): wie viele Platten passen; Ergebnis trägt die zurückgegebene Nummer
    int requestCatalogCount (const dig::filter::Selection&);
    dig::fetch::CountResult getCatalogCount() const;
    // Einrichtung: Token-Prüfung im Hintergrund (lebt hier, damit das Schließen des Fensters nie aufs Netz wartet)
    dig::setup::TokenChecker& getTokenChecker() noexcept { return tokenChecker; }
    dig::install::Installer& getInstaller() noexcept { return installer; }   // Download-Knöpfe

    //== Stems =========================================================
    // Nach jedem Laden zerlegt Crate Cat die Platte im Hintergrund in VOX / DRUMS / BASS / MUSIC.
    StemStatus getStemStatus() const;
    // Die Stems der Platte – schon während der Trennung (blockweise gefüllt, isComplete() sagt, ob alles da ist)
    std::shared_ptr<const dig::StemSet> getStems() const;
    // vox-Tag eines Pads: −1 = noch unbekannt (nicht getrennt), 0 = kein Gesang, 1 = Gesang. Rechnet (bis ~10 ms) –
    // nur aufrufen, wenn sich etwas geändert hat.
    int getPadVocals (int pad) const;
    // Mixer: an/aus + Solo je Stem (DAW-Parameter). Solo schlägt an/aus: Ist irgendein S an, hört man nur die S-Stems.
    bool isStemOn (int stem) const noexcept;
    void setStemOn (int stem, bool on);
    bool isStemSolo (int stem) const noexcept;
    void setStemSolo (int stem, bool solo);
    bool isStemAudible (int stem) const noexcept;   // nach Solo-Regel
    void resetStemMix();                            // alle an, kein Solo (neue Platte ohne LOCK)
    // LOCK („keeps mutes“, 4.4): an = Stumm/Solo bleiben beim Laden einer neuen Platte; aus = jede Platte startet mit allen an
    bool isStemLock() const noexcept;
    void setStemLock (bool locked);
    // Audio-Thread-Zustand für Anzeige/Tests
    bool areStemsInEngine() const noexcept { return engineHasStems.load(); }
    bool isEnginePlayingStems() const noexcept { return enginePlaysStems.load(); }
    // Pegel-Spitze je Stem seit der letzten Abfrage (0 … 1), setzt zurück
    float takeStemLevel (int stem) noexcept;

    // Für Tests: Trennung beim Laden an/aus (Standard für neue Instanzen: stemsByDefault)
    void setStemsEnabled (bool shouldSeparate) noexcept { stemsEnabled = shouldSeparate; }
    static inline std::atomic<bool> stemsByDefault { true };
    // Festplatten-Cache für getrennte Platten. Leer = Standardordner ~/Library/Caches/Crate Cat/Stems; Tests setzen einen
    // eigenen Ordner, damit sie nichts vom Nutzer finden oder überschreiben. Nur vor dem Erzeugen der Instanzen ändern.
    static inline juce::File stemCacheDirectory;
    static inline int64_t stemCacheMaxBytes = (int64_t) 2 * 1024 * 1024 * 1024;
    // Für Snapshots: Anzeige-Zustand direkt setzen
    void setStemStatusForTests (const StemStatus& s);
    // Für Tests/Snapshots: fertige Stems direkt übergeben (statt das Netz rechnen zu lassen). Nur aufrufen,
    // wenn keine Trennung läuft (setStemsEnabled (false)) – sonst gäbe es zwei Absender für den Audio-Thread.
    void setStemsForTests (std::shared_ptr<const dig::StemSet> set);

    // Gibt Speicher alter Platten frei (läuft per Timer im Message-Thread; öffentlich für Tests).
    // Immer im selben Thread (Message-Thread) aufrufen.
    int collectGarbage() { return records.collectGarbage() + stemHandover.collectGarbage() + chopUpdates.collectGarbage(); }

    //== Für die Oberfläche (thread-sicher) =====================================
    // Klicks/Tasten im Fenster landen hier und werden im Audio-Thread als MIDI eingespeist.
    juce::MidiKeyboardState keyboardState;

    int getActivePad() const noexcept { return activePad.load(); }
    float getPadProgress() const noexcept { return padProgress.load(); }
    double getHostBpm() const noexcept { return hostBpm.load(); }   // 0 = kein Tempo vom Host
    bool isHostPlaying() const noexcept { return hostPlaying.load(); }
    bool isRecordInEngine() const noexcept { return engineHasRecord.load(); }

    //== SYNC (Schritt 3.4) ====================================================
    // Mit Host-Tempo folgt die Platte dem Projekt (Tonhöhe bleibt), Pads starten bei laufendem Transport auf dem nächsten Beat.
    // Ohne Host-Tempo (Standalone): manuelles Tempo; 0 = Original-Tempo der Platte. Wird im Projekt gespeichert.
    static constexpr double kMinBpm = 40.0, kMaxBpm = 240.0;
    // Schalter SYNC aus: auch in der DAW Original- oder manuelles Tempo, Antippen startet sofort (wie Standalone).
    bool isSyncOn() const noexcept { return syncOn.load(); }
    void setSyncOn (bool shouldSync) noexcept { syncOn = shouldSync; }
    bool isSyncedToHost() const noexcept { return isSyncOn() && getHostBpm() > 0.0; }
    double getManualBpm() const noexcept { return manualBpm.load(); }
    void setManualBpm (double bpm);           // auf 40…240 begrenzt; ≤ 0 = Original
    double getRecordBpm() const;              // erkanntes Tempo der geladenen Platte (0 = keins)
    double getTargetBpm() const;              // Tempo, in dem Crate Cat gerade spielt (0 = keins bekannt)
    double getSyncRatio() const noexcept { return syncRatio.load(); }   // Tempo-Faktor, mit dem die Platte läuft
    int getPendingPad() const noexcept { return pendingPadShown.load(); }   // wartet auf den nächsten Beat (−1 = keins)
    // Raster für Antippen im Fenster (1/4 · 1/8 · 1/16 · aus), pro Instanz im Projekt gespeichert
    dig::TapQuantize getTapQuantize() const noexcept { return dig::tapQuantizeFromInt (tapQuantize.load()); }
    void setTapQuantize (dig::TapQuantize q) noexcept { tapQuantize.store (static_cast<int> (q)); }

    //== Chops verändern (Schritt 2.3, aus der Oberfläche) ===========================
    void pickAllChops();                      // ⚄ PICK: alle Pads neu würfeln
    void rollPadChop (int pad);               // ⚄ am Pad: andere Stelle; nochmal = zurück zum ersten Chop
    bool resizeSelectedChop (bool doubleIt);  // ½ (false) / 2x (true) für das gewählte Pad
    // Fähnchen ziehen – Chop von pad an eine neue Stelle (rastet auf Beats, Länge bleibt). Wählt das Pad;
    // der Würfel am Pad holt danach die alte Stelle zurück. false = keine Platte / gleiche Stelle.
    bool moveChop (int pad, int64_t wantedStart);
    // Wohin moveChop den Chop legen würde (für die Anzeige beim Ziehen), ohne etwas zu ändern
    std::optional<dig::ChopRegion> previewChopMove (int pad, int64_t wantedStart) const;
    bool canResizeChop (int pad, bool doubleIt) const;
    // Gewähltes Pad = zuletzt gespieltes oder gewürfeltes (Anzeige „pad N“ unter ½ / 2x)
    int getSelectedPad() const noexcept { return selectedPad.load(); }
    void selectPad (int pad) noexcept { if (pad >= 0 && pad < dig::kNumPads) selectedPad = pad; }
    // Für Tests: Chops, die der Audio-Thread gerade benutzt
    dig::ChopSet getEngineChops() const;

    //== Export =========================================================
    // WAV-Griff: rendert Pad pad so, wie es gerade klingt (hörbare Stems, Pitch/TAPE, Tempo, Tilt) als nahtlose Loop
    // (32 bit Float, Samplerate der DAW) in den Export-Ordner. Gleicher Klang = gleiche Datei (wird wiederverwendet), sonst
    // neuer Name – eine schon in die DAW gezogene Datei wird nie überschrieben. Nur im Message-Thread. Leer + error bei Problemen.
    juce::File exportPadWav (int pad, juce::String& error);
    // Export-Ordner: dig::exporter::directory (leer = ~/Music/Crate Cat Export, Tests setzen einen eigenen)
    // MIDI-Griff: der Chop als Noten, eine Spur je Teil – Drums (Kick 36, Snare 38, Hi-Hat 42, Kanal 10),
    // Bass (Kanal 2), Akkorde (Dreiklänge, Kanal 1). In Beats – passt in jedes Projekt-Tempo; Clip-Länge = Chop in Takten.
    // Wie WAV „so, wie es klingt“: nur Teile, deren Stem hörbar ist. Sind die Stems der Stelle noch nicht fertig: Drums +
    // Akkorde aus dem Mix (der Bass nur aus dem BASS-Stem). fromStems (optional): ob aus den Stems erkannt wurde.
    juce::File exportPadMidi (int pad, juce::String& error, bool* fromStems = nullptr);

    // Settings: gelten für alle Projekte (Datei, siehe AppSettings). Nur im Message-Thread.
    const AppSettings& getSettings() const noexcept { return settings; }
    void setSpaceBar (AppSettings::SpaceBar mode);
    void setSamplesHintSeen (bool seen);   // Hinweis „Samples nicht geklärt“ bestätigt (gespeichert)
    // Fenstergröße merken. Gespeichert erst, wenn sie ~0,5 s ruht (Timer), oder beim Schließen des Fensters –
    // nicht bei jedem Ziehschritt.
    void setWindowScale (float scale);
    void saveWindowScaleNow();             // ungespeicherte Fenstergröße sofort schreiben (Fenster zu / Prozessor weg)
    void setPadEngine (AppSettings::PadEngine engine);   // baut die Stretcher neu (Audio kurz angehalten)
    // Leertaste „stoppt, was klingt“: alle Pads weich aus (wirkt im nächsten Audio-Block)
    void stopAllSound();

    // SEQ: Pad-Spiel als Take aufnehmen (REC), bearbeiten, als WAV/MIDI ziehen. Zeit: bei laufender DAW die
    // Projekt-Position (Take beginnt am Takt), sonst eigene Uhr im Ziel-Tempo (Take beginnt mit dem ersten Anschlag).
    // Alles im Message-Thread; der Take wird mit dem Projekt gespeichert.
    void setSeqRecording (bool shouldRecord);   // Stopp macht aus der Aufnahme den Take (ohne Anschlag bleibt der alte)
    bool isSeqRecording() const noexcept { return seqRecording.load(); }
    void pollSeqEvents();                       // Ereignisse aus dem Audio-Thread abholen (Timer des Prozessors + Fensters)
    // Was der Timer (4 Hz, Message-Thread, auch ohne Fenster) erledigt; öffentlich für Tests
    void runTimerTasks();
    dig::Take getTake() const;
    dig::Take getTakeWithVersion (int& version) const;   // Take + Version unter derselben Sperre (gepaart)
    dig::Take getRecordingPreview();            // während REC: was bisher aufgenommen ist
    void setTake (const dig::Take& newTake);
    void quantizeTake();
    bool toggleTakeStep (int pad, int step);
    void clearTake();
    int getTakeVersion() const noexcept { return takeVersion.load(); }
    juce::File exportTakeWav (juce::String& error);
    juce::File exportTakeMidi (juce::String& error);
    // Pad- und Take-WAV im Hintergrund vorab rendern, solange das Fenster offen ist (10 Hz prüfen, nach
    // 300 ms Ruhe rendern). exportPadWav / exportTakeWav nehmen dann das fertige Ergebnis, sonst wie bisher synchron.
    void setExportPreRenderActive (bool shouldBeActive);
    void updateExportPreRender (double nowMs);   // was der Timer macht; öffentlich für Tests
    dig::exporter::PreRender& getExportPreRender() noexcept { return exportPreRender; }
    // Export-Verlauf (⚙ ▸ Recent exports) – jede exportierte Pad-/Take-Datei (WAV/MIDI), neueste zuerst,
    // höchstens 7, ohne Doppelte. Gespeichert mit dem Projekt (Eigenschaft „recentExports“). Thread-sicher, nie im Audio-Thread.
    std::vector<juce::File> getRecentExports() const;

    // Crate: mit „☆ keep“ behaltene Platten, gespeichert mit dem DAW-Projekt. Alle Funktionen thread-sicher
    // (Speichern ruft die DAW evtl. aus einem anderen Thread), nie aus dem Audio-Thread.
    bool isCurrentRecordKept() const;
    bool toggleKeepCurrentRecord();                  // nur mit geladener Platte; Ergebnis: danach behalten?
    std::vector<dig::CrateEntry> getCrateEntries() const;
    bool removeFromCrate (const juce::String& path);
    int getCrateVersion() const noexcept { return crateVersion.load(); }   // zählt jede Änderung (für die Anzeige)
    // gleiche Crate-Platte = gleicher Pfad oder gleiche YouTube-ID im Crate-Cat-Cache (anderer Rechner, RE-DIG)
    static bool isSameCrateRecord (const std::string& entryPath, const std::string& otherPath);
    // Für Tests: zählt die Vergleiche zweier verschiedener Pfade
    static inline std::atomic<int> sameRecordChecksForTests { 0 };

private:
    AppSettings settings = AppSettings::load();
    // Ein Feld ändern und speichern: erst die Datei neu lesen, nur dieses Feld ändern (sonst schreibt eine
    // zweite CrateCat-Instanz ihre alte Kopie der übrigen Felder zurück)
    void changeSettings (const std::function<void (AppSettings&)>& change);
    bool windowScaleUnsaved = false;
    double windowScaleChangedMs = 0.0;
    std::atomic<bool> stopRequested { false };
    mutable std::mutex crateMutex;
    mutable std::mutex recentExportsMutex;
    dig::RecentExports recentExports;
    juce::File noteExport (const juce::File& file);   // gelungenen Export in den Verlauf; gibt file zurück
    dig::Crate crate;
    std::atomic<int> crateVersion { 0 };
    // Chop-Zustand der geladenen Platte (nur unter statusLock, nie im Audio-Thread)
    struct ChopState
    {
        uint64_t recordId = 0;
        std::shared_ptr<const dig::BarGrid> grid;
        dig::ChopSet current {};
        dig::ChopSet first {};                       // erster Chop je Pad (Ziel von „nochmal = zurück“)
        std::array<bool, dig::kNumPads> alternative {};
        uint32_t seedBase = 0;
        uint32_t rolls = 0;                          // jeder Wurf bekommt einen neuen Zufallswert
        dig::FrameMap frames;                        // Frames der Datei ↔ der Platte im Speicher (C6/V3, fürs Projekt)
    };
    // Gespeicherte Chops aus dem Projekt (passen nur zur gleichen Datei = gleiche Länge). Immer in Frames der Datei
    // (Format v0.1.0) – auch wenn die Platte im Speicher umgerechnet ist (> 48 kHz).
    struct SavedChops
    {
        int64_t numFrames = 0;
        dig::ChopSet current {}, first {};
        std::array<bool, dig::kNumPads> alternative {};
    };
    // Von der Oberfläche an den Audio-Thread
    struct ChopUpdate
    {
        uint64_t recordId = 0;
        int version = 0;
        dig::ChopSet chops {};
    };

    void loadFileInternal (const juce::File& file, std::optional<SavedChops> saved);
    void startStemJob (std::shared_ptr<const dig::Record> record, int generation);   // nur im Loader-Thread; generation = die des Lade-Jobs
    void runStemJob (const std::shared_ptr<const dig::Record>& record, uint64_t id, int generation);   // Rumpf des Stem-Jobs
    bool changeChops (const std::function<bool (ChopState&)>& change);
    void publishChopsLocked();                // Status füllen + Update vorbereiten (unter statusLock)
    static void fillChopFields (RecordStatus& s, const ChopState& c);
    static std::optional<SavedChops> readSavedChops (const juce::ValueTree& state);
    static juce::ValueTree writeSavedChops (const SavedChops& chops);

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void timerCallback() override { runTimerTasks(); }
    void renderRange (juce::AudioBuffer<float>& buffer, int start, int count);
    void handleMidi (const juce::MidiMessage& message, int eventPos, bool fromWindow);   // nur Fenster-Noten warten auf den Beat
    void renderWithPending (juce::AudioBuffer<float>& buffer, int start, int end);
    void setStatus (const RecordStatus& newStatus);
    double currentSyncRatio (double recordBpm) const noexcept;   // wie im Audio-Thread (für Export)
    dig::ChopRenderSettings currentRenderSettings (const dig::Record& rec) const;   // wie es gerade klingt
    // Was ein Export braucht (Message-Thread); record == nullptr, wenn keine fertige Platte in der Engine ist
    dig::exporter::Source exportSource() const;

    // SEQ: Audio-Thread -> Message-Thread, lock-frei
    static constexpr int kSeqFifoSize = 2048;
    juce::AbstractFifo seqFifo { kSeqFifoSize };
    std::array<dig::TakeEvent, kSeqFifoSize> seqFifoData {};
    std::atomic<bool> seqRecording { false };
    bool seqWasRecording = false;              // nur Audio-Thread
    double seqClockBeats = 0.0;                // nur Audio-Thread: eigene Uhr seit REC
    std::atomic<double> seqNowBeat { 0.0 };    // Uhr am Ende des letzten Blocks (für noch gehaltene Pads beim Stopp)
    std::atomic<bool> seqNowHost { false };
    std::vector<dig::TakeEvent> seqEvents;     // nur Message-Thread
    mutable std::mutex takeMutex;
    dig::Take take;
    std::atomic<int> takeVersion { 0 };
    void pushSeqEvent (int pad, bool on, int eventPos) noexcept;   // Audio-Thread
    double seqClockBpm() const noexcept;                            // Audio-Thread

    // Nach dem Konstruktor NUR LESEN (keine Formate an-/abmelden): Loader-Thread und Holer-Thread (Format-Prüfung, B2c)
    // rufen createReaderFor gleichzeitig auf – das ist nur sicher, solange die Format-Liste unverändert bleibt.
    juce::AudioFormatManager formatManager;
    dig::RtHandover<dig::Record> records;
    dig::SamplePlayer player;

    std::atomic<float>* modeParam = nullptr;
    std::atomic<float>* gateParam = nullptr;
    std::atomic<float>* tiltParam = nullptr;
    std::atomic<float>* outputParam = nullptr;
    juce::SmoothedValue<float> outputGain { 1.0f };   // Lautheit der Platte × OUTPUT, geglättet (Audio-Thread)
    const dig::Record* gainRecord = nullptr;           // Platte, zu der outputGain gerade passt (nur Vergleich)
    std::atomic<float>* pitchParam = nullptr;
    std::atomic<float>* tapeParam = nullptr;
    std::atomic<float>* keyLockParam = nullptr;
    std::array<std::atomic<float>*, dig::kNumStems> stemOnParams {};
    std::array<std::atomic<float>*, dig::kNumStems> stemSoloParams {};
    std::atomic<float>* stemLockParam = nullptr;
    dig::TiltEq tilt;

    mutable juce::SpinLock statusLock;   // nie im Audio-Thread benutzt
    RecordStatus status;
    RecordStatus lastGood;               // zuletzt erfolgreich geladene Datei (spielt weiter, wenn eine neue scheitert)
    std::atomic<int> loadGeneration { 0 };
    std::atomic<int> loadsInFlight { 0 };
    // Offline-Modus wartet auf Platte + (bei aktivem Stem-Mix) Stems; nach Ablauf der Frist nicht nochmal
    // für denselben Ladevorgang (sonst hinge jeder Block 60 s)
    bool isReadyForOfflineRender() const;
    void waitUntilReadyForOfflineRender();
    int offlineWaitGaveUpGeneration = -1;   // nur Audio-Thread
    int offlineReadyGeneration = -1;        // nur Audio-Thread: diese Generation war schon bereit
    bool offlineReadyWithMix = false;       // … und zwar mit Stumm/Solo (Stems fertig), nicht nur „Original genügt“
    int offlineReadyChopVersion = -1;       // … und für diese Chops (Würfeln/PICK prüft neu)

    std::atomic<int> activePad { -1 };
    std::atomic<float> padProgress { 0.0f };
    std::atomic<double> hostBpm { 0.0 };
    std::atomic<bool> hostPlaying { false };
    std::atomic<bool> syncOn { true };
    std::atomic<double> manualBpm { 0.0 };
    std::atomic<int> tapQuantize { static_cast<int> (dig::TapQuantize::sixteenth) };
    std::atomic<double> syncRatio { 1.0 };
    std::atomic<int> pendingPadShown { -1 };
    // Start auf dem Beat (nur Audio-Thread): Pad + Startzeit in Samples ab Blockbeginn
    std::atomic<double> engineRate { 44100.0 };           // aus prepareToPlay (getSampleRate() setzt nur der Host)
    int pendingPad = -1;
    double pendingAt = 0.0;
    double pendingLimit = 0.0;               // F6: spätestens hier starten (Samples ab Blockbeginn), auch wenn ppq steht
    int blockSamples = 0;                    // Länge des laufenden Blocks
    bool quantiseBlock = false;              // in diesem Block auf den Beat legen?
    double blockPpq = 0.0, blockBpm = 0.0;   // Position/Tempo am Blockbeginn
    double blockGrid = 1.0;                  // Tap-Raster in Vierteln für diesen Block (0 = aus)
    // E3: Taktart + letzter Taktanfang (ppq) vom Host, je Block (ohne Angabe 4/4 ab 0)
    std::atomic<int> hostSigNum { 4 }, hostSigDen { 4 };
    std::atomic<double> hostBarStart { 0.0 };
    juce::MidiBuffer windowMidi;             // Pad-Klicks/Tasten aus dem Fenster (in prepareToPlay reserviert)
    std::atomic<bool> engineHasRecord { false };
    std::atomic<int> selectedPad { 0 };

    ChopState chopState;                       // unter statusLock
    // Zuletzt aus dem Projekt gelesene Chops + Pfad (unter statusLock). Werden unverändert zurückgeschrieben, solange
    // diese Datei noch lädt oder fehlt; weg, sobald sie geladen ist oder eine andere Datei kommt.
    std::optional<std::pair<juce::String, SavedChops>> restoredChops;
    int chopVersionCounter = 0;                // unter statusLock
    // 64 Plätze Rückgabe: Ziehen erzeugt ein Update je Rasterschritt, der Timer räumt nur alle 250 ms auf –
    // mit 8 hinkte die Engine dann bis zum nächsten Tick hinterher. Die Updates sind klein.
    dig::RtHandover<ChopUpdate, 64> chopUpdates;
    int appliedChopVersion = -1;               // nur Audio-Thread
    std::atomic<int> engineChopVersion { -1 };

    // Stems: Zustand + Ergebnis unter statusLock. currentRecord (unter statusLock) = die zuletzt an die Engine gegebene
    // Platte, die auch die Anzeige zeigt; Stem-Job und Export halten eigene Referenzen (A3, kein roher Zeiger mehr).
    StemStatus stemStatus;
    std::shared_ptr<const dig::StemSet> stems;
    std::shared_ptr<const dig::Record> currentRecord;
    std::atomic<bool> stemsEnabled { stemsByDefault.load() };
    // Fertige Stems an den Audio-Thread (gepostet nur vom Loader-Thread; Müll räumt der Timer)
    dig::RtHandover<dig::StemSet> stemHandover;
    std::array<std::atomic<float>, dig::kNumStems> stemLevels {};
    std::atomic<bool> engineHasStems { false };
    std::atomic<bool> enginePlaysStems { false };

    // Platten holen (6.3 – 6.6): Graben, Verlauf, Vorladen, Filter. Der Destruktor beendet den Holer zuerst.
    dig::DigSession digSession { dig::DigSession::Host {
        [this] { return getRecordStatus().path; },
        [this] (const juce::File& f) { loadFile (f); },
        // Nur Dateien liefern, die Crate Cat auch öffnen kann und die Audio haben – sonst nächstes Video
        [this] (const juce::File& f) { return dig::canOpenAudio (f, formatManager); },
        // RE-DIG-Ergebnis nur laden, wenn genau diese Platte noch fehlt (sonst wurde inzwischen anderes geladen)
        [this] (const juce::File& f)
        {
            const auto missing = getRecordStatus().missingPath;
            return missing.isNotEmpty() && juce::File::isAbsolutePath (missing) && dig::fetch::isSameCachedRecord (juce::File (missing), f);
        } } };
    std::unique_ptr<dig::fetch::CatalogCounter> catalogCounter;   // erst beim ersten Zählen
    dig::setup::TokenChecker tokenChecker;
    dig::install::Installer installer;

    dig::exporter::PreRender exportPreRender;   // eigener Thread, hält nur Momentaufnahmen (kein Zugriff auf den Prozessor)
    juce::TimedCallback exportPreRenderTimer { [this] { updateExportPreRender (juce::Time::getMillisecondCounterHiRes()); } };

    // Zuletzt deklariert = zuerst zerstört (der Destruktor stoppt es zusätzlich explizit).
    juce::ThreadPool loader { juce::ThreadPoolOptions{}.withThreadName ("Crate Cat Loader").withNumberOfThreads (1) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DigAudioProcessor)
};
