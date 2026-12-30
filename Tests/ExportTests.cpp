#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Core/ChopRender.h"
#include "Core/PadMap.h"
#include "Core/DrumTranscriber.h"
#include "Core/PitchTranscriber.h"
#include "Core/TempoSync.h"
#include "TestHelpers.h"

#include <limits>
#include <thread>

using testing::u8;
using testing::scaledTimeoutMs;

// WAV-Export eines Pads „so, wie es klingt“
namespace
{
    constexpr double kPi2 = 6.283185307179586;

    // größter Sprung zwischen zwei Nachbar-Samples (Klick-Maß)
    float maxStep (const std::vector<float>& v, size_t from, size_t to)
    {
        float m = 0.0f;
        for (size_t i = from + 1; i < to; ++i)
            m = std::max (m, std::abs (v[i] - v[i - 1]));
        return m;
    }

    void setParam (DigAudioProcessor& p, const juce::String& id, float value)
    {
        auto* param = p.parameters.getParameter (id);
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }
}

class ExportCoreTests final : public juce::UnitTest
{
public:
    ExportCoreTests() : juce::UnitTest ("Export", "DIG") {}

    void runTest() override
    {
        constexpr double sr = 44100.0;
        // 441 Hz: genau 441 Schwingungen pro Sekunde -> ein 1-s-Chop ist eine perfekte Loop
        std::shared_ptr<dig::Record> rec = testing::makeRecord (sr, 44100 * 7, true, [] (int64_t i, int ch)
        {
            const double t = (double) i / sr;
            return (ch == 0 ? 0.5f : 0.4f) * (float) std::sin (kPi2 * 441.0 * t);
        });
        rec->id = 5;
        dig::ChopSet chops = rec->chops;   // 7 × 1 s
        for (auto& c : chops)
            c.bars = 2;

        beginTest (u8 ("Ohne Effekte: eine Loop-Länge, gleich dem Original, nahtlos"));
        {
            dig::ChopRenderSettings s;
            s.sampleRate = sr;
            const auto out = dig::renderChopLoop (*rec, chops, 2, nullptr, s);
            expectEquals ((int) out.numFrames, 44100);
            expect (out.isStereo() && std::abs (out.sampleRate - sr) < 1.0e-9);
            // nach der Überblendung am Loop-Anfang (≤ 10 ms) exakt das Original
            float worst = 0.0f;
            const auto start = (size_t) chops[2].start;
            for (size_t i = 441; i < (size_t) out.numFrames; ++i)
                worst = std::max ({ worst, std::abs (out.left[i] - rec->audio.left[start + i]),
                                    std::abs (out.right[i] - rec->audio.right[start + i]) });
            expect (worst < 1.0e-5f, juce::String (worst));
            // Naht Ende -> Anfang: kein Sprung größer als im Inneren
            const float inner = maxStep (out.left, 0, out.left.size());
            const float seam = std::abs (out.left.front() - out.left.back());
            expect (seam <= inner * 1.05f, "Naht " + juce::String (seam) + " vs. " + juce::String (inner));
        }

        beginTest (u8 ("Tempo (SYNC), TAPE, Pitch, andere Samplerate: Länge stimmt, Naht ohne Klick"));
        {
            struct Case { double rate, varispeed, transpose, ratio; int64_t frames; };
            for (const auto& c : { Case { sr, 1.0, 0.0, 1.25, 35280 }, Case { sr, 2.0, 0.0, 1.0, 22050 },
                                   Case { 48000.0, 1.0, 0.0, 1.0, 48000 }, Case { sr, 1.0, 3.0, 1.25, 35280 },
                                   Case { 48000.0, 1.0, -5.0, 0.8, 60000 } })
            {
                dig::ChopRenderSettings s;
                s.sampleRate = c.rate;
                s.varispeed = c.varispeed;
                s.transpose = c.transpose;
                s.timeRatio = c.ratio;
                const auto out = dig::renderChopLoop (*rec, chops, 0, nullptr, s);
                expectEquals ((juce::int64) out.numFrames, (juce::int64) c.frames);
                expectEquals ((juce::int64) dig::chopLoopSamples (*rec, chops[0], s), (juce::int64) c.frames);
                if (out.numFrames <= 0)
                    continue;
                // Pegel da (nicht stumm), alles endlich, Naht wie das Innere (Stretcher eingeschwungen)
                float peak = 0.0f;
                bool finite = true;
                for (float v : out.left)
                {
                    peak = std::max (peak, std::abs (v));
                    finite = finite && std::isfinite (v);
                }
                expect (finite && peak > 0.2f, juce::String (peak));
                const float inner = maxStep (out.left, 0, out.left.size());
                const float seam = std::abs (out.left.front() - out.left.back());
                expect (seam <= inner * 1.5f, "Naht " + juce::String (seam) + " vs. " + juce::String (inner) + " bei "
                                                  + juce::String (c.ratio) + "/" + juce::String (c.transpose));
            }
        }

        beginTest (u8 ("Stems: nur die hörbaren landen in der Datei; Tilt verändert den Klang"));
        {
            // Stems: VOX = 300 Hz, DRUMS = 600 Hz, BASS = 100 Hz, MUSIC = 0
            auto set = std::make_shared<dig::StemSet>();
            set->recordId = rec->id;
            const double hz[dig::kNumStems] = { 300.0, 600.0, 100.0, 0.0 };
            for (int st = 0; st < dig::kNumStems; ++st)
            {
                dig::AudioData a;
                a.sampleRate = sr;
                a.numFrames = rec->audio.numFrames;
                a.left.resize ((size_t) a.numFrames);
                for (size_t i = 0; i < a.left.size(); ++i)
                    a.left[i] = hz[st] > 0.0 ? 0.2f * (float) std::sin (kPi2 * hz[st] * (double) i / sr) : 0.0f;
                a.right = a.left;
                set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
            }
            dig::ChopRenderSettings s;
            s.sampleRate = sr;
            s.audible = { 0.0f, 1.0f, 0.0f, 0.0f };   // nur DRUMS
            const auto out = dig::renderChopLoop (*rec, chops, 4, set.get(), s);
            expectEquals ((int) out.numFrames, 44100);
            float worst = 0.0f;
            const auto start = (size_t) chops[4].start;
            const auto drums = set->stems[(size_t) dig::kStemDrums].toFloat().left;
            for (size_t i = 2000; i < (size_t) out.numFrames; ++i)
                worst = std::max (worst, std::abs (out.left[i] - drums[start + i]));
            expect (worst < 1.0e-4f, u8 ("nur DRUMS in der Datei: ") + juce::String (worst));

            s.audible = { 1.0f, 1.0f, 1.0f, 1.0f };
            const auto flat = dig::renderChopLoop (*rec, chops, 4, set.get(), s);
            s.tilt = 1.0f;
            const auto bright = dig::renderChopLoop (*rec, chops, 4, set.get(), s);
            double diff = 0.0;
            for (size_t i = 0; i < flat.left.size(); ++i)
                diff += std::abs (flat.left[i] - bright.left[i]);
            expect (diff / (double) flat.left.size() > 1.0e-3, u8 ("Tilt wirkt im Export"));
        }

        beginTest (u8 ("Vorab-Export hält Stems, die nicht mitmischen, nicht fest"));
        {
            auto set = std::make_shared<dig::StemSet>();
            set->recordId = rec->id;
            dig::exporter::Source src;
            src.record = rec;
            src.chops = chops;
            src.stems = set;
            src.render.sampleRate = sr;
            src.name = "B1";
            dig::exporter::PreRender pre;
            pre.update (src, {}, 0, 0, 0.0);
            pre.update (src, {}, 0, 0, 3000.0);   // ruhig -> rendern
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            expectEquals (pre.getNumRendered(), dig::kNumPads);
            src.stems.reset();
            expectEquals ((int) set.use_count(), 1, u8 ("alle Stems hörbar: kein Halten (seen/results/Jobs)"));

            // B9 (b): Stems mischen hörbar mit, sind aber noch nicht fertig -> kein Vorab-Export, erst wenn fertig
            auto busy = std::make_shared<dig::StemSet>();
            busy->recordId = rec->id;
            dig::AudioData silent;
            silent.sampleRate = sr;
            silent.numFrames = rec->audio.numFrames;
            silent.left.assign ((size_t) silent.numFrames, 0.0f);
            silent.right = silent.left;
            for (auto& st : busy->stems)
                st = dig::StemAudio::fromFloat (silent);
            busy->initBlocks (44100);
            src.stems = busy;
            src.render.audible = { 0.0f, 1.0f, 1.0f, 1.0f };   // VOX stumm
            const int before = pre.getNumRendered();
            pre.update (src, {}, 0, 0, 10000.0);
            pre.update (src, {}, 0, 0, 13000.0);
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            expectEquals (pre.getNumRendered(), before, u8 ("Stems in Arbeit, hörbar: nichts vorab"));
            for (int b = 0; b < busy->getNumBlocks(); ++b)
                busy->markBlockReady (b);
            pre.update (src, {}, 0, 0, 13100.0);
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            expectEquals (pre.getNumRendered(), before + dig::kNumPads, u8 ("Stems fertig: jetzt vorab"));
        }

        beginTest (u8 ("Vorab-Rendern bricht ab – veraltet oder Plugin zu, jeweils < 200 ms"));
        {
            dig::exporter::Source src;
            src.record = rec;
            src.chops = chops;
            src.render.sampleRate = sr;
            src.render.transpose = 3.0;   // Time-Stretch: teuer
            src.targetBpm = 60.0;
            src.name = "B2";
            dig::Take take;               // 128 Viertel bei 60 BPM = gut 2 min Audio -> Rendern dauert Sekunden
            take.lengthBeats = 128.0;
            take.hits = { { 0, 0.0, 128.0 } };
            const auto startTake = [&] (dig::exporter::PreRender& pre, double& now)
            {
                const int base = pre.getNumRendered();
                pre.update (src, take, 0, 0, now += 1000.0);
                pre.update (src, take, 0, 0, now += 3000.0);   // lange ruhig -> 7 Pads + Take
                // Pads (je 1 s) sind schnell fertig, danach läuft der Take
                for (int i = 0; i < 4000 && pre.getNumRendered() < base + dig::kNumPads; ++i)
                    juce::Thread::sleep (5);
                juce::Thread::sleep (50);
            };
            double now = 0.0;
            auto pre = std::make_unique<dig::exporter::PreRender>();
            startTake (*pre, now);
            expectEquals (pre->getNumRendered(), dig::kNumPads, u8 ("Pads fertig, Take in Arbeit"));
            auto t0 = juce::Time::getMillisecondCounterHiRes();
            pre->clear();   // Fenster zu: Versionen steigen
            expect (pre->waitUntilIdle (2000));
            double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            logMessage (u8 ("    veraltet -> Abbruch nach ") + juce::String (ms, 1) + " ms");
            expect (ms < scaledTimeoutMs (200), juce::String (ms, 1) + " ms");
            expectEquals (pre->getNumRendered(), dig::kNumPads, u8 ("abgebrochener Take zählt nicht"));

            startTake (*pre, now);
            t0 = juce::Time::getMillisecondCounterHiRes();
            pre.reset();    // Plugin zu: Destruktor wartet auf den Thread
            ms = juce::Time::getMillisecondCounterHiRes() - t0;
            logMessage (u8 ("    zerstören während Rendern: ") + juce::String (ms, 1) + " ms");
            expect (ms < scaledTimeoutMs (200), juce::String (ms, 1) + " ms");
        }

        beginTest (u8 ("Drossel – gewähltes Pad + Take zuerst, Rest nach 2 s, keine Platzhalter, Speichergrenze"));
        {
            dig::exporter::Source src;
            src.record = rec;
            src.chops = chops;
            src.chops[3].bars = 0;        // Platzhalter (gleich nach dem Laden)
            src.render.sampleRate = sr;
            src.targetBpm = 120.0;
            src.name = "B3";
            dig::Take take;
            take.lengthBeats = 4.0;       // 2 s
            take.hits = { { 2, 0.0, 1.0 } };
            {
                dig::exporter::PreRender pre;
                pre.update (src, take, 0, 2, 0.0);
                pre.update (src, take, 0, 2, 350.0);
                expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
                expectEquals (pre.getNumRendered(), 2, u8 ("nach 300 ms: gewähltes Pad + Take"));
                pre.update (src, take, 0, 2, 1500.0);
                expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
                expectEquals (pre.getNumRendered(), 2, u8 ("vor 2 s Ruhe nicht mehr"));
                pre.update (src, take, 0, 2, 2100.0);
                expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
                expectEquals (pre.getNumRendered(), 2 + dig::kNumPads - 2, u8 ("nach 2 s der Rest, ohne Platzhalter-Pad 4"));
            }
            {
                dig::exporter::PreRender pre;
                pre.setMemoryLimit (500 * 1024);   // ein 1-s-Pad (≈ 350 KB) passt, der 2-s-Take nicht mehr
                pre.update (src, take, 0, 2, 0.0);
                pre.update (src, take, 0, 2, 2100.0);
                expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
                pre.update (src, take, 0, 2, 2200.0);
                expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
                expectEquals (pre.getNumRendered(), 1, u8 ("Speichergrenze: nur das gewählte Pad"));
            }
        }

        beginTest (u8 ("Kein Pad / leerer Chop -> nichts"));
        {
            dig::ChopRenderSettings s;
            expectEquals ((int) dig::renderChopLoop (*rec, chops, -1, nullptr, s).numFrames, 0);
            expectEquals ((int) dig::renderChopLoop (*rec, chops, 7, nullptr, s).numFrames, 0);
            auto empty = chops;
            empty[1].length = 0;
            expectEquals ((int) dig::renderChopLoop (*rec, empty, 1, nullptr, s).numFrames, 0);
        }
    }
};

class ExportPluginTests final : public juce::UnitTest
{
public:
    ExportPluginTests() : juce::UnitTest ("Export im Plugin", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("WAV-Griff: Datei im Export-Ordner, DAW-Samplerate, Loop-Länge; gleicher Klang = gleiche Datei"));
        testing::TempDir tmp;
        dig::exporter::directory = tmp.dir.getChildFile ("Export");
        const auto song = tmp.file ("Mein Song.wav");
        expect (testing::writeWav (song, 44100.0, 44100 * 12, 2, [] (int i, int ch)
        {
            const double t = (double) i / 44100.0;
            const float beat = (i % 22050) < 2000 ? 0.6f * (float) std::exp (-(double) (i % 22050) / 400.0) : 0.0f;   // 120 BPM
            return beat + (ch == 0 ? 0.2f : 0.15f) * (float) std::sin (kPi2 * 220.0 * t);
        }));

        DigAudioProcessor p;
        p.setStemsEnabled (false);
        p.prepareToPlay (48000.0, 512);
        juce::String error;
        expect (p.exportPadWav (0, error) == juce::File() && error.isNotEmpty(), u8 ("ohne Platte: nichts"));

        p.loadFile (song);
        expect (p.waitForLoadToFinish (20000));
        {
            juce::AudioBuffer<float> b (2, 512);
            juce::MidiBuffer midi;
            p.processBlock (b, midi);   // Platte in den Player
        }
        const auto chops = p.getEngineChops();
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const auto file = p.exportPadWav (2, error);
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        expect (file.existsAsFile(), error);
        logMessage (u8 ("    Export Pad 3 (") + juce::String (chops[2].bars) + " bars): " + juce::String (ms, 0) + " ms -> "
                    + file.getFileName());
        expect (file.getParentDirectory() == dig::exporter::directory);
        expect (file.getFileName().startsWith ("Mein Song - Pad 3 @0m"), file.getFileName());   // P3: Chop-Start im Namen
        expect (file.getFileName().contains ("BPM"), file.getFileName());

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        if (auto reader = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (file)))
        {
            expectEquals (reader->sampleRate, 48000.0, u8 ("Samplerate der DAW"));
            expectEquals ((int) reader->numChannels, 2);
            expect (reader->usesFloatingPointData && reader->bitsPerSample == 32);
            const auto want = std::llround ((double) chops[2].length * 48000.0 / 44100.0);
            expectEquals ((juce::int64) reader->lengthInSamples, (juce::int64) want, u8 ("eine Loop-Länge"));
            juce::AudioBuffer<float> data (2, (int) reader->lengthInSamples);
            reader->read (&data, 0, data.getNumSamples(), 0, true, true);
            expect (data.getMagnitude (0, data.getNumSamples()) > 0.1f, u8 ("nicht stumm"));
        }
        else
            expect (false, u8 ("WAV nicht lesbar"));

        expect (p.exportPadWav (2, error) == file, u8 ("gleicher Klang -> dieselbe Datei"));
        expectEquals (dig::exporter::directory.getNumberOfChildFiles (juce::File::findFiles), 1);

        setParam (p, DigAudioProcessor::kTiltParamId, 1.0f);
        const auto bright = p.exportPadWav (2, error);
        expect (bright.existsAsFile() && bright != file, u8 ("anderer Klang -> neue Datei, alte bleibt"));
        expect (bright.getFileName().contains ("(2)"), bright.getFileName());
        expect (file.existsAsFile());

        // TAPE +12: halbe Länge (doppelt so schnell)
        setParam (p, DigAudioProcessor::kTiltParamId, 0.0f);
        setParam (p, DigAudioProcessor::kTapeParamId, 1.0f);
        setParam (p, DigAudioProcessor::kPitchParamId, 12.0f);
        const auto fast = p.exportPadWav (2, error);
        if (auto reader = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (fast)))
            expectEquals ((juce::int64) reader->lengthInSamples,
                          (juce::int64) std::llround ((double) chops[2].length * 48000.0 / 44100.0 / 2.0), u8 ("TAPE +12 = halb so lang"));
        else
            expect (false, error);

        // Mit Time-Stretch (Pitch ohne TAPE) – teuerster Fall; der Griff rendert beim Losziehen
        setParam (p, DigAudioProcessor::kTapeParamId, 0.0f);
        setParam (p, DigAudioProcessor::kPitchParamId, 3.0f);
        {
            const auto s0 = juce::Time::getMillisecondCounterHiRes();
            const auto stretched = p.exportPadWav (0, error);
            const double sms = juce::Time::getMillisecondCounterHiRes() - s0;
            logMessage (u8 ("    Export mit Pitch +3 (Pad 1, ") + juce::String (chops[0].bars) + " bars): " + juce::String (sms, 0) + " ms");
            expect (stretched.existsAsFile(), error);
            expect (sms < scaledTimeoutMs (1500), juce::String (sms, 0) + " ms");
        }
        setParam (p, DigAudioProcessor::kPitchParamId, 0.0f);

        // In der DAW (90 BPM): mit SYNC im Projekt-Tempo, ohne SYNC das Original mit seinem eigenen Tempo im Namen
        {
            struct Head final : public juce::AudioPlayHead
            {
                juce::Optional<PositionInfo> getPosition() const override
                {
                    PositionInfo info;
                    info.setBpm (90.0);
                    return info;
                }
            } head;
            const auto exportWith = [&] (bool sync, double expectedBpm)
            {
                p.setSyncOn (sync);
                juce::AudioBuffer<float> b (2, 512);
                juce::MidiBuffer midi;
                p.processBlock (b, midi);
                const auto wav = p.exportPadWav (2, error);
                expect (wav.getFileName().contains (juce::String (juce::roundToInt (expectedBpm)) + " BPM"), wav.getFileName());
                const auto reader = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (wav));
                expect (reader != nullptr, error);
                if (reader != nullptr)
                    expectWithinAbsoluteError ((double) reader->lengthInSamples,
                                               (double) chops[2].length * 48000.0 / 44100.0 * p.getRecordBpm() / expectedBpm, 2.0);
            };
            p.setPlayHead (&head);
            exportWith (true, 90.0);
            exportWith (false, p.getRecordBpm());
            p.setSyncOn (true);
            p.setPlayHead (nullptr);
            juce::AudioBuffer<float> b (2, 512);
            juce::MidiBuffer midi;
            p.processBlock (b, midi);
        }

        beginTest (u8 ("MIDI-Griff: Drums als Noten auf dem Beat-Raster, Clip = Chop-Länge"));
        {
            expect (DigAudioProcessor().exportPadMidi (0, error) == juce::File() && error.isNotEmpty(), u8 ("ohne Platte: nichts"));
            bool fromStems = true;
            const auto mid = p.exportPadMidi (2, error, &fromStems);
            expect (mid.existsAsFile(), error);
            expect (! fromStems, u8 ("Stems aus -> aus dem Mix"));
            const auto at = (int) ((double) chops[2].start / 44100.0);
            const auto wantName = "Mein Song - Pad 3 @" + juce::String (at / 60) + "m" + juce::String (at % 60).paddedLeft ('0', 2)
                                  + "s - " + juce::String (chops[2].bars) + (chops[2].bars == 1 ? " bar" : " bars") + " - Drums.mid";
            expectEquals (mid.getFileName(), wantName);
            juce::MidiFile midi;
            juce::FileInputStream in (mid);
            expect (in.openedOk() && midi.readFrom (in), u8 ("MIDI lesbar"));
            expectEquals ((int) midi.getTimeFormat(), 960, u8 ("960 Ticks je Viertel"));
            expectEquals (midi.getNumTracks(), 1);
            if (midi.getNumTracks() == 1)
            {
                const auto& track = *midi.getTrack (0);
                int notes = 0, offGrid = 0, wrongChannel = 0;
                double tempoMicros = 0.0, endTick = -1.0, lastOff = 0.0;
                bool hasSig = false, hasName = false;
                for (int e = 0; e < track.getNumEvents(); ++e)
                {
                    const auto& m = track.getEventPointer (e)->message;
                    if (m.isTempoMetaEvent())
                        tempoMicros = m.getTempoSecondsPerQuarterNote() * 1.0e6;
                    hasSig = hasSig || m.isTimeSignatureMetaEvent();
                    hasName = hasName || (m.isTrackNameEvent() && m.getTextFromTextMetaEvent().contains ("Pad 3"));
                    if (m.isEndOfTrackMetaEvent())
                        endTick = m.getTimeStamp();
                    if (m.isNoteOff())
                        lastOff = std::max (lastOff, m.getTimeStamp());
                    if (m.isNoteOn())
                    {
                        ++notes;
                        wrongChannel += m.getChannel() == 10 ? 0 : 1;
                        // Testsong: Schläge genau auf den Vierteln (120 BPM)
                        const double t = m.getTimeStamp();
                        const double off = t - 960.0 * std::round (t / 960.0);
                        offGrid += std::abs (off) <= 0.03 * 960.0 ? 0 : 1;
                    }
                }
                logMessage (u8 ("    MIDI Pad 3: ") + juce::String (notes) + " Noten, Ende bei Tick " + juce::String (endTick, 0));
                expect (notes >= 4 * chops[2].bars, juce::String (notes) + u8 (" Noten"));
                expectEquals (offGrid, 0, u8 ("alle Noten auf den Vierteln"));
                expectEquals (wrongChannel, 0, u8 ("Kanal 10 (Schlagzeug)"));
                expect (hasSig && hasName, u8 ("Taktart und Spurname"));
                expectWithinAbsoluteError (tempoMicros, 60.0e6 / p.getTargetBpm(), 1.0, u8 ("Tempo der Platte"));
                expectWithinAbsoluteError (endTick, 960.0 * 4.0 * chops[2].bars, 0.5, u8 ("Clip = Chop-Länge"));
                expect (lastOff <= endTick, u8 ("keine Note über das Clip-Ende"));
            }
            expect (p.exportPadMidi (2, error) == mid, u8 ("gleiche Noten -> dieselbe Datei"));
        }

        beginTest (u8 ("MIDI mit Stems: Spuren Drums / Bass / Chords, stumme Stems fehlen"));
        {
            // Band in 3 Stems: Klick je Viertel (120 BPM), Bass A1 / E2 je halber Takt, Akkorde Am / F je Takt
            const double sr = 44100.0;
            const int64_t beat = 22050, frames = beat * 4 * 12;
            const auto drumAt = [] (int64_t i) { return (i % 22050) < 2000 ? 0.6f * (float) std::exp (-(double) (i % 22050) / 400.0) : 0.0f; };
            const auto bassAt = [&] (int64_t i)
            {
                const double t = (double) i / sr;
                const int64_t half = i / (beat * 2);
                const double tIn = (double) (i - half * beat * 2) / sr;
                const double f = 440.0 * std::pow (2.0, ((half % 2 == 0 ? 33 : 40) - 69) / 12.0);
                double v = 0.0;
                for (int h = 1; h <= 6; ++h)
                    v += std::sin (kPi2 * f * h * t) / h;
                return (float) (0.25 * std::min (1.0, tIn / 0.003) * std::exp (-tIn / 0.6) * v);
            };
            const auto musicAt = [&] (int64_t i)
            {
                const double t = (double) i / sr;
                const bool am = (i / (beat * 4)) % 2 == 0;
                const int notes[2][3] = { { 57, 60, 64 }, { 53, 57, 60 } };
                double v = 0.0;
                for (int k = 0; k < 3; ++k)
                    v += std::sin (kPi2 * 440.0 * std::pow (2.0, (notes[am ? 0 : 1][k] - 69) / 12.0) * t + k);
                return (float) (0.06 * v);
            };
            const auto band = tmp.file ("Band.wav");
            expect (testing::writeWav (band, sr, (int) frames, 2, [&] (int i, int) { return drumAt (i) + bassAt (i) + musicAt (i); }));
            DigAudioProcessor q;
            q.setStemsEnabled (false);
            q.prepareToPlay (48000.0, 512);
            q.loadFile (band);
            expect (q.waitForLoadToFinish (20000));
            {
                juce::AudioBuffer<float> b (2, 512);
                juce::MidiBuffer m;
                q.processBlock (b, m);
            }
            const auto rs = q.getRecordStatus();
            const auto bandChops = q.getEngineChops();
            auto set = std::make_shared<dig::StemSet>();
            set->recordId = rs.recordId;
            for (int st = 0; st < dig::kNumStems; ++st)
            {
                dig::AudioData a;
                a.sampleRate = sr;
                a.numFrames = frames;
                a.left.resize ((size_t) frames);
                for (int64_t i = 0; i < frames; ++i)
                    a.left[(size_t) i] = st == dig::kStemDrums ? drumAt (i) : st == dig::kStemBass ? bassAt (i)
                                                                            : st == dig::kStemMusic ? musicAt (i) : 0.0f;
                a.right = a.left;
                set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);
            }
            q.setStemsForTests (set);

            bool fromStems = false;
            const auto mid = q.exportPadMidi (2, error, &fromStems);
            expect (mid.existsAsFile() && fromStems, error);
            expect (mid.getFileName().endsWith (" - Drums + Bass + Chords.mid"), mid.getFileName());
            juce::MidiFile midi;
            juce::FileInputStream in (mid);
            expect (in.openedOk() && midi.readFrom (in));
            expectEquals (midi.getNumTracks(), 3, u8 ("3 Spuren"));
            const auto trackInfo = [&midi] (int t, int& channel, std::vector<std::pair<double, int>>& notes, juce::StringArray& markers)
            {
                juce::String trackName;
                const auto& track = *midi.getTrack (t);
                for (int e = 0; e < track.getNumEvents(); ++e)
                {
                    const auto& m = track.getEventPointer (e)->message;
                    if (m.isTrackNameEvent())
                        trackName = m.getTextFromTextMetaEvent();
                    if (m.isTextMetaEvent() && m.getMetaEventType() == 6)
                        markers.add (m.getTextFromTextMetaEvent());
                    if (m.isNoteOn())
                    {
                        channel = m.getChannel();
                        notes.push_back ({ m.getTimeStamp() / 960.0, m.getNoteNumber() });
                    }
                }
                return trackName;
            };
            if (midi.getNumTracks() == 3)
            {
                int ch = 0;
                std::vector<std::pair<double, int>> notes;
                juce::StringArray markers;
                expect (trackInfo (0, ch, notes, markers).endsWith ("Drums") && ch == 10, u8 ("Spur 1: Drums, Kanal 10"));

                ch = 0; notes.clear();
                expect (trackInfo (1, ch, notes, markers).endsWith ("Bass") && ch == 2, u8 ("Spur 2: Bass, Kanal 2"));
                int bassOk = 0;
                for (const auto& [b, n] : notes)
                    bassOk += (n == 33 || n == 40) && std::abs (b - std::round (b)) < 0.13 ? 1 : 0;
                logMessage (u8 ("    Bass (") + juce::String (bandChops[2].bars) + " Takte): " + juce::String ((int) notes.size()) + " Noten, " + juce::String (bassOk) + " richtig");
                expect (notes.size() >= (size_t) (2 * bandChops[2].bars) && bassOk == (int) notes.size(),
                        juce::String ((int) notes.size()) + u8 (" Noten bei ") + juce::String (bandChops[2].bars) + " Takten");

                ch = 0; notes.clear(); markers.clear();
                expect (trackInfo (2, ch, notes, markers).endsWith ("Chords") && ch == 1, u8 ("Spur 3: Akkorde, Kanal 1"));
                logMessage (u8 ("    Akkorde: ") + markers.joinIntoString (" "));
                bool chordsOk = ! markers.isEmpty();
                for (const auto& mk : markers)
                    chordsOk = chordsOk && (mk == "Am" || mk == "F");
                expect (chordsOk, markers.joinIntoString (" "));
                expect (notes.size() == (size_t) markers.size() * 3, u8 ("Dreiklänge"));
            }

            // DRUMS stumm -> keine Drum-Spur
            setParam (q, DigAudioProcessor::kStemOnParamIds[(size_t) dig::kStemDrums], 0.0f);
            const auto noDrums = q.exportPadMidi (2, error);
            expect (noDrums.getFileName().endsWith (" - Bass + Chords.mid"), noDrums.getFileName());
            setParam (q, DigAudioProcessor::kStemOnParamIds[(size_t) dig::kStemBass], 0.0f);
            setParam (q, DigAudioProcessor::kStemOnParamIds[(size_t) dig::kStemMusic], 0.0f);
            expect (q.exportPadMidi (2, error) == juce::File() && error.isNotEmpty(), u8 ("alles stumm -> nichts"));
        }

        beginTest (u8 ("gefaltetes SYNC – Pad-MIDI so lang wie das Pad-WAV, Name in Projekt-Takten"));
        {
            // Platte 70 BPM (44,1 kHz), Schlag auf jedem Viertel; Pad 1 = 1 Takt der Platte, Pad 2 = 2 Takte
            constexpr double rate = 44100.0;
            constexpr int64_t beatFrames = 37800;   // 60 / 70 s
            auto rec = std::make_shared<dig::Record> (*testing::makeRecord (rate, beatFrames * 24, true, [] (int64_t i, int ch)
            {
                const auto inBeat = (double) (i % beatFrames);
                const float hit = inBeat < 2000.0 ? 0.6f * (float) std::exp (-inBeat / 400.0) : 0.0f;
                return hit + (ch == 0 ? 0.2f : 0.15f) * (float) std::sin (kPi2 * 220.0 * (double) i / rate);
            }));
            rec->bpm = 70.0;
            rec->id = 77;
            auto beatList = std::make_shared<std::vector<int64_t>>();
            for (int64_t b = 0; b < 24; ++b)
                beatList->push_back (b * beatFrames);
            dig::ChopSet cs {};
            cs[0] = { beatFrames * 4, beatFrames * 4, 1 };
            cs[1] = { beatFrames * 8, beatFrames * 8, 2 };

            const auto sourceFor = [&] (double targetBpm, bool fold)
            {
                dig::exporter::Source s;
                s.record = rec;
                s.chops = cs;
                s.beats = beatList;
                s.name = "Siebzig";
                s.render.sampleRate = rate;
                s.render.timeRatio = dig::syncRatio (targetBpm, rec->bpm, fold);
                s.targetBpm = targetBpm;
                return s;
            };
            struct Midi { double endBeats = -1.0, bpm = 0.0; std::vector<double> noteBeats; };
            const auto readMidi = [this] (const juce::File& f)
            {
                Midi out;
                juce::MidiFile midi;
                juce::FileInputStream in (f);
                expect (in.openedOk() && midi.readFrom (in), f.getFullPathName());
                for (int t = 0; t < midi.getNumTracks(); ++t)
                    for (const auto* ev : *midi.getTrack (t))
                    {
                        const auto& m = ev->message;
                        if (m.isTempoMetaEvent())
                            out.bpm = 60.0 / m.getTempoSecondsPerQuarterNote();
                        if (m.isEndOfTrackMetaEvent())
                            out.endBeats = std::max (out.endBeats, m.getTimeStamp() / 960.0);
                        if (m.isNoteOn())
                            out.noteBeats.push_back (m.getTimeStamp() / 960.0);
                    }
                return out;
            };
            const auto wavSeconds = [] (const juce::File& f)
            {
                juce::AudioFormatManager wavFormats;
                wavFormats.registerBasicFormats();
                const std::unique_ptr<juce::AudioFormatReader> reader (wavFormats.createReaderFor (f));
                return reader != nullptr ? (double) reader->lengthInSamples / reader->sampleRate : -1.0;
            };
            juce::String err;

            struct Case { double target; bool fold; int pad; double projectBeats; const char* bars; };
            for (const auto& c : { Case { 140.0, true, 0, 8.0, "2 bars" },    // 70 in 140: 1 Platten-Takt = 2 Projekt-Takte
                                   Case { 140.0, true, 1, 16.0, "4 bars" },
                                   Case { 35.0 * 1.5, false, 0, 4.0, "1 bar" },   // manuell, ohne Faltung: unverändert
                                   Case { 70.0, false, 1, 8.0, "2 bars" } })      // ohne SYNC (Ziel = Platte)
            {
                const auto src = sourceFor (c.target, c.fold);
                const auto label = juce::String (c.target, 1) + " BPM, Pad " + juce::String (c.pad + 1);
                const auto wav = dig::exporter::padWav (src, c.pad, err);
                const auto mid = dig::exporter::padMidi (src, c.pad, err, nullptr);
                expect (wav.existsAsFile() && mid.existsAsFile(), err);
                expect (wav.getFileName().contains (juce::String (" - ") + c.bars + " - "), label + ": " + wav.getFileName());
                expect (mid.getFileName().contains (juce::String (" - ") + c.bars + " - "), label + ": " + mid.getFileName());
                const auto m = readMidi (mid);
                expectWithinAbsoluteError (m.bpm, c.target, 0.01, label);
                expectWithinAbsoluteError (m.endBeats, c.projectBeats, 1.0e-3, label + u8 (": MIDI-Länge in Projekt-Beats"));
                expectWithinAbsoluteError (wavSeconds (wav), m.endBeats * 60.0 / m.bpm, 0.002, label + u8 (": WAV-Länge = MIDI-Länge"));
                const double step = c.projectBeats / (4.0 * cs[(size_t) c.pad].bars);   // Projekt-Beats je Platten-Viertel
                int offGrid = 0;
                for (auto b : m.noteBeats)
                    offGrid += std::abs (b / step - std::round (b / step)) < 0.03 ? 0 : 1;
                expect (m.noteBeats.size() >= (size_t) (4 * cs[(size_t) c.pad].bars), label + u8 (": Noten gefunden"));
                expectEquals (offGrid, 0, label + u8 (": Schläge auf den Vierteln der Platte"));
            }
            // 140-BPM-Platte im 70-BPM-Projekt: halb so viele Projekt-Takte
            rec->bpm = 140.0;
            const auto half = dig::exporter::padMidi (sourceFor (70.0, true), 1, err, nullptr);
            expect (half.getFileName().contains (" - 1 bar - "), half.getFileName());
            expectWithinAbsoluteError (readMidi (half).endBeats, 4.0, 1.0e-3);
            const auto halfWav = dig::exporter::padWav (sourceFor (70.0, true), 0, err);
            expect (halfWav.getFileName().contains (" - 0.5 bars - 70 BPM"), halfWav.getFileName());
        }

        beginTest (u8 ("Vorab-Export – nach Ruhe Ziehen sofort, bitgleich, Veraltetes wird nicht benutzt"));
        {
            auto& pre = p.getExportPreRender();
            pre.clear();
            setParam (p, DigAudioProcessor::kPitchParamId, 3.0f);   // Time-Stretch: der teure Fall (E2)
            dig::Take take;
            take.lengthBeats = 4.0;
            take.hits = { { 0, 0.0, 1.0 }, { 2, 2.0, 1.0 } };
            p.setTake (take);
            const int rendered0 = pre.getNumRendered();
            double now = 1000.0;
            p.updateExportPreRender (now);           // Änderung gesehen
            p.updateExportPreRender (now += 200.0);  // noch keine 300 padMs Ruhe
            expect (pre.waitUntilIdle (scaledTimeoutMs (2000)));
            expectEquals (pre.getNumRendered(), rendered0, u8 ("vor der Ruhe nichts gerendert"));
            p.updateExportPreRender (now += 150.0);  // ruhig -> gewähltes Pad + Take im Hintergrund
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            expectEquals (pre.getNumRendered(), rendered0 + 2, u8 ("gewähltes Pad + Take vorab"));
            p.updateExportPreRender (now += 2000.0); // lange ruhig -> die übrigen Pads
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            expectEquals (pre.getNumRendered(), rendered0 + dig::kNumPads + 1, u8 ("7 Pads + Take vorab"));

            const auto p0 = juce::Time::getMillisecondCounterHiRes();
            const auto preFile = p.exportPadWav (1, error);
            const double padMs = juce::Time::getMillisecondCounterHiRes() - p0;
            const auto t1 = juce::Time::getMillisecondCounterHiRes();
            const auto fastTake = p.exportTakeWav (error);
            const double takeMs = juce::Time::getMillisecondCounterHiRes() - t1;
            logMessage (u8 ("    Ziehen nach Ruhe: Pad ") + juce::String (padMs, 1) + " ms, Take " + juce::String (takeMs, 1) + " ms");
            expect (preFile.existsAsFile() && fastTake.existsAsFile(), error);
            expect (padMs < scaledTimeoutMs (20), juce::String (padMs, 1) + " ms");
            expect (takeMs < scaledTimeoutMs (20), juce::String (takeMs, 1) + " ms");

            // B9 (c): neuer Take, gleiche Länge (nur Version anders) -> der alte Vorab-Export gilt nicht
            {
                auto other = take;
                other.hits = { { 1, 0.0, 2.0 } };
                p.setTake (other);
                const int rendered1 = pre.getNumRendered();
                const auto otherFile = p.exportTakeWav (error);
                expect (otherFile.existsAsFile() && otherFile != fastTake, u8 ("anderer Take gleicher Länge -> neue Datei"));
                expectEquals (pre.getNumRendered(), rendered1);
                p.setTake (take);
            }

            // bitgleich: synchron gerendert landet in derselben Datei (anderer Inhalt bekäme einen neuen Namen)
            const int files = dig::exporter::directory.getNumberOfChildFiles (juce::File::findFiles);
            pre.clear();
            expect (p.exportPadWav (1, error) == preFile, u8 ("Pad: synchron = vorab"));
            expect (p.exportTakeWav (error) == fastTake, u8 ("Take: synchron = vorab"));
            expectEquals (dig::exporter::directory.getNumberOfChildFiles (juce::File::findFiles), files);

            // Veraltet: neu vorab rendern, dann Tilt drehen – ohne update() und ohne Ruhe darf der alte nicht zählen
            p.updateExportPreRender (now += 1000.0);
            p.updateExportPreRender (now += 400.0);
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            setParam (p, DigAudioProcessor::kTiltParamId, 0.5f);
            const auto changed = p.exportPadWav (1, error);
            expect (changed.existsAsFile() && changed != preFile, u8 ("anderer Klang -> nicht der alte Vorab-Export"));
            p.updateExportPreRender (now += 50.0);   // Änderung gesehen, Ruhe noch nicht vorbei
            expect (pre.waitUntilIdle (scaledTimeoutMs (2000)));
            const int before = pre.getNumRendered();
            pre.clear();
            expect (p.exportPadWav (1, error) == changed, u8 ("veraltet: synchron wie ohne Vorab-Export"));
            expectEquals (pre.getNumRendered(), before);
            p.setTake ({});
            setParam (p, DigAudioProcessor::kTiltParamId, 0.0f);
            setParam (p, DigAudioProcessor::kPitchParamId, 0.0f);
        }

        beginTest (u8 ("andere Samplerate (prepareToPlay) -> alter Vorab-Export gilt nicht"));
        {
            auto& pre = p.getExportPreRender();
            pre.clear();
            double now = 100000.0;
            p.updateExportPreRender (now);
            p.updateExportPreRender (now += 2500.0);
            expect (pre.waitUntilIdle (scaledTimeoutMs (20000)));
            const auto at48 = p.exportPadWav (1, error);
            std::thread audio ([&p] { p.prepareToPlay (44100.0, 512); });   // Host bereitet auf einem anderen Thread vor
            audio.join();
            const auto at44 = p.exportPadWav (1, error);
            expect (at48.existsAsFile() && at44.existsAsFile() && at44 != at48, u8 ("neue Samplerate -> neue Datei"));
            if (auto reader = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (at44)))
                expectEquals (reader->sampleRate, 44100.0);
            else
                expect (false, error);
            p.prepareToPlay (48000.0, 512);
            pre.clear();
        }

        beginTest (u8 ("Take und Version immer gepaart (setTake von einem anderen Thread)"));
        {
            p.setTake ({});
            int v0 = 0;
            p.getTakeWithVersion (v0);
            std::atomic<bool> done { false };
            std::thread writer ([&]
            {
                for (int i = 1; i <= 3000; ++i)
                {
                    dig::Take t;
                    t.lengthBeats = (double) i;   // Länge = wievielter setTake
                    p.setTake (t);
                }
                done = true;
            });
            int mismatches = 0, reads = 0;
            while (! done.load())
            {
                int v = 0;
                const auto t = p.getTakeWithVersion (v);
                ++reads;
                if (v > v0 && ! juce::exactlyEqual (t.lengthBeats, (double) (v - v0)))
                    ++mismatches;
            }
            writer.join();
            expectEquals (mismatches, 0, juce::String (reads) + u8 (" Lesungen"));
            p.setTake ({});
        }

        beginTest (u8 ("Fenster: WAV- und MIDI-Griff erst mit Platte, Ziehen liefert die Datei"));
        {
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            auto& grip = editor->getPad (4).getWavGrip();
            expect (grip.isVisible(), u8 ("mit Platte sichtbar"));
            expect (grip.getTooltip().contains ("DAW"));
            juce::File dragged;
            grip.onDragFile = [&dragged] (const juce::File& f) { dragged = f; };
            const auto at = grip.getLocalBounds().getCentre().toFloat();
            const auto now = juce::Time::getCurrentTime();
            auto source = juce::Desktop::getInstance().getMainMouseSource();
            grip.mouseDown (juce::MouseEvent (source, at, {}, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                              &grip, &grip, now, at, now, 1, false));
            const auto to = at + juce::Point<float> (0.0f, 30.0f);
            grip.mouseDrag (juce::MouseEvent (source, to, {}, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                              &grip, &grip, now, at, now, 1, true));
            expect (dragged.existsAsFile() && dragged.getFileName().contains ("Pad 5"), dragged.getFullPathName());
            expect (! p.keyboardState.isNoteOn (1, dig::noteForPad (4)), u8 ("Griff packen spielt das Pad nicht"));

            auto& midiGrip = editor->getPad (4).getMidiGrip();
            expect (midiGrip.isVisible() && midiGrip.getRight() <= editor->getPad (4).getWidth()
                    && grip.getRight() < midiGrip.getX(), u8 ("MIDI-Griff rechts neben WAV"));
            juce::File draggedMidi;
            midiGrip.onDragFile = [&draggedMidi] (const juce::File& f) { draggedMidi = f; };
            const auto mat = midiGrip.getLocalBounds().getCentre().toFloat();
            midiGrip.mouseDown (juce::MouseEvent (source, mat, {}, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                  &midiGrip, &midiGrip, now, mat, now, 1, false));
            midiGrip.mouseDrag (juce::MouseEvent (source, mat + juce::Point<float> (0.0f, 30.0f), {}, juce::MouseInputSource::defaultPressure,
                                                  0.0f, 0.0f, 0.0f, 0.0f, &midiGrip, &midiGrip, now, mat, now, 1, true));
            expect (draggedMidi.hasFileExtension (".mid") && draggedMidi.getFileName().contains ("Pad 5"), draggedMidi.getFullPathName());
            expect (midiGrip.getTooltip().contains ("mix"), midiGrip.getTooltip());

            // Export-Verlauf – gezogene Dateien, neueste zuerst; ⚙ ▸ Recent exports zeigt sie im Finder
            const auto recent = p.getRecentExports();
            expect (recent.size() >= 2 && recent[0] == draggedMidi && recent[1] == dragged, juce::String ((int) recent.size()));
            const auto recentItems = [&]
            {
                std::vector<juce::PopupMenu::Item> items;
                const auto menu = editor->buildSettingsMenu();
                for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
                    if (const auto id = it.getItem().itemID; id >= DigAudioProcessorEditor::kRecentMenuBase - 1
                                                             && id < DigAudioProcessorEditor::kRecentMenuBase + 7)
                        items.push_back (it.getItem());
                return items;
            };
            auto items = recentItems();
            expect (items.size() == recent.size() && items[0].text == draggedMidi.getFileName() && items[0].isEnabled);
            juce::File revealed;
            {
                testing::ScopedHook hook (DigAudioProcessorEditor::testRevealFile, [&revealed] (const juce::File& f) { revealed = f; });
                editor->chooseSettingsItem (DigAudioProcessorEditor::kRecentMenuBase + 1);
            }
            expect (revealed == dragged, revealed.getFullPathName());

            // mit dem Projekt gespeichert; fehlende Datei ausgegraut
            juce::MemoryBlock saved;
            p.getStateInformation (saved);
            DigAudioProcessor other;
            other.setStemsEnabled (false);
            other.setStateInformation (saved.getData(), (int) saved.getSize());
            expect (other.getRecentExports() == recent, u8 ("Verlauf aus dem Projekt"));
            draggedMidi.deleteFile();
            items = recentItems();
            expect (! items[0].isEnabled && items[1].isEnabled, u8 ("fehlende Datei ausgegraut"));
        }

        beginTest (u8 ("leerer Export-Verlauf -> „No exports yet“ ausgegraut"));
        {
            DigAudioProcessor fresh;
            fresh.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (fresh.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            int found = 0;
            const auto menu = editor->buildSettingsMenu();
            for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
                if (it.getItem().itemID == DigAudioProcessorEditor::kRecentMenuBase - 1)
                {
                    ++found;
                    expect (! it.getItem().isEnabled && it.getItem().text == "No exports yet");
                }
            expectEquals (found, 1);
        }
        dig::exporter::directory = juce::File();
    }
};

// Drums -> MIDI
class DrumMidiTests final : public juce::UnitTest
{
public:
    DrumMidiTests() : juce::UnitTest ("MIDI-Drums", "DIG") {}

    // Treffer einer Art gegen die Wahrheit (± tol Frames): Anteil gefunden / Anteil richtig
    struct Score { double recall = 0.0, precision = 0.0; double worstMs = 0.0; };
    static Score score (const std::vector<dig::DrumHit>& hits, dig::DrumKind kind, const std::vector<int64_t>& truth,
                        double sr, double tolMs)
    {
        std::vector<int64_t> found;
        for (const auto& h : hits)
            if (h.kind == kind)
                found.push_back (h.frame);
        Score sc;
        const auto tol = (int64_t) (tolMs * 0.001 * sr);
        int hitCount = 0;
        for (auto t : truth)
        {
            int64_t best = std::numeric_limits<int64_t>::max();
            for (auto f : found)
                best = std::min (best, std::abs (f - t));
            if (best <= tol)
            {
                ++hitCount;
                sc.worstMs = std::max (sc.worstMs, (double) best / sr * 1000.0);
            }
        }
        int right = 0;
        for (auto f : found)
        {
            int64_t best = std::numeric_limits<int64_t>::max();
            for (auto t : truth)
                best = std::min (best, std::abs (f - t));
            right += best <= tol ? 1 : 0;
        }
        sc.recall = truth.empty() ? 1.0 : (double) hitCount / (double) truth.size();
        sc.precision = found.empty() ? (truth.empty() ? 1.0 : 0.0) : (double) right / (double) found.size();
        return sc;
    }

    void runTest() override
    {
        for (const double sr : { 44100.0, 48000.0 })
        {
            beginTest (u8 ("Kick / Snare / Hi-Hat im synthetischen Pattern finden (") + juce::String (sr, 0) + " Hz)");
            const auto track = testing::makeDrumTrack (sr, 14.0, [] (double t) { return 104.0 + 4.0 * std::sin (t); });
            const auto& audio = track.record->audio;
            // 2 Takte ab dem 2. Takt
            const int64_t from = track.bars[1], to = track.bars[3];
            const auto hits = dig::detectDrumHits (audio, from, to);
            std::vector<int64_t> kicks, snares, hats;
            for (size_t k = 4; k < 12; ++k)
            {
                const int64_t beat = track.beats[k];
                const int64_t next = track.beats[k + 1];
                ((k % 4 == 0 || k % 4 == 2) ? kicks : snares).push_back (beat);
                if (k % 2 == 0)
                    hats.push_back (beat);            // Hi-Hat mit Kick: erkennbar
                hats.push_back ((beat + next) / 2);   // Achtel dazwischen
            }
            const auto k = score (hits, dig::DrumKind::kick, kicks, sr, 15.0);
            const auto sn = score (hits, dig::DrumKind::snare, snares, sr, 15.0);
            const auto h = score (hits, dig::DrumKind::hat, hats, sr, 15.0);
            logMessage (juce::String::formatted (u8 ("    Kick %.0f/%.0f %%, Snare %.0f/%.0f %%, Hat %.0f/%.0f %% (gefunden/richtig), "
                                                 "Abweichung bis %.1f / %.1f / %.1f ms, %d Schläge"),
                                                 100 * k.recall, 100 * k.precision, 100 * sn.recall, 100 * sn.precision,
                                                 100 * h.recall, 100 * h.precision, k.worstMs, sn.worstMs, h.worstMs, (int) hits.size()));
            expect (k.recall >= 1.0 && k.precision >= 1.0, u8 ("Kick"));
            expect (sn.recall >= 1.0 && sn.precision >= 1.0, u8 ("Snare"));
            expect (h.recall >= 0.9 && h.precision >= 0.9, u8 ("Hi-Hat"));
            expect (k.worstMs <= 6.0 && sn.worstMs <= 6.0, u8 ("auf dem Anschlag"));

            // Noten: Kick auf 0 und 2 (je Takt), Snare 1 und 3, Hats auf Achteln; Takt-Länge 8 Viertel
            const auto notes = dig::drumNotes (hits, track.beats, 0.0, sr, from, 8.0);
            int kickOk = 0, snareOk = 0;
            bool inLoop = true;
            for (const auto& note : notes)
            {
                inLoop = inLoop && note.beat >= 0.0 && note.beat < 8.0 && note.velocity >= 1 && note.velocity <= 127
                         && note.length > 0.0 && note.length <= 0.25;
                const double frac = note.beat - std::floor (note.beat + 0.5);
                if (note.note == dig::kKickNote && std::abs (frac) < 0.03 && ((int) std::lround (note.beat) % 2) == 0)
                    ++kickOk;
                if (note.note == dig::kSnareNote && std::abs (frac) < 0.03 && ((int) std::lround (note.beat) % 2) == 1)
                    ++snareOk;
            }
            expect (inLoop);
            expectEquals (kickOk, 4, u8 ("Kick-Noten auf 1 und 3"));
            expectEquals (snareOk, 4, u8 ("Snare-Noten auf 2 und 4"));
        }

        beginTest (u8 ("Stille, gehaltener Ton, leerer Bereich -> keine Schläge"));
        {
            auto silent = testing::makeRecord (44100.0, 44100 * 4, true, [] (int64_t, int) { return 0.0f; });
            expect (dig::detectDrumHits (silent->audio, 0, 44100 * 4).empty());
            auto tone = testing::makeSineRecord (44100.0, 44100 * 4, 220.0, 0.5f);
            const auto toneHits = dig::detectDrumHits (tone->audio, 22050, 44100 * 3);
            expect (toneHits.empty(), juce::String ((int) toneHits.size()) + u8 (" Schläge im Sinus"));
            expect (dig::detectDrumHits (tone->audio, 1000, 1000).empty());
        }

        beginTest (u8 ("Frame -> Beat: zwischen Beats linear, ohne Beats über das Tempo"));
        {
            const std::vector<int64_t> beats { 1000, 2000, 3500, 5000 };
            expectWithinAbsoluteError (dig::frameToBeat (beats, 0.0, 44100.0, 2000, 2000), 0.0, 1.0e-9);
            expectWithinAbsoluteError (dig::frameToBeat (beats, 0.0, 44100.0, 2000, 2750), 0.5, 1.0e-9);
            expectWithinAbsoluteError (dig::frameToBeat (beats, 0.0, 44100.0, 1000, 5000), 3.0, 1.0e-9);
            expectWithinAbsoluteError (dig::frameToBeat ({}, 120.0, 48000.0, 0, 48000), 2.0, 1.0e-9);   // 1 s bei 120 BPM
            expectWithinAbsoluteError (dig::frameToBeat ({}, 0.0, 48000.0, 0, 24000), 1.0, 1.0e-9);     // ohne Tempo: 120
        }
    }
};

static DrumMidiTests drumMidiTests;

// Bass + Akkorde -> MIDI
class PitchMidiTests final : public juce::UnitTest
{
public:
    PitchMidiTests() : juce::UnitTest ("MIDI-Bass+Akkorde", "DIG") {}

    static double hz (double midi, double cents) { return 440.0 * std::pow (2.0, (midi - 69.0 + cents / 100.0) / 12.0); }

    void runTest() override
    {
        constexpr double bpm = 100.0;
        for (const double sr : { 44100.0, 48000.0 })
            for (const double cents : { 0.0, 30.0 })
            {
                const double beatSec = 60.0 / bpm;
                const auto beatFrames = (int64_t) std::llround (beatSec * sr);
                std::vector<int64_t> beats;
                for (int k = 0; k <= 24; ++k)
                    beats.push_back (k * beatFrames);

                beginTest (u8 ("Bass-Linie auf Achteln (") + juce::String (sr, 0) + " Hz, Stimmung " + juce::String (cents, 0) + " ct)");
                {
                    // je Achtel ein Ton (neu angeschlagen), Sägezahn-artig mit 6 Obertönen; zwei gleiche Töne hintereinander
                    const int line[8] = { 33, 33, 36, 40, 43, 40, 36, 31 };
                    const auto rec = testing::makeRecord (sr, beatFrames * 24, true, [&] (int64_t i, int)
                    {
                        const double t = (double) i / sr;
                        const int eighth = (int) std::floor (t / (beatSec * 0.5));
                        const double tIn = t - eighth * beatSec * 0.5;
                        const double f = hz (line[eighth % 8], cents);
                        double v = 0.0;
                        for (int h = 1; h <= 6; ++h)
                            v += std::sin (kPi2 * f * h * t) / h;
                        const double env = std::min (1.0, tIn / 0.003) * std::exp (-tIn / 0.3);
                        return (float) (0.3 * env * v);
                    });
                    // 2 Takte ab Beat 4
                    const auto notes = dig::transcribeBass (rec->audio, beats[4], 8.0, beats, bpm, cents);
                    int right = 0;
                    juce::String got;
                    for (const auto& n : notes)
                    {
                        got << juce::String (n.beat, 2) << ":" << n.note << " ";
                        const int idx = (int) std::lround (n.beat * 2.0);
                        right += std::abs (n.beat - idx * 0.5) < 0.13 && std::abs (n.length - 0.5) < 0.26
                                         && n.note == line[idx % 8] ? 1 : 0;
                    }
                    logMessage ("    " + got);
                    expectEquals ((int) notes.size(), 16, u8 ("16 Achtel (gleiche Töne neu angeschlagen = 2 Noten)"));
                    expectEquals (right, 16, u8 ("Ton, Lage, Länge"));
                }

                beginTest (u8 ("Akkorde C – Am – F – G, je ein Takt (") + juce::String (sr, 0) + " Hz, " + juce::String (cents, 0) + " ct)");
                {
                    const int prog[4][4] = { { 48, 52, 55, 60 }, { 45, 48, 52, 57 }, { 41, 45, 48, 53 }, { 43, 47, 50, 55 } };
                    const auto rec = testing::makeRecord (sr, beatFrames * 24, true, [&] (int64_t i, int)
                    {
                        const double t = (double) i / sr;
                        const int bar = (int) std::floor (t / (beatSec * 4.0)) % 4;
                        double v = 0.0;
                        for (int k = 0; k < 4; ++k)
                            for (int h = 1; h <= 3; ++h)
                                v += std::sin (kPi2 * hz (prog[bar][k], cents) * h * t + k) / (h * h);
                        return (float) (0.08 * v);
                    });
                    // ab Takt 2 (Am) über 4 Takte: Am, F, G, C
                    const auto chords = dig::detectChords (rec->audio, beats[4], 16.0, beats, bpm, cents);
                    juce::String got;
                    for (const auto& c : chords)
                        got << juce::String (c.beat, 0) << "+" << juce::String (c.length, 0) << ":" << dig::chordName (c.root, c.minor) << " ";
                    logMessage ("    " + got);
                    const int wantRoot[4] = { 9, 5, 7, 0 };
                    const bool wantMinor[4] = { true, false, false, false };
                    bool ok = chords.size() == 4;
                    for (size_t k = 0; ok && k < 4; ++k)
                        ok = chords[k].root == wantRoot[k] && chords[k].minor == wantMinor[k]
                             && std::abs (chords[k].beat - 4.0 * (double) k) < 0.01 && std::abs (chords[k].length - 4.0) < 0.01;
                    expect (ok, got);
                    const auto notes = dig::chordNotes (chords);
                    expectEquals ((int) notes.size(), 12);
                    if (notes.size() == 12)
                    {
                        expectEquals (notes[0].note, 57, u8 ("Am: A3"));
                        expectEquals (notes[1].note, 60, u8 ("Am: C4"));
                        expectEquals (notes[2].note, 64, u8 ("Am: E4"));
                    }
                }
            }

        beginTest (u8 ("Stille, nur Drums, Rauschen -> keine Akkorde; Stille -> kein Bass"));
        {
            const auto silent = testing::makeRecord (44100.0, 44100 * 8, true, [] (int64_t, int) { return 0.0f; });
            expect (dig::transcribeBass (silent->audio, 44100, 4.0, {}, 120.0, 0.0).empty());
            expect (dig::detectChords (silent->audio, 44100, 4.0, {}, 120.0, 0.0).empty());
            const auto track = testing::makeDrumTrack (44100.0, 14.0, [] (double) { return 104.0; });
            const auto drumChords = dig::detectChords (track.record->audio, track.bars[1], 8.0, track.beats, 0.0, 0.0);
            expect (drumChords.empty(), juce::String ((int) drumChords.size()) + u8 (" Akkorde in Drums"));
            juce::Random rnd (7);
            const auto noise = testing::makeRecord (44100.0, 44100 * 8, false, [&rnd] (int64_t, int) { return rnd.nextFloat() * 0.4f - 0.2f; });
            expect (dig::detectChords (noise->audio, 44100, 8.0, {}, 120.0, 0.0).empty(), u8 ("Rauschen"));
        }

        beginTest (u8 ("Beat -> Frame ist die Umkehrung von Frame -> Beat"));
        {
            const std::vector<int64_t> beats { 1000, 2000, 3500, 5000 };
            for (const double b : { -0.5, 0.0, 0.25, 1.0, 1.7, 2.5, 4.0 })
                expectWithinAbsoluteError (dig::frameToBeat (beats, 0.0, 44100.0, 1500,
                                                             (int64_t) std::llround (dig::beatToFrame (beats, 0.0, 44100.0, 1500, b))),
                                           b, 1.0e-3);
            expectWithinAbsoluteError (dig::beatToFrame ({}, 120.0, 48000.0, 1000, 2.0), 49000.0, 1.0e-6);
        }
    }
};

static PitchMidiTests pitchMidiTests;
static ExportCoreTests exportCoreTests;
static ExportPluginTests exportPluginTests;
