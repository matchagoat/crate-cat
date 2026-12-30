#include "Exporter.h"

#include "Core/DrumTranscriber.h"
#include "Core/PadMap.h"
#include "Core/PitchTranscriber.h"
#include "Core/TempoSync.h"

#include <algorithm>

namespace dig::exporter
{
    namespace
    {
        // Projekt-Beats je Platten-Beat für diese Momentaufnahme (gefaltetes SYNC: 2 bzw. ½, sonst 1)
        double projectBeatsPerRecordBeat (const Source& source)
        {
            return source.record == nullptr ? 1.0
                                            : dig::projectBeatsPerRecordBeat (source.targetBpm, source.record->bpm,
                                                                               source.render.timeRatio);
        }

        // „ - 2 bars“ im Projekt-Raster: Chop-Takte der Platte × k; krumme Werte mit bis zu 2 Nachkommastellen
        juce::String barsSuffix (int recordBars, double k)
        {
            const double bars = recordBars * k;
            const bool whole = std::abs (bars - std::round (bars)) < 1.0e-6;
            const auto text = whole ? juce::String (juce::roundToInt (bars))
                                    : juce::String (bars, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
            return " - " + text + (whole && juce::roundToInt (bars) == 1 ? " bar" : " bars");
        }

        // „ @1m23s“ – wo der Chop in der Platte beginnt. Gleiche Stelle = gleicher Name; „(n)“ erst bei
        // anderem Klang an derselben Stelle (Pitch, Tilt …).
        juce::String startSuffix (const dig::Record& rec, const dig::ChopRegion& chop)
        {
            const auto seconds = rec.audio.sampleRate > 0.0 ? (int) ((double) chop.start / rec.audio.sampleRate) : 0;
            return " @" + juce::String (seconds / 60) + "m" + juce::String (seconds % 60).paddedLeft ('0', 2) + "s";
        }
    }

    juce::File getDirectory()
    {
        if (directory != juce::File())
            return directory;
        return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Crate Cat Export");
    }

    juce::File padWav (const Source& source, int pad, juce::String& error)
    {
        juce::MemoryBlock bytes;
        juce::String base;
        if (! renderPadWav (source, pad, bytes, base, error))
            return {};
        return saveFile (base, ".wav", bytes, error);
    }

    bool renderPadWav (const Source& source, int pad, juce::MemoryBlock& bytes, juce::String& base, juce::String& error,
                       const dig::RenderAbort& shouldAbort)
    {
        error.clear();
        if (pad < 0 || pad >= dig::kNumPads)
        {
            error = "No pad";
            return false;
        }
        const dig::Record* rec = source.record.get();
        if (rec == nullptr)
        {
            error = juce::String::fromUTF8 ("No record loaded");
            return false;
        }
        const auto& chops = source.chops;
        const auto& chop = chops[(size_t) pad];
        if (chop.length <= 0)
        {
            error = juce::String::fromUTF8 ("Pad has no chop");
            return false;
        }

        const auto audio = dig::renderChopLoop (*rec, chops, pad, source.stems.get(), source.render, shouldAbort);
        if (shouldAbort && shouldAbort())
            return false;
        if (audio.numFrames <= 0)
        {
            error = juce::String::fromUTF8 ("Nothing to export");
            return false;
        }
        if (! wavBytes (audio, bytes, error))
            return false;

        // Name: „Platte - Pad 3 - 2 bars - 120 BPM.wav“
        const auto& name = source.name;
        base = juce::File::createLegalFileName (name.isNotEmpty() ? name : juce::String ("Crate Cat"))
                            + " - Pad " + juce::String (pad + 1) + startSuffix (*rec, chop);
        if (chop.bars > 0)
            base << barsSuffix (chop.bars, projectBeatsPerRecordBeat (source));   // so lang, wie es im Projekt klingt (C2)
        if (const double bpm = source.targetBpm; bpm > 0.0)
            base << " - " << juce::roundToInt (bpm) << " BPM";

        return true;
    }

    bool wavBytes (const dig::AudioData& audio, juce::MemoryBlock& bytes, juce::String& error)
    {
        // 32 bit Float: nichts wird abgeschnitten, auch wenn Tilt/Stems lauter machen – erst in den Speicher
        juce::AudioBuffer<float> buffer (2, (int) audio.numFrames);
        std::copy (audio.left.begin(), audio.left.end(), buffer.getWritePointer (0));
        std::copy (audio.right.begin(), audio.right.end(), buffer.getWritePointer (1));
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (bytes, false);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                       .withSampleRate (audio.sampleRate)
                                                       .withNumChannels (2)
                                                       .withBitsPerSample (32)
                                                       .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()))
        {
            error = juce::String::fromUTF8 ("Writing the WAV failed");
            return false;
        }
        return true;
    }

    juce::File saveFile (const juce::String& base, const juce::String& extension, const juce::MemoryBlock& bytes,
                         juce::String& error)
    {
        const auto dir = getDirectory();
        if (! dir.createDirectory())
        {
            error = juce::String::fromUTF8 ("Cannot create the export folder: ") + dir.getFullPathName();
            return {};
        }
        for (int n = 1; n < 1000; ++n)
        {
            const auto file = dir.getChildFile (base + (n == 1 ? juce::String() : " (" + juce::String (n) + ")") + extension);
            if (file.existsAsFile())
            {
                juce::MemoryBlock existing;
                if (file.getSize() == (juce::int64) bytes.getSize() && file.loadFileAsData (existing) && existing == bytes)
                    return file;   // gleicher Inhalt schon da
                continue;          // anderer Inhalt: nie überschreiben (die DAW könnte die Datei benutzen)
            }
            if (! file.replaceWithData (bytes.getData(), bytes.getSize()))
            {
                error = juce::String::fromUTF8 ("Cannot write the file: ") + file.getFullPathName();
                return {};
            }
            return file;
        }
        error = juce::String::fromUTF8 ("Too many exports with the same name");
        return {};
    }

    juce::File padMidi (const Source& source, int pad, juce::String& error, bool* fromStems)
    {
        error.clear();
        if (pad < 0 || pad >= dig::kNumPads)
        {
            error = "No pad";
            return {};
        }
        const dig::Record* rec = source.record.get();
        if (rec == nullptr)
        {
            error = juce::String::fromUTF8 ("No record loaded");
            return {};
        }
        const auto& set = source.stems;
        const auto& beats = source.beats;
        const auto& name = source.name;
        const auto isStemAudible = [&source] (int stem) { return source.render.audible[(size_t) stem] > 0.0f; };
        const auto& chop = source.chops[(size_t) pad];
        if (chop.length <= 0)
        {
            error = juce::String::fromUTF8 ("Pad has no chop");
            return {};
        }

        // Quelle: die Stems, wenn die Stelle (mit Rand) getrennt ist – sonst der Mix
        const int64_t margin = (int64_t) (0.05 * rec->audio.sampleRate);
        const bool useStems = set != nullptr && set->isRangeReady (std::max<int64_t> (0, chop.start - margin),
                                                                   std::min (rec->audio.numFrames, chop.end() + margin));
        if (fromStems != nullptr)
            *fromStems = useStems;
        const std::vector<int64_t> noBeats;
        const auto& allBeats = beats != nullptr ? *beats : noBeats;
        const double sr = rec->audio.sampleRate;
        const double loopBeats = chop.bars > 0 ? 4.0 * chop.bars
                                               : dig::frameToBeat (allBeats, rec->bpm, sr, chop.start, chop.end());
        // Stems liegen in 16 bit vor: für die Analyse nur die Stelle des Chops (± 2 s) als float holen und
        // alle Positionen (Chop, Beat-Raster) auf deren Anfang beziehen. Der Mix wird direkt gelesen.
        const int64_t offset = useStems ? std::max<int64_t> (0, chop.start - (int64_t) (2.0 * sr)) : 0;
        const int64_t windowEnd = std::min<int64_t> (rec->audio.numFrames, chop.end() + (int64_t) (2.0 * sr));
        std::vector<int64_t> shiftedBeats;
        if (useStems)
            for (auto b : allBeats)
                shiftedBeats.push_back (b - offset);
        const auto& beatList = useStems ? shiftedBeats : allBeats;
        const dig::ChopRegion inWindow { chop.start - offset, chop.length, chop.bars };   // der Chop relativ zu offset
        std::array<dig::AudioData, dig::kNumStems> stemWindows;
        const auto stemOrMix = [&] (int stem) -> const dig::AudioData&
        {
            if (! useStems)
                return rec->audio;
            auto& w = stemWindows[(size_t) stem];
            if (w.numFrames == 0)
                w = set->stems[(size_t) stem].toFloat (offset, windowEnd);
            return w;
        };

        // Teile wie beim WAV „so, wie es klingt“: nur, wessen Stem gerade hörbar ist (ohne Stems: Drums + Akkorde aus dem Mix)
        struct Part { juce::String name; int channel; std::vector<dig::PitchedNote> notes; std::vector<dig::ChordSegment> chords; };
        std::vector<Part> parts;
        if (! useStems || isStemAudible (dig::kStemDrums))
        {
            Part drums { "Drums", 10, {}, {} };
            const auto hits = dig::detectDrumHits (stemOrMix (dig::kStemDrums), inWindow.start, inWindow.end());
            for (const auto& n : dig::drumNotes (hits, beatList, rec->bpm, sr, inWindow.start, loopBeats))
                drums.notes.push_back ({ n.beat, n.length, n.note, n.velocity });
            parts.push_back (std::move (drums));
        }
        if (useStems && isStemAudible (dig::kStemBass))   // aus dem Mix unzuverlässig (Melodie, Kick) – nur mit BASS-Stem
            parts.push_back ({ "Bass", 2, dig::transcribeBass (stemOrMix (dig::kStemBass), inWindow.start, loopBeats, beatList, rec->bpm,
                                                             rec->tuningCents), {} });
        if (! useStems || isStemAudible (dig::kStemMusic))
        {
            Part chords { "Chords", 1, {}, dig::detectChords (stemOrMix (dig::kStemMusic), inWindow.start, loopBeats, beatList, rec->bpm,
                                                             rec->tuningCents) };
            chords.notes = dig::chordNotes (chords.chords);
            parts.push_back (std::move (chords));
        }
        parts.erase (std::remove_if (parts.begin(), parts.end(), [] (const Part& part) { return part.notes.empty(); }), parts.end());
        if (parts.empty())
        {
            error = juce::String::fromUTF8 ("No notes found in the chop (drums, bass, chords)");
            return {};
        }

        // MIDI-Datei Typ 1: eine Spur je Teil (Drums Kanal 10, Bass 2, Akkorde 1), 960 Ticks je Viertel.
        // Noten liegen im Raster der Platte; die Datei zählt in Projekt-Beats (gefaltetes SYNC, k = 2 bzw. ½),
        // damit sie so lang ist wie das gleichzeitig gezogene WAV.
        constexpr int kPpq = 960;
        const double k = projectBeatsPerRecordBeat (source);
        const auto ticks = [k] (double recordBeat) { return (double) juce::roundToInt (recordBeat * k * kPpq); };
        const double bpm = source.targetBpm > 0.0 ? source.targetBpm : 120.0;
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (kPpq);
        juce::StringArray partNames;
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto& part = parts[i];
            partNames.add (part.name);
            juce::MidiMessageSequence track;
            track.addEvent (juce::MidiMessage::textMetaEvent (3, name + " - Pad " + juce::String (pad + 1) + " " + part.name), 0.0);
            if (i == 0)
            {
                track.addEvent (juce::MidiMessage::tempoMetaEvent (juce::roundToInt (60000000.0 / bpm)), 0.0);
                track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4), 0.0);
            }
            for (const auto& c : part.chords)   // Akkord-Namen als Marker (zeigen manche DAWs an)
                track.addEvent (juce::MidiMessage::textMetaEvent (6, dig::chordName (c.root, c.minor)), ticks (c.beat));
            for (const auto& n : part.notes)
            {
                const double endBeat = std::min (loopBeats, n.beat + n.length);
                if (n.beat >= loopBeats || endBeat <= n.beat)
                    continue;
                track.addEvent (juce::MidiMessage::noteOn (part.channel, n.note, (juce::uint8) n.velocity), ticks (n.beat));
                track.addEvent (juce::MidiMessage::noteOff (part.channel, n.note), ticks (endBeat));
            }
            auto end = juce::MidiMessage::endOfTrack();
            end.setTimeStamp (ticks (loopBeats));
            track.addEvent (end);
            track.updateMatchedPairs();
            midi.addTrack (track);
        }
        juce::MemoryBlock bytes;
        {
            juce::MemoryOutputStream out (bytes, false);
            if (! midi.writeTo (out, 1))
            {
                error = juce::String::fromUTF8 ("Writing the MIDI failed");
                return {};
            }
        }

        juce::String base = juce::File::createLegalFileName (name.isNotEmpty() ? name : juce::String ("Crate Cat"))
                            + " - Pad " + juce::String (pad + 1) + startSuffix (*rec, chop);
        if (chop.bars > 0)
            base << barsSuffix (chop.bars, k);
        base << " - " << partNames.joinIntoString (" + ");
        return saveFile (base, ".mid", bytes, error);
    }

    juce::File takeWav (const Source& source, const dig::Take& t, juce::String& error)
    {
        juce::MemoryBlock bytes;
        juce::String base;
        if (! renderTakeWav (source, t, bytes, base, error))
            return {};
        return saveFile (base, ".wav", bytes, error);
    }

    bool renderTakeWav (const Source& source, const dig::Take& t, juce::MemoryBlock& bytes, juce::String& base,
                        juce::String& error, const dig::RenderAbort& shouldAbort)
    {
        error.clear();
        if (t.isEmpty())
        {
            error = juce::String::fromUTF8 ("No take yet – press REC and play the pads");
            return false;
        }
        const dig::Record* rec = source.record.get();
        if (rec == nullptr)
        {
            error = juce::String::fromUTF8 ("No record loaded");
            return false;
        }
        const auto& name = source.name;
        const double bpm = source.targetBpm > 0.0 ? source.targetBpm : 120.0;
        const auto audio = dig::renderTake (*rec, source.chops, source.stems.get(), source.render, source.mode, source.gate, t, bpm,
                                            shouldAbort);
        if (shouldAbort && shouldAbort())
            return false;
        if (audio.numFrames <= 0 || ! wavBytes (audio, bytes, error))
        {
            if (error.isEmpty())
                error = juce::String::fromUTF8 ("Nothing to export");
            return false;
        }
        base = juce::File::createLegalFileName (name.isNotEmpty() ? name : juce::String ("Crate Cat")) + " - Take - "
                          + juce::String (t.bars()) + (t.bars() == 1 ? " bar" : " bars") + " - " + juce::String (juce::roundToInt (bpm)) + " BPM";
        return true;
    }

    juce::File takeMidi (const juce::String& name, double targetBpm, const dig::Take& t, juce::String& error)
    {
        error.clear();
        if (t.isEmpty())
        {
            error = juce::String::fromUTF8 ("No take yet – press REC and play the pads");
            return {};
        }
        // Die Noten sind die Pad-Noten von Crate Cat (C3…F#3): auf der CrateCat-Spur gespielt, klingt der Take wie aufgenommen
        constexpr int kPpq = 960;
        const auto ticks = [] (double beat) { return (double) juce::roundToInt (beat * kPpq); };
        const double bpm = targetBpm > 0.0 ? targetBpm : 120.0;
        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage::textMetaEvent (3, (name.isNotEmpty() ? name : juce::String ("Crate Cat")) + " - Take"), 0.0);
        track.addEvent (juce::MidiMessage::tempoMetaEvent (juce::roundToInt (60000000.0 / bpm)), 0.0);
        track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (t.sigNum, t.sigDen), 0.0);   // E3
        for (const auto& h : t.hits)
        {
            const int note = dig::noteForPad (h.pad);
            track.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), ticks (h.beat));
            track.addEvent (juce::MidiMessage::noteOff (1, note), std::max (ticks (h.beat) + 1.0, ticks (h.beat + h.length)));
        }
        auto end = juce::MidiMessage::endOfTrack();
        end.setTimeStamp (ticks (t.lengthBeats));
        track.addEvent (end);
        track.updateMatchedPairs();
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (kPpq);
        midi.addTrack (track);
        juce::MemoryBlock bytes;
        {
            juce::MemoryOutputStream out (bytes, false);
            if (! midi.writeTo (out, 1))
            {
                error = juce::String::fromUTF8 ("Writing the MIDI failed");
                return {};
            }
        }
        const auto base = juce::File::createLegalFileName (name.isNotEmpty() ? name : juce::String ("Crate Cat")) + " - Take - "
                          + juce::String (t.bars()) + (t.bars() == 1 ? " bar" : " bars") + " - Pads";
        return saveFile (base, ".mid", bytes, error);
    }

    //== Vorab-Export ================================================================
    namespace
    {
        // Mischen hörbare Stems mit? Sonst klingt es bitgleich wie ohne Stems (SamplePlayer::readFrame, Normalfall)
        bool stemsMatter (const Source& s)
        {
            if (s.stems == nullptr)
                return false;
            for (float a : s.render.audible)
                if (a < 1.0f)
                    return true;
            return false;
        }

        // Klang steht fest: keine Stems in Arbeit, die mitmischen (sonst ändert jeder fertige Block den Export)
        bool isStable (const Source& s)
        {
            return ! stemsMatter (s) || s.stems->isComplete();
        }

        // ungefähre Größe des Ergebnisses (32-bit-Float-Stereo = 8 Byte je Ausgabe-Frame)
        size_t estimateBytes (int index, const Source& s, const dig::Take& take)
        {
            int64_t frames = 0;
            if (index < dig::kNumPads)
                frames = dig::chopLoopSamples (*s.record, s.chops[(size_t) index], s.render);
            else
                frames = (int64_t) (take.lengthBeats * 60.0 / (s.targetBpm > 0.0 ? s.targetBpm : 120.0) * s.render.sampleRate);
            return (size_t) std::max<int64_t> (0, frames) * 8 + 1024;
        }

        // Gleicher Export für Job index (Pad bzw. Take)? Vergleicht alles, was Bytes oder Namen ändert.
        bool sameExport (int index, const Source& a, int takeVersionA, const Source& b, int takeVersionB)
        {
            if (a.record != b.record || ! (a.render == b.render) || ! juce::exactlyEqual (a.targetBpm, b.targetBpm) || a.name != b.name
                || stemsMatter (a) != stemsMatter (b) || (stemsMatter (a) && a.stems != b.stems))
                return false;
            if (index < dig::kNumPads)
                return a.chops[(size_t) index] == b.chops[(size_t) index];
            return a.chops == b.chops && a.mode == b.mode && a.gate == b.gate && takeVersionA == takeVersionB;
        }
    }

    class PreRender::Worker final : public juce::Thread
    {
    public:
        explicit Worker (PreRender& o) : juce::Thread ("Crate Cat export pre-render"), owner (o) {}
        void run() override { owner.run (*this); }
        juce::WaitableEvent wake;

    private:
        PreRender& owner;
    };

    PreRender::PreRender() : worker (std::make_unique<Worker> (*this))
    {
        worker->startThread (juce::Thread::Priority::low);
    }

    PreRender::~PreRender()
    {
        worker->signalThreadShouldExit();
        worker->wake.signal();
        worker->stopThread (10000);
    }

    void PreRender::update (const Source& fullSource, const dig::Take& take, int takeVersion, int firstPad, double nowMs)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        // Stems, die nicht mitmischen, gar nicht erst festhalten (bitgleich ohne, SamplePlayer::readFrame) –
        // sonst hielten seen/results/Jobs ein ersetztes StemSet (mehrere hundert MB) unbemerkt im Speicher
        Source source = fullSource;
        if (! stemsMatter (source))
            source.stems = nullptr;
        if (source.record == nullptr)
        {
            clear();
            return;
        }
        std::array<int, kNumJobs> order {};
        order[0] = juce::jlimit (0, dig::kNumPads - 1, firstPad);
        for (int i = 0, n = 1; i < dig::kNumPads; ++i)
            if (i != order[0])
                order[(size_t) n++] = i;
        order[(size_t) kTakeJob] = kTakeJob;
        {
            // Vorab-Exporte einer anderen Platte sofort loslassen (halten sonst die alte Platte im Speicher)
            const juce::ScopedLock sl (lock);
            for (auto& r : results)
                if (r.valid && r.source.record != source.record)
                    r = {};
        }

        bool added = false;
        for (const int index : order)
        {
            auto& s = seen[(size_t) index];
            if (! s.valid || ! sameExport (index, s.source, s.takeVersion, source, takeVersion))
            {
                // geändert: alter Vorab-Export ist veraltet, laufende/wartende Jobs dafür verfallen
                s = { true, source, takeVersion, nowMs, false };
                ++versions[(size_t) index];
                lastChangeAt = nowMs;
                continue;
            }
            const bool isTake = index == kTakeJob;
            const bool soon = isTake || index == order[0];   // B3: gewähltes Pad + Take zuerst, der Rest bei längerer Ruhe
            if (s.queued || nowMs - s.changedAt < kQuietMs || (! soon && nowMs - lastChangeAt < kIdleMs) || ! isStable (source))
                continue;
            if (isTake ? take.isEmpty() : (source.chops[(size_t) index].length <= 0 || source.chops[(size_t) index].bars <= 0))
                continue;   // B3: Platzhalter-Chops (bars == 0, gleich nach dem Laden) nicht vorab
            {
                const juce::ScopedLock sl (lock);
                if (results[(size_t) index].valid
                    && sameExport (index, results[(size_t) index].source, results[(size_t) index].takeVersion, source, takeVersion))
                {
                    s.queued = true;
                    continue;   // schon fertig (z. B. zurück auf denselben Klang)
                }
                // B3: Speicher-Obergrenze – was nicht mehr passt, rendert das Ziehen wie bisher synchron
                const size_t estimate = estimateBytes (index, source, take);
                const auto used = [&]
                {
                    size_t sum = estimate;
                    for (size_t i = 0; i < results.size(); ++i)
                        if (results[i].valid && (int) i != index)
                            sum += results[i].bytes.getSize();
                    for (const auto& j : queue)
                        sum += j.estimatedBytes;
                    return sum;
                };
                if (used() > memoryLimit)
                {
                    // zuerst veraltete Ergebnisse loslassen (passen nicht mehr zum aktuellen Klang)
                    for (int i = 0; i < kNumJobs; ++i)
                        if (auto& r = results[(size_t) i]; r.valid && ! sameExport (i, r.source, r.takeVersion, source, takeVersion))
                            r = {};
                    if (used() > memoryLimit)
                        continue;
                }
                s.queued = true;
                queue.push_back ({ index, source, isTake ? take : dig::Take {}, takeVersion, versions[(size_t) index].load(), estimate });
            }
            added = true;
        }
        if (added)
            worker->wake.signal();
    }

    void PreRender::run (Worker& w)
    {
        while (! w.threadShouldExit())
        {
            Job job;
            {
                const juce::ScopedLock sl (lock);
                busy = ! queue.empty();
                if (busy)
                {
                    job = std::move (queue.front());
                    queue.pop_front();
                }
            }
            if (! busy)
            {
                w.wake.wait (500);
                continue;
            }
            if (job.version == versions[(size_t) job.index].load())   // inzwischen geändert -> verwerfen
            {
                Result r { true, job.source, job.takeVersion, {}, {} };
                juce::String error;
                // Plugin zu (threadShouldExit) oder inzwischen veraltet -> mitten im Rendern aufhören
                const auto& version = versions[(size_t) job.index];
                const dig::RenderAbort abort = [&w, &version, v = job.version] { return w.threadShouldExit() || version.load() != v; };
                const bool ok = job.index == kTakeJob ? renderTakeWav (job.source, job.take, r.bytes, r.base, error, abort)
                                                      : renderPadWav (job.source, job.index, r.bytes, r.base, error, abort);
                if (ok && job.version == versions[(size_t) job.index].load())
                {
                    const juce::ScopedLock sl (lock);
                    results[(size_t) job.index] = std::move (r);
                    ++numRendered;
                }
            }
            const juce::ScopedLock sl (lock);
            busy = false;
        }
    }

    juce::File PreRender::save (int index, const Source& source, int takeVersion, juce::String& error)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        if (source.record == nullptr || ! isStable (source))
            return {};
        juce::MemoryBlock bytes;
        juce::String base;
        {
            const juce::ScopedLock sl (lock);
            const auto& r = results[(size_t) index];
            if (! r.valid || ! sameExport (index, r.source, r.takeVersion, source, takeVersion))
                return {};
            bytes = r.bytes;   // Kopie: saveFile schreibt ohne Sperre
            base = r.base;
        }
        error.clear();
        return saveFile (base, ".wav", bytes, error);
    }

    juce::File PreRender::savePad (const Source& source, int pad, juce::String& error)
    {
        if (pad < 0 || pad >= dig::kNumPads)
            return {};
        return save (pad, source, 0, error);
    }

    juce::File PreRender::saveTake (const Source& source, const dig::Take& take, int takeVersion, juce::String& error)
    {
        if (take.isEmpty())
            return {};
        return save (kTakeJob, source, takeVersion, error);
    }

    void PreRender::clear()
    {
        JUCE_ASSERT_MESSAGE_THREAD
        for (size_t i = 0; i < seen.size(); ++i)
        {
            seen[i] = {};
            ++versions[i];
        }
        const juce::ScopedLock sl (lock);
        queue.clear();
        for (auto& r : results)
            r = {};
    }

    bool PreRender::waitUntilIdle (int timeoutMs)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
        while (juce::Time::getMillisecondCounterHiRes() < end)
        {
            {
                const juce::ScopedLock sl (lock);
                if (queue.empty() && ! busy)
                    return true;
            }
            juce::Thread::sleep (2);
        }
        return false;
    }
}
