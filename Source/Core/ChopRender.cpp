#include "ChopRender.h"
#include "SamplePlayer.h"
#include "TiltEq.h"

#include <algorithm>
#include <cmath>

namespace dig
{
    int64_t chopLoopSamples (const Record& record, const ChopRegion& chop, const ChopRenderSettings& s) noexcept
    {
        if (chop.length <= 0 || s.sampleRate <= 0.0 || record.audio.sampleRate <= 0.0)
            return 0;
        // wie im SamplePlayer: Datei-Frames je Ausgabe-Sample = (Datei-Rate / DAW-Rate) · TAPE · SYNC (beide begrenzt)
        const double outSpeed = record.audio.sampleRate / s.sampleRate * std::clamp (s.varispeed, 0.25, 4.0)
                                * std::clamp (s.timeRatio, 0.25, 4.0);
        return std::max<int64_t> (1, std::llround ((double) chop.length / outSpeed));
    }

    AudioData renderChopLoop (const Record& record, const ChopSet& chops, int pad, const StemSet* stems,
                              const ChopRenderSettings& s, const RenderAbort& shouldAbort)
    {
        AudioData out;
        out.sampleRate = s.sampleRate;
        if (pad < 0 || pad >= kNumPads)
            return out;
        const int64_t loop = chopLoopSamples (record, chops[(size_t) pad], s);
        if (loop <= 0)
            return out;

        SamplePlayer player;
        player.prepare (s.sampleRate);
        player.setRecord (&record);
        player.setChops (chops);
        player.setStems (stems);
        player.setStemMix (s.audible);
        player.setMode (PlayMode::loop, true);   // gehalten: läuft und läuft
        player.setVarispeed (s.varispeed);
        player.setTranspose (s.transpose);
        player.setTimeRatio (s.timeRatio);

        TiltEq tilt;
        tilt.setTilt (s.tilt);
        tilt.prepare (s.sampleRate);   // nach setTilt: startet direkt auf dem Wert (kein Gleiten)

        out.numFrames = loop;
        out.left.assign ((size_t) loop, 0.0f);
        out.right.assign ((size_t) loop, 0.0f);

        constexpr int kBlock = 512;
        std::vector<float> l ((size_t) kBlock), r ((size_t) kBlock);
        float* channels[2] = { l.data(), r.data() };
        player.padDown (pad);
        for (int64_t done = 0; done < 2 * loop; done += kBlock)
        {
            if (shouldAbort && shouldAbort())
                return AudioData { s.sampleRate, 0, {}, {} };
            const int n = (int) std::min<int64_t> (kBlock, 2 * loop - done);
            std::fill (l.begin(), l.end(), 0.0f);
            std::fill (r.begin(), r.end(), 0.0f);
            player.render (channels, 2, 0, n);
            tilt.process (channels, 2, 0, n);
            for (int i = 0; i < n; ++i)
            {
                l[(size_t) i] *= s.gain;
                r[(size_t) i] *= s.gain;
            }
            // zweiter Durchlauf -> Ergebnis
            for (int i = 0; i < n; ++i)
            {
                const int64_t at = done + i - loop;
                if (at >= 0)
                {
                    out.left[(size_t) at] = l[(size_t) i];
                    out.right[(size_t) at] = r[(size_t) i];
                }
            }
        }
        return out;
    }
}
