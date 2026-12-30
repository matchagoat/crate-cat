#include "PeakMap.h"

#include <algorithm>
#include <cmath>

namespace dig
{
    PeakMap PeakMap::build (const AudioData& audio, int fpb)
    {
        PeakMap map;
        map.framesPerBucket = std::max (1, fpb);
        map.numFrames = audio.numFrames;
        if (audio.numFrames <= 0 || audio.left.size() < (size_t) audio.numFrames)
            return map;

        const bool stereo = audio.isStereo() && audio.right.size() >= (size_t) audio.numFrames;
        const int64_t numBuckets = (audio.numFrames + map.framesPerBucket - 1) / map.framesPerBucket;
        map.buckets.resize ((size_t) numBuckets);

        for (int64_t b = 0; b < numBuckets; ++b)
        {
            const int64_t start = b * map.framesPerBucket;
            const int64_t end = std::min (audio.numFrames, start + map.framesPerBucket);
            float lo = audio.left[(size_t) start];
            float hi = lo;

            for (int64_t i = start; i < end; ++i)
            {
                const float l = audio.left[(size_t) i];
                lo = std::min (lo, l);
                hi = std::max (hi, l);
                if (stereo)
                {
                    const float r = audio.right[(size_t) i];
                    lo = std::min (lo, r);
                    hi = std::max (hi, r);
                }
            }

            map.buckets[(size_t) b] = { lo, hi };
            map.overallPeak = std::max (map.overallPeak, std::max (std::abs (lo), std::abs (hi)));
        }
        return map;
    }

    std::vector<PeakMap::MinMax> PeakMap::columns (int64_t startFrame, int64_t endFrame, int numColumns) const
    {
        std::vector<MinMax> out;
        if (numColumns <= 0 || endFrame <= startFrame)
            return out;

        out.resize ((size_t) numColumns);
        if (buckets.empty())
            return out;

        const double span = (double) (endFrame - startFrame);
        const auto numBuckets = (int64_t) buckets.size();

        for (int c = 0; c < numColumns; ++c)
        {
            const auto a = startFrame + (int64_t) std::floor (span * c / numColumns);
            const auto b = startFrame + (int64_t) std::floor (span * (c + 1) / numColumns);

            // Spalte komplett außerhalb der Datei -> Stille
            if (b <= 0 || a >= numFrames)
                continue;

            auto firstBucket = std::max<int64_t> (0, a / framesPerBucket);
            auto lastBucket = std::min<int64_t> (numBuckets, (std::max (b, a + 1) + framesPerBucket - 1) / framesPerBucket);
            lastBucket = std::max (lastBucket, firstBucket + 1);   // stark hineingezoomt: mindestens ein Block

            MinMax m = buckets[(size_t) firstBucket];
            for (auto k = firstBucket + 1; k < lastBucket; ++k)
            {
                m.min = std::min (m.min, buckets[(size_t) k].min);
                m.max = std::max (m.max, buckets[(size_t) k].max);
            }
            out[(size_t) c] = m;
        }
        return out;
    }
}
