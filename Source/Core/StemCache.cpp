#include "StemCache.h"
#include "Paths.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace dig
{
    namespace
    {
        constexpr char kMagic[8] = { 'D', 'I', 'G', 'S', 'T', 'E', 'M', '1' };
        // 1 = eine Skala je Stem/Kanal (im Kopf), 2 = Skala je Block wie im Speicher (nach dem Kopf).
        // Version 1 wird weiter gelesen.
        constexpr uint32_t kVersion = 2;
        constexpr const char* kExtension = ".digstems";
        constexpr const char* kTempExtension = ".digstems-tmp";

        struct Header
        {
            char magic[8];
            uint32_t version;
            uint32_t channels;
            int64_t numFrames;
            double sampleRate;
            float scale[kNumStems][2];
        };

        uint64_t mix (uint64_t h, uint64_t v) noexcept
        {
            h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h * 0x100000001b3ull;
        }
    }

    uint64_t audioFingerprint (const AudioData& audio) noexcept
    {
        uint64_t h = 0xcbf29ce484222325ull;
        h = mix (h, (uint64_t) audio.numFrames);
        uint64_t rateBits = 0;
        std::memcpy (&rateBits, &audio.sampleRate, sizeof (rateBits));
        h = mix (h, rateBits);
        h = mix (h, audio.isStereo() ? 2u : 1u);
        for (const auto* ch : { &audio.left, &audio.right })
            for (float v : *ch)
            {
                uint32_t bits = 0;
                std::memcpy (&bits, &v, sizeof (bits));
                h = mix (h, bits);
            }
        return h;
    }

    StemCache::StemCache (juce::File directory, int64_t maxSize) : dir (std::move (directory)), maxBytes (maxSize) {}

    juce::File StemCache::defaultDirectory()
    {
        return dig::paths::caches().getChildFile ("Stems");
    }

    juce::File StemCache::fileFor (uint64_t key) const
    {
        return dir.getChildFile (juce::String::toHexString ((juce::int64) key).paddedLeft ('0', 16) + kExtension);
    }

    std::shared_ptr<StemSet> StemCache::load (uint64_t key, const AudioData& audio) const
    {
        const auto file = fileFor (key);
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return nullptr;
        Header h {};
        const int channels = audio.isStereo() ? 2 : 1;
        if (in.read (&h, (int) sizeof (h)) != (int) sizeof (h) || std::memcmp (h.magic, kMagic, sizeof (kMagic)) != 0
            || (h.version != 1 && h.version != kVersion) || (int) h.channels != channels || h.numFrames != audio.numFrames
            || std::abs (h.sampleRate - audio.sampleRate) > 1.0e-9 || h.numFrames <= 0)
            return nullptr;
        const auto blocks = StemAudio::numScaleBlocks (h.numFrames);
        const auto scaleBytes = h.version == 1 ? 0 : (juce::int64) kNumStems * channels * blocks * (juce::int64) sizeof (float);
        const auto expected = (juce::int64) sizeof (h) + scaleBytes
                              + (juce::int64) kNumStems * channels * h.numFrames * (juce::int64) sizeof (int16_t);
        if (file.getSize() != expected)
            return nullptr;

        // Im Speicher wie in der Datei: 16 bit + Skalen – direkt einlesen
        auto set = std::make_shared<StemSet>();
        for (auto& a : set->stems)
            a.allocate (audio.sampleRate, audio.numFrames, channels == 2);
        for (int st = 0; st < kNumStems; ++st)
            for (int c = 0; c < channels; ++c)
            {
                auto& scales = c == 0 ? set->stems[(size_t) st].leftScale : set->stems[(size_t) st].rightScale;
                if (h.version == 1)
                    std::fill (scales.begin(), scales.end(), h.scale[st][c]);
                else if (in.read (scales.data(), (int) (blocks * (int64_t) sizeof (float))) != (int) (blocks * (int64_t) sizeof (float)))
                    return nullptr;
                for (float v : scales)
                    if (! (std::isfinite (v) && v >= 0.0f))
                        return nullptr;
            }
        for (int st = 0; st < kNumStems; ++st)
        {
            auto& a = set->stems[(size_t) st];
            for (int c = 0; c < channels; ++c)
            {
                auto& data = c == 0 ? a.left : a.right;
                constexpr int64_t kChunk = 1 << 16;
                for (int64_t done = 0; done < h.numFrames;)
                {
                    const auto n = (int) std::min<int64_t> (kChunk, h.numFrames - done);
                    if (in.read (data.data() + done, n * (int) sizeof (int16_t)) != n * (int) sizeof (int16_t))
                        return nullptr;
                    done += n;
                }
            }
        }
        set->mixPower = mixPowerOf (audio);   // steht nicht in der Datei, aus der Platte
        file.setLastModificationTime (juce::Time::getCurrentTime());   // benutzt -> bleibt länger
        return set;
    }

    bool StemCache::store (uint64_t key, const StemSet& set) const
    {
        const auto& first = set.stems[0];
        if (first.numFrames <= 0 || ! set.isComplete() || ! dir.createDirectory())
            return false;
        const int channels = first.isStereo() ? 2 : 1;
        Header h {};
        std::memcpy (h.magic, kMagic, sizeof (kMagic));
        h.version = kVersion;
        h.channels = (uint32_t) channels;
        h.numFrames = first.numFrames;
        h.sampleRate = first.sampleRate;
        for (int st = 0; st < kNumStems; ++st)
        {
            const auto& a = set.stems[(size_t) st];
            const auto blocks = (size_t) StemAudio::numScaleBlocks (a.numFrames);
            if (a.numFrames != first.numFrames || (a.isStereo() ? 2 : 1) != channels
                || (int64_t) a.left.size() != a.numFrames || a.leftScale.size() != blocks
                || (a.isStereo() && ((int64_t) a.right.size() != a.numFrames || a.rightScale.size() != blocks)))
                return false;
        }

        const auto target = fileFor (key);
        // eindeutiger Temp-Name (zwei CrateCat-Instanzen können dieselbe Platte gleichzeitig speichern) und bei
        // Fehler (Platte voll) wieder weg – sonst blieben ~130 MB liegen, die trim() nie sieht
        const auto temp = target.getSiblingFile (target.getFileNameWithoutExtension() + "-" + juce::Uuid().toString() + kTempExtension);
        struct RemoveOnFail
        {
            const juce::File& f;
            bool keep = false;
            ~RemoveOnFail() { if (! keep) f.deleteFile(); }
        } guard { temp };
        {
            juce::FileOutputStream out (temp);
            if (! out.openedOk() || ! out.write (&h, sizeof (h)))
                return false;
            for (int st = 0; st < kNumStems; ++st)   // Skalen je Block (Version 2), dann die Samples – wie im Speicher
                for (int c = 0; c < channels; ++c)
                {
                    const auto& scales = c == 0 ? set.stems[(size_t) st].leftScale : set.stems[(size_t) st].rightScale;
                    if (! out.write (scales.data(), scales.size() * sizeof (float)))
                        return false;
                }
            for (int st = 0; st < kNumStems; ++st)
                for (int c = 0; c < channels; ++c)
                {
                    const auto& data = c == 0 ? set.stems[(size_t) st].left : set.stems[(size_t) st].right;
                    if (! out.write (data.data(), (size_t) h.numFrames * sizeof (int16_t)))
                        return false;
                }
            out.flush();
            if (out.getStatus().failed())
                return false;
        }
        if (! temp.moveFileTo (target))
            return false;
        guard.keep = true;
        trim();
        return target.existsAsFile();
    }

    int64_t StemCache::totalBytes() const
    {
        int64_t total = 0;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, juce::String ("*") + kExtension))
            total += f.getSize();
        return total;
    }

    void StemCache::trim() const
    {
        // Reste abgebrochener Schreibvorgänge (Absturz, Platte voll) – älter als eine Stunde, also sicher
        // nicht mehr in Arbeit
        const auto staleBefore = juce::Time::getCurrentTime() - juce::RelativeTime::hours (1.0);
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, juce::String ("*") + kTempExtension + ";*.tmp"))
            if (f.getLastModificationTime() < staleBefore)
                f.deleteFile();
        auto files = dir.findChildFiles (juce::File::findFiles, false, juce::String ("*") + kExtension);
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
        {
            return a.getLastModificationTime() < b.getLastModificationTime();
        });
        int64_t total = 0;
        for (const auto& f : files)
            total += f.getSize();
        for (const auto& f : files)
        {
            if (total <= maxBytes)
                break;
            total -= f.getSize();
            f.deleteFile();   // nur unsere eigenen Cache-Dateien (*.digstems)
        }
    }
}
