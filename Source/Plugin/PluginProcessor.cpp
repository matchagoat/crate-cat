#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <utility>
#include "Core/BuildInfo.h"
#include "Core/PadMap.h"
#include "Core/RecordLoader.h"
#include "Core/SharedRecords.h"
#include "Core/OnnxStemModel.h"
#include "Core/StemCache.h"
#include "Core/ChopRender.h"
#include "Core/Loudness.h"
#include "Core/TempoSync.h"

namespace
{
    // 1 = nur Kennung, 2 = Parameter + Dateipfad (v0.1.0, eingefroren: Tests/fixtures/state-v0.1.0.*).
    // Regel (V1): Parameter-IDs, Bereiche und Kind-Knoten nie umbenennen/umdeuten, nur hinzufügen; ändert sich die Bedeutung
    // eines Feldes, Version erhöhen und alte Werte beim Laden umrechnen.
    constexpr int kStateVersion = 2;
}

juce::AudioProcessorValueTreeState::ParameterLayout DigAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { kModeParamId, 1 }, "Mode",
                                                              juce::StringArray { "LOOP", "TRIG" }, 0));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { kGateParamId, 1 }, "Gate", true));

    // Tilt: in der DAW als „dark 50 %“ / „neutral“ / „bright 50 %“ lesbar
    juce::AudioParameterFloatAttributes tiltAttributes;
    tiltAttributes = tiltAttributes
        .withStringFromValueFunction ([] (float v, int)
        {
            const int percent = juce::roundToInt (std::abs (v) * 100.0f);
            return percent == 0 ? juce::String ("neutral") : juce::String (v < 0.0f ? "dark " : "bright ") + juce::String (percent) + " %";
        })
        .withValueFromStringFunction ([] (const juce::String& t)
        {
            const float percent = (float) t.retainCharacters ("0123456789.").getDoubleValue() / 100.0f;
            return t.containsIgnoreCase ("dark") ? -percent : (t.containsIgnoreCase ("bright") ? percent : 0.0f);
        });
    // Pitch: −12 … +12 Halbtöne, Anzeige „+3 st“ / „-2.5 st“
    juce::AudioParameterFloatAttributes pitchAttributes;
    pitchAttributes = pitchAttributes
        .withStringFromValueFunction ([] (float v, int)
        {
            const float rounded = std::round (v * 10.0f) / 10.0f;
            const bool whole = std::abs (rounded - std::round (rounded)) < 0.05f;
            const auto number = whole ? juce::String (juce::roundToInt (rounded)) : juce::String (rounded, 1);
            return (rounded > 0.0f ? "+" : "") + number + " st";
        })
        .withValueFromStringFunction ([] (const juce::String& t)
        {
            return (float) t.retainCharacters ("+-0123456789.").getDoubleValue();
        });
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { kPitchParamId, 1 }, "Pitch",
                                                             juce::NormalisableRange<float> (-12.0f, 12.0f, 0.01f), 0.0f,
                                                             pitchAttributes));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { kTapeParamId, 1 }, "Tape", false));

    // Key-Lock: aus / Tonart halten / Ziel-Tonart C … B (in der DAW automatisierbar)
    juce::StringArray keyLockChoices { "off", "hold" };
    for (int pc = 0; pc < 12; ++pc)
        keyLockChoices.add (dig::pitchClassName (pc));
    jassert (keyLockChoices.size() == dig::kKeyLockChoices);
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { kKeyLockParamId, 1 }, "Key-Lock",
                                                              keyLockChoices, dig::kKeyLockOff));

    // Stems: an/aus + Solo (in der DAW „VOX“ / „VOX Solo“ …)
    for (int st = 0; st < dig::kNumStems; ++st)
    {
        const juce::String name (dig::stemName (st));
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { kStemOnParamIds[(size_t) st], 1 }, name, true));
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { kStemSoloParamIds[(size_t) st], 1 },
                                                                name + " Solo", false));
    }
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { kStemLockParamId, 1 }, "LOCK", false));

    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { kTiltParamId, 1 }, "Tilt",
                                                             juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f,
                                                             tiltAttributes));

    // OUTPUT: −24 … +6 dB, Anzeige „-3.5 dB“ / „0 dB“; Mitte des Knopfs bei etwa −6 dB
    juce::AudioParameterFloatAttributes outputAttributes;
    outputAttributes = outputAttributes
        .withLabel ("dB")
        .withStringFromValueFunction ([] (float v, int)
        {
            const float rounded = std::round (v * 10.0f) / 10.0f;
            const bool whole = std::abs (rounded - std::round (rounded)) < 0.05f;
            return (rounded > 0.0f ? "+" : "") + (whole ? juce::String (juce::roundToInt (rounded)) : juce::String (rounded, 1)) + " dB";
        })
        .withValueFromStringFunction ([] (const juce::String& t)
        {
            return (float) t.retainCharacters ("+-0123456789.").getDoubleValue();
        });
    juce::NormalisableRange<float> outputRange (-24.0f, 6.0f, 0.1f);
    outputRange.setSkewForCentre (-6.0f);
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { kOutputParamId, 1 }, "Output",
                                                             outputRange, 0.0f, outputAttributes));
    return layout;
}

DigAudioProcessor::DigAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      parameters (*this, nullptr, "DIG", createParameterLayout())
{
    formatManager.registerBasicFormats();
    modeParam = parameters.getRawParameterValue (kModeParamId);
    gateParam = parameters.getRawParameterValue (kGateParamId);
    tiltParam = parameters.getRawParameterValue (kTiltParamId);
    outputParam = parameters.getRawParameterValue (kOutputParamId);
    pitchParam = parameters.getRawParameterValue (kPitchParamId);
    tapeParam = parameters.getRawParameterValue (kTapeParamId);
    keyLockParam = parameters.getRawParameterValue (kKeyLockParamId);
    for (size_t st = 0; st < (size_t) dig::kNumStems; ++st)
    {
        stemOnParams[st] = parameters.getRawParameterValue (kStemOnParamIds[st]);
        stemSoloParams[st] = parameters.getRawParameterValue (kStemSoloParamIds[st]);
    }
    stemLockParam = parameters.getRawParameterValue (kStemLockParamId);
    startTimerHz (4);
}

DigAudioProcessor::~DigAudioProcessor()
{
    stopTimer();
    exportPreRenderTimer.stopTimer();
    saveWindowScaleNow();
    digSession.shutdown();                  // Holen abbrechen (beendet auch yt-dlp)
    ++loadGeneration;                       // laufendes Laden abbrechen
    loader.removeAllJobs (true, 10000);
}

const juce::String DigAudioProcessor::getName() const
{
    return dig::build::kProductName;
}

bool DigAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.inputBuses.size() > 0 && ! layouts.getMainInputChannelSet().isDisabled())
        return false;

    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void DigAudioProcessor::prepareToPlay (double sampleRate, int)
{
    engineRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    pendingPad = -1;
    windowMidi.ensureSize (8192);   // Audio-Thread: clear() behält den Platz, addEvent allokiert nicht
    player.prepare (sampleRate, settings.padEngine == AppSettings::PadEngine::realtime);
    appliedChopVersion = -1;   // prepare setzt die Chops der Platte – die aktuellen (gewürfelten) im nächsten Block neu übernehmen
    tilt.setTilt (getTilt());
    tilt.prepare (sampleRate);
    outputGain.reset (engineRate, 0.05);   // 50 ms gleiten (OUTPUT drehen knackst nicht)
    outputGain.setCurrentAndTargetValue (currentOutputGain());
    gainRecord = player.getRecord();
    keyboardState.reset();
    activePad = -1;
    padProgress = 0.0f;
}

//==============================================================================
dig::PlayMode DigAudioProcessor::getPlayMode() const noexcept
{
    return modeParam->load() >= 0.5f ? dig::PlayMode::trig : dig::PlayMode::loop;
}

bool DigAudioProcessor::isGateOn() const noexcept
{
    return gateParam->load() >= 0.5f;
}

float DigAudioProcessor::getOutputDb() const noexcept
{
    return outputParam->load();
}

float DigAudioProcessor::currentOutputGain() const noexcept
{
    const auto* rec = player.getRecord();
    return (rec != nullptr ? rec->loudnessGain : 1.0f) * juce::Decibels::decibelsToGain (getOutputDb(), -100.0f);
}

float DigAudioProcessor::getTilt() const noexcept
{
    // Die Mitte exakt als 0 liefern (Rasterung -1 … +1 in 0,01 ergibt sonst z. B. -2e-8) -> Klang bitgenau unverändert
    const float v = tiltParam->load();
    return std::abs (v) < 0.005f ? 0.0f : v;
}

namespace
{
    void setParameterFromUi (juce::RangedAudioParameter* param, float plainValue)
    {
        if (param == nullptr)
            return;
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (plainValue));
        param->endChangeGesture();
    }
}

void DigAudioProcessor::setPlayMode (dig::PlayMode mode)
{
    setParameterFromUi (parameters.getParameter (kModeParamId), mode == dig::PlayMode::trig ? 1.0f : 0.0f);
}

void DigAudioProcessor::setGateOn (bool shouldBeOn)
{
    setParameterFromUi (parameters.getParameter (kGateParamId), shouldBeOn ? 1.0f : 0.0f);
}

float DigAudioProcessor::getPitch() const noexcept
{
    const float v = pitchParam->load();
    return std::abs (v) < 0.005f ? 0.0f : v;   // Mitte exakt 0 (Parameter-Raster)
}

bool DigAudioProcessor::isTapeOn() const noexcept
{
    return tapeParam->load() >= 0.5f;
}

void DigAudioProcessor::setTapeOn (bool shouldBeOn)
{
    setParameterFromUi (parameters.getParameter (kTapeParamId), shouldBeOn ? 1.0f : 0.0f);
}

double DigAudioProcessor::getTapeSpeed() const noexcept
{
    return isTapeOn() ? std::pow (2.0, (double) getPitch() / 12.0) : 1.0;
}

int DigAudioProcessor::getKeyLock() const noexcept
{
    return juce::jlimit (0, dig::kKeyLockChoices - 1, juce::roundToInt (keyLockParam->load()));
}

void DigAudioProcessor::setKeyLock (int choice)
{
    setParameterFromUi (parameters.getParameter (kKeyLockParamId), (float) juce::jlimit (0, dig::kKeyLockChoices - 1, choice));
}

dig::PitchPlan DigAudioProcessor::getPitchPlan() const
{
    const auto s = getRecordStatus();
    return dig::planPitch ((double) getPitch(), isTapeOn(), getKeyLock(), s.keyTonic, s.tuningCents);
}

juce::String DigAudioProcessor::getSoundingKey() const
{
    const auto s = getRecordStatus();
    const auto plan = dig::planPitch ((double) getPitch(), isTapeOn(), getKeyLock(), s.keyTonic, s.tuningCents);
    const int tonic = dig::soundingTonic (s.keyTonic, plan.keyShift);
    if (tonic < 0)
        return {};
    return juce::String (dig::pitchClassName (tonic)) + (s.keyMinor ? "m" : "");
}

//==============================================================================
bool DigAudioProcessor::isSupportedFile (const juce::File& file) const
{
    return file.existsAsFile() && formatManager.findFormatForFileExtension (file.getFileExtension()) != nullptr;
}

RecordStatus DigAudioProcessor::getRecordStatus() const
{
    const juce::SpinLock::ScopedLockType lock (statusLock);
    return status;
}

void DigAudioProcessor::setStatus (const RecordStatus& newStatus)
{
    const juce::SpinLock::ScopedLockType lock (statusLock);
    status = newStatus;
}

bool DigAudioProcessor::waitForLoadToFinish (int timeoutMs) const
{
    const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (loadsInFlight.load() > 0)
    {
        if (juce::Time::getMillisecondCounter() > deadline)
            return false;
        juce::Thread::sleep (2);
    }
    return true;
}

void DigAudioProcessor::loadFile (const juce::File& file)
{
    // ohne LOCK startet jede neue Platte mit allen Stems an; mit LOCK bleiben Stumm/Solo („keeps mutes“).
    // Nur beim Laden durch dich – ein geöffnetes Projekt behält seine Einstellungen ohnehin.
    if (! isStemLock())
        resetStemMix();
    loadFileInternal (file, std::nullopt);
}

//== Platten aus Discogs + YouTube – Zustandsmaschine in dig::DigSession =========
dig::filter::Selection DigAudioProcessor::getDigSelection() const { return digSession.getSelection(); }
void DigAudioProcessor::setDigSelection (const dig::filter::Selection& selection) { digSession.setSelection (selection); }
dig::discogs::Filter DigAudioProcessor::currentDigFilter() { return digSession.currentFilter(); }
void DigAudioProcessor::digNextRecord (bool forwardInHistory) { digSession.next (forwardInHistory); }
void DigAudioProcessor::cancelDig() { digSession.cancel(); }
bool DigAudioProcessor::redigMissingRecord()
{
    const auto path = getRecordStatus().missingPath;
    return path.isNotEmpty() && juce::File::isAbsolutePath (path) && digSession.redig (juce::File (path));
}
dig::fetch::Status DigAudioProcessor::getDigStatus() const { return digSession.getStatus(); }
bool DigAudioProcessor::digBack() { return digSession.back(); }
bool DigAudioProcessor::digForward() { return digSession.forward(); }
bool DigAudioProcessor::canDigBack() const { return digSession.canGoBack(); }
bool DigAudioProcessor::hasDigForward() const { return digSession.hasForward(); }
juce::String DigAudioProcessor::getHistoryPosition() const { return digSession.getHistoryPosition(); }
bool DigAudioProcessor::isNextRecordReady() const { return digSession.isNextRecordReady(); }
bool DigAudioProcessor::isPreloading() const { return digSession.isPreloading(); }
bool DigAudioProcessor::pollDig() { return digSession.poll(); }

int DigAudioProcessor::requestCatalogCount (const dig::filter::Selection& selection)
{
    if (catalogCounter == nullptr)
        catalogCounter = std::make_unique<dig::fetch::CatalogCounter>();
    return catalogCounter->request (dig::filter::countQueries (selection));
}

dig::fetch::CountResult DigAudioProcessor::getCatalogCount() const
{
    return catalogCounter != nullptr ? catalogCounter->getResult() : dig::fetch::CountResult {};
}

//== Mixer =====================================================================
bool DigAudioProcessor::isStemOn (int stem) const noexcept
{
    return stem >= 0 && stem < dig::kNumStems && stemOnParams[(size_t) stem]->load() > 0.5f;
}

bool DigAudioProcessor::isStemSolo (int stem) const noexcept
{
    return stem >= 0 && stem < dig::kNumStems && stemSoloParams[(size_t) stem]->load() > 0.5f;
}

bool DigAudioProcessor::isStemAudible (int stem) const noexcept
{
    bool anySolo = false;
    for (int st = 0; st < dig::kNumStems; ++st)
        anySolo = anySolo || isStemSolo (st);
    return anySolo ? isStemSolo (stem) : isStemOn (stem);
}

void DigAudioProcessor::setStemOn (int stem, bool on)
{
    if (stem >= 0 && stem < dig::kNumStems)
        setParameterFromUi (parameters.getParameter (kStemOnParamIds[(size_t) stem]), on ? 1.0f : 0.0f);
}

void DigAudioProcessor::setStemSolo (int stem, bool solo)
{
    if (stem >= 0 && stem < dig::kNumStems)
        setParameterFromUi (parameters.getParameter (kStemSoloParamIds[(size_t) stem]), solo ? 1.0f : 0.0f);
}

bool DigAudioProcessor::isStemLock() const noexcept
{
    return stemLockParam->load() > 0.5f;
}

void DigAudioProcessor::setStemLock (bool locked)
{
    setParameterFromUi (parameters.getParameter (kStemLockParamId), locked ? 1.0f : 0.0f);
}

void DigAudioProcessor::resetStemMix()
{
    for (int st = 0; st < dig::kNumStems; ++st)
    {
        if (! isStemOn (st))
            setStemOn (st, true);
        if (isStemSolo (st))
            setStemSolo (st, false);
    }
}

float DigAudioProcessor::takeStemLevel (int stem) noexcept
{
    return stem >= 0 && stem < dig::kNumStems ? stemLevels[(size_t) stem].exchange (0.0f) : 0.0f;
}

namespace
{
    // Ausnahme in einem Hintergrund-Job (meist zu wenig Speicher) als Text für die Anzeige.
    // Ohne Abfangen beendet JUCEs ThreadPool den Job still, und die Anzeige stünde für immer auf „loading“/„Separating“.
    juce::String describeJobFailure (std::exception_ptr failure, const char* outOfMemory)
    {
        try
        {
            std::rethrow_exception (failure);
        }
        catch (const std::bad_alloc&)
        {
            return juce::String::fromUTF8 (outOfMemory);
        }
        catch (const std::exception& e)
        {
            return juce::String::fromUTF8 ("Unexpected error: ") + juce::String::fromUTF8 (e.what());
        }
        catch (...)
        {
            jassertfalse;   // unbekannte Ausnahme = Programmierfehler: im Debug-Build auffallen lassen
            return juce::String::fromUTF8 ("Unexpected error");
        }
    }
}

void DigAudioProcessor::loadFileInternal (const juce::File& file, std::optional<SavedChops> saved)
{
    int generation = 0;
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        generation = ++loadGeneration;
        // V4: RE-DIG kann eine andere Endung liefern (.flac statt .m4a) und lädt immer in den eigenen Cache (RD1, auch
        // bei einem Projekt von einem anderen Rechner) – gleiche YouTube-ID = gleiche Platte
        if (restoredChops.has_value() && juce::File::isAbsolutePath (restoredChops->first)
            && dig::fetch::isSameCachedRecord (juce::File (restoredChops->first), file))
            restoredChops->first = file.getFullPathName();
        if (restoredChops.has_value() && restoredChops->first != file.getFullPathName())
            restoredChops.reset();   // andere Datei: die Chops aus dem Projekt gehören nicht mehr dazu (C1)
        else if (restoredChops.has_value() && ! saved.has_value())
            saved = restoredChops->second;   // C1-2: dieselbe (z. B. fehlende, zurückgekommene) Platte bekommt ihre Chops
        status = {};
        status.state = RecordStatus::State::loading;
        status.path = file.getFullPathName();
        status.fileName = file.getFileName();
    }

    ++loadsInFlight;
    loader.addJob ([this, file, generation, saved]
    {
        // Zählt auch zurück, wenn unten etwas wirft
        struct InFlight { std::atomic<int>& n; ~InFlight() { --n; } } inFlight { loadsInFlight };
        const auto isStale = [this, generation]
        {
            const auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
            return generation != loadGeneration.load() || (job != nullptr && job->shouldExit());
        };

        if (isStale())
            return;
        try
        {
            juce::String error;
            std::shared_ptr<const dig::AnalysedRecord> shared;   // P2: von allen Instanzen geteilt (unveränderlich)
            std::shared_ptr<const dig::Record> record;
            ChopState chops;
            bool chopsDropped = false;
            RecordStatus result;
            result.path = file.getFullPathName();
            result.fileName = file.getFileName();
            try
            {
                // Hat eine andere Instanz (oder diese) dieselbe Datei schon geladen, nur teilen
                const auto fileKey = dig::FileKey::of (file);
                shared = dig::sharedRecords().find (fileKey);
                if (shared == nullptr)
                {
                    if (auto loadedRecord = dig::loadRecord (file, formatManager, error, {}, isStale);
                        loadedRecord != nullptr && ! isStale())
                    {
                        // Tempo erkennen und die Chops auf Takte legen (ohne Tempo bleiben die gleich langen Stücke).
                        auto a = std::make_shared<dig::AnalysedRecord>();
                        a->record = std::move (*loadedRecord);
                        loadedRecord.reset();
                        auto& rec = a->record;
                        a->tempo = dig::analyzeTempo (rec.audio, isStale);
                        a->key = dig::analyzeKey (rec.audio, isStale);
                        a->grid = std::make_shared<const dig::BarGrid> (dig::makeBarGrid (rec.audio, a->tempo, isStale));
                        a->seedBase = dig::contentSeed (rec.audio);
                        a->loudness = dig::loudness::measure (rec.audio, isStale);
                        a->peaks = std::make_shared<const dig::PeakMap> (dig::PeakMap::build (rec.audio));
                        rec.id = dig::nextSharedRecordId();
                        rec.chops = dig::pickBarChops (*a->grid, a->seedBase, true);
                        rec.bpm = a->tempo.isValid() ? a->tempo.bpm : 0.0;
                        rec.keyTonic = a->key.isValid() ? a->key.tonic : -1;
                        rec.keyMinor = a->key.minor;
                        rec.tuningCents = a->key.isValid() ? a->key.tuningCents : 0.0;
                        rec.loudnessGain = dig::loudness::gainFor (a->loudness);
                        // Abgebrochen = unvollständige Analyse: nicht teilen (wird unten ohnehin nicht übernommen)
                        shared = isStale() ? std::shared_ptr<const dig::AnalysedRecord> (std::move (a))
                                           : dig::sharedRecords().insert (fileKey, std::move (a));
                    }
                }
                record = dig::recordOf (shared);
                if (record != nullptr && ! isStale())
                {
                    chops.recordId = record->id;
                    chops.grid = shared->grid;
                    chops.seedBase = shared->seedBase;
                    chops.current = record->chops;
                    chops.first = chops.current;
                    chops.frames = record->frameMap();

                    // Projekt öffnen: gewürfelte Chops wiederherstellen, wenn es dieselbe Datei ist (Länge in Frames der
                    // Datei; bei umgerechneten Platten > 48 kHz in Frames der Platte übersetzt)
                    if (saved.has_value() && saved->numFrames == chops.frames.fileFrames)
                    {
                        chops.current = chops.frames.toRecord (saved->current);
                        chops.first = chops.frames.toRecord (saved->first);
                        chops.alternative = saved->alternative;
                    }
                    else
                        chopsDropped = saved.has_value();   // z. B. RE-DIG lieferte eine andere Fassung: neu gewürfelt, Hinweis
                }
                static const dig::AnalysedRecord kNothing {};
                const auto& analysed = shared != nullptr ? *shared : kNothing;
                const auto& tempo = analysed.tempo;
                const auto& key = analysed.key;
                const auto& loudness = analysed.loudness;
                if (record == nullptr)
                {
                    result.state = RecordStatus::State::error;
                    result.error = error;
                    if (! file.existsAsFile() && dig::fetch::redigVideoId (file).isNotEmpty())
                        result.missingPath = result.path;   // V4/RD1: aus Crate Cats Cache, dort geräumt -> RE-DIG anbieten
                }
                else
                {
                    const auto& audio = record->audio;
                    result.lengthSeconds = audio.lengthSeconds();
                    result.sampleRate = audio.sampleRate;
                    result.fileSampleRate = record->fileSampleRate > 0.0 ? record->fileSampleRate : audio.sampleRate;
                    result.stereo = audio.isStereo();
                    result.recordId = record->id;
                    result.loudnessLufs = loudness.lufs;
                    result.loudnessGain = record->loudnessGain;
                    fillChopFields (result, chops);
                    if (tempo.isValid())
                    {
                        result.bpm = tempo.bpm;
                        result.beats = std::make_shared<const std::vector<int64_t>> (tempo.beats);
                        result.barStarts = std::make_shared<const std::vector<int64_t>> (tempo.barStarts());
                    }
                    if (key.isValid())
                    {
                        result.key = juce::String (key.name());
                        result.keyTonic = key.tonic;
                        result.keyMinor = key.minor;
                        result.tuningCents = key.tuningCents;
                    }
                    result.peaks = analysed.peaks != nullptr ? analysed.peaks
                                                             : std::make_shared<const dig::PeakMap> (dig::PeakMap::build (audio));
                    if (auto info = dig::readRecordInfo (file))
                        result.info = std::make_shared<const dig::RecordInfo> (std::move (*info));
                }

                if (const auto* hook = testBeforePublishRecord.load (std::memory_order_acquire))
                    (*hook)();
            }
            catch (...)
            {
                // Analyse gescheitert (z. B. zu wenig Speicher): wie eine Datei, die nicht lädt – alte Platte bleibt
                record.reset();
                shared.reset();
                chops = {};
                result = {};
                result.path = file.getFullPathName();
                result.fileName = file.getFileName();
                result.state = RecordStatus::State::error;
                result.error = describeJobFailure (std::current_exception(), "Not enough memory for this file");
            }

            bool separate = false;
            std::shared_ptr<const dig::Record> loaded = std::move (record);   // ab hier unveränderlich (A3)
            std::shared_ptr<const dig::Record> stemRecord;
            // Was unter der Sperre ersetzt wird, erst danach freigeben (bis zu ~400 MB je Platte)
            std::shared_ptr<const dig::Record> releaseAfterLock, displaced;
            bool nowReady = false;   // D4: danach den Crate-Pfad nachziehen (außerhalb der Sperre)
            if (const auto* hook = testBeforeHandover.load (std::memory_order_acquire))
                (*hook)();
            auto prepared = records.prepare (loaded);   // Knoten vor der Sperre anlegen (post ist dann noexcept)
            // P2: Die geteilte Platte trägt die Chops ihres ersten Ladens – die eigenen (gespeicherten) Chops dieser Instanz
            // gehen als Chop-Update mit. Vor der Platte gepostet: Die Engine übernimmt beide im selben Block (B4); und lädt
            // dieselbe Datei erneut (gleiche Platte, gleiche ID), setzt das Update die Chops trotzdem neu.
            // Wie bei der Platte: Knoten vor der Sperre anlegen (unter der Sperre weder Allokation noch Ausnahme);
            // Version und Chops kommen erst unter der Sperre hinein (vor post sieht der Audio-Thread das Objekt nicht).
            auto loadChopsOwner = loaded != nullptr ? std::make_shared<ChopUpdate>() : nullptr;
            auto* loadChops = loadChopsOwner.get();
            auto preparedChops = chopUpdates.prepare (std::move (loadChopsOwner));
            std::shared_ptr<const ChopUpdate> displacedChops;   // nach der Sperre freigeben
            {
                // Erst prüfen, ob dieser Ladevorgang noch aktuell ist, dann posten und den Status setzen – beides unter
                // derselben Sperre, unter der loadFileInternal die Generation erhöht. So spielt die Engine nie eine Platte,
                // die die Anzeige nicht kennt. records.post ersetzt nur den „Neuestes“-Platz (nie ein Fehler, B6).
                const juce::SpinLock::ScopedLockType lock (statusLock);
                if (generation == loadGeneration.load())
                {
                    if (loaded != nullptr)
                    {
                        const auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
                        if (! (job != nullptr && job->shouldExit()))
                        {
                            result.chopVersion = ++chopVersionCounter;
                            loadChops->recordId = chops.recordId;
                            loadChops->version = result.chopVersion;
                            loadChops->chops = chops.current;
                            displacedChops = chopUpdates.post (std::move (preparedChops));
                            displaced = records.post (std::move (prepared));
                            result.state = RecordStatus::State::ready;
                            releaseAfterLock = std::exchange (currentRecord, loaded);
                        }
                        else
                        {
                            result.state = RecordStatus::State::error;
                            result.error = juce::String::fromUTF8 ("Loading cancelled");
                        }
                    }

                    // Neue Platte -> Stems neu; gescheiterte neue Datei -> die alte Platte bekommt ihre (abgebrochene) Trennung zurück
                    separate = currentRecord != nullptr
                               && (result.state == RecordStatus::State::ready || stemStatus.recordId != currentRecord->id
                                   || stemStatus.state == StemStatus::State::running);
                    if (result.state == RecordStatus::State::ready)
                    {
                        if (chopsDropped)
                            result.chopsDroppedVersion = result.chopVersion;
                        status = result;
                        lastGood = result;
                        nowReady = true;
                        chopState = chops;
                        restoredChops.reset();   // ab jetzt gelten die echten Chops (C1)
                    }
                    else if (lastGood.state == RecordStatus::State::ready)
                    {
                        // Alte Datei bleibt geladen (und im Projekt gespeichert) – nur die Meldung kommt dazu.
                        status = lastGood;
                        status.error = juce::String::fromUTF8 ("\"") + result.fileName
                                       + juce::String::fromUTF8 ("\" not loaded: ") + result.error;
                        status.missingPath = result.missingPath;
                    }
                    else
                    {
                        status = result;
                    }
                    if (separate)
                        stemRecord = currentRecord;
                }
            }
            releaseAfterLock.reset();
            displaced.reset();
            displacedChops.reset();
            loaded.reset();
            shared.reset();
            if (nowReady)
            {
                // Crate-Platte von einem anderen Rechner / nach RE-DIG -> Eintrag zeigt ab jetzt auf diese Datei
                bool changed = false;
                {
                    const std::lock_guard<std::mutex> lock (crateMutex);
                    changed = crate.adoptPath (result.path.toStdString(), &isSameCrateRecord);
                }
                if (changed)
                    ++crateVersion;
            }
            if (stemRecord != nullptr)
            {
                if (const auto* hook = testBeforeStemStart.load (std::memory_order_acquire))
                    (*hook)();
                startStemJob (std::move (stemRecord), generation);
            }
        }
        catch (...)
        {
            // Nach dem inneren try (Knoten anlegen, Stem-Start o. Ä.): steht die Anzeige noch auf „loading“, das beenden –
            // mit derselben Regel wie oben: Ist eine alte Platte geladen, bleibt sie (die Engine spielt sie
            // ohnehin weiter) und nur die Meldung kommt dazu. Eine hängende Trennung wird ebenfalls beendet.
            const auto message = describeJobFailure (std::current_exception(), "Not enough memory for this file");
            const juce::SpinLock::ScopedLockType lock (statusLock);
            if (generation == loadGeneration.load() && status.state == RecordStatus::State::loading)
            {
                if (lastGood.state == RecordStatus::State::ready)
                {
                    status = lastGood;
                    status.error = juce::String::fromUTF8 ("\"") + file.getFileName()
                                   + juce::String::fromUTF8 ("\" not loaded: ") + message;
                }
                else
                {
                    status.state = RecordStatus::State::error;
                    status.error = message;
                }
            }
            if (generation == loadGeneration.load() && currentRecord != nullptr && stemStatus.recordId == currentRecord->id
                && stemStatus.state == StemStatus::State::running)
            {
                stemStatus.state = StemStatus::State::error;
                stemStatus.message = message;
            }
        }
    });
}

std::weak_ptr<const dig::Record> DigAudioProcessor::getCurrentRecordForTests() const
{
    const juce::SpinLock::ScopedLockType lock (statusLock);
    return currentRecord;
}

//==============================================================================
void DigAudioProcessor::startStemJob (std::shared_ptr<const dig::Record> record, int generation)
{
    std::shared_ptr<const dig::StemSet> old;   // alte Stems außerhalb der Sperre freigeben (bis zu ~400 MB)
    const uint64_t id = record->id;
    const bool enabled = stemsEnabled.load();
    const bool installed = enabled && (dig::OnnxStemModel::isInstalled() || testInStemJob.load (std::memory_order_acquire) != nullptr);
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        // Generation des Lade-Jobs, nicht neu lesen: Kam inzwischen eine neue Datei, kümmert sich deren
        // Ladevorgang um die Stems. (`record` lebt dank shared_ptr ohnehin, solange der Job ihn hält – A3.)
        if (generation != loadGeneration.load())
            return;
        old = std::move (stems);
        stemStatus = {};
        stemStatus.recordId = id;
        if (! enabled)
            stemStatus.state = StemStatus::State::none;
        else if (! installed)
        {
            stemStatus.state = StemStatus::State::unavailable;
            stemStatus.message = juce::String::fromUTF8 ("Stem engine not installed");
        }
        else
            stemStatus.state = StemStatus::State::running;
    }
    old.reset();
    if (! installed)
        return;

    loader.addJob ([this, record, id, generation]
    {
        try
        {
            runStemJob (record, id, generation);
        }
        catch (...)
        {
            // z. B. zu wenig Speicher für die Stems – Fehler zeigen statt ewig „Separating …“
            const auto message = describeJobFailure (std::current_exception(), "Not enough memory for stems");
            const juce::SpinLock::ScopedLockType lock (statusLock);
            if (stemStatus.recordId == id && stemStatus.state == StemStatus::State::running)
            {
                stemStatus.state = StemStatus::State::error;
                stemStatus.message = message;
            }
        }
    });
}

void DigAudioProcessor::runStemJob (const std::shared_ptr<const dig::Record>& record, uint64_t id, int generation)
{
    const auto isStale = [this, generation]
    {
        const auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        return generation != loadGeneration.load() || (job != nullptr && job->shouldExit());
    };
    if (isStale())
        return;   // neue Datei kommt: deren Ladevorgang kümmert sich um die Stems
    if (const auto* hook = testInStemJob.load (std::memory_order_acquire))
        (*hook)();

    // An den Audio-Thread: er nutzt sie, sobald die Pad-Stellen fertig sind und etwas stumm/solo ist
    // (die ID verhindert falsche Platten). Warteschlange voll (Audio steht seit Langem): am Ende nochmal versuchen.
    bool posted = false;
    const auto post = [this, &posted] (std::shared_ptr<const dig::StemSet> set)
    {
        stemHandover.post (std::move (set));   // ersetzt nur noch nicht Abgeholtes (wird hier freigegeben, nie im Audio-Thread)
        posted = true;
    };

    // Hat eine andere Instanz dieselbe Platte (gleiche ID) schon fertig getrennt, nur teilen.
    // (Rechnen zwei Instanzen gleichzeitig, rechnen beide.)
    if (auto sharedSet = dig::sharedStems().find (id))
    {
        if (isStale())
            return;
        const double share = dig::stemShare (*sharedSet, dig::kStemVox);
        post (sharedSet);
        const juce::SpinLock::ScopedLockType lock (statusLock);
        if (stemStatus.recordId == id)
        {
            stemStatus.state = StemStatus::State::ready;
            stemStatus.progress = 1.0;
            stemStatus.fromCache = true;
            stemStatus.voxShare = share;
            stems = std::move (sharedSet);
        }
        return;
    }

    // schon einmal getrennt? Dann aus dem Festplatten-Cache (Sekundenbruchteil statt ~30 s).
    // Schlüssel = Inhalt der Platte + Modell-Datei (neues Modell -> neu rechnen).
    const dig::StemCache cache (stemCacheDirectory == juce::File() ? dig::StemCache::defaultDirectory() : stemCacheDirectory,
                                stemCacheMaxBytes);
    const auto modelSize = (uint64_t) juce::File (juce::String::fromUTF8 (dig::OnnxStemModel::defaultDirectory().c_str()))
                               .getChildFile ("htdemucs.onnx").getSize();
    const uint64_t cacheKey = dig::audioFingerprint (record->audio) ^ (modelSize * 0x9e3779b97f4a7c15ull);
    if (auto cached = cache.load (cacheKey, record->audio))
    {
        if (isStale())
            return;
        cached->recordId = id;
        const auto set = dig::sharedStems().insert (id, std::move (cached));
        const double share = dig::stemShare (*set, dig::kStemVox);
        post (set);
        const juce::SpinLock::ScopedLockType lock (statusLock);
        if (stemStatus.recordId == id)
        {
            stemStatus.state = StemStatus::State::ready;
            stemStatus.progress = 1.0;
            stemStatus.fromCache = true;
            stemStatus.voxShare = share;
            stems = set;
        }
        return;
    }

    std::string error;
    std::shared_ptr<dig::StemSet> result;
    if (auto model = dig::OnnxStemModel::shared (error))
    {
        dig::StemCallbacks callbacks;
        callbacks.recordId = id;
        callbacks.shouldCancel = isStale;
        callbacks.progress = [this, id, model] (double fraction)
        {
            const bool fast = model->isAccelerated();
            const juce::SpinLock::ScopedLockType lock (statusLock);
            if (stemStatus.recordId == id)
            {
                stemStatus.progress = fraction;
                stemStatus.accelerated = fast;
            }
        };
        // Chops zuerst: immer die aktuellen (PICK/Würfel während der Trennung kommen sofort dran),
        // das gewählte (zuletzt gespielte) Pad vor allen anderen
        callbacks.priority = [this, id, record]
        {
            dig::ChopSet chops {};
            {
                const juce::SpinLock::ScopedLockType lock (statusLock);
                chops = chopState.recordId == id ? chopState.current : record->chops;
            }
            const int first = juce::jlimit (0, dig::kNumPads - 1, selectedPad.load());
            std::rotate (chops.begin(), chops.begin() + first, chops.begin() + first + 1);   // gewähltes nach vorn
            return chops;
        };
        callbacks.started = [this, id, &post] (std::shared_ptr<const dig::StemSet> set)
        {
            {
                const juce::SpinLock::ScopedLockType lock (statusLock);
                if (stemStatus.recordId == id)
                    stems = set;
            }
            post (std::move (set));
        };
        result = dig::separateStems (record->audio, *model, callbacks, error);
    }
    if (result == nullptr && isStale())
        return;

    if (result != nullptr && ! posted)
        post (result);
    if (result != nullptr && result->isComplete())
        dig::sharedStems().insert (id, result);   // fertig: ab jetzt für andere Instanzen mit derselben Platte
    const double share = result != nullptr ? dig::stemShare (*result, dig::kStemVox) : -1.0;
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        if (stemStatus.recordId != id)
            return;
        if (result != nullptr)
        {
            stemStatus.state = StemStatus::State::ready;
            stemStatus.progress = 1.0;
            stemStatus.seconds = result->secondsTaken;
            stemStatus.voxShare = share;
            stems = result;
        }
        else
        {
            stemStatus.state = StemStatus::State::error;
            stemStatus.message = juce::String::fromUTF8 (error.c_str());
        }
    }
    // Für das nächste Mal merken (~0,3 s schreiben, im Hintergrund nach der Anzeige „fertig“)
    if (result != nullptr && ! isStale())
        cache.store (cacheKey, *result);
}

StemStatus DigAudioProcessor::getStemStatus() const
{
    std::shared_ptr<const dig::StemSet> set;
    dig::ChopSet chops {};
    double rate = 0.0;
    StemStatus result;
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        result = stemStatus;
        result.padsReady = result.state == StemStatus::State::ready;
        result.padsDone = result.padsReady ? dig::kNumPads : 0;
        if (result.state != StemStatus::State::running || stems == nullptr || stems->recordId != result.recordId
            || chopState.recordId != result.recordId)
            return result;
        set = stems;
        chops = chopState.current;
        rate = set->stems[0].sampleRate;
    }
    for (const auto& c : chops)
    {
        dig::ChopSet one {};
        one[0] = c;
        if (dig::stemsReadyForChops (*set, one, rate))
            ++result.padsDone;
    }
    result.padsReady = result.padsDone == dig::kNumPads;
    return result;
}

int DigAudioProcessor::getPadVocals (int pad) const
{
    if (pad < 0 || pad >= dig::kNumPads)
        return 0;
    std::shared_ptr<const dig::StemSet> set;
    dig::ChopRegion chop;
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        if (stems == nullptr || stems->recordId != status.recordId || chopState.recordId != status.recordId
            || status.state != RecordStatus::State::ready)
            return -1;
        set = stems;
        chop = chopState.current[(size_t) pad];
    }
    return dig::chopHasVocals (*set, chop);
}

std::shared_ptr<const dig::StemSet> DigAudioProcessor::getStems() const
{
    const juce::SpinLock::ScopedLockType lock (statusLock);
    return stems;
}


void DigAudioProcessor::setStemsForTests (std::shared_ptr<const dig::StemSet> set)
{
    jassert (! stemsEnabled.load());
    stemHandover.post (set);
    const juce::SpinLock::ScopedLockType lock (statusLock);
    stemStatus = {};
    stemStatus.state = set != nullptr ? StemStatus::State::ready : StemStatus::State::none;
    stemStatus.progress = 1.0;
    stemStatus.recordId = set != nullptr ? set->recordId : 0;
    stemStatus.seconds = set != nullptr ? set->secondsTaken : 0.0;
    stemStatus.voxShare = set != nullptr && set->isComplete() ? dig::stemShare (*set, dig::kStemVox) : -1.0;
    stems = std::move (set);
}

void DigAudioProcessor::setStemStatusForTests (const StemStatus& s)
{
    const juce::SpinLock::ScopedLockType lock (statusLock);
    stemStatus = s;
}

//==============================================================================
void DigAudioProcessor::handleMidi (const juce::MidiMessage& message, int eventPos, bool fromWindow)
{
    if (message.isNoteOn())
    {
        // Während eine neue Platte wartet, nichts Neues starten (sonst wird es nie still für den Wechsel).
        const int pad = dig::padForNote (message.getNoteNumber());
        if (pad >= 0)
            selectedPad = pad;
        if (pad < 0 || records.hasPending())
            return;

        // SYNC: Antippen im Fenster bei laufendem Transport auf den nächsten Rasterpunkt legen (⚙ Tap quantize,
        // Standard 1/16, „off“ = sofort). Noten aus der DAW haben
        // schon ihren Zeitpunkt und spielen sample-genau. Ausnahme: LOOP ohne GATE – dasselbe Pad
        // nochmal antippen stoppt sofort.
        const bool stopsLoop = player.getMode() == dig::PlayMode::loop && ! player.isGate() && player.activePad() == pad;
        if (fromWindow && quantiseBlock && blockGrid > 0.0 && ! stopsLoop)
        {
            const double ppq = blockPpq + eventPos * blockBpm / 60.0 / engineRate;
            const double wait = dig::tapWaitSamples (ppq, blockGrid, blockBpm, engineRate);   // knapp zu spät = sofort
            if (wait >= 0.5)
            {
                pendingPad = pad;
                pendingAt = eventPos + wait;
                // Obergrenze in Samples (2 Beats + 1 Block) – meldet ein Host „spielt“ mit stehendem
                // ppq (Vorlauf, Count-in), wartet das Pad sonst beliebig lange. 2 Beats: Tempo darf sich halbieren.
                pendingLimit = eventPos + 2.0 * 60.0 / blockBpm * engineRate + blockSamples;
                return;
            }
        }
        if (fromWindow)
            pendingPad = -1;   // neuer Klick ersetzt den wartenden; DAW-Noten lassen ihn stehen
        player.padDown (pad);
        pushSeqEvent (pad, true, eventPos);   // SEQ: aufgenommen wird, wann das Pad wirklich startet
    }
    else if (message.isNoteOff())
    {
        const int pad = dig::padForNote (message.getNoteNumber());
        if (pad >= 0)
            pushSeqEvent (pad, false, eventPos);
        if (fromWindow && pad == pendingPad && player.isGate())
            pendingPad = -1;   // GATE: vor dem Beat losgelassen -> spielt gar nicht
        player.padUp (pad);
    }
    else if (message.isAllNotesOff() || message.isAllSoundOff())
    {
        pendingPad = -1;
        player.allOff();
    }
}

void DigAudioProcessor::renderWithPending (juce::AudioBuffer<float>& buffer, int start, int end)
{
    // Wartendes Pad sample-genau auf seinem Beat starten
    if (pendingPad >= 0 && pendingAt < (double) end)
    {
        const int at = juce::jlimit (start, end, (int) std::ceil (pendingAt - 1.0e-6));
        renderRange (buffer, start, at - start);
        player.padDown (pendingPad);
        pushSeqEvent (pendingPad, true, at);   // SEQ: auf dem Beat, wie es klingt
        pendingPad = -1;
        start = at;
    }
    renderRange (buffer, start, end - start);
}

void DigAudioProcessor::setManualBpm (double bpm)
{
    manualBpm = bpm > 0.0 ? juce::jlimit (kMinBpm, kMaxBpm, bpm) : 0.0;
}

double DigAudioProcessor::getRecordBpm() const
{
    return getRecordStatus().bpm;
}

double DigAudioProcessor::currentSyncRatio (double recordBpm) const noexcept
{
    const double host = isSyncOn() ? hostBpm.load() : 0.0;
    const double manual = manualBpm.load();
    return host > 0.0 ? dig::syncRatio (host, recordBpm, true)
                      : (manual > 0.0 ? dig::syncRatio (manual, recordBpm, false) : 1.0);
}

//== Export – Dateien schreibt dig::exporter =======================================
dig::exporter::Source DigAudioProcessor::exportSource() const
{
    // Die Platte, die die Anzeige zeigt (= zuletzt an die Engine gegeben). Der Export hält sie selbst (A3).
    dig::exporter::Source src;
    std::shared_ptr<const dig::Record> rec;
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        rec = currentRecord;
        if (rec == nullptr || status.state != RecordStatus::State::ready || rec->id != status.recordId
            || chopState.recordId != rec->id)
            return src;   // record == nullptr: „No record loaded“
        src.chops = chopState.current;
        if (stems != nullptr && stems->recordId == rec->id)
            src.stems = stems;
        src.beats = status.beats;
        src.name = juce::File (status.path).getFileNameWithoutExtension();
    }
    src.record = rec;
    src.render = currentRenderSettings (*rec);
    src.targetBpm = getTargetBpm();
    src.mode = getPlayMode();
    src.gate = isGateOn();
    return src;
}

juce::File DigAudioProcessor::exportPadWav (int pad, juce::String& error)
{
    JUCE_ASSERT_MESSAGE_THREAD
    const auto src = exportSource();
    error.clear();
    if (auto file = exportPreRender.savePad (src, pad, error); file != juce::File() || error.isNotEmpty())
        return noteExport (file);   // Vorab-Export passt (P1) – oder der Export-Ordner geht nicht (dann auch synchron nicht)
    return noteExport (dig::exporter::padWav (src, pad, error));
}

juce::File DigAudioProcessor::exportPadMidi (int pad, juce::String& error, bool* fromStems)
{
    JUCE_ASSERT_MESSAGE_THREAD
    return noteExport (dig::exporter::padMidi (exportSource(), pad, error, fromStems));
}

juce::File DigAudioProcessor::exportTakeWav (juce::String& error)
{
    JUCE_ASSERT_MESSAGE_THREAD
    int version = 0;
    const auto t = getTakeWithVersion (version);
    const auto src = t.isEmpty() ? dig::exporter::Source {} : exportSource();
    error.clear();
    if (auto file = exportPreRender.saveTake (src, t, version, error); file != juce::File() || error.isNotEmpty())
            return noteExport (file);
    return noteExport (dig::exporter::takeWav (src, t, error));
}

void DigAudioProcessor::setExportPreRenderActive (bool shouldBeActive)
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (shouldBeActive)
        exportPreRenderTimer.startTimerHz (10);
    else
    {
        exportPreRenderTimer.stopTimer();
        exportPreRender.clear();
    }
}

void DigAudioProcessor::updateExportPreRender (double nowMs)
{
    JUCE_ASSERT_MESSAGE_THREAD
    int version = 0;
    const auto t = getTakeWithVersion (version);
    exportPreRender.update (exportSource(), t, version, getSelectedPad(), nowMs);
}

juce::File DigAudioProcessor::exportTakeMidi (juce::String& error)
{
    JUCE_ASSERT_MESSAGE_THREAD
    return noteExport (dig::exporter::takeMidi (juce::File (getRecordStatus().path).getFileNameWithoutExtension(),
                                                getTargetBpm(), getTake(), error));
}

juce::File DigAudioProcessor::noteExport (const juce::File& file)
{
    if (file != juce::File())
    {
        const std::lock_guard<std::mutex> lock (recentExportsMutex);
        recentExports.add (file.getFullPathName().toStdString());
    }
    return file;
}

std::vector<juce::File> DigAudioProcessor::getRecentExports() const
{
    std::vector<juce::File> files;
    const std::lock_guard<std::mutex> lock (recentExportsMutex);
    for (const auto& path : recentExports.entries())
        files.emplace_back (juce::String::fromUTF8 (path.c_str()));
    return files;
}

dig::ChopRenderSettings DigAudioProcessor::currentRenderSettings (const dig::Record& rec) const
{
    dig::ChopRenderSettings render;
    render.sampleRate = engineRate;
    const auto plan = dig::planPitch ((double) getPitch(), isTapeOn(), getKeyLock(), rec.keyTonic, rec.tuningCents);
    render.varispeed = plan.varispeed;
    render.transpose = plan.transpose;
    render.timeRatio = currentSyncRatio (rec.bpm);
    render.tilt = getTilt();
    render.gain = rec.loudnessGain;
    for (int st = 0; st < dig::kNumStems; ++st)
        render.audible[(size_t) st] = isStemAudible (st) ? 1.0f : 0.0f;
    return render;
}

double DigAudioProcessor::getTargetBpm() const
{
    if (isSyncedToHost())
        return getHostBpm();
    if (getManualBpm() > 0.0)
        return getManualBpm();
    return getRecordBpm();
}

void DigAudioProcessor::renderRange (juce::AudioBuffer<float>& buffer, int start, int count)
{
    if (count > 0)
        player.render (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, count);
}

bool DigAudioProcessor::isReadyForOfflineRender() const
{
    if (loadsInFlight.load() > 0)
        return false;   // Platte lädt noch (z. B. Bounce direkt nach dem Öffnen des Projekts)
    bool mixActive = false;
    for (int st = 0; st < dig::kNumStems; ++st)
        mixActive = mixActive || ! isStemAudible (st);
    if (! mixActive)
        return true;    // alle Stems an: das Original klingt, Stems werden nicht gebraucht
    // Stumm/Solo aktiv und die Trennung läuft noch: warten, bis die Stellen der Pads getrennt sind (sonst enthielte der
    // Bounce das Original, z. B. mit Gesang). Fehler/keine Engine: nicht warten, es kommt nichts mehr.
    // läuft im Audio-Thread – nur Zahlen unter der Sperre lesen, keine Kopie von Status/shared_ptr (sonst
    // könnte hier die letzte Referenz eines ersetzten Stem-Satzes oder eines Strings freigegeben werden).
    const juce::SpinLock::ScopedLockType lock (statusLock);
    if (stemStatus.state != StemStatus::State::running || stemStatus.recordId != status.recordId)
        return true;
    if (stems == nullptr || stems->recordId != stemStatus.recordId || chopState.recordId != stemStatus.recordId)
        return false;
    const double rate = stems->stems[0].sampleRate;
    for (const auto& c : chopState.current)
    {
        dig::ChopSet one {};
        one[0] = c;
        if (! dig::stemsReadyForChops (*stems, one, rate))
            return false;
    }
    return true;
}

void DigAudioProcessor::waitUntilReadyForOfflineRender()
{
    // Im Offline-Modus darf der Audio-Thread blockieren (die DAW wartet auf uns, nichts ist zu hören).
    const int generation = loadGeneration.load();
    if (generation == offlineWaitGaveUpGeneration)
        return;
    // einmal „bereit“ (Stems fertig oder nicht gebraucht) gilt für diese Lade-Generation und Chops; neu prüfen nur,
    // wenn Stumm/Solo erst danach eingeschaltet wurde (dann braucht der Bounce die Stems doch).
    bool mixActive = false;
    for (int st = 0; st < dig::kNumStems; ++st)
        mixActive = mixActive || ! isStemAudible (st);
    // neue Chops (Würfeln/PICK zwischen zwei Bounces) können Stellen brauchen, die noch nicht getrennt sind
    int chopVersion = 0;
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        chopVersion = chopVersionCounter;
    }
    if (generation == offlineReadyGeneration && chopVersion == offlineReadyChopVersion && (offlineReadyWithMix || ! mixActive))
        return;
    ++offlineReadyChecksForTests;
    const double started = juce::Time::getMillisecondCounterHiRes();
    while (! isReadyForOfflineRender())
    {
        if (juce::Time::getMillisecondCounterHiRes() - started > offlineWaitLimitSeconds * 1000.0)
        {
            offlineWaitGaveUpGeneration = generation;
            DBG ("Crate Cat: Offline-Bounce wartet nicht länger auf Platte/Stems");
            return;
        }
        juce::Thread::sleep (5);
    }
    offlineReadyGeneration = generation;
    offlineReadyWithMix = mixActive;
    offlineReadyChopVersion = chopVersion;
}

void DigAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    buffer.clear();

    // Bounce/Freeze: erst rendern, wenn Platte und benötigte Stems da sind. Echtzeit: nie warten.
    if (isNonRealtime())
        waitUntilReadyForOfflineRender();

    // Neue Platte übernehmen – erst wenn nichts mehr klingt (sonst Knacksen). Bis dahin ausblenden.
    if (records.hasPending())
    {
        if (player.isSilent())
        {
            // Nur bei echtem Wechsel: bei voller Rückgabe liefert acquireLatest die alte Platte – deren
            // Chops sollen dann nicht in jedem Block auf die Werkseinstellung zurückgesetzt werden
            if (const auto* latest = records.acquireLatest(); latest != player.getRecord())
                player.setRecord (latest);
            engineHasRecord = player.getRecord() != nullptr;
        }
        else
        {
            player.allOff();
        }
    }

    // Geänderte Chops (PICK, Würfel, ½/2x) übernehmen – nur für die Platte, für die sie gedacht sind.
    // Gehören sie zu einer Platte, die noch wartet, bleiben sie liegen, bis diese da ist.
    if (chopUpdates.hasPending())
        chopUpdates.acquireLatest();
    if (const auto* update = chopUpdates.current())
    {
        const auto* rec = player.getRecord();
        if (rec != nullptr && update->recordId == rec->id && update->version != appliedChopVersion)
        {
            player.setChops (update->chops);
            appliedChopVersion = update->version;
            engineChopVersion = update->version;
        }
    }

    // Stems: neueste fertige übernehmen (der Player prüft, ob sie zur Platte passen) + Mischung aus an/aus/Solo
    if (stemHandover.hasPending())
        stemHandover.acquireLatest();
    {
        player.setStems (stemHandover.current());
        std::array<float, dig::kNumStems> audible {};
        for (int st = 0; st < dig::kNumStems; ++st)
            audible[(size_t) st] = isStemAudible (st) ? 1.0f : 0.0f;
        player.setStemMix (audible);
    }

    player.setMode (getPlayMode(), isGateOn());
    // Pitch / TAPE / Key-Lock: TAPE = Varispeed (Tonhöhe + Tempo), sonst Transpose per Time-Stretch.
    // Key-Lock rechnet die Tonhöhe von TAPE heraus bzw. bringt die Platte in die Ziel-Tonart.
    {
        const auto* current = player.getRecord();
        const auto plan = dig::planPitch ((double) getPitch(), isTapeOn(), getKeyLock(),
                                          current != nullptr ? current->keyTonic : -1,
                                          current != nullptr ? current->tuningCents : 0.0);
        player.setVarispeed (plan.varispeed);
        player.setTranspose (plan.transpose);
    }

    // Tempo + Transport vom Host
    double bpmNow = 0.0;
    bool playingNow = false;
    std::optional<double> ppqNow;
    int sigNumNow = 4, sigDenNow = 4;
    double barStartNow = 0.0;
    const bool followHost = isSyncOn();
    if (auto* hostPlayHead = getPlayHead())
    {
        if (const auto position = hostPlayHead->getPosition())
        {
            bpmNow = position->getBpm().orFallback (0.0);
            playingNow = position->getIsPlaying();
            if (const auto ppq = position->getPpqPosition())
                ppqNow = *ppq;
            // E3: Taktart + letzter Taktanfang (nur Werte; ohne Angabe 4/4 ab ppq 0)
            const auto sig = position->getTimeSignature();
            const bool sigOk = followHost && sig.hasValue() && dig::validTimeSignature (sig->numerator, sig->denominator);
            sigNumNow = sigOk ? sig->numerator : 4;
            sigDenNow = sigOk ? sig->denominator : 4;
            barStartNow = sigOk ? position->getPpqPositionOfLastBarStart().orFallback (0.0) : 0.0;
        }
    }
    hostSigNum.store (sigNumNow, std::memory_order_relaxed);
    hostSigDen.store (sigDenNow, std::memory_order_relaxed);
    hostBarStart.store (barStartNow, std::memory_order_relaxed);
    hostBpm = bpmNow;
    hostPlaying = playingNow;

    // SYNC: Platte ins Ziel-Tempo bringen (Tonhöhe bleibt). Host-Tempo: halb/doppelt zählt mit.
    const auto* rec = player.getRecord();
    const double recordBpm = rec != nullptr ? rec->bpm : 0.0;
    player.setTimeRatio (currentSyncRatio (recordBpm));   // derselbe Weg wie beim Export
    syncRatio = player.getTimeRatio();

    // Start auf dem Beat nur bei laufendem Transport mit Tempo + Position
    blockGrid = dig::tapQuantizeBeats (getTapQuantize());
    quantiseBlock = followHost && playingNow && bpmNow > 0.0 && ppqNow.has_value();
    blockBpm = followHost ? bpmNow : 0.0;   // SYNC aus: SEQ zählt im Tempo der Platte
    blockPpq = ppqNow.value_or (0.0);
    blockSamples = numSamples;
    if (pendingPad >= 0 && quantiseBlock)   // E5: Start jeden Block aus der Host-Position neu (Tempo, Sprung, Loop)
        pendingAt = std::min (dig::samplesToNextGrid (blockPpq, blockGrid, blockBpm, engineRate), std::max (0.0, pendingLimit));
    if (pendingPad >= 0 && (! quantiseBlock || records.hasPending()))
    {
        if (! records.hasPending())
            player.padDown (pendingPad);   // Transport angehalten: sofort statt nie
        pendingPad = -1;
    }

    // SEQ: eigene Uhr beginnt bei REC
    const bool recordingNow = seqRecording.load (std::memory_order_acquire);
    if (recordingNow && ! seqWasRecording)
        seqClockBeats = 0.0;
    seqWasRecording = recordingNow;

    // Leertaste „Stop“ aus dem Fenster
    if (stopRequested.exchange (false))
    {
        player.allOff();
        pendingPad = -1;
    }

    // Pad-Klicks und Tasten aus dem Fenster in einem eigenen Puffer (nur die warten auf den Beat). Host-Noten
    // gehen bewusst NICHT in keyboardState: sonst löscht ein DAW-Note-Off das Bit einer noch
    // gedrückten Maus-Note, das Loslassen erzeugt kein Note-Off mehr (hängende GATE-Note), und
    // processNextMidiEvent liefe ohne den Lock von MidiKeyboardState. Crate Cat liest noteStates nirgends.
    windowMidi.clear();
    keyboardState.processNextMidiBuffer (windowMidi, 0, numSamples, true);

    // Sample-genau: bis zum Ereignis rendern, dann das Ereignis anwenden (beide Puffer nach Zeit). Gleichstand:
    // Note-Off zuerst, egal aus welchem Puffer, sonst Host zuerst; im Host-Puffer gilt seine Reihenfolge.
    int position = 0;
    auto host = midi.cbegin(), window = windowMidi.cbegin();
    while (host != midi.cend() || window != windowMidi.cend())
    {
        const auto windowFirst = [&]
        {
            const auto w = *window, h = *host;
            if (w.samplePosition != h.samplePosition)
                return w.samplePosition < h.samplePosition;
            return w.getMessage().isNoteOff() && ! h.getMessage().isNoteOff();
        };
        const bool fromWindow = host == midi.cend() || (window != windowMidi.cend() && windowFirst());
        const auto metadata = fromWindow ? *window++ : *host++;
        const int eventPos = juce::jlimit (position, numSamples, metadata.samplePosition);
        renderWithPending (buffer, position, eventPos);
        position = eventPos;
        handleMidi (metadata.getMessage(), eventPos, fromWindow);
    }
    renderWithPending (buffer, position, numSamples);
    if (recordingNow)
    {
        seqClockBeats += numSamples * seqClockBpm() / 60.0 / engineRate;
        seqNowHost = quantiseBlock;
        seqNowBeat = quantiseBlock ? blockPpq + numSamples * blockBpm / 60.0 / engineRate : seqClockBeats;
    }
    pendingPadShown = pendingPad;
    pendingLimit -= numSamples;   // F6: Obergrenze zählt mit, ab dem nächsten Block gemessen

    // Klang: Tilt dark ↔ bright auf die ganze Ausgabe
    tilt.setTilt (getTilt());
    tilt.process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), 0, numSamples);

    // Lautheit der Platte × OUTPUT. Neue Platte: Sprung (sie kommt erst, wenn es still ist), OUTPUT drehen: gleiten
    if (player.getRecord() != gainRecord)
    {
        gainRecord = player.getRecord();
        outputGain.setCurrentAndTargetValue (currentOutputGain());
    }
    else
        outputGain.setTargetValue (currentOutputGain());
    if (outputGain.isSmoothing())
        outputGain.applyGain (buffer, numSamples);
    else
        buffer.applyGain (outputGain.getCurrentValue());

    activePad = player.activePad();
    padProgress = player.progress();
    const auto peaks = player.takeStemPeaks();
    for (size_t st = 0; st < peaks.size(); ++st)
        if (peaks[st] > stemLevels[st].load (std::memory_order_relaxed))
            stemLevels[st].store (peaks[st], std::memory_order_relaxed);
    engineHasStems = player.hasStems();
    enginePlaysStems = player.isPlayingStems();
}

juce::AudioProcessorEditor* DigAudioProcessor::createEditor()
{
    return new DigAudioProcessorEditor (*this);
}

//==============================================================================
void DigAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = parameters.copyState();
    state.setProperty ("stateVersion", kStateVersion, nullptr);
    state.setProperty ("pluginVersion", juce::String (dig::build::version()), nullptr);
    state.setProperty ("filePath", getRecordStatus().path, nullptr);
    state.setProperty ("manualBpm", getManualBpm(), nullptr);
    state.setProperty ("hostSync", isSyncOn(), nullptr);
    state.setProperty ("tapQuantize", static_cast<int> (getTapQuantize()), nullptr);   // 0 = 1/4 … 3 = aus
    state.setProperty ("digFilter", dig::filter::toJson (getDigSelection()), nullptr);
    {
        juce::StringArray recent;   // Export-Verlauf, eine Datei je Zeile, neueste zuerst
        for (const auto& f : getRecentExports())
            recent.add (f.getFullPathName());
        state.setProperty ("recentExports", recent.joinIntoString ("\n"), nullptr);
    }

    // Chops (gewürfelt / ½ / 2x) – passen beim Öffnen nur zur gleichen Datei
    if (auto old = state.getChildWithName ("CHOPS"); old.isValid())
        state.removeChild (old, nullptr);
    {
        std::optional<SavedChops> toWrite;
        {
            const juce::SpinLock::ScopedLockType lock (statusLock);
            if (chopState.recordId != 0 && chopState.grid != nullptr && status.recordId == chopState.recordId)
                toWrite = SavedChops { chopState.frames.fileFrames, chopState.frames.toFile (chopState.current),
                                       chopState.frames.toFile (chopState.first), chopState.alternative };   // Frames der Datei
            else if (restoredChops.has_value() && restoredChops->first == status.path)
                toWrite = restoredChops->second;   // Platte lädt noch oder fehlt: Chops aus dem Projekt behalten (C1)
        }
        if (toWrite.has_value())
            state.appendChild (writeSavedChops (*toWrite), nullptr);
    }

    // SEQ-Take
    if (auto old = state.getChildWithName ("TAKE"); old.isValid())
        state.removeChild (old, nullptr);
    if (const auto t = getTake(); ! t.isEmpty())
    {
        juce::ValueTree takeTree ("TAKE");
        takeTree.setProperty ("length", t.lengthBeats, nullptr);
        if (t.sigNum != 4 || t.sigDen != 4)   // E3: nur abweichende Taktart speichern (4/4-Projekte bleiben gleich)
        {
            takeTree.setProperty ("sigNum", t.sigNum, nullptr);
            takeTree.setProperty ("sigDen", t.sigDen, nullptr);
        }
        for (const auto& h : t.hits)
        {
            juce::ValueTree hit ("HIT");
            hit.setProperty ("pad", h.pad, nullptr);
            hit.setProperty ("beat", h.beat, nullptr);
            hit.setProperty ("len", h.length, nullptr);
            takeTree.appendChild (hit, nullptr);
        }
        state.appendChild (takeTree, nullptr);
    }

    // Crate
    if (auto old = state.getChildWithName ("CRATE"); old.isValid())
        state.removeChild (old, nullptr);
    {
        juce::ValueTree crateTree ("CRATE");
        for (const auto& e : getCrateEntries())
        {
            juce::ValueTree entry ("ENTRY");
            entry.setProperty ("path", juce::String::fromUTF8 (e.path.c_str()), nullptr);
            entry.setProperty ("title", juce::String::fromUTF8 (e.title.c_str()), nullptr);
            entry.setProperty ("bpm", e.bpm, nullptr);
            entry.setProperty ("key", juce::String::fromUTF8 (e.key.c_str()), nullptr);
            entry.setProperty ("length", e.lengthSeconds, nullptr);
            crateTree.appendChild (entry, nullptr);
        }
        state.appendChild (crateTree, nullptr);
    }

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void DigAudioProcessor::changeSettings (const std::function<void (AppSettings&)>& change)
{
    change (settings);
    // Lesen-Ändern-Schreiben auch gegen Instanzen in anderen Prozessen absichern (Logic/AUHostingService,
    // Bitwig-Sandbox). Eigene Sperre je Datei, damit Tests nie mit dem echten Plugin um dieselbe Sperre ringen.
    // Kommt die Sperre nicht (kurze Frist, Message-Thread), trotzdem speichern – besser als die Änderung zu verlieren.
    juce::InterProcessLock fileLock ("CrateCat-Settings-" + juce::String::toHexString (AppSettings::file().getFullPathName().hashCode64()));
    const bool locked = fileLock.enter (500);
    if (! locked)
    {
        DBG ("Crate Cat: Settings-Sperre nicht bekommen, speichere ohne");
    }
    auto onDisk = AppSettings::load();
    change (onDisk);
    // Scheitert das Speichern (z. B. Windows: Datei gerade von anderem Prozess offen), bleibt die alte Datei heil
    // (writeTo ersetzt über eine Temp-Datei); die Änderung gilt dann nur in dieser Instanz.
    if (! onDisk.save())
    {
        DBG ("Crate Cat: Settings.xml konnte nicht gespeichert werden: " + AppSettings::file().getFullPathName());
    }
    if (locked)
        fileLock.exit();
}

void DigAudioProcessor::setSpaceBar (AppSettings::SpaceBar mode)
{
    changeSettings ([mode] (AppSettings& s) { s.spaceBar = mode; });
}

void DigAudioProcessor::setSamplesHintSeen (bool seen)
{
    changeSettings ([seen] (AppSettings& s) { s.samplesHintSeen = seen; });
}

void DigAudioProcessor::setWindowScale (float scale)
{
    scale = juce::jlimit (AppSettings::kMinScale, AppSettings::kMaxScale, scale);
    if (std::abs (scale - settings.windowScale) < 0.001f)
        return;
    settings.windowScale = scale;
    windowScaleUnsaved = true;
    windowScaleChangedMs = juce::Time::getMillisecondCounterHiRes();
}

void DigAudioProcessor::saveWindowScaleNow()
{
    if (! std::exchange (windowScaleUnsaved, false))
        return;
    const float scale = settings.windowScale;
    changeSettings ([scale] (AppSettings& s) { s.windowScale = scale; });
}

void DigAudioProcessor::runTimerTasks()
{
    collectGarbage();
    pollDig();
    pollSeqEvents();
    if (windowScaleUnsaved && juce::Time::getMillisecondCounterHiRes() - windowScaleChangedMs >= 500.0)
        saveWindowScaleNow();   // Größe ruht: jetzt einmal schreiben
}

void DigAudioProcessor::setPadEngine (AppSettings::PadEngine engine)
{
    if (settings.padEngine == engine)
        return;
    changeSettings ([engine] (AppSettings& s) { s.padEngine = engine; });
    // Stretcher neu anlegen (allokiert): Audio anhalten, damit processBlock nicht gleichzeitig läuft
    suspendProcessing (true);
    player.prepare (engineRate, engine == AppSettings::PadEngine::realtime);
    appliedChopVersion = -1;   // siehe prepareToPlay
    suspendProcessing (false);
}

void DigAudioProcessor::stopAllSound()
{
    keyboardState.allNotesOff (1);   // gehaltene Tasten/Klicks loslassen
    stopRequested = true;
}

//== SEQ ==================================================================
double DigAudioProcessor::seqClockBpm() const noexcept
{
    // Audio-Thread: Tempo der DAW (auch bei gestopptem Transport), sonst manuell, sonst Platte, sonst 120
    if (blockBpm > 0.0)
        return blockBpm;
    if (const double manual = manualBpm.load(); manual > 0.0)
        return manual;
    if (const auto* rec = player.getRecord(); rec != nullptr && rec->bpm > 0.0)
        return rec->bpm;
    return 120.0;
}

void DigAudioProcessor::pushSeqEvent (int pad, bool on, int eventPos) noexcept
{
    if (! seqRecording.load (std::memory_order_acquire))
        return;
    dig::TakeEvent e;
    e.pad = pad;
    e.on = on;
    e.hostClock = quantiseBlock;
    e.sigNum = hostSigNum.load (std::memory_order_relaxed);
    e.sigDen = hostSigDen.load (std::memory_order_relaxed);
    e.barStart = quantiseBlock ? hostBarStart.load (std::memory_order_relaxed) : 0.0;
    e.beat = quantiseBlock ? blockPpq + eventPos * blockBpm / 60.0 / engineRate
                           : seqClockBeats + eventPos * seqClockBpm() / 60.0 / engineRate;
    const auto scope = seqFifo.write (1);
    if (scope.blockSize1 > 0)
        seqFifoData[(size_t) scope.startIndex1] = e;   // voll: Ereignis fällt weg (Timer holt 4× je Sekunde ab, Fenster 30×)
}

void DigAudioProcessor::pollSeqEvents()
{
    const auto scope = seqFifo.read (seqFifo.getNumReady());
    for (int i = 0; i < scope.blockSize1; ++i)
        seqEvents.push_back (seqFifoData[(size_t) (scope.startIndex1 + i)]);
    for (int i = 0; i < scope.blockSize2; ++i)
        seqEvents.push_back (seqFifoData[(size_t) (scope.startIndex2 + i)]);
}

void DigAudioProcessor::setSeqRecording (bool shouldRecord)
{
    if (shouldRecord == seqRecording.load())
        return;
    if (shouldRecord)
    {
        pollSeqEvents();
        seqEvents.clear();
        seqNowBeat = 0.0;
        seqRecording = true;
        ++takeVersion;
        return;
    }
    seqRecording = false;
    pollSeqEvents();
    auto recorded = dig::buildTake (seqEvents, seqNowBeat.load());
    seqEvents.clear();
    if (! recorded.isEmpty())
        setTake (recorded);
    else
        ++takeVersion;
}

dig::Take DigAudioProcessor::getRecordingPreview()
{
    pollSeqEvents();
    return dig::buildTake (seqEvents, seqNowBeat.load());
}

dig::Take DigAudioProcessor::getTake() const
{
    const std::lock_guard<std::mutex> lock (takeMutex);
    return take;
}

dig::Take DigAudioProcessor::getTakeWithVersion (int& version) const
{
    const std::lock_guard<std::mutex> lock (takeMutex);
    version = takeVersion.load();
    return take;
}

void DigAudioProcessor::setTake (const dig::Take& newTake)
{
    const std::lock_guard<std::mutex> lock (takeMutex);
    take = newTake;
    ++takeVersion;   // unter der Sperre – wer Take und Version zusammen liest, sieht immer ein Paar
}

void DigAudioProcessor::quantizeTake()
{
    auto t = getTake();
    dig::quantizeTake (t);
    setTake (t);
}

bool DigAudioProcessor::toggleTakeStep (int pad, int step)
{
    auto t = getTake();
    const bool set = dig::toggleTakeStep (t, pad, step);
    setTake (t);
    return set;
}

void DigAudioProcessor::clearTake()
{
    setTake ({});
}

bool DigAudioProcessor::isSameCrateRecord (const std::string& entryPath, const std::string& otherPath)
{
    if (entryPath == otherPath)
        return true;
    const auto a = juce::String::fromUTF8 (entryPath.c_str()), b = juce::String::fromUTF8 (otherPath.c_str());
    ++sameRecordChecksForTests;
    // Cache-Ordner einmal je Vergleich; nur Pfad-Text (auch Windows-Pfad auf dem Mac und umgekehrt)
    const auto cacheDir = dig::fetch::RecordFetcher::getCacheDirectory();
    return dig::fetch::isSameCachedRecordPath (a, b, cacheDir) || dig::fetch::isSameCachedRecordPath (b, a, cacheDir);
}

bool DigAudioProcessor::isCurrentRecordKept() const
{
    const auto path = getRecordStatus().path;
    const std::lock_guard<std::mutex> lock (crateMutex);
    return path.isNotEmpty() && crate.contains (path.toStdString(), &isSameCrateRecord);
}

bool DigAudioProcessor::toggleKeepCurrentRecord()
{
    const auto s = getRecordStatus();
    if (s.state != RecordStatus::State::ready || s.path.isEmpty())
        return false;
    dig::CrateEntry entry;
    entry.path = s.path.toStdString();
    entry.title = juce::File (s.path).getFileNameWithoutExtension().toStdString();
    entry.bpm = s.bpm;
    entry.key = s.key.toStdString();
    entry.lengthSeconds = s.lengthSeconds;
    bool kept = false;
    {
        const std::lock_guard<std::mutex> lock (crateMutex);
        kept = crate.toggle (entry, &isSameCrateRecord);
    }
    ++crateVersion;
    return kept;
}

std::vector<dig::CrateEntry> DigAudioProcessor::getCrateEntries() const
{
    const std::lock_guard<std::mutex> lock (crateMutex);
    return crate.entries();
}

bool DigAudioProcessor::removeFromCrate (const juce::String& path)
{
    bool removed = false;
    {
        const std::lock_guard<std::mutex> lock (crateMutex);
        removed = crate.remove (path.toStdString());
    }
    if (removed)
        ++crateVersion;
    return removed;
}

void DigAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr)
        return;

    const auto state = juce::ValueTree::fromXml (*xml);
    if (! state.hasType ("DIG"))
        return;

    const auto saved = readSavedChops (state);
    {
        // Parameter (Format v0.1.0 eingefroren): Ein Parameter, der im Zustand fehlt (älteres Projekt, neuer
        // Parameter; Phase-0-Zustand ganz ohne), geht auf seinen Standardwert – JUCE würde sonst den aktuellen Wert
        // behalten (Host-Preset/Rückgängig auf einer laufenden Instanz). Fehlt „stateVersion“, wird trotzdem geladen, was da ist.
        // Unbekannte PARAM-Kinder (Projekt aus einer neueren Version) ignoriert JUCE.
        auto params = state.createCopy();
        if (auto chops = params.getChildWithName ("CHOPS"); chops.isValid())
            params.removeChild (chops, nullptr);
        if (auto crateTree = params.getChildWithName ("CRATE"); crateTree.isValid())
            params.removeChild (crateTree, nullptr);
        if (auto takeTree = params.getChildWithName ("TAKE"); takeTree.isValid())
            params.removeChild (takeTree, nullptr);
        for (auto* p : getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
                if (! params.getChildWithProperty ("id", ranged->getParameterID()).isValid())
                {
                    juce::ValueTree child ("PARAM");
                    child.setProperty ("id", ranged->getParameterID(), nullptr);
                    child.setProperty ("value", ranged->convertFrom0to1 (ranged->getDefaultValue()), nullptr);
                    params.appendChild (child, nullptr);
                }
        parameters.replaceState (params);
    }

    setManualBpm ((double) state.getProperty ("manualBpm", 0.0));
    setSyncOn ((bool) state.getProperty ("hostSync", true));   // ältere Projekte: folgen der DAW wie bisher
    setTapQuantize (dig::tapQuantizeFromInt ((int) state.getProperty ("tapQuantize", 2)));   // ältere Projekte: 1/16 (neuer Standard)
    // Filter gehört zum Projekt (ältere Projekte ohne: Startauswahl)
    setDigSelection (state.hasProperty ("digFilter") ? dig::filter::fromJson (state.getProperty ("digFilter").toString())
                                                     : dig::filter::defaultSelection());
    {
        // Export-Verlauf gehört zum Projekt (ältere Projekte ohne -> leer)
        std::vector<std::string> paths;
        for (const auto& line : juce::StringArray::fromLines (state.getProperty ("recentExports").toString()))
            if (line.isNotEmpty())
                paths.push_back (line.toStdString());
        const std::lock_guard<std::mutex> lock (recentExportsMutex);
        recentExports.assign (paths);
    }

    // SEQ-Take gehört zum Projekt: ersetzen (ohne -> leer)
    {
        dig::Take restored;
        const auto takeTree = state.getChildWithName ("TAKE");
        const int num = takeTree.getProperty ("sigNum", 4), den = takeTree.getProperty ("sigDen", 4);
        if (dig::validTimeSignature (num, den))
        {
            restored.sigNum = num;
            restored.sigDen = den;
        }
        restored.lengthBeats = juce::jlimit (0.0, restored.beatsPerBar() * restored.maxBars(),
                                             (double) takeTree.getProperty ("length", 0.0));
        for (int i = 0; i < takeTree.getNumChildren(); ++i)
        {
            const auto hit = takeTree.getChild (i);
            const int pad = (int) hit.getProperty ("pad", -1);
            const double beat = (double) hit.getProperty ("beat", -1.0);
            const double len = (double) hit.getProperty ("len", 0.0);
            if (pad >= 0 && pad < dig::kNumPads && beat >= 0.0 && beat < restored.lengthBeats && len > 0.0)
                restored.hits.push_back ({ pad, beat, std::min (len, restored.lengthBeats - beat) });
        }
        setTake (restored);
    }

    // Crate gehört zum Projekt: ersetzen (ältere Projekte ohne Crate -> leer). Reihenfolge wie gespeichert.
    {
        dig::Crate restored;
        const auto crateTree = state.getChildWithName ("CRATE");
        for (int i = crateTree.getNumChildren() - 1; i >= 0; --i)
        {
            const auto entry = crateTree.getChild (i);
            dig::CrateEntry e;
            e.path = entry.getProperty ("path").toString().toStdString();
            e.title = entry.getProperty ("title").toString().toStdString();
            e.bpm = (double) entry.getProperty ("bpm", 0.0);
            e.key = entry.getProperty ("key").toString().toStdString();
            e.lengthSeconds = (double) entry.getProperty ("length", 0.0);
            restored.add (e, &isSameCrateRecord);   // add setzt nach oben -> rückwärts einlesen; D4: Doppel zusammenlegen
        }
        {
            const std::lock_guard<std::mutex> lock (crateMutex);
            crate = restored;
        }
        ++crateVersion;
    }

    const auto path = state.getProperty ("filePath", {}).toString();
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        if (saved.has_value() && path.isNotEmpty())
            restoredChops.emplace (juce::File::isAbsolutePath (path) ? juce::File (path).getFullPathName() : path, *saved);
        else
            restoredChops.reset();
    }
    if (path.isNotEmpty() && juce::File::isAbsolutePath (path) && path != getRecordStatus().path)
    {
        loadFileInternal (juce::File (path), saved);
    }
    else if (saved.has_value() && path == getRecordStatus().path)
    {
        const auto loadState = getRecordStatus().state;
        if (loadState == RecordStatus::State::loading)
        {
            // C1-1: Dieselbe Datei lädt noch (zweiter Aufruf, z. B. Rückgängig/A-B-Vergleich in der DAW): mit den
            // neuen Chops neu laden – sonst gälten nach dem Laden die alten, gespeichert würden aber die neuen.
            loadFileInternal (juce::File (path), saved);
        }
        else if (loadState == RecordStatus::State::ready)
        {
            // Gleiche Datei ist schon geladen (z. B. Rückgängig in der DAW): nur die Chops übernehmen.
            changeChops ([&saved] (ChopState& c)
            {
                if (c.grid == nullptr || c.frames.fileFrames != saved->numFrames)
                    return false;
                c.current = c.frames.toRecord (saved->current);
                c.first = c.frames.toRecord (saved->first);
                c.alternative = saved->alternative;
                return true;
            });
            const juce::SpinLock::ScopedLockType lock (statusLock);
            restoredChops.reset();   // C1-2: ab jetzt gelten die Chops der geladenen Platte
        }
        // Fehler (Datei fehlt): restoredChops bleibt – sie werden weiter mitgespeichert (C1)
    }
}

juce::ValueTree DigAudioProcessor::writeSavedChops (const SavedChops& saved)
{
    juce::ValueTree chops ("CHOPS");
    chops.setProperty ("numFrames", (juce::int64) saved.numFrames, nullptr);
    for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
    {
        const auto& c = saved.current[i];
        const auto& f = saved.first[i];
        juce::ValueTree pad ("PAD");
        pad.setProperty ("start", (juce::int64) c.start, nullptr);
        pad.setProperty ("length", (juce::int64) c.length, nullptr);
        pad.setProperty ("bars", c.bars, nullptr);
        pad.setProperty ("firstStart", (juce::int64) f.start, nullptr);
        pad.setProperty ("firstLength", (juce::int64) f.length, nullptr);
        pad.setProperty ("firstBars", f.bars, nullptr);
        pad.setProperty ("alternative", saved.alternative[i], nullptr);
        chops.appendChild (pad, nullptr);
    }
    return chops;
}

std::optional<DigAudioProcessor::SavedChops> DigAudioProcessor::readSavedChops (const juce::ValueTree& state)
{
    const auto chops = state.getChildWithName ("CHOPS");
    if (! chops.isValid() || chops.getNumChildren() != dig::kNumPads)
        return std::nullopt;

    SavedChops saved;
    saved.numFrames = (juce::int64) chops.getProperty ("numFrames", 0);
    for (int i = 0; i < dig::kNumPads; ++i)
    {
        const auto pad = chops.getChild (i);
        auto& c = saved.current[(size_t) i];
        auto& f = saved.first[(size_t) i];
        c.start = (juce::int64) pad.getProperty ("start", -1);
        c.length = (juce::int64) pad.getProperty ("length", 0);
        c.bars = (int) pad.getProperty ("bars", 0);
        f.start = (juce::int64) pad.getProperty ("firstStart", -1);
        f.length = (juce::int64) pad.getProperty ("firstLength", 0);
        f.bars = (int) pad.getProperty ("firstBars", 0);
        saved.alternative[(size_t) i] = (bool) pad.getProperty ("alternative", false);

        // Unsinnige Werte (kaputtes Projekt) -> lieber neu würfeln
        for (const auto* r : { &c, &f })
            if (r->start < 0 || r->length <= 0 || r->end() > saved.numFrames || r->bars < 0 || r->bars > dig::kMaxChopBars)
                return std::nullopt;
    }
    return saved;
}

//==============================================================================
void DigAudioProcessor::fillChopFields (RecordStatus& s, const ChopState& c)
{
    const double sr = c.grid != nullptr ? c.grid->sampleRate : 44100.0;
    for (size_t i = 0; i < (size_t) dig::kNumPads; ++i)
    {
        const auto& chop = c.current[i];
        s.chopStartSeconds[i] = (double) chop.start / sr;
        s.chopEndSeconds[i] = (double) chop.end() / sr;
        s.chopStartFrame[i] = chop.start;
        s.chopEndFrame[i] = chop.end();
        s.chopBars[i] = chop.bars;
        s.chopIsAlternative[i] = c.alternative[i];
    }
}

bool DigAudioProcessor::changeChops (const std::function<bool (ChopState&)>& change)
{
    {
        const juce::SpinLock::ScopedLockType lock (statusLock);
        if (chopState.recordId == 0 || chopState.grid == nullptr || status.recordId != chopState.recordId
            || status.state != RecordStatus::State::ready)
            return false;

        auto copy = chopState;
        if (! change (copy))
            return false;
        chopState = copy;
        publishChopsLocked();
    }
    return true;
}

void DigAudioProcessor::publishChopsLocked()
{
    const int version = ++chopVersionCounter;
    for (auto* s : { &status, &lastGood })
    {
        if (s->recordId == chopState.recordId)
        {
            fillChopFields (*s, chopState);
            s->chopVersion = version;
        }
    }
    // An den Audio-Thread: nur das Neueste zählt (ein nicht abgeholtes älteres Update wird hier verworfen – klein)
    auto update = std::make_shared<ChopUpdate>();
    update->recordId = chopState.recordId;
    update->version = version;
    update->chops = chopState.current;
    chopUpdates.post (std::move (update));
}

void DigAudioProcessor::pickAllChops()
{
    changeChops ([] (ChopState& c)
    {
        c.current = dig::pickBarChops (*c.grid, c.seedBase + 0x9E3779B9u * ++c.rolls, false);
        c.first = c.current;
        c.alternative = {};
        return true;
    });
}

void DigAudioProcessor::rollPadChop (int pad)
{
    if (pad < 0 || pad >= dig::kNumPads)
        return;
    selectPad (pad);
    changeChops ([pad] (ChopState& c)
    {
        const auto i = (size_t) pad;
        if (c.alternative[i])
        {
            c.current[i] = c.first[i];          // nochmal = zurück zum ersten Chop
            c.alternative[i] = false;
            return true;
        }
        const auto another = dig::pickAnotherChop (*c.grid, c.current, pad, c.first[i], c.seedBase + 0x85EBCA6Bu * ++c.rolls);
        if (another == c.current[i])
            return false;                        // Platte zu kurz für eine andere Stelle
        c.first[i] = c.current[i];
        c.current[i] = another;
        c.alternative[i] = true;
        return true;
    });
}

bool DigAudioProcessor::resizeSelectedChop (bool doubleIt)
{
    const int pad = selectedPad.load();
    return changeChops ([pad, doubleIt] (ChopState& c)
    {
        auto& chop = c.current[(size_t) pad];
        return doubleIt ? dig::doubleChop (*c.grid, chop) : dig::halveChop (*c.grid, chop);
    });
}

bool DigAudioProcessor::moveChop (int pad, int64_t wantedStart)
{
    if (pad < 0 || pad >= dig::kNumPads)
        return false;
    selectPad (pad);
    return changeChops ([this, pad, wantedStart] (ChopState& c)
    {
        // läuft unter statusLock: status.beats gehört zur selben Platte (changeChops prüft die Kennung)
        static const std::vector<int64_t> none;
        const auto& beats = status.beats != nullptr ? *status.beats : none;
        const auto i = (size_t) pad;
        const auto moved = dig::moveChop (*c.grid, beats, c.current[i], wantedStart);
        if (moved == c.current[i])
            return false;
        if (! c.alternative[i])
            c.first[i] = c.current[i];   // Würfel = zurück an die Stelle vor dem Ziehen
        c.current[i] = moved;
        c.alternative[i] = ! (moved == c.first[i]);
        return true;
    });
}

std::optional<dig::ChopRegion> DigAudioProcessor::previewChopMove (int pad, int64_t wantedStart) const
{
    if (pad < 0 || pad >= dig::kNumPads)
        return std::nullopt;
    const juce::SpinLock::ScopedLockType lock (statusLock);
    if (chopState.grid == nullptr || status.recordId != chopState.recordId || status.state != RecordStatus::State::ready)
        return std::nullopt;
    static const std::vector<int64_t> none;
    return dig::moveChop (*chopState.grid, status.beats != nullptr ? *status.beats : none,
                          chopState.current[(size_t) pad], wantedStart);
}

bool DigAudioProcessor::canResizeChop (int pad, bool doubleIt) const
{
    if (pad < 0 || pad >= dig::kNumPads)
        return false;
    const juce::SpinLock::ScopedLockType lock (statusLock);
    if (chopState.grid == nullptr || status.recordId != chopState.recordId || status.state != RecordStatus::State::ready)
        return false;
    auto chop = chopState.current[(size_t) pad];
    return doubleIt ? dig::doubleChop (*chopState.grid, chop) : dig::halveChop (*chopState.grid, chop);
}

dig::ChopSet DigAudioProcessor::getEngineChops() const
{
    return player.getChops();
}

// Einstiegspunkt für die Plugin-Hülle (VST3/AU/Standalone).
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new DigAudioProcessor();
}
