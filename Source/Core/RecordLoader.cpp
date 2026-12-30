#include "RecordLoader.h"
#include "Resampler.h"

#include <algorithm>
#include <array>
#include <new>
#include <vector>

namespace dig
{
    std::unique_ptr<Record> loadRecord (const juce::File& file,
                                        juce::AudioFormatManager& formats,
                                        juce::String& errorMessage,
                                        const LoadLimits& limits,
                                        const std::function<bool()>& shouldCancel)
    {
        errorMessage.clear();

        if (! file.existsAsFile())
        {
            errorMessage = juce::String::fromUTF8 ("File not found");
            return nullptr;
        }

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr)
        {
            errorMessage = juce::String::fromUTF8 ("File format not supported");
            return nullptr;
        }

        const double sampleRate = reader->sampleRate;
        const juce::int64 numFrames = reader->lengthInSamples;
        const int numChannels = juce::jmin (2, (int) reader->numChannels);

        if (! isUsableSampleRate (sampleRate) || numChannels <= 0 || numFrames <= 0)
        {
            errorMessage = juce::String::fromUTF8 ("File contains no audio");
            return nullptr;
        }

        const double seconds = (double) numFrames / sampleRate;
        if (seconds < limits.minSeconds)
        {
            errorMessage = juce::String::fromUTF8 ("File is too short");
            return nullptr;
        }
        if (seconds > limits.maxSeconds)
        {
            errorMessage = juce::String::fromUTF8 ("File is too long (max. ")
                           + juce::String (juce::roundToInt (limits.maxSeconds / 60.0)) + " min)";
            return nullptr;
        }

        // Über 48 kHz: beim Lesen blockweise auf 48 kHz umrechnen – halber Speicher bei 96 kHz, und der
        // Player liest nie schneller als die Datei-Rate erlaubt (kein Aliasing). Das Original liegt nie ganz im Speicher.
        const RateConverter converter (sampleRate, sampleRate > kMaxRecordSampleRate ? kMaxRecordSampleRate : sampleRate);
        auto record = std::make_unique<Record>();
        auto& audio = record->audio;
        audio.sampleRate = converter.isIdentity() ? sampleRate : converter.toRate();
        audio.numFrames = converter.outputLength (numFrames);
        record->fileSampleRate = sampleRate;
        record->fileNumFrames = numFrames;

        constexpr int kChunk = 1 << 16;
        std::array<std::vector<float>, 2> window;   // nur beim Umrechnen: noch benötigte Eingangs-Samples
        try
        {
            audio.left.assign ((size_t) audio.numFrames, 0.0f);
            if (numChannels == 2)
                audio.right.assign ((size_t) audio.numFrames, 0.0f);
            if (! converter.isIdentity())
                for (int c = 0; c < numChannels; ++c)
                    window[(size_t) c].reserve ((size_t) (kChunk + converter.numTaps() + 16));
        }
        catch (const std::bad_alloc&)
        {
            errorMessage = juce::String::fromUTF8 ("Not enough memory for this file");
            return nullptr;
        }

        int64_t windowStart = 0, written = 0;
        for (juce::int64 pos = 0; pos < numFrames; pos += kChunk)
        {
            if (shouldCancel && shouldCancel())
            {
                errorMessage = juce::String::fromUTF8 ("Loading cancelled");
                return nullptr;
            }

            const int n = (int) juce::jmin ((juce::int64) kChunk, numFrames - pos);
            float* dest[2] = { nullptr, nullptr };
            if (converter.isIdentity())
            {
                dest[0] = audio.left.data() + pos;
                dest[1] = numChannels == 2 ? audio.right.data() + pos : nullptr;
            }
            else
                for (int c = 0; c < numChannels; ++c)
                {
                    auto& w = window[(size_t) c];
                    const auto old = w.size();
                    w.resize (old + (size_t) n);
                    dest[c] = w.data() + old;
                }

            if (! reader->read (dest, numChannels, pos, n))
            {
                errorMessage = juce::String::fromUTF8 ("Could not read the file (damaged?)");
                return nullptr;
            }

            if (! converter.isIdentity())
            {
                const int64_t available = pos + n;
                const int64_t outTo = available >= numFrames ? audio.numFrames
                                                             : std::min (audio.numFrames, converter.outputsCoveredBy (available));
                const auto windowLength = (int64_t) window[0].size();
                for (int c = 0; c < numChannels; ++c)
                    converter.process (window[(size_t) c].data(), windowStart, windowLength, numFrames,
                                       (c == 0 ? audio.left : audio.right).data() + written, written, outTo);
                written = std::max (written, outTo);
                // Was keine künftige Ausgabe mehr braucht, vorn wegwerfen
                const int64_t keepFrom = std::clamp<int64_t> (converter.firstInput (written), windowStart, available);
                for (int c = 0; c < numChannels; ++c)
                {
                    auto& w = window[(size_t) c];
                    w.erase (w.begin(), w.begin() + (keepFrom - windowStart));
                }
                windowStart = keepFrom;
            }
        }

        record->chops = makeEqualChops (audio.numFrames);
        return record;
    }


    bool canOpenAudio (const juce::File& file, juce::AudioFormatManager& formats)
    {
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        return reader != nullptr && reader->lengthInSamples > 0;
    }
}
