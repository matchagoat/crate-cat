// DigTests – Unit-Tests und UI-Snapshots.
//   DigTests                     -> alle Unit-Tests (Exit-Code 1 bei Fehler)
//   DigTests --snapshot <ordner> -> PNGs der Oberfläche in <ordner>
//   DigTests --load <datei>      -> prüft, ob Crate Cat die Datei lesen kann
//   DigTests --analyze <datei>   -> zeigt erkanntes Tempo, Beats, Tonart und Chops
//   DigTests --only <gruppe>     -> nur eine Testgruppe (z. B. Stems)
//   DigTests --stems <datei> [ordner] -> Stem-Trennung messen, optional VOX/DRUMS/BASS/MUSIC als WAV schreiben
//   DigTests --count  -> echtes Discogs: „N records fit“ für ein paar Auswahlen
//   DigTests --dig [style=… genre=… country=… year=1970-1979 pop=known|hidden runs=5]
//                                -> echte Discogs-Gegenprobe des Diggers (Token aus discogs-token.sh)
//   DigTests --fetch [dieselben Filter, runs=2] -> echt holen: Discogs → yt-dlp → Cache → Laden prüfen

#include <JuceHeader.h>
#include "Core/OnnxStemModel.h"
#include "Core/DrumTranscriber.h"
#include "Core/PitchTranscriber.h"
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Core/PadMap.h"
#include "TestHelpers.h"
#include "Core/RecordLoader.h"
#include "Core/TempoAnalyzer.h"
#include "Core/ChopPicker.h"
#include "Core/KeyAnalyzer.h"
#include "Core/Discogs.h"
#include "Core/RecordFetcher.h"
#include "Core/RecordInfo.h"
#include "Core/CatalogCounter.h"
#if JUCE_MAC
 #include <mach/mach.h>
#endif
#include <iomanip>

namespace
{
    bool writePng (const juce::Image& image, const juce::File& file)
    {
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && juce::PNGImageFormat().writeImageToStream (image, out);
    }

    void runBlock (DigAudioProcessor& processor, int count = 1)
    {
        for (int i = 0; i < count; ++i)
        {
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            processor.processBlock (buffer, midi);
            processor.collectGarbage();
        }
    }

    int writeSnapshots (const juce::File& dir)
    {
        DigAudioProcessor::stemsByDefault = false;   // Anzeige wird unten gezielt gesetzt
        dir.createDirectory();
        testing::TempDir tmp;
        const auto wav = tmp.file ("Demo record.wav");
        // „Musik-ähnlich“: Schläge alle 0,5 s mit Ausklang, Abschnitte unterschiedlich laut, ruhiges Intro
        // part: 0 = alles, 1 = nur Schläge, 2 = nur Fläche (für die gestellten Stems im Snapshot)
        const auto demo = [] (int i, int ch, int part)
        {
            const double t = i / 48000.0;
            const double beat = std::fmod (t, 0.5);
            const double section = 0.35 + 0.6 * std::abs (std::sin (t / 23.0));
            const double intro = std::min (1.0, t / 12.0);
            const double kick = std::exp (-beat * 9.0) * std::sin (6.283185307179586 * 55.0 * beat * (1.0 + 2.0 * std::exp (-beat * 30.0)));
            const double pad = 0.25 * std::sin (6.283185307179586 * (ch == 0 ? 220.0 : 221.0) * t);
            return (float) (intro * section * ((part != 2 ? 0.7 * kick : 0.0) + (part != 1 ? pad : 0.0)));
        };
        constexpr int kDemoFrames = 48000 * 217;   // 3:37
        testing::writeWav (wav, 48000.0, kDemoFrames, 2, [&demo] (int i, int ch) { return demo (i, ch, 0); });

        DigAudioProcessor processor;
        processor.prepareToPlay (48000.0, 512);
        processor.setSamplesHintSeen (true);   // Hinweis nur im eigenen Bild (07)

        std::unique_ptr<juce::AudioProcessorEditor> editorBase (processor.createEditor());
        auto* editor = dynamic_cast<DigAudioProcessorEditor*> (editorBase.get());
        if (editor == nullptr)
            return 1;
        editor->focusGained (juce::Component::focusChangedDirectly);   // Bilder wie nach Klick in Crate Cat (03g zeigt ohne Fokus)

        auto snap = [&] (const juce::String& name)
        {
            editor->refreshFromProcessor();
            const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
            const auto file = dir.getChildFile (name);
            const bool ok = writePng (image, file);
            std::cout << (ok ? "  geschrieben: " : "  FEHLER: ") << file.getFullPathName() << std::endl;
            return ok;
        };

        bool ok = snap ("01_leer.png");

        // NEXT RECORD mit nachgebautem Discogs + Download, der hängen bleibt (bis STOP)
        namespace df = dig::fetch;
        df::RecordFetcher::cacheDirectory = tmp.file ("Records");
        df::RecordFetcher::minRequestGapMs = 0;
        testing::setHook (df::RecordFetcher::testHttp, [] (const juce::String& path)
        {
            if (path.startsWith ("/database/search"))
            {
                juce::String hits;   // 10 Platten, damit jede Aufnahme eine noch nicht gehörte findet
                for (int i = 0; i < 10; ++i)
                    hits << (i > 0 ? "," : "") << "{\"id\":" << (6817571 + i) << ",\"community\":{\"have\":294,\"want\":80}}";
                return df::HttpResult { 200, "{\"pagination\":{\"items\":10},\"results\":[" + hits + "]}" };
            }
            const auto id = path.fromLastOccurrenceOf ("/", false, false);
            return df::HttpResult { 200, "{\"id\":" + id + R"(,"title":"Heads","year":1977,"country":"US","artists":[{"name":"Bob James"}],)"
                                         R"("uri":"https://www.discogs.com/release/6817571-Bob-James-Heads","genres":["Jazz"],"styles":["Jazz-Funk"],"images":[{"type":"primary","uri":"https://i.discogs.com/x.jpg"}],)"
                                         R"("videos":[{"uri":"https://www.youtube.com/watch?v=iEYFVWqG0a)" + id.getLastCharacters (1)
                                         + R"(","duration":350}]})" };
        });
        const auto hangingDownload = [] (const juce::String&, const juce::File&, const std::function<void (double)>& progress,
                                         const std::function<bool()>& shouldStop, juce::String&, bool&)
        {
            progress (0.4);
            while (! shouldStop())
                juce::Thread::sleep (2);
            return juce::File();
        };
        const auto digUntil = [&processor] (df::Status::State state)
        {
            processor.digNextRecord();
            for (int i = 0; i < 3000 && processor.getDigStatus().state != state; ++i)
                juce::Thread::sleep (2);
        };
        const auto stopDig = [&processor]
        {
            processor.cancelDig();
            for (int i = 0; i < 3000 && processor.getDigStatus().isBusy(); ++i)
                juce::Thread::sleep (2);
        };
        testing::setHook (df::RecordFetcher::testDownload, hangingDownload);
        digUntil (df::Status::State::downloading);
        ok = snap ("01b_next_grabt.png") && ok;
        stopDig();

        // Datei wird gezogen -> Hinweis "Loslassen zum Laden"
        editor->fileDragEnter ({ wav.getFullPathName() }, 100, 100);
        ok = snap ("02_datei_ziehen.png") && ok;
        editor->filesDropped ({ wav.getFullPathName() }, 100, 100);
        processor.waitForLoadToFinish (20000);
        runBlock (processor, 2);
        const auto stemsAt = [&processor] (StemStatus::State state, double progress, double seconds)
        {
            StemStatus st;
            st.state = state;
            st.progress = progress;
            st.seconds = seconds;
            st.recordId = processor.getRecordStatus().recordId;
            processor.setStemStatusForTests (st);
        };
        // Gestellte Stems (Mono, aus den Bestandteilen der Demo-Platte), damit die Pegel im Mixer etwas zeigen.
        // VOX nur in der zweiten Hälfte der Platte (-> vox-Tags nur an den Pads dort).
        const auto demoStems = [&processor, &demo] (bool partial)
        {
            auto set = std::make_shared<dig::StemSet>();
            set->recordId = processor.getRecordStatus().recordId;
            set->secondsTaken = 27.2;
            const float share[dig::kNumStems][2] = { { 0.0f, 0.5f }, { 0.8f, 0.0f }, { 0.2f, 0.0f }, { 0.0f, 0.5f } };
            for (int st = 0; st < dig::kNumStems; ++st)
            {
                dig::AudioData a;
                a.sampleRate = 48000.0;
                a.numFrames = kDemoFrames;
                a.left.resize ((size_t) kDemoFrames);
                for (int i = 0; i < kDemoFrames; ++i)
                    a.left[(size_t) i] = (st == dig::kStemVox && i < kDemoFrames / 2) ? 0.0f
                                                                                    : share[st][0] * demo (i, 0, 1) + share[st][1] * demo (i, 0, 2);
                set->stems[(size_t) st] = dig::StemAudio::fromFloat (a);   // Stems im Speicher: 16 bit (C6/V3)
            }
            if (partial)
                set->initBlocks (48000);
            return set;
        };
        processor.setStemsForTests (demoStems (false));
        stemsAt (StemStatus::State::ready, 1.0, 27.2);

        processor.toggleKeepCurrentRecord();   // ★ kept + CRATE 1 im Bild
        // Pad 3 spielt seit ~1/3 des Chops (LOOP · GATE an)

        processor.keyboardState.noteOn (1, dig::noteForPad (2), 1.0f);
        runBlock (processor, (int) (48000.0 * 31.0 / 3.0 / 512.0));
        ok = snap ("03_geladen_pad3_spielt.png") && ok;
        // DAW angeklickt -> Tasten-Plaketten gedimmt
        editor->focusLost (juce::Component::focusChangedDirectly);
        ok = snap ("03g_ohne_tastaturfokus.png") && ok;
        editor->focusGained (juce::Component::focusChangedDirectly);
        // Maus über LOOP und ☆ (Tasten hellen auf)
        editor->getLoopButton().setState (juce::Button::buttonOver);
        editor->getKeepButton().setState (juce::Button::buttonOver);
        ok = snap ("03e_maus_ueber_tasten.png") && ok;
        editor->getLoopButton().setState (juce::Button::buttonNormal);
        editor->getKeepButton().setState (juce::Button::buttonNormal);
        // Fenster auf 150 % (feste Stufe; 1 Bildpunkt = 1 Gerätepixel) – Pixelschrift bleibt scharf
        {
            editor->chooseSettingsItem (42);   // ⚙ ▸ Size ▸ 150 %
            editor->refreshFromProcessor();
            const auto file = dir.getChildFile ("03f_fenster_150_prozent.png");
            const bool written = writePng (editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f), file);
            std::cout << (written ? "  geschrieben: " : "  FEHLER: ") << file.getFullPathName() << std::endl;
            ok = written && ok;
            editor->setSize (DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight);
        }
        processor.keyboardState.noteOff (1, dig::noteForPad (2), 0.0f);
        runBlock (processor, 2);

        // Anderer Modus: TRIG · GATE aus
        editor->getTrigButton().onClick();
        editor->getGateButton().onClick();
        ok = snap ("04_trig_ohne_gate.png") && ok;

        // Würfel an Pad 5 (andere Stelle) und 2x für Pad 5
        editor->getPad (4).getDiceButton().onClick();
        editor->getDoubleButton().onClick();
        runBlock (processor, 2);
        ok = snap ("04b_wuerfel_pad5.png") && ok;

        // Klang: TAPE an, Pitch +3 st, Tilt etwas heller
        editor->getTapeButton().onClick();
        editor->getPitchSlider().setValue (3.0, juce::sendNotificationSync);
        editor->getTiltSlider().setValue (0.4, juce::sendNotificationSync);
        ok = snap ("04c_tape_pitch.png") && ok;
        editor->getTapeButton().onClick();   // TAPE aus: Pitch per Time-Stretch
        editor->getPitchSlider().setValue (-5.0, juce::sendNotificationSync);
        ok = snap ("04d_pitch_ohne_tape.png") && ok;

        // SYNC: DAW mit 97 BPM, Transport läuft
        struct SnapHead final : public juce::AudioPlayHead
        {
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo info;
                info.setBpm (97.0);
                info.setIsPlaying (true);
                info.setPpqPosition (0.0);
                return info;
            }
        } head;
        processor.setPlayHead (&head);
        runBlock (processor, 2);
        ok = snap ("04e_sync_host.png") && ok;
        processor.setSyncOn (false);
        runBlock (processor, 2);
        ok = snap ("04e2_sync_aus.png") && ok;
        processor.setSyncOn (true);
        processor.setPlayHead (nullptr);
        runBlock (processor, 2);

        // Key-Lock: Ziel-Tonart C mit TAPE −4 (Tonart bleibt, nur langsamer)
        editor->getTapeButton().onClick();
        editor->getPitchSlider().setValue (-4.0, juce::sendNotificationSync);
        editor->chooseKeyLock (dig::kKeyLockFirstTarget + 0);
        ok = snap ("04f_key_lock.png") && ok;
        // Trennung läuft, Pad-Stellen noch offen: Mixer gedimmt, keine Tags
        auto partial = demoStems (true);
        processor.setStemsForTests (partial);
        stemsAt (StemStatus::State::running, 0.12, 0.0);
        ok = snap ("04g_stems_laufen.png") && ok;
        // Pad-Stellen fertig (Rest läuft noch): LED an, Mixer wirkt, vox-Tags da
        {
            const auto rs = processor.getRecordStatus();
            for (int b = 0; b < partial->getNumBlocks(); ++b)
                for (int pad = 0; pad < dig::kNumPads; ++pad)
                {
                    const auto from = (int64_t) b * partial->getBlockFrames();
                    if (from < rs.chopEndFrame[(size_t) pad] + 24000 && from + partial->getBlockFrames() > rs.chopStartFrame[(size_t) pad] - 24000)
                        partial->markBlockReady (b);
                }
        }
        stemsAt (StemStatus::State::running, 0.45, 0.0);
        ok = snap ("04g2_stems_pads_fertig.png") && ok;
        processor.setStemsForTests (demoStems (false));
        stemsAt (StemStatus::State::ready, 1.0, 27.2);

        // Mixer: DRUMS stumm, Pad 3 spielt (Pegel sichtbar, DRUMS gedimmt)
        processor.setStemOn (dig::kStemDrums, false);
        processor.keyboardState.noteOn (1, dig::noteForPad (2), 1.0f);
        runBlock (processor, 40);
        ok = snap ("04h_stems_mixer.png") && ok;
        processor.keyboardState.noteOff (1, dig::noteForPad (2), 0.0f);
        runBlock (processor, 2);
        processor.setStemOn (dig::kStemDrums, true);

        // Platte ohne Gesang (VOX leer -> Hinweis) und LOCK an
        {
            auto noVox = demoStems (false);
            std::fill (noVox->stems[dig::kStemVox].left.begin(), noVox->stems[dig::kStemVox].left.end(), 0.0f);
            processor.setStemsForTests (noVox);
            processor.setStemLock (true);
            ok = snap ("04i_vox_leer_lock.png") && ok;
            processor.setStemLock (false);
            processor.setStemsForTests (demoStems (false));
        }
        editor->chooseKeyLock (dig::kKeyLockOff);
        editor->getTapeButton().onClick();
        editor->getPitchSlider().setValue (0.0, juce::sendNotificationSync);

        // SEQ-Seite mit einem 2-Takt-Take, danach während REC
        {
            dig::Take take;
            take.lengthBeats = 8.0;
            for (int i = 0; i < 8; ++i)
                take.hits.push_back ({ 5, i * 1.0, 0.25 });                        // Drums auf jedem Beat
            take.hits.push_back ({ 0, 0.0, 2.0 });
            take.hits.push_back ({ 2, 2.5, 1.0 });
            take.hits.push_back ({ 0, 4.0, 1.5 });
            take.hits.push_back ({ 6, 6.75, 0.5 });
            dig::quantizeTake (take);
            processor.setTake (take);
            editor->showSeqPage (true);
            editor->refreshFromProcessor();
            ok = snap ("06_seq_take.png") && ok;
            processor.setSeqRecording (true);
            processor.keyboardState.noteOn (1, dig::noteForPad (3), 1.0f);
            runBlock (processor, 10);
            processor.keyboardState.noteOff (1, dig::noteForPad (3), 0.0f);
            runBlock (processor, 4);
            editor->refreshFromProcessor();
            ok = snap ("06b_seq_rec.png") && ok;
            processor.setSeqRecording (false);
            // F8: 3/4-Take, 2 Takte – Lineal, Taktstrich und Zählzeiten nach der Taktart (12 Sechzehntel je Takt)
            dig::Take waltz;
            waltz.sigNum = 3;
            waltz.lengthBeats = 6.0;
            for (int i = 0; i < 6; ++i)
                waltz.hits.push_back ({ 5, i * 1.0, 0.25 });
            waltz.hits.push_back ({ 0, 0.0, 1.0 });
            waltz.hits.push_back ({ 2, 3.0, 1.0 });
            waltz.hits.push_back ({ 6, 4.5, 0.5 });
            processor.setTake (waltz);
            editor->refreshFromProcessor();
            ok = snap ("06c_seq_34.png") && ok;
            processor.clearTake();
            editor->showSeqPage (false);
        }

        // NEXT RECORD gräbt, während die Platte weiterspielt; danach Fehlerfall
        processor.keyboardState.noteOn (1, dig::noteForPad (2), 1.0f);
        runBlock (processor, 2);
        digUntil (df::Status::State::downloading);
        ok = snap ("03b_next_grabt_platte_spielt.png") && ok;
        stopDig();
        testing::setHook (df::RecordFetcher::testDownload, [] (const juce::String&, const juce::File&, const std::function<void (double)>&,
                                              const std::function<bool()>&, juce::String& error, bool& skippable)
        {
            error = dig::fetch::explainYtDlpError ("ERROR: Sign in to confirm you're not a bot", skippable);
            return juce::File();
        });
        digUntil (df::Status::State::error);
        ok = snap ("05b_next_fehler.png") && ok;
        processor.keyboardState.noteOff (1, dig::noteForPad (2), 0.0f);
        runBlock (processor, 2);

        // zwei Platten geholt -> Titel, Jahr · Land · Style, Pixel-Cover, Stelle im Verlauf, ◀ an
        testing::setHook (df::RecordFetcher::testImage, [] (const juce::String&)
        {
            // nachgebautes Cover: dunkler Grund, helle Platte mit Etikett, Schriftbalken
            juce::Image img (juce::Image::RGB, 300, 300, true);
            juce::Graphics g (img);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff202830), 0, 0, juce::Colour (0xff607080), 300, 300, false));
            g.fillAll();
            g.setColour (juce::Colour (0xffe0d8c0));
            g.fillEllipse (60.0f, 70.0f, 200.0f, 200.0f);
            g.setColour (juce::Colour (0xff302010));
            g.fillEllipse (130.0f, 140.0f, 60.0f, 60.0f);
            g.setColour (juce::Colours::white);
            g.fillRect (20, 20, 180, 22);
            return img;
        });
        testing::setHook (df::RecordFetcher::testDownload, [wav] (const juce::String&, const juce::File& outBase, const std::function<void (double)>&,
                                                 const std::function<bool()>&, juce::String&, bool&)
        {
            const auto file = outBase.withFileExtension ("wav");
            return wav.copyFileTo (file) ? file : juce::File();
        });
        for (int i = 0; i < 2; ++i)
        {
            digUntil (df::Status::State::done);
            for (int t = 0; t < 1000 && ! processor.pollDig(); ++t)
                juce::Thread::sleep (2);
            processor.waitForLoadToFinish (20000);
            runBlock (processor, 2);
        }
        // die nächste liegt still vorgeladen bereit -> LED über NEXT RECORD
        for (int t = 0; t < 5000 && processor.isPreloading(); ++t)
            juce::Thread::sleep (2);
        processor.pollDig();
        editor->refreshFromProcessor();
        ok = snap ("03c_platte_mit_cover.png") && ok;
        // Fähnchen 4 wird gerade gezogen (Vorschau in Pad-Farbe, rastet auf einen Beat); Loslassen ohne Übernahme
        {
            auto& ov = editor->getOverview();
            const int x = ov.markerX (3);
            const auto mouse = juce::Desktop::getInstance().getMainMouseSource();
            const auto event = [&] (float px, float py, bool dragged)
            {
                return juce::MouseEvent (mouse, { px, py }, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                         &ov, &ov, juce::Time::getCurrentTime(), { (float) x + 4.0f, 5.0f },
                                         juce::Time::getCurrentTime(), 1, dragged);
            };
            ov.mouseDown (event ((float) x + 4.0f, 5.0f, false));
            ov.mouseDrag (event ((float) x + 74.0f, 6.0f, true));
            ok = snap ("03d_faehnchen_ziehen.png") && ok;
            ov.mouseUp (event ((float) x + 74.0f, 6.0f, false));   // nicht gezogen gemeldet -> bleibt, wo es war
        }
        processor.loadFile (wav);
        processor.waitForLoadToFinish (20000);
        runBlock (processor, 2);

        processor.cancelDig();   // ohne Hooks gingen echte Abfragen raus
        for (int t = 0; t < 5000 && processor.isPreloading(); ++t)
            juce::Thread::sleep (2);
        testing::clearHook (df::RecordFetcher::testImage);   // erst nach dem Vorladen (holt sonst echte Cover)
        testing::clearHook (df::RecordFetcher::testHttp);
        testing::clearHook (df::RecordFetcher::testDownload);
        df::RecordFetcher::cacheDirectory = juce::File();
        df::RecordFetcher::minRequestGapMs = 1100;

        // Filter-Sheet (Startauswahl + Japan, Obscure, eine freie Spanne) und die Länderliste mit Suche
        {
            auto sel = dig::filter::defaultSelection();
            sel.countries = { "Japan", "Brazil", "Ethiopia" };
            sel.popularity = dig::discogs::Popularity::obscure;
            processor.setDigSelection (sel);
            editor->refreshFromProcessor();
            // Zählen ohne echtes Discogs: feste Trefferzahl je Kombination
            testing::setHook (dig::fetch::RecordFetcher::testHttp, [] (const juce::String&)
            { return dig::fetch::HttpResult { 200, "{\"pagination\":{\"items\":3109},\"results\":[]}" }; });
            const auto waitForCount = [&]
            {
                for (int i = 0; i < 600; ++i)
                {
                    editor->refreshFromProcessor();
                    if (! editor->getFilterSheet().getCountLine().startsWith ("Counting"))
                        break;
                    juce::Thread::sleep (5);
                }
            };
            editor->getFilterBar().onClick();
            waitForCount();
            auto& sheet = editor->getFilterSheet();
            sheet.getYearSlider().dragHandleTo (0, 1965);
            sheet.getYearSlider().dragHandleTo (1, 1982);
            waitForCount();
            ok = snap ("08_filter_sheet.png") && ok;
            sheet.showCountryList (true);
            sheet.getSearchField().setText ("gu", false);
            sheet.getSearchField().onTextChange();
            ok = snap ("08b_filter_laender.png") && ok;
            sheet.showCountryList (false);
            sheet.close();
            testing::clearHook (dig::fetch::RecordFetcher::testHttp);   // Zähler ist fertig (waitForCount), fragt nicht mehr
            processor.setDigSelection (dig::filter::defaultSelection());
            editor->refreshFromProcessor();
        }

        // Einrichtung – Token gespeichert + angenommen (Test-Datei, nie die echte), Werkzeuge wie auf diesem Rechner
        {
            dig::fetch::RecordFetcher::tokenFile = tmp.file ("Crate Cat").getChildFile ("discogs-token");
            testing::setHook (dig::fetch::RecordFetcher::testHttp, [] (const juce::String&)
            { return dig::fetch::HttpResult { 200, "{\"username\":\"digger\"}" }; });
            dig::setup::saveDiscogsToken ("AbCdEfGhIjKlMnOpQrStUvWxYz0123456789abcd");
            editor->openSetup();
            for (int i = 0; i < 300 && processor.getTokenChecker().get().result == dig::setup::TokenCheck::Result::checking; ++i)
                juce::Thread::sleep (10);
            ok = snap ("09_setup.png") && ok;
            dig::setup::removeDiscogsToken();
            editor->getSetupSheet().open();   // ohne Token: Hinweis, Feld mit Platzhalter
            for (int i = 0; i < 300 && processor.getTokenChecker().get().result == dig::setup::TokenCheck::Result::checking; ++i)
                juce::Thread::sleep (10);
            ok = snap ("09b_setup_ohne_token.png") && ok;
            editor->getSetupSheet().close();

            // leerer CrateCat-Ordner (Test) – yt-dlp lädt gerade (hängt bei 0 %), Stem-Engine mit INSTALL-Knopf
            dig::install::testRoot = tmp.file ("CrateCat-leer");
            std::atomic<bool> release { false };
            testing::setHook (dig::install::testFetch, [&release] (const juce::String&, const juce::File&, const std::function<void (double)>& progress,
                                                  const std::function<bool()>& stop, juce::String& error)
            {
                if (progress)
                    progress (0.42);
                while (! release && ! stop())
                    juce::Thread::sleep (2);
                error = "Cancelled";
                return false;
            });
            editor->openSetup();
            editor->getSetupSheet().getInstallButton (0).onClick();
            for (int i = 0; i < 100 && ! editor->getSetupSheet().getToolLine (0).contains ("%"); ++i)
            {
                juce::Thread::sleep (5);
                editor->getSetupSheet().poll();
            }
            juce::Thread::sleep (30);
            editor->getSetupSheet().poll();
            ok = snap ("09c_setup_download.png") && ok;
            release = true;
            processor.getInstaller().cancel();
            for (int i = 0; i < 400 && processor.getInstaller().isBusy(); ++i)
                juce::Thread::sleep (5);
            editor->getSetupSheet().close();
            testing::clearHook (dig::install::testFetch);
            dig::install::testRoot = juce::File();
            testing::clearHook (dig::fetch::RecordFetcher::testHttp);
            dig::fetch::RecordFetcher::tokenFile = juce::File();
        }

        // Hinweis „Samples nicht geklärt“
        editor->showSamplesHint (true);
        ok = snap ("07_hinweis_samples.png") && ok;
        editor->showSamplesHint (false);

        // Fehlerfall
        processor.loadFile (tmp.file ("gibt es nicht.wav"));
        processor.waitForLoadToFinish (5000);
        ok = snap ("05_fehler.png") && ok;

        // V4: Projekt öffnet eine geholte Platte, die der Cache weggeräumt hat -> „Record missing“ + RE-DIG
        {
            DigAudioProcessor missingProcessor;
            missingProcessor.prepareToPlay (48000.0, 512);
            missingProcessor.setSamplesHintSeen (true);
            missingProcessor.setStemsEnabled (false);
            // seit RD1 zählt nur Crate Cats Cache-Ordner (…/Crate Cat/Records/<ID>/) – ein beliebiges „Records“ zeigte nur
            // „FILE NOT FOUND“ ohne RE-DIG
            missingProcessor.loadFile (tmp.file (juce::String::fromUTF8 ("Crate Cat/Records/iEYFVWqG0a1/Bob James – Heads.m4a")));
            missingProcessor.waitForLoadToFinish (5000);
            std::unique_ptr<juce::AudioProcessorEditor> missingBase (missingProcessor.createEditor());
            if (auto* missingEditor = dynamic_cast<DigAudioProcessorEditor*> (missingBase.get()))
            {
                missingEditor->refreshFromProcessor();
                if (! missingEditor->getRedigButton().isVisible())
                {
                    std::cout << "  FEHLER: 05c zeigt keinen RE-DIG-Knopf" << std::endl;
                    ok = false;
                }
                const auto image = missingEditor->createComponentSnapshot (missingEditor->getLocalBounds(), true, 2.0f);
                const auto file = dir.getChildFile ("05c_platte_fehlt_redig.png");
                const bool written = writePng (image, file);
                std::cout << (written ? "  geschrieben: " : "  FEHLER: ") << file.getFullPathName() << std::endl;
                ok = written && ok;
            }
        }

        editorBase.reset();
        return ok ? 0 : 1;
    }

    // DigTests --load <datei>: prüft, ob Crate Cat eine Datei lesen kann (Diagnose für Nutzer-Dateien).
    int checkLoad (const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::String error;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const auto rec = dig::loadRecord (file, formats, error);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - start;
        if (rec == nullptr)
        {
            std::cout << "FEHLER: " << error << "  (" << file.getFileName() << ")" << std::endl;
            return 1;
        }
        std::cout << "OK: " << file.getFileName() << "  " << rec->audio.lengthSeconds() << " s, "
                  << rec->audio.sampleRate << " Hz, " << (rec->audio.isStereo() ? "Stereo" : "Mono")
                  << ", geladen in " << juce::roundToInt (ms) << " ms" << std::endl;
        return 0;
    }

    // DigTests --analyze <datei>: zeigt Tempo, Beats und Chops so, wie Crate Cat sie erkennt.
    int analyzeFile (const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::String error;
        const auto rec = dig::loadRecord (file, formats, error);
        if (rec == nullptr)
        {
            std::cout << "FEHLER: " << error << std::endl;
            return 1;
        }
        const auto& audio = rec->audio;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const auto tempo = dig::analyzeTempo (audio);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - start;
        const auto gridStart = juce::Time::getMillisecondCounterHiRes();
        const auto grid = dig::makeBarGrid (audio, tempo);
        const auto gridMs = juce::Time::getMillisecondCounterHiRes() - gridStart;
        const auto chops = dig::pickBarChops (grid, dig::contentSeed (audio), true);

        const auto secs = [&] (int64_t f) { return juce::String ((double) f / audio.sampleRate, 2) + " s"; };
        std::cout << file.getFileName() << "  (" << juce::String (audio.lengthSeconds(), 1) << " s, Analyse "
                  << juce::roundToInt (ms) << " ms)" << std::endl;
        std::cout << "  BPM: " << juce::String (tempo.bpm, 2) << "   Sicherheit: " << juce::String (tempo.confidence, 2)
                  << "   Beats: " << tempo.beats.size() << "   Takte: " << tempo.barStarts().size() << std::endl;
        if (! tempo.beats.empty())
        {
            std::cout << "  erste Beats:";
            for (size_t i = 0; i < std::min<size_t> (8, tempo.beats.size()); ++i)
                std::cout << " " << secs (tempo.beats[i]) << (i == (size_t) tempo.downbeatIndex ? "*" : "");
            std::cout << "   (* = erste 1)" << std::endl;
        }
        {
            // Stellschrauben nur für den Benchmark (Umgebungsvariablen), sonst Voreinstellung
            dig::KeyOptions options;
            const auto env = [] (const char* name, double fallback)
            {
                const auto* v = std::getenv (name);
                return v != nullptr ? std::atof (v) : fallback;
            };
            options.profile = (int) env ("DIG_KEY_PROFILE", options.profile);
            options.normaliseFrames = env ("DIG_KEY_NORM", options.normaliseFrames ? 1.0 : 0.0) > 0.5;
            options.bassBoost = env ("DIG_KEY_BASS", options.bassBoost);
            options.minConfidence = env ("DIG_KEY_MINCONF", options.minConfidence);
            const auto keyStart = juce::Time::getMillisecondCounterHiRes();
            const auto key = dig::analyzeKey (audio, {}, options);
            const auto keyMs = juce::Time::getMillisecondCounterHiRes() - keyStart;
            std::cout << "  Key: " << (key.isValid() ? key.name() : std::string ("-"))
                      << "   Sicherheit: " << juce::String (key.confidence, 2)
                      << "   Stimmung: " << juce::String (key.tuningCents, 0) << " ct"
                      << "   (" << juce::roundToInt (keyMs) << " ms)   Chroma:";
            for (int pc = 0; pc < 12; ++pc)
                std::cout << " " << dig::pitchClassName (pc) << "=" << juce::String (key.chroma[(size_t) pc], 2);
            std::cout << std::endl;
        }
        // Schlagzeug-Anteil je Takt (für Pad 6)
        const auto shareOf = [&grid] (const dig::ChopRegion& c)
        {
            float sum = 0.0f;
            int count = 0;
            for (int b = 0; b < grid.numBars() && b < (int) grid.drumShare.size(); ++b)
                if (grid.starts[(size_t) b] >= c.start && grid.starts[(size_t) b] < c.end())
                {
                    sum += grid.drumShare[(size_t) b];
                    ++count;
                }
            return count > 0 ? sum / (float) count : -1.0f;
        };
        if (! grid.drumShare.empty())
        {
            std::cout << "  Drums je Takt (" << juce::roundToInt (gridMs) << " ms):";
            for (size_t b = 0; b < grid.drumShare.size(); ++b)
                std::cout << " " << juce::roundToInt (grid.drumShare[b] * 100.0f);
            std::cout << std::endl;
        }
        for (int i = 0; i < dig::kNumPads; ++i)
        {
            const auto& c = chops[(size_t) i];
            std::cout << "  Pad " << (i + 1) << ": " << secs (c.start) << " – " << secs (c.end())
                      << "  (" << c.bars << " bars)";
            if (shareOf (c) >= 0.0f)
                std::cout << "  Drums " << juce::roundToInt (shareOf (c) * 100.0f) << " %";
            std::cout << std::endl;
        }
        return 0;
    }

    // DigTests --stems <datei> [zielordner]: trennt eine Datei wie das Plugin, misst die Zeit, schreibt optional 4 WAVs.
    // Speicher wie in der Aktivitätsanzeige („Speicher“ = phys_footprint), in MB
    static double footprintMb()
    {
       #if JUCE_MAC
        task_vm_info_data_t info {};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        if (task_info (mach_task_self(), TASK_VM_INFO, (task_info_t) &info, &count) != KERN_SUCCESS)
            return -1.0;
        return (double) info.phys_footprint / (1024.0 * 1024.0);
       #else
        return -1.0;   // Speichermessung nur auf dem Mac
       #endif
    }

    // DigTests --perf <datei>: Ladezeit, Speicher, Rechenlast des Audio-Threads. Wie in einer DAW: 48 kHz, 256er Blöcke.
    int measurePerformance (const juce::File& file)
    {
        if (! file.existsAsFile())
        {
            std::cout << "FEHLER: Datei fehlt" << std::endl;
            return 1;
        }
        const auto cacheDir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DigPerfStems");
        cacheDir.deleteRecursively();
        DigAudioProcessor::stemCacheDirectory = cacheDir;   // leerer Cache: Trennung wird wirklich gerechnet
        DigAudioProcessor::stemsByDefault = true;

        constexpr double sr = 48000.0;
        constexpr int block = 256;
        const double mb0 = footprintMb();
        auto p = std::make_unique<DigAudioProcessor>();
        p->setDigPreloadEnabled (false);
        if (std::getenv ("DIG_PERF_NOSTEMS") != nullptr)
            p->setStemsEnabled (false);
        p->prepareToPlay (sr, block);
        const double mbEmpty = footprintMb();

        std::unique_ptr<juce::AudioProcessorEditor> editor;
        auto t = juce::Time::getMillisecondCounterHiRes();
        editor.reset (p->createEditor());
        const double editorMs = juce::Time::getMillisecondCounterHiRes() - t;
        const double mbEditor = footprintMb();

        t = juce::Time::getMillisecondCounterHiRes();
        p->loadFile (file);
        if (! p->waitForLoadToFinish (120000) || p->getRecordStatus().state != RecordStatus::State::ready)
        {
            std::cout << "FEHLER: Laden" << std::endl;
            return 1;
        }
        const double loadS = (juce::Time::getMillisecondCounterHiRes() - t) / 1000.0;
        const double songS = p->getRecordStatus().lengthSeconds;
        const double mbLoaded = footprintMb();

        double padsS = -1.0, stemsS = -1.0;
        while ((juce::Time::getMillisecondCounterHiRes() - t) < 600000.0)
        {
            const auto st = p->getStemStatus();
            const double now = (juce::Time::getMillisecondCounterHiRes() - t) / 1000.0;
            if (padsS < 0.0 && st.padsReady)
                padsS = now;
            if (st.state == StemStatus::State::ready) { stemsS = now; break; }
            if (st.state == StemStatus::State::error || st.state == StemStatus::State::unavailable || st.state == StemStatus::State::none)
            {
                std::cout << "Stems: " << st.message << std::endl;
                break;
            }
            juce::Thread::sleep (50);
        }
        const double mbStems = footprintMb();
        juce::Thread::sleep (5000);   // Trennung vorbei: gibt sie den Speicher wieder her?
        const double mbAfter = footprintMb();
        // nach der Pause schläft die Stem-Engine (gibt Modell + Core-ML-Speicher frei)
        double mbAsleep = -1.0;
        {
            std::string error;
            if (auto model = dig::OnnxStemModel::shared (error))
            {
                const auto w0 = juce::Time::getMillisecondCounterHiRes();
                while (! model->isAsleep() && juce::Time::getMillisecondCounterHiRes() - w0 < 90000.0)
                    juce::Thread::sleep (200);
                if (model->isAsleep())
                    mbAsleep = footprintMb();
            }
        }
        if (std::getenv ("DIG_PERF_PAUSE") != nullptr)   // Zeit, um mit vmmap/heap hineinzuschauen
        {
            std::cout << "PAUSE" << std::endl;
            juce::Thread::sleep (40000);
        }

        auto setParam = [&] (const juce::String& id, float value)
        {
            auto* prm = p->parameters.getParameter (id);
            prm->setValueNotifyingHost (prm->convertTo0to1 (value));
        };
        setParam (DigAudioProcessor::kModeParamId, 0.0f);
        setParam (DigAudioProcessor::kGateParamId, 0.0f);

        // Rechenlast: wie beim Spielen – alle ¼ s ein anderes Pad (jeder Anschlag startet einen Stretcher neu), 20 s Audio
        struct Load { double average = 0, worst = 0; float peak = 0; };
        auto measure = [&] (bool transpose) -> Load
        {
            setParam (DigAudioProcessor::kPitchParamId, transpose ? 3.0f : 0.0f);
            juce::AudioBuffer<float> buffer (2, block);
            juce::MidiBuffer midi;
            const int blocksPerHit = (int) (0.25 * sr / block);
            const int blocks = (int) (20.0 * sr / block);
            double total = 0.0, worst = 0.0;
            float peak = 0.0f;
            int pad = 0;
            for (int i = -200; i < blocks; ++i)   // 200 Blöcke einschwingen
            {
                buffer.clear();
                midi.clear();   // wie in der DAW: jeder Block bekommt frische MIDI-Daten
                if (i % blocksPerHit == 0)
                {
                    midi.addEvent (juce::MidiMessage::noteOff (1, dig::noteForPad (pad)), 0);
                    pad = (pad + 1) % dig::kNumPads;
                    midi.addEvent (juce::MidiMessage::noteOn (1, dig::noteForPad (pad), 1.0f), 0);
                }
                const auto b0 = juce::Time::getMillisecondCounterHiRes();
                p->processBlock (buffer, midi);
                const double ms = juce::Time::getMillisecondCounterHiRes() - b0;
                if (i >= 0)
                {
                    total += ms;
                    worst = juce::jmax (worst, ms);
                    peak = juce::jmax (peak, buffer.getMagnitude (0, block));
                }
            }
            buffer.clear();
            midi.clear();
            midi.addEvent (juce::MidiMessage::noteOff (1, dig::noteForPad (pad)), 0);
            p->processBlock (buffer, midi);
            const double blockMs = 1000.0 * block / sr;
            return { 100.0 * (total / blocks) / blockMs, 100.0 * worst / blockMs, peak };
        };
        const auto high = measure (false);
        const auto highT = measure (true);
        p->setPadEngine (AppSettings::PadEngine::realtime);
        const auto rt = measure (false);
        const auto rtT = measure (true);
        p->setPadEngine (AppSettings::PadEngine::high);

        std::cout << std::fixed << std::setprecision (1)
                  << "Datei: " << file.getFileName() << " (" << songS << " s Audio)\n"
                  << "Fenster öffnen:      " << editorMs << " ms\n"
                  << "Platte laden:        " << loadS << " s (Pads spielbar)\n"
                  << "Stems Pad-Stellen:   " << padsS << " s · ganze Platte " << stemsS << " s\n"
                  << "Speicher (MB):       Start " << mb0 << " · Instanz " << mbEmpty << " · +Fenster " << mbEditor
                  << " · +Platte " << mbLoaded << " · Stems fertig " << mbStems << " · 5 s später " << mbAfter
                  << " · Engine schläft (nach " << dig::OnnxStemModel::sleepAfterSeconds.load() << " s) " << mbAsleep << "\n"
                  << "Audio-Thread, alle 1/4 s ein anderes Pad, Anteil am 5,3-ms-Block (Mittel / schlimmster Block / Pegel):\n"
                  << "  Hoch:               " << high.average << " % / " << high.worst << " % / " << high.peak << "\n"
                  << "  Hoch + Pitch +3:    " << highT.average << " % / " << highT.worst << " % / " << highT.peak << "\n"
                  << "  Echtzeit:           " << rt.average << " % / " << rt.worst << " % / " << rt.peak << "\n"
                  << "  Echtzeit + Pitch +3:" << rtT.average << " % / " << rtT.worst << " % / " << rtT.peak << "" << std::endl;
        editor.reset();
        p.reset();
        cacheDir.deleteRecursively();
        return 0;
    }

    int separateFile (const juce::File& file, const juce::File& outDir)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::String loadError;
        const auto rec = dig::loadRecord (file, formats, loadError);
        if (rec == nullptr)
        {
            std::cout << "FEHLER: " << loadError << std::endl;
            return 1;
        }
        std::string error;
        auto model = dig::OnnxStemModel::shared (error);
        if (model == nullptr)
        {
            std::cout << "FEHLER: " << error << std::endl;
            return 1;
        }
        // Zeit im Netz getrennt messen (Rest = STFT/iSTFT, Umrechnung, Abschnitte)
        struct Timed final : public dig::StemModel
        {
            dig::StemModel& inner;
            double seconds = 0.0;
            int calls = 0;
            explicit Timed (dig::StemModel& m) : inner (m) {}
            bool run (const float* a, const float* b, float* c, float* d, std::string& e) override
            {
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                const bool ok = inner.run (a, b, c, d, e);
                seconds += (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
                ++calls;
                return ok;
            }
        } timed (*model);
        // Wie im Plugin: Chops auf Takte legen, dann Chops zuerst trennen – messen, wann die 7 Pad-Stellen fertig sind
        const auto tempo = dig::analyzeTempo (rec->audio);
        const auto key = dig::analyzeKey (rec->audio);
        std::cout << "Tonart " << key.name() << ", Stimmung " << juce::String (key.tuningCents, 0) << " ct, " << juce::String (tempo.bpm, 1) << " BPM" << std::endl;
        rec->chops = dig::pickBarChops (dig::makeBarGrid (rec->audio, tempo), dig::contentSeed (rec->audio), true);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        double padsAfter = -1.0;
        int padsCalls = 0;
        std::array<double, dig::kNumPads> padAfter;
        padAfter.fill (-1.0);
        std::shared_ptr<const dig::StemSet> running;
        dig::StemCallbacks cb;
        cb.priority = [&rec] { return rec->chops; };
        cb.started = [&running] (std::shared_ptr<const dig::StemSet> s) { running = std::move (s); };
        cb.blockReady = [&]
        {
            for (int pad = 0; pad < dig::kNumPads; ++pad)
            {
                dig::ChopSet one {};
                one[0] = rec->chops[(size_t) pad];
                if (padAfter[(size_t) pad] < 0.0 && dig::stemsReadyForChops (*running, one, rec->audio.sampleRate))
                    padAfter[(size_t) pad] = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
            }
            if (padsAfter < 0.0 && dig::stemsReadyForChops (*running, rec->chops, rec->audio.sampleRate))
            {
                padsAfter = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
                padsCalls = timed.calls;
            }
        };
        const auto set = dig::separateStems (rec->audio, timed, cb, error);
        if (set == nullptr)
        {
            std::cout << "FEHLER: " << error << std::endl;
            return 1;
        }
        const double len = rec->audio.lengthSeconds();
        std::cout << file.getFileName() << ": " << juce::String (len, 1) << " s Audio, " << timed.calls << " Abschnitte, "
                  << juce::String (set->secondsTaken, 1) << " s gesamt (" << juce::String (len / set->secondsTaken, 1)
                  << "x Echtzeit), davon Netz " << juce::String (timed.seconds, 1) << " s ("
                  << juce::String (timed.seconds / timed.calls * 1000.0, 0) << " ms je Abschnitt)" << std::endl;
        std::cout << "  Pad 1…7 fertig nach";
        for (double t : padAfter)
            std::cout << " " << juce::String (t, 1);
        std::cout << " s" << std::endl;
        std::cout << "  alle Pads fertig nach " << juce::String (padsAfter, 1) << " s (" << padsCalls << " Abschnitte), vox-Tags:";
        for (int pad = 0; pad < dig::kNumPads; ++pad)
            std::cout << " " << (pad + 1) << "=" << (dig::chopHasVocals (*set, rec->chops[(size_t) pad]) == 1 ? "vox" : "-");
        std::cout << std::endl;
        // Drums je Pad aus dem DRUMS-Stem als 16tel-Raster (K = Kick, S = Snare, H = Hi-Hat)
        for (int pad = 0; pad < dig::kNumPads; ++pad)
        {
            const auto& chop = rec->chops[(size_t) pad];
            const double loopBeats = chop.bars > 0 ? 4.0 * chop.bars : dig::frameToBeat (tempo.beats, tempo.bpm, rec->audio.sampleRate, chop.start, chop.end());
            const auto hits = dig::detectDrumHits (set->stems[(size_t) dig::kStemDrums].toFloat(), chop.start, chop.end());
            const auto notes = dig::drumNotes (hits, tempo.beats, tempo.bpm, rec->audio.sampleRate, chop.start, loopBeats);
            const int steps = std::min (64, (int) std::lround (loopBeats * 4.0));
            std::cout << "  Pad " << (pad + 1) << " (" << chop.bars << " bars, " << notes.size() << " Noten)" << std::endl;
            for (const auto& [noteNumber, letter] : { std::pair<int, char> { dig::kHatNote, 'H' }, { dig::kSnareNote, 'S' }, { dig::kKickNote, 'K' } })
            {
                std::string row ((size_t) steps, '.');
                for (const auto& n : notes)
                    if (n.note == noteNumber)
                    {
                        const int step = (int) std::lround (n.beat * 4.0);
                        if (step >= 0 && step < steps)
                            row[(size_t) step] = letter;
                    }
                for (int st = steps - 4; st > 0; st -= 4)
                    row.insert ((size_t) st, 1, st % 16 == 0 ? '|' : ' ');
                std::cout << "    " << letter << " " << row << std::endl;
            }
            // Bass (BASS-Stem) + Akkorde (MUSIC-Stem)
            const auto bass = dig::transcribeBass (set->stems[(size_t) dig::kStemBass].toFloat(), chop.start, loopBeats, tempo.beats, tempo.bpm, key.tuningCents);
            std::cout << "    Bass:";
            for (const auto& n : bass)
                std::cout << " " << juce::String (n.beat, 2) << "=" << dig::pitchClassName (n.note % 12) << (n.note / 12 - 1)
                          << "(" << juce::String (n.length, 2) << ")";
            std::cout << std::endl << "    Akkorde:";
            for (const auto& c : dig::detectChords (set->stems[(size_t) dig::kStemMusic].toFloat(), chop.start, loopBeats, tempo.beats, tempo.bpm, key.tuningCents))
                std::cout << " " << juce::String (c.beat, 0) << "+" << juce::String (c.length, 0) << "=" << dig::chordName (c.root, c.minor);
            std::cout << std::endl;
        }
        if (outDir != juce::File())
        {
            outDir.createDirectory();
            for (int s = 0; s < dig::kNumStems; ++s)
            {
                const auto st = set->stems[(size_t) s].toFloat();
                juce::AudioBuffer<float> buf (st.isStereo() ? 2 : 1, (int) st.numFrames);
                buf.copyFrom (0, 0, st.left.data(), (int) st.numFrames);
                if (st.isStereo())
                    buf.copyFrom (1, 0, st.right.data(), (int) st.numFrames);
                juce::WavAudioFormat wav;
                auto target = outDir.getChildFile (file.getFileNameWithoutExtension() + " - " + dig::stemName (s) + ".wav");
                target.deleteFile();
                std::unique_ptr<juce::OutputStream> stream (target.createOutputStream());
                if (stream != nullptr)
                    if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                                       .withSampleRate (st.sampleRate)
                                                                       .withNumChannels (buf.getNumChannels())
                                                                       .withBitsPerSample (24)))
                        writer->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
            }
            std::cout << "Stems geschrieben nach " << outDir.getFullPathName() << std::endl;
        }
        return 0;
    }

    // Settings: Tests und Snapshots nie mit der Datei des Nutzers (Voreinstellungen, leere Datei)
    void useTestSettingsFile()
    {
        AppSettings::fileOverride = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DigTests-Settings.xml");
        AppSettings::fileOverride.deleteFile();
    }

    // only: leer = alle Tests, sonst nur die Gruppe mit diesem Namen (z. B. „Stems“)
    int runUnitTests (const juce::String& only = {})
    {
        // Trennung nur in den Stem-Tests (sonst rechnet jeder Ladevorgang im Hintergrund mit)
        DigAudioProcessor::stemsByDefault = false;
        // Eigener Stem-Cache für Tests (leer am Anfang) – nie der echte Ordner des Nutzers
        const auto cacheDir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DigTests-StemCache");
        cacheDir.deleteRecursively();
        DigAudioProcessor::stemCacheDirectory = cacheDir;
        useTestSettingsFile();
        juce::UnitTestRunner runner;
        runner.setAssertOnFailure (false);
        if (only.isEmpty())
            runner.runTestsInCategory ("DIG");
        else
        {
            // mehrere Gruppen mit Komma: --only "Filter,Fetch im Plugin"
            juce::StringArray names;
            names.addTokens (only, ",", "");
            names.trim();
            juce::Array<juce::UnitTest*> selected;
            for (auto* t : juce::UnitTest::getTestsInCategory ("DIG"))
                if (names.contains (t->getName()))
                    selected.add (t);
            if (selected.size() != names.size())
            {
                std::cout << "Unbekannte Testgruppe in: " << only << std::endl;
                return 1;
            }
            runner.runTests (selected);
        }

        int failures = 0, passes = 0;
        juce::StringArray failed;   // alle Fehler gesammelt, damit niemand im langen Protokoll suchen muss
        for (int i = 0; i < runner.getNumResults(); ++i)
        {
            const auto* result = runner.getResult (i);
            failures += result->failures;
            passes += result->passes;
            for (const auto& message : result->messages)
                failed.add ("  " + juce::String (failed.size() + 1) + ") " + result->unitTestName + " / " + result->subcategoryName
                            + "\n     " + message.fromFirstOccurrenceOf ("!!! ", false, false));
        }

        if (! failed.isEmpty())
            std::cout << "\n========== FEHLER (" << failures << ") ==========\n" << failed.joinIntoString ("\n") << std::endl;
        std::cout << "\nErgebnis: " << passes << " Prüfungen bestanden, " << failures << " fehlgeschlagen" << std::endl;
        return failures > 0 ? 1 : 0;
    }
}

namespace
{
    // Gegenprobe gegen das echte Discogs: höchstens eine Abfrage pro 1,1 s, Token nur im Header
    int digLive (const juce::StringArray& args)
    {
        const auto tokenFile = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                                   .getChildFile ("Application Support/Crate Cat/discogs-token");
        const auto token = tokenFile.loadFileAsString().trim();
        if (token.isEmpty())
        {
            std::cout << "Kein Token – erst ./Tools/discogs-token.sh ausführen" << std::endl;
            return 1;
        }
        namespace dc = dig::discogs;
        dc::Filter f;
        int runs = 5;
        for (const auto& a : args)
        {
            const auto key = a.upToFirstOccurrenceOf ("=", false, false), value = a.fromFirstOccurrenceOf ("=", false, false);
            if (key == "style") f.styles.push_back (value.toStdString());
            if (key == "genre") f.genres.push_back (value.toStdString());
            if (key == "country") f.countries.push_back (value.toStdString());
            if (key == "year") { f.yearFrom = value.upToFirstOccurrenceOf ("-", false, false).getIntValue();
                                 f.yearTo = value.contains ("-") ? value.fromFirstOccurrenceOf ("-", false, false).getIntValue() : f.yearFrom; }
            if (key == "pop") f.popularity = value == "hits" ? dc::Popularity::hits : value == "known" ? dc::Popularity::known
                                           : value == "deep" ? dc::Popularity::deep : value == "obscure" ? dc::Popularity::obscure
                                           : value == "unheard" ? dc::Popularity::unheard : dc::Popularity::any;
            if (key == "label") f.tags.push_back ({ "", "", value.toStdString() });
            if (key == "runs") runs = juce::jlimit (1, 30, value.getIntValue());
        }
        std::set<int64_t> seen;
        int ok = 0;
        auto lastCall = juce::Time::getMillisecondCounterHiRes() - 2000.0;
        for (int run = 0; run < runs; ++run)
        {
            dc::Digger d (f, (uint32_t) juce::Random::getSystemRandom().nextInt(), seen);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            while (! d.isDone())
            {
                const auto wait = 1100.0 - (juce::Time::getMillisecondCounterHiRes() - lastCall);
                if (wait > 0)
                    juce::Thread::sleep ((int) wait);
                lastCall = juce::Time::getMillisecondCounterHiRes();
                int status = 0;
                const auto path = d.nextRequest();
                auto stream = juce::URL ("https://api.discogs.com" + path).createInputStream (
                    juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                        .withExtraHeaders ("User-Agent: CrateCat/0.2 +https://github.com/matchagoat/crate-cat\r\nAuthorization: Discogs token=" + token)
                        .withConnectionTimeoutMs (15000)
                        .withStatusCode (&status));
                const auto body = stream != nullptr ? stream->readEntireStreamAsString() : juce::String();
                std::cout << "    " << status << "  " << path << std::endl;
                d.feed (stream != nullptr ? status : 0, body);
            }
            const double secs = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
            if (d.succeeded())
            {
                const auto& r = d.getRelease();
                seen.insert (r.id);
                ++ok;
                std::cout << "OK  " << r.artist << " – " << r.title << " (" << r.year << ", " << r.country << ", have " << r.have
                          << ")  ▸ " << r.chosen.title << " " << r.chosen.seconds << " s  " << r.chosen.url
                          << "  [" << d.getRequestCount() << " Abfragen, " << juce::String (secs, 1) << " s, Treffer "
                          << d.getTotalMatches() << "]" << std::endl;
            }
            else
                std::cout << "FEHLER  " << d.getError() << "  [" << d.getRequestCount() << " Abfragen]" << std::endl;
        }
        std::cout << "\n" << ok << " von " << runs << " Platten gefunden" << std::endl;
        return ok == runs ? 0 : 1;
    }

    dig::discogs::Filter parseFilter (const juce::StringArray& args, int& runs)
    {
        namespace dc = dig::discogs;
        dc::Filter f;
        for (const auto& a : args)
        {
            const auto key = a.upToFirstOccurrenceOf ("=", false, false), value = a.fromFirstOccurrenceOf ("=", false, false);
            if (key == "style") f.styles.push_back (value.toStdString());
            if (key == "genre") f.genres.push_back (value.toStdString());
            if (key == "country") f.countries.push_back (value.toStdString());
            if (key == "year") { f.yearFrom = value.upToFirstOccurrenceOf ("-", false, false).getIntValue();
                                 f.yearTo = value.contains ("-") ? value.fromFirstOccurrenceOf ("-", false, false).getIntValue() : f.yearFrom; }
            if (key == "pop") f.popularity = value == "hits" ? dc::Popularity::hits : value == "known" ? dc::Popularity::known
                                           : value == "deep" ? dc::Popularity::deep : value == "obscure" ? dc::Popularity::obscure
                                           : value == "unheard" ? dc::Popularity::unheard : dc::Popularity::any;
            if (key == "label") f.tags.push_back ({ "", "", value.toStdString() });
            if (key == "runs") runs = juce::jlimit (1, 30, value.getIntValue());
        }
        return f;
    }

    // Ende-zu-Ende wie im Plugin: RecordFetcher (echtes Discogs + yt-dlp) und danach Crate Cats Lader
    int fetchLive (const juce::StringArray& args)
    {
        int runs = 2;
        const auto filter = parseFilter (args, runs);
        int ok = 0;
        juce::File lastFile;
        dig::fetch::RecordFetcher fetcher ([&lastFile] (const juce::File& f, const dig::discogs::Release&) { lastFile = f; });
        for (int run = 0; run < runs; ++run)
        {
            lastFile = juce::File();
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            fetcher.start (filter);
            juce::String lastStep;
            while (! fetcher.waitUntilIdle (250))
            {
                const auto st = fetcher.getStatus();
                const auto step = st.step + (st.state == dig::fetch::Status::State::downloading
                                                 ? " " + juce::String ((int) (st.progress * 10.0) * 10) + "%" : juce::String());
                if (step != lastStep)
                    std::cout << "    " << juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 1) << " s  " << step << std::endl;
                lastStep = step;
            }
            const auto st = fetcher.getStatus();
            const double secs = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
            if (st.state != dig::fetch::Status::State::done)
            {
                std::cout << "FEHLER  " << st.message << std::endl;
                continue;
            }
            std::cout << "GEHOLT  " << st.release.artist << " – " << st.release.title << " (" << st.release.year << ")  "
                      << juce::String (secs, 1) << " s" << (st.fromCache ? " (Cache)" : "") << "\n        " << st.file.getFullPathName() << std::endl;
            // Platten-Info + Pixel-Cover (als Textbild)
            const auto info = dig::readRecordInfo (st.file);
            if (! info.has_value())
                std::cout << "        ohne record.json" << std::endl;
            else
            {
                std::cout << "        " << info->details() << (info->hasCover ? "  · Cover:" : "  · ohne Cover") << std::endl;
                if (info->hasCover)
                    for (int y = 0; y < dig::kCoverCells; ++y)
                    {
                        std::string row = "        ";
                        for (int x = 0; x < dig::kCoverCells; ++x)
                        {
                            const char c = " .:o@"[info->cover[(size_t) (y * dig::kCoverCells + x)]];
                            row += c;
                            row += c;
                        }
                        std::cout << row << std::endl;
                    }
            }
            if (lastFile == st.file && info.has_value() && checkLoad (st.file) == 0)
                ++ok;
        }
        std::cout << "\n" << ok << " von " << runs << " Platten geholt und geladen" << std::endl;
        return ok == runs ? 0 : 1;
    }
}

#if JUCE_WINDOWS
 #include <windows.h>
 #include <dbghelp.h>
 #include <cstdio>
 #pragma comment (lib, "dbghelp.lib")

// JUCE schreibt Testmeldungen unter Windows nur in den Debugger – im CI sollen sie auf die Konsole
struct ConsoleLogger final : juce::Logger
{
    void logMessage (const juce::String& message) override { std::cout << message.toRawUTF8() << std::endl; }
};

// CI-Diagnose: bei schweren Fehlern (Stapelüberlauf, Zugriffsfehler) den Aufrufstapel mit Datei/Zeile ausgeben
static LONG WINAPI printCrashStack (EXCEPTION_POINTERS* info)
{
    const auto code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    static LONG once = 0;
    if (InterlockedExchange (&once, 1) != 0)
        return EXCEPTION_CONTINUE_SEARCH;
    std::fprintf (stdout, "\n*** DIGCRASH 0x%08lX in Thread %lu\n", (unsigned long) code, GetCurrentThreadId());
    const HANDLE process = GetCurrentProcess();
    SymSetOptions (SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize (process, nullptr, TRUE);
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 frame {};
    frame.AddrPC.Offset = ctx.Rip;    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp; frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp; frame.AddrStack.Mode = AddrModeFlat;
    static char symbolBuffer[sizeof (SYMBOL_INFO) + 512];
    DWORD64 lastPc = 0;
    int repeats = 0;
    for (int i = 0; i < 400 && StackWalk64 (IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &ctx, nullptr,
                                             SymFunctionTableAccess64, SymGetModuleBase64, nullptr); ++i)
    {
        const DWORD64 pc = frame.AddrPC.Offset;
        if (pc == lastPc && ++repeats > 3)
            continue;   // Rekursion: nicht hundertfach dieselbe Zeile
        if (pc != lastPc)
            repeats = 0;
        lastPc = pc;
        auto* sym = reinterpret_cast<SYMBOL_INFO*> (symbolBuffer);
        sym->SizeOfStruct = sizeof (SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line { sizeof (IMAGEHLP_LINE64) };
        DWORD lineDisp = 0;
        const bool hasSym = SymFromAddr (process, pc, &disp, sym) != FALSE;
        const bool hasLine = SymGetLineFromAddr64 (process, pc, &lineDisp, &line) != FALSE;
        std::fprintf (stdout, "  #%02d %s  %s:%lu  (rsp %llx)\n", i, hasSym ? sym->Name : "?", hasLine ? line.FileName : "?",
                      hasLine ? (unsigned long) line.LineNumber : 0ul, (unsigned long long) frame.AddrStack.Offset);
    }
    std::fflush (stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;
   #if JUCE_WINDOWS
    std::cout << "DigTests gestartet" << std::endl;
    ULONG guarantee = 128 * 1024;   // Platz, damit der Melder auch bei Stapelüberlauf noch laufen kann
    SetThreadStackGuarantee (&guarantee);
    AddVectoredExceptionHandler (1, printCrashStack);
    ConsoleLogger consoleLogger;
    juce::Logger::setCurrentLogger (&consoleLogger);
    const struct ResetLogger { ~ResetLogger() { juce::Logger::setCurrentLogger (nullptr); } } resetLogger;
   #endif

    if (argc >= 3 && juce::String (argv[1]) == "--load")
        return checkLoad (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])));

    if (argc >= 3 && juce::String (argv[1]) == "--analyze")
        return analyzeFile (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])));

    if (argc >= 3 && juce::String (argv[1]) == "--snapshot")
    {
        useTestSettingsFile();
        return writeSnapshots (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
    }

    if (argc >= 3 && juce::String (argv[1]) == "--perf")
        return useTestSettingsFile(), measurePerformance (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])));

    if (argc >= 3 && juce::String (argv[1]) == "--stems")
        return separateFile (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])),
                             argc >= 4 ? juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[3]))
                                       : juce::File());

    // DigTests --count: echtes Discogs zählen lassen – ein paar typische Auswahlen
    if (argc >= 2 && juce::String (argv[1]) == "--count")
    {
        namespace flt = dig::filter;
        auto japan = flt::anySelection();
        japan.countries = { "Japan" };
        japan.styles = { "jazz", "psych" };
        japan.decades = { 1970, 1980 };
        auto lib = flt::anySelection();
        lib.styles = { "library" };
        auto none = flt::anySelection();
        none.countries = { "Greenland" };
        none.styles = { "bollywood" };
        none.decades = { 1960 };
        const std::pair<const char*, flt::Selection> cases[] = {
            { "Startauswahl", flt::defaultSelection() }, { "alles Any", flt::anySelection() },
            { "Japan · Jazz + Psych · 70s-80s", japan }, { "Library (18 Labels)", lib }, { "Greenland · Bollywood · 60s", none } };
        int failures = 0;
        dig::fetch::CatalogCounter counter;
        for (const auto& [name, sel] : cases)
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const int before = counter.getRequestsSent();
            counter.request (flt::countQueries (sel));
            counter.waitUntilIdle (60000);
            const auto r = counter.getResult();
            const bool ok = r.state == dig::fetch::CountResult::State::done;
            failures += ok ? 0 : 1;
            std::cout << (ok ? "OK  " : "FEHLER  ") << name << ": " << (r.partial ? "> " : "~ ")
                      << flt::countText (r.total) << "  [" << (counter.getRequestsSent() - before) << " Abfragen, "
                      << juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 1) << " s] "
                      << r.message << std::endl;
        }
        return failures == 0 ? 0 : 1;
    }

    if (argc >= 2 && juce::String (argv[1]) == "--dig")
    {
        juce::StringArray args;
        for (int i = 2; i < argc; ++i)
            args.add (juce::String::fromUTF8 (argv[i]));
        return digLive (args);
    }

    if (argc >= 2 && juce::String (argv[1]) == "--fetch")
    {
        juce::StringArray args;
        for (int i = 2; i < argc; ++i)
            args.add (juce::String::fromUTF8 (argv[i]));
        return fetchLive (args);
    }

    if (argc >= 3 && juce::String (argv[1]) == "--only")
        return runUnitTests (juce::String::fromUTF8 (argv[2]));   // DigTests --only Stems

    return runUnitTests();
}
