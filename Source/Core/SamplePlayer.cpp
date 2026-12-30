// Signalsmith zuerst: es zieht Accelerate mit alten Mac-Headern.
#include <signalsmith-stretch.h>

#include "SamplePlayer.h"

#include <algorithm>
#include <cmath>

namespace dig
{
    struct StretchBank
    {
        static constexpr int kSlots = SamplePlayer::kMaxTails + 1;   // Hauptstimme + Ausklänge
        static constexpr int kChunk = 128;                           // so viele Ausgabe-Samples rechnet der Stretcher am Stück
        static constexpr double kMaxRatio = 4.0;                     // Tempo-Faktor höchstens (siehe setTimeRatio)
        static constexpr int kMaxIn = (int) (kChunk * kMaxRatio) + 2;  // Eingabe-Samples pro Stück höchstens

        struct Slot
        {
            signalsmith::stretch::SignalsmithStretch<float> stretch { 0x5eed };   // fester Startwert: reproduzierbar
            std::vector<float> seekL, seekR;                  // Vorfütterung beim Start (outputSeekLength)
            std::array<float, kMaxIn> inL {}, inR {};
            std::array<float, kChunk> outL {}, outR {};
            int fifoPos = kChunk;                             // nächstes Ausgabe-Sample in outL/outR
            double inDebt = 0.0;                              // Bruchteil eines Eingabe-Samples, der noch fehlt (Tempo ≠ 1)
        };

        std::array<Slot, kSlots> slots;
        int maxSeekLength = 0;

        void prepare (double sampleRate, bool cheaper)
        {
            for (auto& s : slots)
            {
                if (cheaper)
                    s.stretch.presetCheaper (2, (float) sampleRate, false);   // ohne geteilte Rechnung: gleiche Latenz-Logik
                else
                    s.stretch.presetDefault (2, (float) sampleRate);
                maxSeekLength = s.stretch.outputSeekLength ((float) kMaxRatio) + 2;
                s.seekL.assign ((size_t) maxSeekLength, 0.0f);
                s.seekR.assign ((size_t) maxSeekLength, 0.0f);
                s.fifoPos = kChunk;
            }
        }
    };

    SamplePlayer::SamplePlayer() = default;
    SamplePlayer::~SamplePlayer() = default;
    SamplePlayer::SamplePlayer (SamplePlayer&&) noexcept = default;
    SamplePlayer& SamplePlayer::operator= (SamplePlayer&&) noexcept = default;

    void SamplePlayer::prepare (double hostSampleRate, bool cheaperStretch)
    {
        hostRate = hostSampleRate > 0.0 ? hostSampleRate : 44100.0;
        if (bank == nullptr)
            bank = std::make_unique<StretchBank>();
        bank->prepare (hostRate, cheaperStretch);
        setRecord (record);
    }

    void SamplePlayer::setRecord (const Record* newRecord) noexcept
    {
        record = newRecord;
        stems = nullptr;
        stemPeaks = {};
        updateMixTargets (true);
        chops = record != nullptr ? record->chops : ChopSet {};
        main = {};
        tails = {};
        baseSpeed = (record != nullptr && record->audio.sampleRate > 0.0) ? record->audio.sampleRate / hostRate : 1.0;
        speed = baseSpeed * varispeed;
        outSpeed = speed * timeRatio;
    }

    void SamplePlayer::setStems (const StemSet* newStems) noexcept
    {
        if (newStems != nullptr)
        {
            const bool fits = record != nullptr && newStems->recordId == record->id;
            bool sameLength = fits;
            for (int s = 0; s < kNumStems && sameLength; ++s)
            {
                const auto& st = newStems->stems[(size_t) s];
                const auto blocks = (size_t) StemAudio::numScaleBlocks (st.numFrames);
                sameLength = st.numFrames == record->audio.numFrames && (int64_t) st.left.size() == st.numFrames
                             && st.leftScale.size() == blocks
                             && (! st.isStereo() || ((int64_t) st.right.size() == st.numFrames && st.rightScale.size() == blocks));
            }
            if (! sameLength)
                newStems = nullptr;
        }
        if (newStems == stems)
            return;
        stems = newStems;
        // Stems weg: sofort zurück aufs Original (nichts mehr zu lesen); neue Stems: weich einblenden (render prüft je Stimme)
        main.stemsReady = false;
        main.stemBlend = 0.0f;
        for (auto& t : tails)
        {
            t.stemsReady = false;
            t.stemBlend = 0.0f;
        }
        updateMixTargets (stems == nullptr);
    }

    void SamplePlayer::setStemMix (const std::array<float, kNumStems>& audible) noexcept
    {
        if (audible == stemAudible)
            return;
        for (int s = 0; s < kNumStems; ++s)
            stemAudible[(size_t) s] = std::clamp (audible[(size_t) s], 0.0f, 1.0f);
        updateMixTargets (false);
    }

    void SamplePlayer::updateMixTargets (bool jump) noexcept
    {
        bool allOn = true;
        for (float a : stemAudible)
            allOn = allOn && a >= 1.0f;
        const bool useStems = stems != nullptr && ! allOn;
        mixTarget[0] = useStems ? 0.0f : 1.0f;
        for (int s = 0; s < kNumStems; ++s)
            mixTarget[(size_t) s + 1] = useStems ? stemAudible[(size_t) s] : 0.0f;
        if (jump || stems == nullptr)
        {
            mixGain = mixTarget;
            mixMoving = false;
        }
        else
            mixMoving = mixGain != mixTarget;
    }

    std::array<float, kNumStems> SamplePlayer::takeStemPeaks() noexcept
    {
        const auto p = stemPeaks;
        stemPeaks = {};
        return p;
    }

    void SamplePlayer::readFrame (double pos, float blend, float& left, float& right) const noexcept
    {
        const auto& audio = record->audio;
        left = right = 0.0f;
        // blend: 1 = Stem-Mischung wie eingestellt, 0 = Original (Stelle noch nicht getrennt)
        const bool useStems = stems != nullptr && blend > 0.0f;
        const float originalGain = (! useStems || mixGain[0] >= 1.0f) ? 1.0f : (1.0f - blend) + blend * mixGain[0];
        if (originalGain > 0.0f)
        {
            const float l = readSample (audio.left, pos);
            const float r = audio.isStereo() ? readSample (audio.right, pos) : l;
            if (originalGain >= 1.0f)
            {
                left = l;   // Normalfall: bitgleich wie ohne Stems
                right = r;
            }
            else
            {
                left = l * originalGain;
                right = r * originalGain;
            }
        }
        if (! useStems)
            return;
        for (int s = 0; s < kNumStems; ++s)
        {
            const float g = blend * mixGain[(size_t) s + 1];
            if (g <= 0.0f)
                continue;
            const auto& st = stems->stems[(size_t) s];
            const float l = readSample (st.left, st.leftScale, pos);
            left += g * l;
            right += g * (st.isStereo() ? readSample (st.right, st.rightScale, pos) : l);
        }
    }

    void SamplePlayer::setVarispeed (double factor) noexcept
    {
        varispeed = std::clamp (factor, 0.25, 4.0);
        speed = baseSpeed * varispeed;
        outSpeed = speed * timeRatio;
    }

    void SamplePlayer::setTimeRatio (double ratio) noexcept
    {
        const double v = std::clamp (std::isfinite (ratio) ? ratio : 1.0, 0.25, StretchBank::kMaxRatio);
        if (std::abs (v - timeRatio) < 1.0e-9)
            return;
        const bool wasNeeded = needsStretch();
        timeRatio = std::abs (v - 1.0) < 1.0e-9 ? 1.0 : v;
        outSpeed = speed * timeRatio;
        stretchNeedChanged (wasNeeded);   // neues Tempo gilt für laufende Stretcher ab dem nächsten Stück
    }

    void SamplePlayer::stretchNeedChanged (bool wasNeeded) noexcept
    {
        if (main.active && ! main.releasing && wasNeeded != needsStretch())
            startMain (main.pad, main.pos);   // Stretcher rein/raus: an derselben Stelle überblenden
    }

    void SamplePlayer::setTranspose (double semitones) noexcept
    {
        const double v = std::clamp (semitones, -24.0, 24.0);
        if (std::abs (v - transpose) < 1.0e-9)
            return;
        const bool wasNeeded = needsStretch();
        transpose = std::abs (v) < 1.0e-9 ? 0.0 : v;

        if (main.active && main.slot >= 0)
            bank->slots[(size_t) main.slot].stretch.setTransposeSemitones ((float) transpose);
        stretchNeedChanged (wasNeeded);
    }

    int SamplePlayer::freeSlot() const noexcept
    {
        for (int k = 0; k < StretchBank::kSlots; ++k)
        {
            bool used = main.active && main.slot == k;
            for (const auto& t : tails)
                used = used || (t.active && t.slot == k);
            if (! used)
                return k;
        }
        return -1;
    }

    void SamplePlayer::startStretch (Voice& v) noexcept
    {
        v.slot = (bank != nullptr && needsStretch()) ? freeSlot() : -1;
        if (v.slot < 0)
            return;

        auto& s = bank->slots[(size_t) v.slot];
        s.stretch.setTransposeSemitones ((float) transpose);

        // Den Chop-Anfang vorfüttern: die nächste Ausgabe beginnt genau bei v.pos – ohne Verzögerung.
        // Die Länge der Vorfütterung sagt dem Stretcher auch das Tempo (outputSeekLength).
        const int seekLen = std::min (s.stretch.outputSeekLength ((float) timeRatio), bank->maxSeekLength);
        double p = v.pos;
        for (int i = 0; i < seekLen; ++i, p += speed)
            readFrame (p, v.stemBlend, s.seekL[(size_t) i], s.seekR[(size_t) i]);
        float* in[] = { s.seekL.data(), s.seekR.data() };
        s.stretch.outputSeek (in, seekLen);
        s.fifoPos = StretchBank::kChunk;
        s.inDebt = 0.0;
        v.readPos = p;
    }

    void SamplePlayer::refill (Voice& v) noexcept
    {
        auto& s = bank->slots[(size_t) v.slot];
        // Tempo-Faktor r: für kChunk Ausgabe-Samples braucht es r · kChunk Eingabe-Samples (Bruchteile werden mitgezählt).
        s.inDebt += StretchBank::kChunk * timeRatio;
        const int numIn = std::clamp ((int) s.inDebt, 1, StretchBank::kMaxIn);
        s.inDebt -= numIn;
        for (int i = 0; i < numIn; ++i, v.readPos += speed)
            readFrame (v.readPos, v.stemBlend, s.inL[(size_t) i], s.inR[(size_t) i]);
        float* in[] = { s.inL.data(), s.inR.data() };
        float* out[] = { s.outL.data(), s.outR.data() };
        s.stretch.process (in, numIn, out, StretchBank::kChunk);
        s.fifoPos = 0;
    }

    void SamplePlayer::setChops (const ChopSet& newChops) noexcept
    {
        const bool activeChanged = main.active && ! main.releasing && main.pad >= 0
                                   && chops[(size_t) main.pad] != newChops[(size_t) main.pad];
        chops = newChops;
        if (activeChanged && chopIsPlayable (main.pad))
            startMain (main.pad, (double) chops[(size_t) main.pad].start);   // alte Stimme klingt aus
        else if (activeChanged)
            release (main);
    }

    bool SamplePlayer::chopIsPlayable (int pad) const noexcept
    {
        return record != nullptr && pad >= 0 && pad < kNumPads
               && record->audio.numFrames > 0
               && chops[(size_t) pad].length > 0;
    }

    void SamplePlayer::startMain (int pad, double startPos) noexcept
    {
        if (main.active)
            retireMain();

        const auto& chop = chops[(size_t) pad];
        const double chopOut = (double) chop.length / outSpeed;   // Chop-Länge in Ausgabe-Samples
        const double fadeIn = std::max (1.0, std::min (kFadeInSeconds * hostRate, chopOut / 4.0));
        const double fadeOut = std::max (1.0, std::min (kFadeOutSeconds * hostRate, chopOut / 4.0));

        main.active = true;
        main.releasing = false;
        main.pad = pad;
        main.pos = startPos;
        main.gain = 0.0f;
        main.gainStep = static_cast<float> (1.0 / fadeIn);
        main.fadeOutStep = static_cast<float> (1.0 / fadeOut);
        main.slot = -1;
        // Ist die Stelle schon getrennt, beginnt die Stimme gleich mit den Stems (kein Überblenden am Anschlag)
        main.stemsReady = voiceStemsReady (main, 0, true);
        main.stemBlend = main.stemsReady ? 1.0f : 0.0f;
        startStretch (main);
    }

    bool SamplePlayer::voiceStemsReady (const Voice& v, int numSamples, bool wholeChop) const noexcept
    {
        if (stems == nullptr || ! v.active)
            return false;
        if (stems->isComplete())
            return true;
        // Lesebereich dieses Blocks: Position (und Stretcher-Eingang) plus Vorlauf, ±Interpolation
        const double ahead = (double) numSamples * outSpeed + (v.slot >= 0 ? StretchBank::kMaxIn * speed : 0.0) + 4.0;
        const double from = std::min (v.pos, v.slot >= 0 ? v.readPos : v.pos) - 4.0;
        const double to = std::max (v.pos, v.slot >= 0 ? v.readPos : v.pos) + ahead;
        if (! stems->isRangeReady ((int64_t) std::floor (from), (int64_t) std::ceil (to)))
            return false;
        if (wholeChop && v.pad >= 0)
        {
            // Hauptstimme springt am Loop-Ende zurück: der ganze Chop (mit Rand) muss fertig sein
            const auto& c = chops[(size_t) v.pad];
            const auto margin = (int64_t) std::ceil (kStemChopMarginSeconds * record->audio.sampleRate);
            return stems->isRangeReady (c.start - margin, c.end() + margin);
        }
        return true;
    }

    void SamplePlayer::updateVoiceStems (Voice& v, int numSamples, bool wholeChop) noexcept
    {
        v.stemsReady = voiceStemsReady (v, numSamples, wholeChop);
        if (! v.stemsReady)
            v.stemBlend = 0.0f;   // offene Stelle: sofort Original (dort stehen noch unfertige Werte)
    }

    void SamplePlayer::release (Voice& v) noexcept
    {
        v.releasing = true;
        v.gainStep = -v.fadeOutStep;
    }

    void SamplePlayer::retireMain() noexcept
    {
        // Freien Ausklang-Platz nehmen, sonst den leisesten überschreiben.
        Voice* slot = nullptr;
        for (auto& t : tails)
            if (! t.active) { slot = &t; break; }

        if (slot == nullptr)
        {
            slot = &tails[0];
            for (auto& t : tails)
                if (t.gain < slot->gain)
                    slot = &t;
        }

        *slot = main;
        release (*slot);
        main = {};
    }

    void SamplePlayer::padDown (int pad) noexcept
    {
        if (! chopIsPlayable (pad))
            return;

        // LOOP ohne GATE: dasselbe Pad nochmal antippen = stoppen.
        if (mode == PlayMode::loop && ! gate && main.active && ! main.releasing && main.pad == pad)
        {
            release (main);
            return;
        }

        startMain (pad, (double) chops[(size_t) pad].start);
    }

    void SamplePlayer::padUp (int pad) noexcept
    {
        // GATE: Loslassen beendet – aber nur das Pad, das gerade spielt (ein neueres hat übernommen).
        if (gate && main.active && ! main.releasing && main.pad == pad)
            release (main);
    }

    void SamplePlayer::allOff() noexcept
    {
        if (main.active && ! main.releasing)
            release (main);
    }

    namespace
    {
        // 4-Punkt-Hermite-Interpolation (für abweichende Samplerate Datei ↔ DAW); value (k) liefert Sample k als float
        template <typename Value>
        float hermite (int64_t n, double pos, const Value& value) noexcept
        {
            const auto i = static_cast<int64_t> (std::floor (pos));
            const auto at = [&] (int64_t k) { return (k >= 0 && k < n) ? value (k) : 0.0f; };

            const float f = static_cast<float> (pos - (double) i);
            if (f <= 0.0f)   // genau auf einem Sample (f liegt in [0, 1))
                return at (i);

            const float y0 = at (i - 1), y1 = at (i), y2 = at (i + 1), y3 = at (i + 2);
            const float c1 = 0.5f * (y2 - y0);
            const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            return ((c3 * f + c2) * f + c1) * f + y1;
        }
    }

    float SamplePlayer::readSample (const std::vector<float>& data, double pos) const noexcept
    {
        return hermite (record->audio.numFrames, pos, [&data] (int64_t k) { return data[(size_t) k]; });
    }

    float SamplePlayer::readSample (const std::vector<int16_t>& data, const std::vector<float>& scales, double pos) const noexcept
    {
        return hermite (record->audio.numFrames, pos, [&data, &scales] (int64_t k)
        {
            return (float) data[(size_t) k] * scales[(size_t) (k >> StemAudio::kScaleShift)];
        });
    }

    void SamplePlayer::addVoice (Voice& v, float& left, float& right) noexcept
    {
        v.gain += v.gainStep;
        if (v.gainStep > 0.0f && v.gain >= 1.0f)
        {
            v.gain = 1.0f;
            v.gainStep = 0.0f;
        }
        if (v.gain <= 0.0f)
        {
            v = {};
            return;
        }

        float l = 0.0f, r = 0.0f;
        if (v.stemsReady && v.stemBlend < 1.0f)
            v.stemBlend = std::min (1.0f, v.stemBlend + mixStep);   // Stelle wurde fertig: weich auf die Stems

        if (v.slot >= 0)
        {
            auto& s = bank->slots[(size_t) v.slot];
            if (s.fifoPos >= StretchBank::kChunk)
                refill (v);
            l = s.outL[(size_t) s.fifoPos];
            r = s.outR[(size_t) s.fifoPos];
            ++s.fifoPos;
        }
        else
        {
            readFrame (v.pos, v.stemBlend, l, r);
        }
        left += l * v.gain;
        right += r * v.gain;
        v.pos += outSpeed;
    }

    void SamplePlayer::render (float* const* channels, int numChannels, int startSample, int numSamples) noexcept
    {
        if (record == nullptr || numSamples <= 0 || numChannels <= 0)
            return;

        // Stems je Stimme nur dort, wo sie schon getrennt sind (sonst Original)
        mixStep = (float) (1.0 / std::max (1.0, kStemFadeSeconds * hostRate));
        if (main.active)
            updateVoiceStems (main, numSamples, true);
        for (auto& t : tails)
            if (t.active)
                updateVoiceStems (t, numSamples, false);
        for (int i = 0; i < numSamples; ++i)
        {
            float left = 0.0f, right = 0.0f;

            if (mixMoving)
            {
                // Original ↔ Stem-Mischung weich überblenden
                bool moving = false;
                for (size_t k = 0; k < mixGain.size(); ++k)
                {
                    const float d = mixTarget[k] - mixGain[k];
                    mixGain[k] = std::abs (d) <= mixStep ? mixTarget[k] : mixGain[k] + (d > 0.0f ? mixStep : -mixStep);
                    moving = moving || std::abs (mixTarget[k] - mixGain[k]) > 0.0f;
                }
                mixMoving = moving;
            }

            if (main.active)
            {
                const auto& chop = chops[(size_t) main.pad];
                const double end = (double) chop.end();

                if (! main.releasing)
                {
                    if (mode == PlayMode::loop)
                    {
                        if (main.pos >= end)
                        {
                            // Loop-Punkt: alte Stimme klingt weiter aus, neue beginnt am Chop-Anfang.
                            const double over = std::fmod (main.pos - end, (double) chop.length);
                            const int pad = main.pad;
                            startMain (pad, (double) chop.start + over);
                        }
                    }
                    else
                    {
                        // TRIG: so ausblenden, dass die Stimme genau am Chop-Ende stumm ist.
                        const double remainingOut = (end - main.pos) / outSpeed;
                        if (remainingOut * main.fadeOutStep <= 1.0)
                        {
                            main.releasing = true;
                            main.gainStep = -main.gain / static_cast<float> (std::max (1.0, remainingOut));
                        }
                    }
                }

                // Pegel je Stem an der hörbaren Stelle (vor Stumm/Solo)
                if (main.stemsReady && main.gain > 0.0f)
                {
                    const auto k = (int64_t) main.pos;
                    if (k >= 0 && k < record->audio.numFrames)
                        for (int s = 0; s < kNumStems; ++s)
                        {
                            const auto& st = stems->stems[(size_t) s];
                            const float v = std::max (std::abs (st.sample (0, k)), std::abs (st.sample (1, k)));
                            stemPeaks[(size_t) s] = std::max (stemPeaks[(size_t) s], v * main.gain);
                        }
                }

                addVoice (main, left, right);
            }

            for (auto& t : tails)
                if (t.active)
                    addVoice (t, left, right);

            const int idx = startSample + i;
            if (numChannels >= 2)
            {
                channels[0][idx] += left;
                channels[1][idx] += right;
            }
            else
            {
                channels[0][idx] += 0.5f * (left + right);
            }
        }
    }

    int SamplePlayer::activePad() const noexcept
    {
        return (main.active && ! main.releasing) ? main.pad : -1;
    }

    float SamplePlayer::progress() const noexcept
    {
        if (! main.active || main.releasing || record == nullptr)
            return 0.0f;

        const auto& chop = chops[(size_t) main.pad];
        const double p = (main.pos - (double) chop.start) / (double) chop.length;
        return static_cast<float> (std::clamp (p, 0.0, 1.0));
    }

    bool SamplePlayer::isSilent() const noexcept
    {
        if (main.active)
            return false;
        for (const auto& t : tails)
            if (t.active)
                return false;
        return true;
    }
}
