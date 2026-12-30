#include "ChopPicker.h"
#include "DrumShare.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace dig
{
    namespace
    {
        // Eigener kleiner Zufallsgenerator: liefert auf jedem System dieselbe Folge (std-Verteilungen nicht).
        struct XorShift32
        {
            uint32_t state;
            explicit XorShift32 (uint32_t seed) : state (seed != 0 ? seed : 0x9E3779B9u) { next(); next(); }
            uint32_t next() noexcept
            {
                state ^= state << 13;
                state ^= state >> 17;
                state ^= state << 5;
                return state;
            }
            int below (int n) noexcept { return n > 0 ? (int) (next() % (uint32_t) n) : 0; }
        };

        int randomLength (XorShift32& rng)
        {
            // 1 bar : 2 bars : 4 bars = 2 : 3 : 2
            const int r = rng.below (7);
            return r < 2 ? 1 : (r < 5 ? 2 : 4);
        }

        constexpr double kMinChopSeconds = 0.25;

        bool overlaps (const ChopRegion& a, const ChopRegion& b) noexcept
        {
            return a.start < b.end() && b.start < a.end();
        }

        int barIndexOf (const BarGrid& grid, int64_t frame)
        {
            const auto it = std::lower_bound (grid.starts.begin(), grid.starts.end(), frame);
            return (it != grid.starts.end() && *it == frame) ? (int) (it - grid.starts.begin()) : -1;
        }

        ChopRegion barChop (const BarGrid& grid, int startBar, int len)
        {
            ChopRegion c;
            c.start = grid.starts[(size_t) startBar];
            c.length = grid.starts[(size_t) (startBar + len)] - c.start;
            c.bars = len;
            return c;
        }

        bool rangeUsable (const BarGrid& grid, int s, int len)
        {
            return grid.usable[(size_t) s] && grid.usable[(size_t) (s + len - 1)];
        }

        // Drum-Break-Kandidaten mit Bewertung (mittlerer Schlagzeug-Anteil), bester zuerst.
        std::vector<std::pair<int, float>> scoredDrumCandidates (const BarGrid& grid, int len)
        {
            std::vector<std::pair<int, float>> result;
            const int numBars = grid.numBars();
            if (len < 1 || (int) grid.drumShare.size() != numBars || (int) grid.drumEnergy.size() != numBars)
                return result;

            std::vector<float> energies;
            for (int b = 0; b < numBars; ++b)
                if (grid.usable[(size_t) b])
                    energies.push_back (grid.drumEnergy[(size_t) b]);
            if (energies.empty())
                return result;
            std::nth_element (energies.begin(), energies.begin() + (ptrdiff_t) energies.size() / 2, energies.end());
            const float minEnergy = 0.3f * energies[energies.size() / 2];   // Break muss kräftig sein, nicht nur leise

            for (int s = 0; s + len <= numBars; ++s)
            {
                bool ok = true;
                float share = 0.0f, energy = 0.0f;
                for (int b = s; b < s + len && ok; ++b)
                {
                    ok = grid.usable[(size_t) b];
                    share += grid.drumShare[(size_t) b];
                    energy += grid.drumEnergy[(size_t) b];
                }
                if (ok && energy / (float) len >= minEnergy)
                    result.emplace_back (s, share / (float) len);
            }
            std::stable_sort (result.begin(), result.end(),
                              [] (const auto& a, const auto& b) { return a.second > b.second; });
            return result;
        }

        // Die Spitzengruppe für Pad 6: höchstens 0,1 schlechter als der beste Takt, mindestens 3, höchstens 8 Stellen.
        std::vector<int> drumGroup (const BarGrid& grid, int len)
        {
            const auto scored = scoredDrumCandidates (grid, len);
            std::vector<int> group;
            for (size_t i = 0; i < scored.size() && group.size() < 8; ++i)
                if (group.size() < 3 || scored[i].second >= scored[0].second - 0.1f)
                    group.push_back (scored[i].first);
            return group;
        }

        // Ohne Tempo: 7 gleich lange Stücke, die Lage gewürfelt (seed == 0 -> lückenlos).
        ChopSet pickTimeChops (const BarGrid& grid, uint32_t seed)
        {
            auto chops = makeEqualChops (grid.numFrames);
            if (seed == 0 || grid.numFrames <= 0)
                return chops;
            XorShift32 rng (seed);
            const int64_t len = grid.numFrames / kNumPads;
            for (auto& c : chops)
            {
                c.length = len;
                c.start = (int64_t) (rng.next() % (uint32_t) std::max<int64_t> (1, grid.numFrames - len + 1));
            }
            std::sort (chops.begin(), chops.end(), [] (const ChopRegion& a, const ChopRegion& b) { return a.start < b.start; });
            return chops;
        }
    }

    uint32_t contentSeed (const AudioData& audio)
    {
        uint32_t h = 2166136261u;   // FNV-1a
        const auto mix = [&h] (uint32_t v) { for (int i = 0; i < 4; ++i) { h ^= (v >> (8 * i)) & 0xFFu; h *= 16777619u; } };
        mix ((uint32_t) audio.numFrames);
        mix ((uint32_t) (audio.numFrames >> 32));
        const int64_t step = std::max<int64_t> (1, audio.numFrames / 997);
        for (int64_t i = 0; i < audio.numFrames && (size_t) i < audio.left.size(); i += step)
            mix ((uint32_t) (int32_t) std::lround (audio.left[(size_t) i] * 32767.0f));
        return h;
    }

    std::vector<int> drumBreakCandidates (const BarGrid& grid, int len)
    {
        std::vector<int> starts;
        for (const auto& c : scoredDrumCandidates (grid, len))
            starts.push_back (c.first);
        return starts;
    }

    BarGrid makeBarGrid (const AudioData& audio, const TempoResult& tempo, const std::function<bool()>& shouldCancel)
    {
        BarGrid grid;
        grid.numFrames = audio.numFrames;
        grid.sampleRate = audio.sampleRate;
        if (! tempo.isValid())
            return grid;

        const auto bars = tempo.barStarts();
        if (bars.size() < 3)
            return grid;
        grid.starts = bars;

        const int numBars = (int) bars.size() - 1;
        std::vector<double> rms ((size_t) numBars, 0.0);
        for (int i = 0; i < numBars; ++i)
        {
            double sum = 0.0;
            int64_t count = 0;
            for (int64_t f = bars[(size_t) i]; f < bars[(size_t) i + 1] && f < audio.numFrames; f += 4)
            {
                const float l = audio.left[(size_t) f];
                const float r = audio.isStereo() ? audio.right[(size_t) f] : l;
                sum += 0.5 * ((double) l * l + (double) r * r);
                ++count;
            }
            rms[(size_t) i] = count > 0 ? std::sqrt (sum / (double) count) : 0.0;
        }
        auto sorted = rms;
        std::nth_element (sorted.begin(), sorted.begin() + numBars / 2, sorted.end());
        const double median = sorted[(size_t) numBars / 2];
        grid.usable.resize ((size_t) numBars);
        for (int i = 0; i < numBars; ++i)
            grid.usable[(size_t) i] = rms[(size_t) i] > 1.0e-4 && rms[(size_t) i] >= 0.2 * median;

        auto drums = measureDrumShare (audio, grid.starts, shouldCancel);
        if (drums.share.size() == (size_t) numBars)
        {
            grid.drumShare = std::move (drums.share);
            grid.drumEnergy = std::move (drums.energy);
        }
        return grid;
    }

    ChopSet pickBarChops (const AudioData& audio, const TempoResult& tempo, uint32_t seed)
    {
        return pickBarChops (makeBarGrid (audio, tempo), seed, true);
    }

    ChopSet pickBarChops (const BarGrid& grid, uint32_t seed, bool firstPadAtStart)
    {
        if (! grid.hasBars())
            return pickTimeChops (grid, firstPadAtStart ? 0u : seed);

        const int numBars = grid.numBars();
        XorShift32 rng (seed);
        ChopSet chops {};
        std::array<bool, kNumPads> placed {};

        const auto clashes = [&] (const ChopRegion& c)
        {
            for (int p = 0; p < kNumPads; ++p)
                if (placed[(size_t) p] && overlaps (c, chops[(size_t) p]))
                    return true;
            return false;
        };

        // Aus Startakten wählen; Stellen ohne Überlappung bevorzugt. random = false -> die erste (beste) Stelle.
        const auto chooseFrom = [&] (const std::vector<int>& starts, int len, bool random) -> std::optional<ChopRegion>
        {
            std::vector<int> free;
            for (int st : starts)
                if (! clashes (barChop (grid, st, len)))
                    free.push_back (st);
            const auto& pool = ! free.empty() ? free : starts;
            if (pool.empty())
                return std::nullopt;
            const int st = random ? pool[(size_t) rng.below ((int) pool.size())] : pool.front();
            return barChop (grid, st, len);
        };

        // Eine freie Stelle im Bereich [r0, r1) suchen; sonst kürzer; sonst irgendwo in der Platte;
        // erst wenn es nirgends frei ist, darf der Chop über einem anderen Pad liegen.
        const auto place = [&] (int pad, int wantLen, int r0, int r1)
        {
            for (int strict = 1; strict >= 0; --strict)
            {
                for (int pass = 0; pass < 2; ++pass)
                {
                    const int lo = pass == 0 ? std::max (0, r0) : 0;
                    const int hi = pass == 0 ? std::min (r1, numBars) : numBars;
                    for (int len = std::min (wantLen, numBars); len >= 1; len /= 2)
                    {
                        std::vector<int> candidates;
                        for (int st = lo; st + len <= hi; ++st)
                            if (rangeUsable (grid, st, len) && (strict == 0 || ! clashes (barChop (grid, st, len))))
                                candidates.push_back (st);
                        if (! candidates.empty())
                        {
                            chops[(size_t) pad] = barChop (grid, candidates[(size_t) rng.below ((int) candidates.size())], len);
                            placed[(size_t) pad] = true;
                            return;
                        }
                    }
                }
            }
            chops[(size_t) pad] = barChop (grid, 0, std::max (1, std::min (wantLen, numBars)));
            placed[(size_t) pad] = true;
        };

        int restStart = 0;
        int firstLoopPad = 0;
        if (firstPadAtStart)
        {
            // Pad 1: Loop ab dem ersten hörbaren Takt
            int first = 0;
            while (first < numBars && ! grid.usable[(size_t) first])
                ++first;
            if (first >= numBars)
                first = 0;
            const int firstLen = std::max (1, std::min (4, numBars - first));
            chops[0] = barChop (grid, first, firstLen);
            placed[0] = true;
            restStart = first + firstLen;
            firstLoopPad = 1;
        }

        // Pad 6: Drum-Break (beim Laden der beste Takt, bei PICK einer aus der Spitzengruppe)
        if (const auto c = chooseFrom (drumGroup (grid, 1), 1, ! firstPadAtStart))
        {
            chops[(size_t) kDrumPad] = *c;
            placed[(size_t) kDrumPad] = true;
        }
        else
        {
            place (kDrumPad, 1, 0, numBars);   // keine Schlagzeug-Messung: irgendein hörbarer Takt
        }

        // Pad 7: Wild Card irgendwo in der Platte
        place (kWildPad, randomLength (rng), 0, numBars);

        // Loop-Pads: Rest der Platte in gleiche Bereiche, je Pad einer (von vorn nach hinten)
        const int regions = kDrumPad - firstLoopPad;
        const int restBars = numBars - restStart;
        for (int pad = firstLoopPad; pad < kDrumPad; ++pad)
        {
            const int k = pad - firstLoopPad;
            const int r0 = restStart + (restBars * k) / regions;
            const int r1 = restStart + (restBars * (k + 1)) / regions;
            place (pad, randomLength (rng), r0, r1);
        }
        return chops;
    }

    ChopRegion pickAnotherChop (const BarGrid& grid, const ChopSet& current, int pad, const ChopRegion& avoid, uint32_t seed)
    {
        const auto& mine = current[(size_t) pad];
        XorShift32 rng (seed);

        // Kandidaten sammeln; erst ohne Überlappung mit anderen Pads, dann mit.
        std::vector<ChopRegion> free, any;
        const auto consider = [&] (const ChopRegion& c)
        {
            if (c.start == mine.start || c.start == avoid.start)
                return;
            any.push_back (c);
            bool clash = false;
            for (int p = 0; p < kNumPads; ++p)
                if (p != pad && overlaps (c, current[(size_t) p]))
                    clash = true;
            if (! clash)
                free.push_back (c);
        };

        if (grid.hasBars() && mine.bars > 0)
        {
            const int len = std::min (mine.bars, grid.numBars());
            // Pad 6 bleibt ein Drum-Break: nur Stellen aus der Spitzengruppe (gibt es dort nichts Neues -> überall)
            if (pad == kDrumPad)
                for (int s : drumGroup (grid, len))
                    consider (barChop (grid, s, len));
            if (any.empty())
                for (int s = 0; s + len <= grid.numBars(); ++s)
                    if (rangeUsable (grid, s, len))
                        consider (barChop (grid, s, len));
        }
        else if (mine.length > 0 && mine.length <= grid.numFrames)
        {
            // Ohne Tempo: Raster in halben Chop-Längen
            const int64_t step = std::max<int64_t> (1, mine.length / 2);
            for (int64_t s = 0; s + mine.length <= grid.numFrames; s += step)
                consider ({ s, mine.length, 0 });
        }

        const auto& pool = ! free.empty() ? free : any;
        if (pool.empty())
            return mine;
        return pool[(size_t) rng.below ((int) pool.size())];
    }

    bool halveChop (const BarGrid& grid, ChopRegion& chop)
    {
        if (chop.bars > 0)
        {
            const int startBar = barIndexOf (grid, chop.start);
            if (chop.bars < 2)
                return false;
            if (startBar < 0)
            {
                // von Hand verschoben (Start zwischen den Takten): Länge anteilig
                chop.length = chop.length * (chop.bars / 2) / chop.bars;
                chop.bars /= 2;
                return true;
            }
            chop = barChop (grid, startBar, chop.bars / 2);
            return true;
        }
        const auto minLen = (int64_t) (kMinChopSeconds * grid.sampleRate);
        if (chop.length / 2 < minLen)
            return false;
        chop.length /= 2;
        return true;
    }

    ChopRegion moveChop (const BarGrid& grid, const std::vector<int64_t>& beats, const ChopRegion& chop, int64_t wantedStart)
    {
        if (chop.length <= 0 || grid.numFrames <= 0)
            return chop;
        const int64_t maxStart = std::max<int64_t> (0, grid.numFrames - chop.length);
        int64_t start = std::clamp<int64_t> (wantedStart, 0, maxStart);
        // nächster Beat, der den Chop noch ganz in die Datei passen lässt
        int64_t best = -1;
        for (const auto b : beats)
            if (b >= 0 && b <= maxStart && (best < 0 || std::llabs (b - wantedStart) < std::llabs (best - wantedStart)))
                best = b;
        if (best >= 0)
            start = best;

        ChopRegion moved = chop;
        moved.start = start;
        if (chop.bars > 0)
            if (const int bar = barIndexOf (grid, start); bar >= 0 && bar + chop.bars <= grid.numBars())
                moved = barChop (grid, bar, chop.bars);
        return moved;
    }

    bool doubleChop (const BarGrid& grid, ChopRegion& chop)
    {
        if (chop.bars > 0)
        {
            int startBar = barIndexOf (grid, chop.start);
            const int len = chop.bars * 2;
            if (len > kMaxChopBars || len > grid.numBars())
                return false;
            if (startBar < 0)
            {
                // von Hand verschoben: Länge verdoppeln, passt es nicht bis zum Ende, rückt der Start nach vorn
                const int64_t newLength = chop.length * 2;
                if (newLength > grid.numFrames)
                    return false;
                chop.start = std::min (chop.start, grid.numFrames - newLength);
                chop.length = newLength;
                chop.bars = len;
                return true;
            }
            startBar = std::min (startBar, grid.numBars() - len);   // passt nicht bis zum Ende -> Start nach vorn
            chop = barChop (grid, startBar, len);
            return true;
        }
        const int64_t len = chop.length * 2;
        if (chop.length <= 0 || len > grid.numFrames)
            return false;
        chop.start = std::min (chop.start, grid.numFrames - len);
        chop.length = len;
        return true;
    }
}
