#include <JuceHeader.h>
#include "Core/RecentExports.h"
#include "Core/RecordHistory.h"
#include "Core/RecordInfo.h"
#include "TestHelpers.h"

#include <set>

using testing::u8;

// Verlauf ◀ / NEXT RECORD und Platten-Info mit Pixel-Cover
class HistoryCoreTests final : public juce::UnitTest
{
public:
    HistoryCoreTests() : juce::UnitTest ("Verlauf", "DIG") {}

    void runTest() override
    {
        const auto all = [] (const std::string&) { return true; };

        beginTest (u8 ("Verlauf: leer, hinzufügen, zurück und vor"));
        {
            dig::RecordHistory h;
            expect (h.peekBack ("", all).empty());
            expect (h.peekForward ("", all).empty());
            expectEquals (h.positionOf ("a"), 0);

            h.add ("a");
            h.add ("b");
            h.add ("c");
            expectEquals ((int) h.size(), 3);
            expectEquals (h.positionOf ("c"), 3);
            expect (h.peekBack ("c", all) == "b");
            expect (h.peekForward ("c", all).empty());           // am Ende: NEXT gräbt neu

            expect (h.goBack ("c", all) == "b");
            expect (h.goBack ("b", all) == "a");
            expect (h.goBack ("a", all).empty());                 // Anfang
            expect (h.peekBack ("a", all).empty());
            expect (h.goForward ("a", all) == "b");
            expect (h.goForward ("b", all) == "c");
            expect (h.goForward ("c", all).empty());
            expectEquals ((int) h.size(), 3);
        }

        beginTest (u8 ("Export-Verlauf: neueste zuerst, keine Doppelten, höchstens 7"));
        {
            dig::RecentExports r;
            expectEquals ((int) r.size(), 0);
            r.add ("a.wav");
            r.add ("b.mid");
            r.add ("");                                   // leer zählt nicht
            expect (r.entries() == std::vector<std::string> { "b.mid", "a.wav" });
            r.add ("a.wav");                              // gleicher Pfad wandert nach oben
            expect (r.entries() == std::vector<std::string> { "a.wav", "b.mid" });
            for (int i = 0; i < 10; ++i)
                r.add ("f" + std::to_string (i) + ".wav");
            expectEquals ((int) r.size(), 7);
            expect (r.entries().front() == "f9.wav" && r.entries().back() == "f3.wav");
            r.assign ({ "x", "y", "x", "z" });              // aus dem Projekt: Reihenfolge bleibt, Doppelte raus
            expect (r.entries() == std::vector<std::string> { "x", "y", "z" });
        }

        beginTest (u8 ("Verlauf: eigene Datei dazwischen, doppelte, Höchstzahl"));
        {
            dig::RecordHistory h;
            h.add ("a");
            h.add ("b");
            h.add ("c");
            expect (h.goBack ("c", all) == "b");
            // eigene Datei geladen: ◀ führt zurück zur zuletzt gezeigten Platte, NEXT zur danach
            expect (h.peekBack ("/eigene.wav", all) == "b");
            expect (h.peekForward ("/eigene.wav", all) == "c");
            expectEquals (h.positionOf ("/eigene.wav"), 0);

            // gleiche Datei nochmal (gleiches Video) -> nur einmal, ans Ende
            h.add ("a");
            expectEquals ((int) h.size(), 3);
            expect (h.entries().front() == "b" && h.entries().back() == "a");
            expect (h.peekBack ("a", all) == "c");

            // Leerer Pfad zählt nicht
            h.add ("");
            expectEquals ((int) h.size(), 3);

            dig::RecordHistory big;
            for (size_t i = 0; i < dig::RecordHistory::kMaxEntries + 20; ++i)
                big.add ("p" + std::to_string (i));
            expectEquals (big.size(), dig::RecordHistory::kMaxEntries);
            expect (big.entries().front() == "p20");             // die ältesten fallen raus
            expect (big.peekBack ("p" + std::to_string (dig::RecordHistory::kMaxEntries + 19), all)
                    == "p" + std::to_string (dig::RecordHistory::kMaxEntries + 18));
        }

        beginTest (u8 ("Verlauf: fehlende Dateien (Cache aufgeräumt) werden übersprungen"));
        {
            dig::RecordHistory h;
            for (const auto* p : { "a", "b", "c", "d", "e" })
                h.add (p);
            std::set<std::string> gone { "b", "c" };
            const auto exists = [&gone] (const std::string& p) { return gone.count (p) == 0; };

            // Nur schauen verändert nichts
            expect (h.peekBack ("d", exists) == "a");
            expectEquals ((int) h.size(), 5);

            expect (h.goBack ("e", exists) == "d");
            expect (h.goBack ("d", exists) == "a");               // b, c übersprungen und entfernt
            expectEquals ((int) h.size(), 3);
            expect (h.goForward ("a", exists) == "d");
            expect (h.goForward ("d", exists) == "e");

            // Alles weg: nichts mehr da, kein Absturz
            gone = { "a", "d", "e" };
            expect (h.goBack ("e", exists).empty());
            expectEquals ((int) h.size(), 1);                     // die gezeigte bleibt (wird nicht geprüft)
            expect (h.goBack ("/x.wav", exists).empty());          // eigene Datei: ◀ wollte zu „e“ – fehlt auch
            expectEquals ((int) h.size(), 0);
            expect (h.peekBack ("", exists).empty());
            h.add ("f");
            expect (h.peekBack ("/x.wav", exists) == "f");

            // vorwärts überspringen
            dig::RecordHistory f;
            for (const auto* p : { "a", "b", "c" })
                f.add (p);
            std::set<std::string> gone2 { "b" };
            expect (f.goForward ("a", [&gone2] (const std::string& p) { return gone2.count (p) == 0; }) == "c");
            expectEquals ((int) f.size(), 2);
        }

        beginTest (u8 ("Platten-Info: Kopfzeile, Details, aus dem Release"));
        {
            dig::discogs::Release r;
            r.id = 6817571;
            r.artist = "Bob James";
            r.title = "Heads";
            r.year = 1977;
            r.country = "US";
            r.genres = { "Jazz" };
            r.styles = { "Jazz-Funk", "Smooth Jazz" };
            r.webUrl = "https://www.discogs.com/release/6817571";
            r.coverUrl = "https://i.discogs.com/abc.jpg";
            r.chosen.title = "Bob James - Heads";
            const auto info = dig::infoFromRelease (r);
            expect (info.headline() == u8 ("Bob James – Heads"));
            expect (info.details() == u8 ("1977 · US · Jazz-Funk"));
            expect (! info.hasCover);

            dig::RecordInfo partial;
            partial.title = "Nur Titel";
            partial.genres = { "Latin" };
            expect (partial.headline() == "Nur Titel");
            expect (partial.details() == "Latin");                // ohne Jahr, ohne Land
            partial.artist = "Nur Artist";
            partial.title.clear();
            expect (partial.headline() == "Nur Artist");
            expect (dig::RecordInfo{}.details().isEmpty());
        }

        beginTest (u8 ("Platten-Info: JSON hin und zurück, kaputte Dateien"));
        {
            dig::RecordInfo info;
            info.discogsId = 123456789012LL;
            info.artist = u8 ("Os Mutantes").toStdString();
            info.title = u8 ("A Divina Comédia Ou Ando Meio Desligado").toStdString();
            info.year = 1970;
            info.country = "Brazil";
            info.genres = { "Rock", "Latin" };
            info.styles = { "Psychedelic Rock" };
            info.webUrl = "https://www.discogs.com/release/1";
            info.videoTitle = u8 ("Ando Meio Desligado – 1970").toStdString();
            info.hasCover = true;
            for (size_t i = 0; i < info.cover.size(); ++i)
                info.cover[i] = (uint8_t) (i % dig::kCoverLevels);

            dig::RecordInfo back;
            expect (dig::fromJson (dig::toJson (info), back));
            expect (back.discogsId == info.discogsId);
            expect (back.artist == info.artist && back.title == info.title && back.country == info.country);
            expect (back.year == 1970 && back.genres == info.genres && back.styles == info.styles);
            expect (back.webUrl == info.webUrl && back.videoTitle == info.videoTitle);
            expect (back.hasCover && back.cover == info.cover);
            expect (back.headline() == info.headline());

            dig::RecordInfo tmp;
            expect (! dig::fromJson ("", tmp));
            expect (! dig::fromJson ("[1,2]", tmp));
            expect (! dig::fromJson ("{\"year\":1977}", tmp));    // ohne Artist und Titel unbrauchbar
            // Cover kaputt (falsche Länge / Zeichen) -> Info ja, Cover nein
            expect (dig::fromJson ("{\"artist\":\"A\",\"cover\":\"0123\"}", tmp) && ! tmp.hasCover);
            juce::String badCells;
            for (int i = 0; i < dig::kCoverCells * dig::kCoverCells; ++i)
                badCells << (i == 100 ? "9" : "1");
            expect (dig::fromJson ("{\"artist\":\"A\",\"cover\":\"" + badCells + "\"}", tmp) && ! tmp.hasCover);
            expect (tmp.cover == dig::PixelCover {});

            // Datei neben der Audiodatei
            juce::TemporaryFile dir;
            dir.getFile().createDirectory();
            const auto audio = dir.getFile().getChildFile (u8 ("Os Mutantes – A Divina.m4a"));
            expect (! dig::readRecordInfo (audio).has_value());
            expect (dig::writeRecordInfo (audio, info));
            expect (dig::recordInfoFileFor (audio) == dir.getFile().getChildFile ("record.json"));
            const auto read = dig::readRecordInfo (audio);
            expect (read.has_value() && read->title == info.title && read->hasCover);
            dig::recordInfoFileFor (audio).replaceWithText ("{kaputt");
            expect (! dig::readRecordInfo (audio).has_value());
            dir.getFile().deleteRecursively();
        }

        beginTest (u8 ("Pixel-Cover: Flächen, Verlauf, Kontrast, Seitenverhältnis"));
        {
            const auto solid = [] (juce::Colour c, int w = 300, int h = 300)
            {
                juce::Image img (juce::Image::RGB, w, h, false);
                juce::Graphics g (img);
                g.fillAll (c);
                return img;
            };
            const auto countLevel = [] (const dig::PixelCover& p, int level)
            {
                return (int) std::count (p.begin(), p.end(), (uint8_t) level);
            };
            constexpr int n = dig::kCoverCells;
            constexpr int top = dig::kCoverLevels - 1;

            expect (dig::makePixelCover (juce::Image()) == dig::PixelCover {});
            expectEquals (countLevel (dig::makePixelCover (solid (juce::Colours::black)), 0), n * n);
            expectEquals (countLevel (dig::makePixelCover (solid (juce::Colours::white)), top), n * n);

            // Heller Fleck in der Mitte auf Schwarz
            {
                auto img = solid (juce::Colours::black);
                {
                    // Windows (Direct2D): Pixel kommen erst an, wenn Graphics endet
                    juce::Graphics g (img);
                    g.setColour (juce::Colours::white);
                    g.fillRect (100, 100, 100, 100);
                }
                const auto p = dig::makePixelCover (img);
                expectEquals ((int) p[(size_t) (12 * n + 12)], top);
                expectEquals ((int) p[0], 0);
                expectEquals ((int) p[(size_t) (n * n - 1)], 0);
            }

            // Verlauf links dunkel -> rechts hell: Spaltenmittel steigt, Ränder ganz aus / ganz an
            {
                juce::Image img (juce::Image::RGB, 250, 250, false);
                for (int x = 0; x < 250; ++x)
                    for (int y = 0; y < 250; ++y)
                        img.setPixelAt (x, y, juce::Colour::greyLevel ((float) x / 249.0f));
                const auto p = dig::makePixelCover (img);
                double prev = -1.0;
                bool rising = true;
                for (int bx = 0; bx + 4 <= n; bx += 4)   // je 4 Spalten (eine Raster-Periode)
                {
                    double sum = 0.0;
                    for (int cx = bx; cx < bx + 4; ++cx)
                        for (int cy = 0; cy < n; ++cy)
                            sum += p[(size_t) (cy * n + cx)];
                    rising = rising && sum >= prev - 1.0e-9;
                    prev = sum;
                }
                expect (rising, "Helligkeit steigt nach rechts");
                for (int cy = 0; cy < n; ++cy)
                {
                    expectEquals ((int) p[(size_t) (cy * n)], 0);
                    expectEquals ((int) p[(size_t) (cy * n + n - 1)], top);
                }
                // Raster nutzt Zwischenstufen
                for (int level = 1; level < top; ++level)
                    expect (countLevel (p, level) > 0, "Stufe " + juce::String (level) + " kommt vor");
            }

            // Blasses Cover (nur Mittelgrau 40 … 60 %) wird gestreckt: es gibt ganz aus und ganz an
            {
                juce::Image img (juce::Image::RGB, 200, 200, false);
                for (int x = 0; x < 200; ++x)
                    for (int y = 0; y < 200; ++y)
                        img.setPixelAt (x, y, juce::Colour::greyLevel (0.4f + 0.2f * (float) y / 199.0f));
                const auto p = dig::makePixelCover (img);
                expect (countLevel (p, 0) >= n, "oben ganz dunkel");
                expect (countLevel (p, top) >= n, "unten ganz hell");
            }

            // Querformat: mittiges Quadrat (linker und rechter Rand fallen weg)
            {
                auto img = solid (juce::Colours::white, 600, 200);
                juce::Graphics g (img);
                g.setColour (juce::Colours::black);
                g.fillRect (0, 0, 200, 200);     // links (fällt weg)
                g.fillRect (400, 0, 200, 200);   // rechts (fällt weg)
                expectEquals (countLevel (dig::makePixelCover (img), top), n * n);
            }

            // Winzig (10 × 10) geht auch
            expectEquals (countLevel (dig::makePixelCover (solid (juce::Colours::white, 10, 10)), top), n * n);
        }
    }
};

static HistoryCoreTests historyCoreTests;
