#include <JuceHeader.h>
#include "Core/Loudness.h"
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "TestHelpers.h"
#include <limits>

// Lautheit messen (BS.1770) und Angleichungs-Faktor
using testing::u8;

namespace
{
    namespace dl = dig::loudness;

    dig::AudioData sine (double fs, double seconds, double hz, float amp, bool stereo, double silentSeconds = 0.0)
    {
        dig::AudioData a;
        a.sampleRate = fs;
        a.numFrames = (int64_t) (fs * (seconds + silentSeconds));
        a.left.assign ((size_t) a.numFrames, 0.0f);
        for (int64_t i = 0; i < (int64_t) (fs * seconds); ++i)
            a.left[(size_t) i] = amp * (float) std::sin (2.0 * juce::MathConstants<double>::pi * hz * (double) i / fs);
        if (stereo)
            a.right = a.left;
        return a;
    }
}

class LoudnessTests final : public juce::UnitTest
{
public:
    LoudnessTests() : juce::UnitTest ("Lautheit", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Messen: 997-Hz-Sinus 0 dBFS auf beiden Kanälen = 0 LUFS, −20 dB = −20 LUFS; 44,1 + 48 kHz"));
        {
            for (const double fs : { 44100.0, 48000.0 })
            {
                const auto full = dl::measure (sine (fs, 5.0, 997.0, 1.0f, true));
                expectWithinAbsoluteError (full.lufs, 0.0, 0.1, juce::String (fs));
                expectWithinAbsoluteError ((double) full.peak, 1.0, 0.001);
                const auto quiet = dl::measure (sine (fs, 5.0, 997.0, 0.1f, true));
                expectWithinAbsoluteError (quiet.lufs, -20.0, 0.1);
            }
            // Nur ein Kanal: −3 LU (Norm-Beispiel)
            auto left = sine (48000.0, 5.0, 997.0, 1.0f, true);
            std::fill (left.right.begin(), left.right.end(), 0.0f);
            expectWithinAbsoluteError (dl::measure (left).lufs, -3.01, 0.1);
            // Mono klingt auf beiden Seiten = wie Stereo mit zwei gleichen Kanälen
            expectWithinAbsoluteError (dl::measure (sine (48000.0, 5.0, 997.0, 0.5f, false)).lufs,
                                       dl::measure (sine (48000.0, 5.0, 997.0, 0.5f, true)).lufs, 0.01);
        }

        beginTest (u8 ("Messen: Stille zählt nicht mit (Schwelle), tiefe Töne zählen weniger (K-Filter), Sonderfälle"));
        {
            const auto withSilence = dl::measure (sine (48000.0, 5.0, 997.0, 0.1f, true, 5.0));
            expectWithinAbsoluteError (withSilence.lufs, -20.0, 0.2, u8 ("5 s Stille dahinter ändern nichts"));
            const auto bass = dl::measure (sine (48000.0, 5.0, 30.0, 0.1f, true));
            expect (bass.lufs < -21.0, u8 ("30 Hz zählt leiser als 1 kHz: ") + juce::String (bass.lufs));

            expect (! dl::measure (sine (48000.0, 5.0, 997.0, 0.0f, true)).valid(), u8 ("Stille: ungültig"));
            expect (! dl::measure (sine (48000.0, 0.3, 997.0, 1.0f, true)).valid(), u8 ("kürzer als 400 ms: ungültig"));
            expect (! dl::measure (dig::AudioData {}).valid());
            int calls = 0;
            expect (! dl::measure (sine (48000.0, 5.0, 997.0, 1.0f, true), [&calls] { return ++calls > 1; }).valid(),
                    u8 ("Abbruch"));

            // unbrauchbare Abtastrate → ungültig (Faktor 1), nie NaN aus dem K-Filter
            for (const double fs : { std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(), 0.0, -48000.0, 2000.0 })
            {
                auto bad = sine (48000.0, 2.0, 997.0, 0.5f, true);
                bad.sampleRate = fs;
                const auto r = dl::measure (bad);
                expect (! r.valid() && std::isfinite (r.lufs), u8 ("Rate ") + juce::String (fs));
                expect (dig::isUsableSampleRate (fs) == false);
            }
            expect (dig::isUsableSampleRate (8000.0) && dig::isUsableSampleRate (44100.0));
        }

        beginTest (u8 ("Faktor: auf −16 LUFS, leiser immer, lauter nur bis −1 dBFS Spitze, ±12 dB, still = 1"));
        {
            const auto res = [] (double lufs, float peak) { dl::Result r; r.lufs = lufs; r.peak = peak; return r; };
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (-8.0, 1.0f))), -8.0, 0.01, u8 ("lauter Master: −8 dB"));
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (-16.0, 0.5f))), 0.0, 0.01);
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (-22.0, 0.1f))), 6.0, 0.01, u8 ("leise: +6 dB"));
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (-22.0, 0.5f))), 20.0 * std::log10 (0.891 / 0.5), 0.01,
                                       u8 ("Spitze bremst das Anheben"));
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (-22.0, 1.0f))), 0.0, 0.01, u8 ("Spitze schon oben: nicht leiser"));
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (-40.0, 0.001f))), 12.0, 0.01, u8 ("höchstens +12 dB"));
            expectWithinAbsoluteError (dl::toDb (dl::gainFor (res (5.0, 1.0f))), -12.0, 0.01, u8 ("höchstens −12 dB"));
            expectEquals (dl::gainFor (dl::Result {}), 1.0f);

            // Ganzer Weg: −8-LUFS-Platte → nach dem Faktor −16 LUFS
            auto loud = sine (44100.0, 4.0, 997.0, 0.398f, true);   // ≈ −8 LUFS
            const auto m = dl::measure (loud);
            const float g = dl::gainFor (m);
            for (auto* ch : { &loud.left, &loud.right })
                for (auto& v : *ch)
                    v *= g;
            expectWithinAbsoluteError (dl::measure (loud).lufs, dl::kTargetLufs, 0.1);
        }
    }
};

class LoudnessPluginTests final : public juce::UnitTest
{
public:
    LoudnessPluginTests() : juce::UnitTest ("Lautheit im Plugin", "DIG") {}

    // Platte laden, Pad 1 drücken, nach dem Einschwingen RMS des linken Kanals über ~0,5 s
    static double playRms (DigAudioProcessor& p, int skipBlocks = 20, int blocks = 40)
    {
        juce::MidiBuffer on;
        on.addEvent (juce::MidiMessage::noteOn (1, dig::noteForPad (0), (juce::uint8) 100), 0);
        double sum = 0.0;
        int64_t count = 0;
        for (int b = 0; b < skipBlocks + blocks; ++b)
        {
            juce::AudioBuffer<float> buf (2, 512);
            juce::MidiBuffer midi;
            p.processBlock (buf, b == 0 ? on : midi);
            if (b >= skipBlocks)
                for (int i = 0; i < 512; ++i)
                {
                    sum += (double) buf.getSample (0, i) * buf.getSample (0, i);
                    ++count;
                }
        }
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, dig::noteForPad (0)), 0);
        juce::AudioBuffer<float> buf (2, 512);
        p.processBlock (buf, off);
        return count > 0 ? std::sqrt (sum / (double) count) : 0.0;
    }

    bool loadInto (DigAudioProcessor& p, const juce::File& f)
    {
        p.loadFile (f);
        if (! p.waitForLoadToFinish (20000))
            return false;
        for (int i = 0; i < 20; ++i)
        {
            juce::AudioBuffer<float> buf (2, 512);
            juce::MidiBuffer midi;
            p.processBlock (buf, midi);
            p.collectGarbage();
        }
        return p.isRecordInEngine();
    }

    void runTest() override
    {
        beginTest (u8 ("OUTPUT-Parameter: −24 … +6 dB, Start 0 dB, lesbar in der DAW"));
        {
            DigAudioProcessor p;
            auto* param = p.parameters.getParameter (DigAudioProcessor::kOutputParamId);
            expect (param != nullptr);
            if (param == nullptr)
                return;
            expectWithinAbsoluteError (p.getOutputDb(), 0.0f, 1.0e-4f);
            expectEquals (param->getName (32), juce::String ("Output"));
            expectEquals (param->getCurrentValueAsText(), juce::String ("0 dB"));
            expectEquals (param->getText (param->convertTo0to1 (-6.5f), 16), juce::String ("-6.5 dB"));
            expectEquals (param->getText (param->convertTo0to1 (6.0f), 16), juce::String ("+6 dB"));
            expectWithinAbsoluteError (param->convertFrom0to1 (param->getValueForText ("-12 dB")), -12.0f, 0.05f);
            expectWithinAbsoluteError (param->convertFrom0to1 (0.5f), -6.0f, 0.1f, u8 ("Mitte ≈ −6 dB"));
        }

        beginTest (u8 ("Laute und leise Platte klingen gleich laut; OUTPUT −6 dB halbiert; Export hat die Angleichung"));
        {
            testing::TempDir tmp;
            dig::exporter::directory = tmp.dir.getChildFile ("Export");
            const auto sineWav = [&tmp] (const juce::String& fileName, float amp)
            {
                const auto f = tmp.file (fileName);
                testing::writeWav (f, 44100.0, 44100 * 8, 2, [amp] (int i, int)
                { return amp * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 997.0 * i / 44100.0); });
                return f;
            };
            const auto loudFile = sineWav ("Laut.wav", 0.4f);     // ≈ −8 LUFS
            const auto quietFile = sineWav ("Leise.wav", 0.05f);  // ≈ −26 LUFS

            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);

            expect (loadInto (p, loudFile));
            auto st = p.getRecordStatus();
            expectWithinAbsoluteError (st.loudnessLufs, -8.0, 0.3, juce::String (st.loudnessLufs));
            expectWithinAbsoluteError (dig::loudness::toDb (st.loudnessGain), -8.0, 0.3);
            const double loud = playRms (p);

            // Export Pad 1: gleicher Pegel wie gespielt (nicht die rohe Datei)
            juce::String error;
            const auto file = p.exportPadWav (0, error);
            expect (file.existsAsFile(), error);
            {
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
                expect (reader != nullptr);
                if (reader != nullptr)
                {
                    juce::AudioBuffer<float> b (2, (int) reader->lengthInSamples);
                    reader->read (&b, 0, b.getNumSamples(), 0, true, true);
                    const double exported = b.getRMSLevel (0, b.getNumSamples() / 4, b.getNumSamples() / 2);
                    expectWithinAbsoluteError (exported / loud, 1.0, 0.03, u8 ("Export = gespielt: ") + juce::String (exported / loud));
                }
            }

            expect (loadInto (p, quietFile));
            st = p.getRecordStatus();
            expectWithinAbsoluteError (st.loudnessLufs, -26.0, 0.3);
            expect (st.loudnessGain > 3.0f, u8 ("leise Platte wird angehoben"));
            const double quiet = playRms (p);
            logMessage (u8 ("    RMS laut ") + juce::String (loud, 4) + u8 (" · leise ") + juce::String (quiet, 4)
                        + u8 (" (roh 0,283 / 0,035)"));
            expectWithinAbsoluteError (20.0 * std::log10 (quiet / loud), 0.0, 0.5, u8 ("gleich laut"));
            expectWithinAbsoluteError (loud, 0.4 / std::sqrt (2.0) * std::pow (10.0, -8.0 / 20.0), 0.01,
                                       u8 ("−16 LUFS ≈ RMS 0,113 beim Sinus"));

            p.parameters.getParameter (DigAudioProcessor::kOutputParamId)
                ->setValueNotifyingHost (p.parameters.getParameter (DigAudioProcessor::kOutputParamId)->convertTo0to1 (-6.0f));
            expectWithinAbsoluteError (p.getOutputDb(), -6.0f, 0.05f);
            const double softer = playRms (p);
            expectWithinAbsoluteError (20.0 * std::log10 (softer / quiet), -6.0, 0.2, u8 ("OUTPUT −6 dB"));
            dig::exporter::directory = juce::File();
        }

        beginTest (u8 ("Fenster: OUTPUT-Knopf im Mischpult, Anzeige „Out -6 dB“, Doppelklick = 0 dB, Tooltip"));
        {
            DigAudioProcessor p;
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            auto& knob = editor->getOutputSlider();
            expect (knob.isVisible() && knob.getWidth() >= 50 && knob.getHeight() >= 50);
            expect (knob.getTooltip().contains ("loudness"), knob.getTooltip());
            expect (! knob.getBounds().intersects (editor->getTiltSlider().getBounds()));
            for (int st = 0; st < dig::kNumStems; ++st)
                expect (! knob.getBounds().intersects (editor->getStemChannel (st).getBounds()), u8 ("neben den Kanälen"));
            expect (editor->getContentPane().getLocalBounds().contains (knob.getBounds()));
            expect (knob.getRight() < editor->getTiltSlider().getX(), u8 ("im Mischpult links von 05 Ton"));

            knob.setValue (-6.0, juce::sendNotificationSync);
            expectWithinAbsoluteError (p.getOutputDb(), -6.0f, 0.05f);
            editor->refreshFromProcessor();
            expectEquals (editor->getOutputText(), juce::String ("-6 dB"));
            expect (knob.isDoubleClickReturnEnabled() && std::abs (knob.getDoubleClickReturnValue()) < 1.0e-4,
                    juce::String (knob.getDoubleClickReturnValue()));

            // Projekt speichern / öffnen behält OUTPUT
            juce::MemoryBlock state;
            p.getStateInformation (state);
            DigAudioProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            expectWithinAbsoluteError (q.getOutputDb(), -6.0f, 0.05f);
        }
    }
};

static LoudnessTests loudnessTests;
static LoudnessPluginTests loudnessPluginTests;
