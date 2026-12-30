#include "RecordInfo.h"

#include <algorithm>
#include <cmath>

namespace dig
{
namespace
{
    juce::String u8 (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

    juce::var stringList (const std::vector<std::string>& list)
    {
        juce::Array<juce::var> a;
        for (const auto& s : list)
            a.add (u8 (s));
        return a;
    }

    std::vector<std::string> readList (const juce::var& v)
    {
        std::vector<std::string> out;
        if (const auto* a = v.getArray())
            for (const auto& s : *a)
                if (s.isString() && s.toString().isNotEmpty())
                    out.push_back (s.toString().toStdString());
        return out;
    }
}

juce::String RecordInfo::headline() const
{
    const auto a = u8 (artist).trim(), t = u8 (title).trim();
    if (a.isEmpty())
        return t;
    if (t.isEmpty())
        return a;
    return a + juce::String::fromUTF8 (" – ") + t;
}

juce::String RecordInfo::details() const
{
    juce::StringArray parts;
    if (year > 0)
        parts.add (juce::String (year));
    if (! country.empty())
        parts.add (u8 (country));
    if (! styles.empty())
        parts.add (u8 (styles.front()));
    else if (! genres.empty())
        parts.add (u8 (genres.front()));
    return parts.joinIntoString (juce::String::fromUTF8 (" · "));
}

RecordInfo infoFromRelease (const discogs::Release& r)
{
    RecordInfo info;
    info.discogsId = r.id;
    info.artist = r.artist;
    info.title = r.title;
    info.country = r.country;
    info.webUrl = r.webUrl;
    info.coverUrl = r.coverUrl;
    info.year = r.year;
    info.genres = r.genres;
    info.styles = r.styles;
    info.videoTitle = r.chosen.title;
    return info;
}

juce::String toJson (const RecordInfo& info)
{
    auto obj = std::make_unique<juce::DynamicObject>();
    obj->setProperty ("discogsId", (juce::int64) info.discogsId);
    obj->setProperty ("artist", u8 (info.artist));
    obj->setProperty ("title", u8 (info.title));
    obj->setProperty ("year", info.year);
    obj->setProperty ("country", u8 (info.country));
    obj->setProperty ("genres", stringList (info.genres));
    obj->setProperty ("styles", stringList (info.styles));
    obj->setProperty ("url", u8 (info.webUrl));
    obj->setProperty ("coverUrl", u8 (info.coverUrl));
    obj->setProperty ("video", u8 (info.videoTitle));
    if (info.hasCover)
    {
        juce::String cells;
        cells.preallocateBytes ((size_t) info.cover.size() + 1);
        for (const auto c : info.cover)
            cells << juce::String::charToString ((juce::juce_wchar) ('0' + std::min<int> (c, kCoverLevels - 1)));
        obj->setProperty ("cover", cells);
    }
    return juce::JSON::toString (juce::var (obj.release()));
}

bool fromJson (const juce::String& json, RecordInfo& out)
{
    const auto v = juce::JSON::parse (json);
    if (! v.isObject())
        return false;
    RecordInfo info;
    info.discogsId = (int64_t) (juce::int64) v.getProperty ("discogsId", 0);
    info.artist = v.getProperty ("artist", {}).toString().toStdString();
    info.title = v.getProperty ("title", {}).toString().toStdString();
    info.year = (int) v.getProperty ("year", 0);
    info.country = v.getProperty ("country", {}).toString().toStdString();
    info.genres = readList (v.getProperty ("genres", {}));
    info.styles = readList (v.getProperty ("styles", {}));
    info.webUrl = v.getProperty ("url", {}).toString().toStdString();
    info.coverUrl = v.getProperty ("coverUrl", {}).toString().toStdString();
    info.videoTitle = v.getProperty ("video", {}).toString().toStdString();
    if (info.artist.empty() && info.title.empty())
        return false;

    // Cover nur übernehmen, wenn es vollständig und gültig ist
    const auto cells = v.getProperty ("cover", {}).toString();
    if (cells.length() == (int) info.cover.size())
    {
        bool ok = true;
        for (int i = 0; i < cells.length() && ok; ++i)
        {
            const int c = (int) cells[i] - '0';
            ok = c >= 0 && c < kCoverLevels;
            if (ok)
                info.cover[(size_t) i] = (uint8_t) c;
        }
        info.hasCover = ok;
        if (! ok)
            info.cover = {};
    }
    out = std::move (info);
    return true;
}

juce::File recordInfoFileFor (const juce::File& audioFile)
{
    return audioFile.getSiblingFile (kRecordInfoFileName);
}

bool writeRecordInfo (const juce::File& audioFile, const RecordInfo& info)
{
    const auto target = recordInfoFileFor (audioFile);
    // Erst daneben schreiben, dann tauschen: nie eine halbe Datei
    juce::TemporaryFile temp (target);
    if (! temp.getFile().replaceWithText (toJson (info), false, false, "\n"))
        return false;
    return temp.overwriteTargetFileWithTemporary();
}

std::optional<RecordInfo> readRecordInfo (const juce::File& audioFile)
{
    const auto file = recordInfoFileFor (audioFile);
    if (! file.existsAsFile() || file.getSize() > 64 * 1024)
        return std::nullopt;
    RecordInfo info;
    if (! fromJson (file.loadFileAsString(), info))
        return std::nullopt;
    return info;
}

PixelCover makePixelCover (const juce::Image& image)
{
    PixelCover out {};
    if (! image.isValid() || image.getWidth() <= 0 || image.getHeight() <= 0)
        return out;

    constexpr int n = kCoverCells;
    const int side = std::min (image.getWidth(), image.getHeight());
    const int x0 = (image.getWidth() - side) / 2, y0 = (image.getHeight() - side) / 2;
    const juce::Image::BitmapData data (image, juce::Image::BitmapData::readOnly);

    // 1. mittlere Helligkeit je Zelle
    std::array<float, (size_t) (n * n)> lum {};
    for (int cy = 0; cy < n; ++cy)
    {
        const int ya = y0 + cy * side / n;
        const int yb = std::max (ya + 1, y0 + (cy + 1) * side / n);
        for (int cx = 0; cx < n; ++cx)
        {
            const int xa = x0 + cx * side / n;
            const int xb = std::max (xa + 1, x0 + (cx + 1) * side / n);
            double sum = 0.0;
            int count = 0;
            for (int y = ya; y < yb && y < image.getHeight(); ++y)
                for (int x = xa; x < xb && x < image.getWidth(); ++x)
                {
                    const auto c = data.getPixelColour (x, y);
                    sum += 0.2126 * c.getFloatRed() + 0.7152 * c.getFloatGreen() + 0.0722 * c.getFloatBlue();
                    ++count;
                }
            lum[(size_t) (cy * n + cx)] = count > 0 ? (float) (sum / count) : 0.0f;
        }
    }

    // 2. Kontrast strecken (3 … 97 %), damit dunkle oder blasse Cover im Display lesbar werden
    auto sorted = lum;
    std::sort (sorted.begin(), sorted.end());
    float lo = sorted[(size_t) (0.03 * (n * n - 1))];
    float hi = sorted[(size_t) (0.97 * (n * n - 1))];
    if (hi - lo < 0.08f)
    {
        lo = 0.0f;   // fast einfarbig: so lassen, wie es ist
        hi = 1.0f;
    }

    // 3. geordnetes Raster (Bayer 4 × 4) auf 5 Stufen
    static constexpr int bayer[16] { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    for (int cy = 0; cy < n; ++cy)
        for (int cx = 0; cx < n; ++cx)
        {
            const float v = juce::jlimit (0.0f, 1.0f, (lum[(size_t) (cy * n + cx)] - lo) / (hi - lo));
            const float scaled = v * (float) (kCoverLevels - 1);
            int level = (int) std::floor (scaled);
            const float threshold = ((float) bayer[(cy % 4) * 4 + (cx % 4)] + 0.5f) / 16.0f;
            if (scaled - (float) level > threshold)
                ++level;
            out[(size_t) (cy * n + cx)] = (uint8_t) juce::jlimit (0, kCoverLevels - 1, level);
        }
    return out;
}
}
