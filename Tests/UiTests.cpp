#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"
#include "Plugin/PluginEditor.h"
#include "Plugin/Exporter.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/EditorLayout.h"
#include "Plugin/Ui/EditorTexts.h"
#include "TestHelpers.h"

#include <functional>
#include <set>

// Fenster – Tooltips (Board 04), Größe
using testing::u8;

namespace
{
    // Alle Bedienelemente (Knöpfe, Regler, eigene klickbare Teile) ohne Tooltip, mit Pfad zum Finden
    juce::StringArray elementsWithoutTooltip (juce::Component& root)
    {
        juce::StringArray missing;
        std::function<void (juce::Component&, juce::String)> walk = [&] (juce::Component& c, juce::String path)
        {
            for (auto* child : c.getChildren())
            {
                if (! child->isVisible())
                    continue;
                const auto name = path + "/" + (child->getName().isNotEmpty() ? child->getName()
                                                                                : juce::String (typeid (*child).name()));
                // Knöpfe, Regler und alle eigenen Teile, die einen Tooltip haben können (Pads, Übersicht, Raster, Länderliste …)
                const bool interactive = dynamic_cast<juce::Button*> (child) != nullptr || dynamic_cast<juce::Slider*> (child) != nullptr
                                         || dynamic_cast<juce::SettableTooltipClient*> (child) != nullptr;
                bool clicksSelf = true, clicksChildren = true;
                child->getInterceptsMouseClicks (clicksSelf, clicksChildren);
                if (interactive && ! clicksSelf && dynamic_cast<juce::Button*> (child) == nullptr)
                    missing.add (name + u8 (" (nimmt keine Maus: Tooltip erscheint nie)"));
                if (interactive)
                {
                    auto* tip = dynamic_cast<juce::TooltipClient*> (child);
                    if (tip == nullptr || tip->getTooltip().trim().isEmpty())
                        missing.add (name + (dynamic_cast<juce::Button*> (child) != nullptr
                                                 ? " „" + dynamic_cast<juce::Button*> (child)->getButtonText() + "“" : juce::String()));
                }
                walk (*child, name);
            }
        };
        walk (root, {});
        return missing;
    }
}

class UiTests final : public juce::UnitTest
{
public:
    UiTests() : juce::UnitTest ("Fenster", "DIG") {}

    void runTest() override
    {
        beginTest (u8 ("Tooltips (Board 04): jedes Bedienelement hat einen, und sie werden überhaupt angezeigt"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            testing::TempDir tmp;
            const auto song = tmp.file ("Song.wav");
            testing::writeWav (song, 44100.0, 44100 * 12, 2, [] (int i, int)
            {
                return (i % 22050) < 2000 ? 0.5f : 0.1f * (float) std::sin (0.03 * i);
            });
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();

            // JUCE zeigt Tooltips nur, wenn es ein TooltipWindow gibt – im Plugin muss es im Fenster selbst liegen
            bool hasTooltipWindow = false;
            for (auto* c : editor->getChildren())
                hasTooltipWindow = hasTooltipWindow || dynamic_cast<juce::TooltipWindow*> (c) != nullptr;
            expect (hasTooltipWindow, u8 ("kein TooltipWindow: Tooltips erscheinen nie"));

            auto missing = elementsWithoutTooltip (*editor);
            expect (missing.isEmpty(), u8 ("PADS-Seite ohne Tooltip: ") + missing.joinIntoString (" · "));

            editor->showSeqPage (true);
            editor->refreshFromProcessor();
            missing = elementsWithoutTooltip (*editor);
            expect (missing.isEmpty(), u8 ("SEQ-Seite ohne Tooltip: ") + missing.joinIntoString (" · "));
            editor->showSeqPage (false);

            editor->getFilterBar().onClick();
            missing = elementsWithoutTooltip (editor->getFilterSheet());
            expect (missing.isEmpty(), u8 ("Filter-Sheet ohne Tooltip: ") + missing.joinIntoString (" · "));
            editor->getFilterSheet().showCountryList (true);
            missing = elementsWithoutTooltip (editor->getFilterSheet());
            expect (missing.isEmpty(), u8 ("Länderliste ohne Tooltip: ") + missing.joinIntoString (" · "));
            editor->getFilterSheet().close();
        }

        beginTest (u8 ("Fähnchen mit der Maus ziehen: Griff, Vorschau rastet ein, Loslassen verschiebt; Klick allein nicht"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            testing::TempDir tmp;
            const auto song = tmp.file ("Beat.wav");
            testing::writeWav (song, 44100.0, 44100 * 40, 2, [] (int i, int)   // 120 BPM, 40 s
            {
                const int k = i % 22050;
                return (k < 3000 ? 0.7f * (float) std::exp (-k / 500.0) : 0.0f) + 0.05f * (float) std::sin (0.03 * i);
            });
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            auto& ov = editor->getOverview();
            const auto before = p.getRecordStatus();
            expect (before.beats != nullptr && ! before.beats->empty(), u8 ("Tempo erkannt"));
            if (before.beats == nullptr || before.beats->empty())
                return;

            const int pad = 2;
            const int x = ov.markerX (pad);
            expect (x >= 0);
            expectEquals (ov.flagAt ({ x + 4, 5 }), pad, u8 ("Fähnchen greifbar"));
            expectEquals (ov.flagAt ({ x + 4, 40 }), -1, u8 ("in der Wellenform kein Griff"));
            // Trefferfläche 16 × 16 (sichtbar 9 × 11)
            expectEquals (ov.flagAt ({ x - 3, 0 }), pad, u8 ("Fähnchen links daneben greifbar"));
            expectEquals (ov.flagAt ({ x + 12, 15 }), pad, u8 ("Fähnchen rechts unten greifbar"));
            expectEquals (ov.flagAt ({ x + 4, 16 }), -1);
            {
                // Würfel, Griffe, ◀ ▶: mindestens 24 px treffbar
                auto& padCard = editor->getPad (0);
                expect (padCard.getDiceButton().getWidth() >= 24 && padCard.getDiceButton().getHeight() >= 24,
                        padCard.getDiceButton().getBounds().toString());
                expect (padCard.getWavGrip().getHeight() >= 24 && padCard.getMidiGrip().getHeight() >= 24);
                expect (padCard.getLocalBounds().contains (padCard.getDiceButton().getBounds()));
                expect (padCard.getLocalBounds().contains (padCard.getMidiGrip().getBounds()));
                expect (! padCard.getWavGrip().getBounds().intersects (padCard.getMidiGrip().getBounds()));
                expect (editor->getBackButton().getWidth() >= 24 && editor->getBackButton().getHeight() >= 24);
                expect (editor->getForwardButton().getWidth() >= 24 && editor->getForwardButton().getHeight() >= 24);
                expect (! editor->getBackButton().getBounds().intersects (editor->getForwardButton().getBounds()));
            }
            expect (ov.getTooltip().contains ("drag a flag"), ov.getTooltip());

            const auto mouse = juce::Desktop::getInstance().getMainMouseSource();
            const auto event = [&] (juce::Point<float> pos, bool dragged)
            {
                return juce::MouseEvent (mouse, pos, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                         &ov, &ov, juce::Time::getCurrentTime(), juce::Point<float> ((float) x + 4.0f, 5.0f),
                                         juce::Time::getCurrentTime(), 1, dragged);
            };
            // nur klicken: nichts verschiebt sich
            ov.mouseDown (event ({ (float) x + 4.0f, 5.0f }, false));
            expectEquals (ov.getDraggedPad(), pad);
            ov.mouseUp (event ({ (float) x + 4.0f, 5.0f }, false));
            expect (p.getRecordStatus().chopStartFrame[(size_t) pad] == before.chopStartFrame[(size_t) pad]);

            // ziehen: Vorschau auf einem Beat, Loslassen übernimmt
            const int dx = x > ov.getWidth() / 2 ? -60 : 60;
            ov.mouseDown (event ({ (float) x + 4.0f, 5.0f }, false));
            ov.mouseDrag (event ({ (float) (x + 4 + dx), 9.0f }, true));
            const auto preview = ov.getDragPreview();
            expect (preview.has_value());
            const std::set<int64_t> beatSet (before.beats->begin(), before.beats->end());
            if (preview.has_value())
                expect (beatSet.count (preview->start) == 1, u8 ("Vorschau auf einem Beat"));
            expect (p.getRecordStatus().chopStartFrame[(size_t) pad] == before.chopStartFrame[(size_t) pad], u8 ("erst beim Loslassen"));
            ov.mouseUp (event ({ (float) (x + 4 + dx), 9.0f }, true));
            const auto after = p.getRecordStatus();
            expect (ov.getDraggedPad() < 0 && ! ov.getDragPreview().has_value());
            expect (preview.has_value() && after.chopStartFrame[(size_t) pad] == preview->start, u8 ("übernommen"));
            expect (std::abs (ov.markerX (pad) - (x + dx)) <= 6, u8 ("Fähnchen sitzt, wo es losgelassen wurde: ")
                                                                    + juce::String (ov.markerX (pad)) + " / " + juce::String (x + dx));
            expectEquals (p.getSelectedPad(), pad);
            expect (after.chopIsAlternative[(size_t) pad], u8 ("Würfel am Pad zeigt „zurück“"));
        }

        beginTest (u8 ("gewähltes Pad ist markiert (Rahmen), ½ / 2× wirkt sichtbar dort"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            testing::TempDir tmp;
            const auto song = tmp.file ("Beat.wav");
            testing::writeWav (song, 44100.0, 44100 * 40, 2, [] (int i, int)
            {
                const int k = i % 22050;
                return (k < 3000 ? 0.7f * (float) std::exp (-k / 500.0) : 0.0f) + 0.05f * (float) std::sin (0.03 * i);
            });
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto selectedPads = [editor]
            {
                juce::String s;
                for (int i = 0; i < dig::kNumPads; ++i)
                    if (editor->getPad (i).isSelected())
                        s << (i + 1);
                return s;
            };
            editor->refreshFromProcessor();
            expectEquals (selectedPads(), juce::String(), u8 ("ohne Platte kein Rahmen"));
            p.loadFile (song);
            editor->refreshFromProcessor();
            expectEquals (selectedPads(), juce::String(), u8 ("erste Platte lädt noch: kein Rahmen"));
            expect (p.waitForLoadToFinish (20000));
            editor->refreshFromProcessor();
            expectEquals (selectedPads(), juce::String (p.getSelectedPad() + 1), u8 ("genau ein Pad markiert"));

            p.selectPad (2);
            editor->refreshFromProcessor();
            expectEquals (selectedPads(), juce::String ("3"));
            const auto chopBefore = editor->getPad (2).getChopText();
            const auto otherBefore = editor->getPad (0).getChopText();
            auto& resize = editor->getHalfButton().isEnabled() ? editor->getHalfButton() : editor->getDoubleButton();
            expect (resize.isEnabled());
            resize.onClick();
            expect (editor->getPad (2).getChopText() != chopBefore, u8 ("Länge am markierten Pad geändert"));
            expectEquals (editor->getPad (0).getChopText(), otherBefore, u8 ("andere Pads bleiben"));
            expectEquals (selectedPads(), juce::String ("3"), u8 ("Rahmen bleibt an Pad 3"));

            // nächste Platte lädt -> Rahmen bleibt stehen (verschwindet nicht kurz)
            p.loadFile (song);
            editor->refreshFromProcessor();
            expectEquals (selectedPads(), juce::String (p.getSelectedPad() + 1), u8 ("beim Laden bleibt der Rahmen"));
            expect (p.waitForLoadToFinish (20000));
            editor->refreshFromProcessor();
            expectEquals (selectedPads(), juce::String (p.getSelectedPad() + 1));
        }

        beginTest (u8 ("Pad-Karte ohne Notenname (nur im Tooltip), Inspektor zeigt „PAD n“ / Länge / Stelle · Rolle"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            testing::TempDir tmp;
            const auto song = tmp.file ("Beat.wav");
            testing::writeWav (song, 44100.0, 44100 * 40, 2, [] (int i, int)
            {
                const int k = i % 22050;
                return (k < 3000 ? 0.7f * (float) std::exp (-k / 500.0) : 0.0f) + 0.05f * (float) std::sin (0.03 * i);
            });
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            auto lines = editor->getInspectorLines();
            expectEquals (lines[0], dig::theme::text ("PAD –"), u8 ("ohne Platte: „PAD –“"));
            expectEquals (lines[1], dig::theme::text ("–"));
            for (int i = 0; i < dig::kNumPads; ++i)
            {
                auto& pad = editor->getPad (i);
                const juce::String note (dig::kPadNoteNames[i]);
                expect (! pad.getHeadLabels().contains (note), u8 ("Notenname nicht mehr auf der Karte: Pad ") + juce::String (i + 1));
                expect (pad.getTooltip().contains (note), u8 ("Notenname steht im Tooltip: Pad ") + juce::String (i + 1));
                expectEquals (pad.getHeadLabels()[0],
                              juce::String::charToString ((juce::juce_wchar) dig::kPadKeys[i]).toUpperCase(), u8 ("Taste zuerst"));
            }
            expectEquals (editor->getPad (5).getHeadLabels()[1], juce::String ("drums"), u8 ("Tag neben dem Tastenkasten"));

            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            p.selectPad (2);
            editor->refreshFromProcessor();
            lines = editor->getInspectorLines();
            expectEquals (lines[0], juce::String ("PAD 3"));
            const auto chop = editor->getPad (2).getChopText();
            expect (chop.toUpperCase().startsWith (lines[1]) && lines[1] != dig::theme::text ("–"),
                    u8 ("Länge wie auf der Karte: ") + lines[1] + " / " + chop);
            expect (lines[2].endsWith ("LOOP") && lines[2].contains (":"), u8 ("Stelle · Rolle: ") + lines[2]);
            p.selectPad (6);
            editor->refreshFromProcessor();
            expect (editor->getInspectorLines()[2].endsWith ("WILD"));
            expect (editor->getHalfButton().getTooltip().contains (dig::theme::text ("½ shorter")), u8 ("Satz wandert in den Tooltip"));
            expect (editor->getDoubleButton().getTooltip().contains (dig::theme::text ("2× longer")));
        }

        beginTest (u8 ("Modusleiste über den Pads – LOOP TRIG GATE PICK links, PADS SEQ rechts; auf SEQ nur PADS / SEQ"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto l = dig::ui::computeLayout ({ 0, 0, DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight });
            const auto pad1 = editor->getPad (0).getBounds();
            const std::vector<std::pair<const char*, juce::Component*>> strip {
                { "LOOP", &editor->getLoopButton() }, { "TRIG", &editor->getTrigButton() }, { "GATE", &editor->getGateButton() },
                { "PICK", &editor->getPickButton() }, { "PADS", &editor->getPadsPageButton() }, { "SEQ", &editor->getSeqPageButton() } };
            for (size_t i = 0; i < strip.size(); ++i)
            {
                const auto b = strip[i].second->getBounds();
                expect (l.padsModule.contains (b), juce::String (strip[i].first) + u8 (" liegt in 03"));
                expect (l.modeStrip.contains (b), juce::String (strip[i].first) + u8 (" liegt in der Modusleiste"));
                expect (b.getBottom() <= pad1.getY(), juce::String (strip[i].first) + u8 (" über Pad 1"));
                for (size_t j = i + 1; j < strip.size(); ++j)
                    expect (! b.intersects (strip[j].second->getBounds()), juce::String (strip[i].first) + " / " + strip[j].first);
                expect (! l.display.intersects (b) && ! l.top.intersects (b), u8 ("nicht mehr in Kopfzeile oder 02"));
            }
            expect (editor->getPickButton().getX() < editor->getPadsPageButton().getX());
            expectEquals (pad1.getWidth(), 202);
            expectEquals (pad1.getHeight(), 123);
            for (int i = 0; i < dig::kNumPads; ++i)
                expect (l.padArea.contains (editor->getPad (i).getBounds()));

            editor->showSeqPage (true);
            for (int i = 0; i < 4; ++i)
                expect (! strip[(size_t) i].second->isVisible(), juce::String (strip[(size_t) i].first) + u8 (" auf SEQ unsichtbar"));
            expect (editor->getPadsPageButton().isVisible() && editor->getSeqPageButton().isVisible());
            expect (editor->getSeqView().getBounds() == l.padArea, u8 ("Sequenzer füllt das Raster"));
            editor->showSeqPage (false);
            for (const auto& [caption, c] : strip)
                expect (c->isVisible(), juce::String (caption) + u8 (" auf PADS sichtbar"));
        }

        beginTest (u8 ("02 Tempo schmal (216), Display 624 breit, Übersicht ≥ 570, − + übereinander, Status passt"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto l = dig::ui::computeLayout ({ 0, 0, DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight });
            expectEquals (l.tempo.getWidth(), 216);
            expectEquals (l.display.getWidth(), 624);
            expect (editor->getOverview().getWidth() >= 570, juce::String (editor->getOverview().getWidth()));
            expect (l.display.contains (editor->getOverview().getBounds()));
            using dig::theme::pixelWidth;
            expect (editor->getBpmField().getWidth() > pixelWidth ("188,5", 4), u8 ("„188,5“ in Maßstab 4 passt"));
            const auto plus = editor->getBpmPlusButton().getBounds(), minus = editor->getBpmMinusButton().getBounds();
            expect (plus.getBottom() <= minus.getY() && plus.getX() == minus.getX(), u8 ("+ über −"));
            expect (plus.getX() >= l.bpmScreen.getRight() && l.tempo.contains (plus) && l.tempo.contains (minus));
            // Statustexte (mit SYNC-LED davor: 10 px) ohne „…“
            for (const auto& s : { dig::theme::text ("SYNC · DAW TEMPO"), juce::String ("Original 188,5"), juce::String ("no tempo found"),
                                   juce::String ("no host tempo"), juce::String ("sync off"), juce::String ("original tempo") })
                expect (pixelWidth (s.toUpperCase(), 1) + 10 <= l.tempoStatus.getWidth(), s);
        }

        beginTest (u8 ("Key in 02 unter dem BPM-Display, 05 Tone schmal (Pitch · TAPE · Tilt), Mischpult breiter"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto l = dig::ui::computeLayout ({ 0, 0, DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight });
            const auto key = editor->getKeyField().getBounds();
            expect (l.tempo.contains (key) && ! l.ton.intersects (key), u8 ("Key-Feld liegt in 02, nicht in 05"));
            expect (key.getY() >= l.bpmScreen.getBottom(), u8 ("unter dem BPM-Display"));
            const auto sync = editor->getSyncButton().getBounds();
            expect (l.tempo.contains (sync) && sync.getRight() <= key.getX() && sync.getBottom() == key.getBottom(), u8 ("SYNC links neben Key"));
            expect (l.tempo.contains (l.keyLabel) && l.keyLabel.getY() >= key.getBottom());
            expectEquals (l.ton.getWidth(), 228);
            expectEquals (l.mixer.getWidth(), 612);
            for (auto* c : std::initializer_list<juce::Component*> { &editor->getPitchSlider(), &editor->getTapeButton(),
                                                                   &editor->getTiltSlider() })
                expect (l.ton.contains (c->getBounds()));
            expect (editor->getPitchSlider().getRight() <= editor->getTapeButton().getX()
                    && editor->getTapeButton().getRight() <= editor->getTiltSlider().getX());
            for (int st = 0; st < dig::kNumStems; ++st)
            {
                expect (editor->getStemChannel (st).getWidth() >= 100, juce::String (editor->getStemChannel (st).getWidth()));
                expect (l.mixer.contains (editor->getStemChannel (st).getBounds()));
            }
            expect (l.ton.contains (l.pitchHint) && l.pitchHint.getWidth() >= 54);
        }

        beginTest (u8 ("eingebettete OFL-Schriften (Barlow für Ziffern, Nunito Sans für Beschriftung/Text) – überall gleich"));
        {
            using namespace dig::theme;
            const auto faceName = [] (const juce::Font& f) { return f.getTypefacePtr() != nullptr ? f.getTypefacePtr()->getName() : juce::String(); };
            expectEquals (faceName (digits (54.0f)), juce::String ("Barlow"));
            expectEquals (faceName (label (11.0f)), juce::String ("Nunito Sans"));
            expectEquals (faceName (font (12.0f)), juce::String ("Nunito Sans"));
            expect (fonts::Faces::getInstance()->digits->getStyle().containsIgnoreCase ("Bold"));
            expect (fonts::Faces::getInstance()->label->getStyle().containsIgnoreCase ("SemiBold"),
                    fonts::Faces::getInstance()->label->getStyle());
            expect (fonts::Faces::getInstance()->text->getStyle().containsIgnoreCase ("Regular"));
            expectEquals (font (12.0f).getHeight(), 12.0f);
            // Glyphen sind da (Ziffern, Großbuchstaben, ½ × – ·)
            for (const auto& s : { juce::String ("0123456789"), juce::String ("NEXT RECORD"), text ("½ 2× – ·") })
                expect (juce::GlyphArrangement::getStringWidthInt (label (11.0f), s) > 0, s);
        }

        beginTest (u8 ("Kopfzeile – Build-Nummer klein sichtbar, Version/Build-Zeit/Host im Logo-Tooltip und im Setup"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            expect (editor->getBuildText().startsWith ("B") && editor->getBuildText().substring (1).containsOnly ("0123456789"),
                    editor->getBuildText());
            const auto tip = editor->getLogoArea().getTooltip();
            expect (tip.contains ("Build " + editor->getBuildText().substring (1)) && tip.contains ("Test environment"), tip);
            expectEquals (editor->getSetupSheet().getBuildInfo(), tip);
            // Filterleiste hat den Platz von „Model 01“ und Build-Kasten bekommen; seit U2a teilt sie die Zeile mit
            // ☆ · NEXT RECORD · LOAD … (Spezifikation: 300 breit)
            expect (editor->getFilterBar().getWidth() >= 300, juce::String (editor->getFilterBar().getWidth()));
            // Logo-Fläche liegt unter den Sheets (fängt dort keine Klicks ab)
            auto& kids = editor->getContentPane().getChildren();
            expect (kids.indexOf (&editor->getLogoArea()) < kids.indexOf (&editor->getSetupSheet()));
            expect (kids.indexOf (&editor->getLogoArea()) < kids.indexOf (&editor->getFilterSheet()));
        }

        beginTest (u8 ("Modus-Erklärung im Tooltip der Statuszeile statt als 7-px-Satz"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            p.setPlayMode (dig::PlayMode::loop);
            p.setGateOn (true);
            editor->refreshFromProcessor();
            // ohne Platte steht dort „TAP A PAD“, nicht der Modus -> keine Modus-Erklärung
            expect (! editor->statusShowsMode());
            expect (editor->getStatusArea().getTooltip().isEmpty(), editor->getStatusArea().getTooltip());
            testing::TempDir tmp;
            const auto song = tmp.file ("Beat.wav");
            testing::writeWav (song, 44100.0, 44100 * 8, 2, [] (int i, int) { return 0.3f * (float) std::sin (0.03 * i); });
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            editor->refreshFromProcessor();
            expect (editor->statusShowsMode());
            expect (editor->getStatusArea().getTooltip().contains ("Let go to stop"), editor->getStatusArea().getTooltip());
            editor->getTrigButton().onClick();
            expect (editor->getStatusArea().getTooltip().startsWith ("TRIG"), editor->getStatusArea().getTooltip());
            expect (editor->getStatusArea().getTooltip().contains ("Plays once"), editor->getStatusArea().getTooltip());
        }

        beginTest (u8 ("Stem-Fortschritt rechts in der Statuszeile des Displays"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            testing::TempDir tmp;
            const auto song = tmp.file ("Song.wav");
            testing::writeWav (song, 44100.0, 44100 * 12, 2, [] (int i, int) { return 0.2f * (float) std::sin (0.03 * i); });
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            StemStatus st;
            st.state = StemStatus::State::running;
            st.progress = 0.64;
            st.recordId = p.getRecordStatus().recordId;
            p.setStemStatusForTests (st);
            editor->refreshFromProcessor();
            auto& badge = editor->getStemBadge();
            expect (badge.isVisible());
            expectEquals (badge.getText(), juce::String ("64 %"));
            // liegt im Display (über der Übersicht nichts verdeckt), rechts neben dem Statustext
            const auto overview = editor->getOverview().getBounds();
            expect (badge.getY() >= overview.getBottom(), badge.getBounds().toString() + " / " + overview.toString());
            expect (badge.getRight() <= overview.getRight() + 1 && badge.getX() > overview.getCentreX(), badge.getBounds().toString());
            expectEquals (badge.getBounds().getCentreY(), editor->getStatusArea().getBounds().getCentreY(), u8 ("in der Statuszeile"));
            // liegt über der Tooltip-Fläche der Statuszeile (eigener Tooltip bleibt erreichbar)
            auto& kids = editor->getContentPane().getChildren();
            expect (kids.indexOf (&badge) > kids.indexOf (&editor->getStatusArea()));
        }

        beginTest (u8 ("Tastenkürzel 1–7 (wählen ohne Spielen), , ., K, P; Pad-Tasten bleiben Pads"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            testing::TempDir tmp;
            const auto song = tmp.file ("Beat.wav");
            testing::writeWav (song, 44100.0, 44100 * 40, 2, [] (int i, int)
            {
                const int k = i % 22050;
                return (k < 3000 ? 0.7f * (float) std::exp (-k / 500.0) : 0.0f) + 0.05f * (float) std::sin (0.03 * i);
            });
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto key = [] (char c) { return juce::KeyPress (c, {}, (juce::juce_wchar) c); };
            editor->refreshFromProcessor();
            expect (! editor->keyPressed (key ('k')), u8 ("ohne Platte: K gesperrt -> nicht verbraucht"));
            expect (! editor->keyPressed (key ('p')));
            {
                const int selectedBefore = p.getSelectedPad();
                expect (! editor->keyPressed (key ('5')), u8 ("ohne Platte: Ziffer nicht verbraucht"));
                expectEquals (p.getSelectedPad(), selectedBefore);
            }
            p.loadFile (song);
            expect (p.waitForLoadToFinish (20000));
            editor->refreshFromProcessor();

            // 1–7 wählt, ohne zu spielen
            expect (editor->keyPressed (key ('4')));
            expectEquals (p.getSelectedPad(), 3);
            expect (editor->getPad (3).isSelected());
            juce::MidiBuffer midi;
            p.keyboardState.processNextMidiBuffer (midi, 0, 512, true);   // true: sonst sähe der Test noteOn nie
            expect (midi.isEmpty(), u8 ("Zifferntaste spielt nicht"));

            // , . = ½ / 2× am gewählten Pad (gehen auch auf deutscher Tastatur ohne ⌥)
            const auto before = editor->getPad (3).getChopText();
            const bool canHalf = editor->getHalfButton().isEnabled();
            expect (editor->keyPressed (key (canHalf ? ',' : '.')));
            expect (editor->getPad (3).getChopText() != before, editor->getPad (3).getChopText());

            // P = PICK (neue Stellen), K = keep
            const int chops = p.getRecordStatus().chopVersion;
            expect (editor->keyPressed (key ('p')));
            expect (p.getRecordStatus().chopVersion != chops, u8 ("P würfelt neu"));
            expect (! p.isCurrentRecordKept());
            expect (editor->keyPressed (juce::KeyPress ('K', juce::ModifierKeys::shiftModifier, 'K')), u8 ("auch groß"));
            expect (p.isCurrentRecordKept());
            // gehaltene Taste (Tasten-Wiederholung des Systems) löst nicht erneut aus – K kippt nicht hin und her
            expect (editor->keyPressed (juce::KeyPress ('K', juce::ModifierKeys::shiftModifier, 'K')), u8 ("Wiederholung verbraucht"));
            expect (p.isCurrentRecordKept(), u8 ("K gehalten: bleibt behalten"));
            expect (! editor->keyPressed (juce::KeyPress ('k', juce::ModifierKeys::commandModifier, 'k')), u8 ("⌘K gehört dem Host"));
            expect (p.isCurrentRecordKept());
            {
                const int chopsBefore = p.getRecordStatus().chopVersion;
                expect (editor->keyPressed (key ('p')));
                const int once = p.getRecordStatus().chopVersion;
                expect (editor->keyPressed (key ('p')) && editor->keyPressed (key ('p')));
                expect (once != chopsBefore && p.getRecordStatus().chopVersion == once, u8 ("P gehalten würfelt nur einmal"));
                editor->keyStateChanged (false);   // losgelassen -> nächster Druck wirkt wieder
                expect (editor->keyPressed (key ('k')));
                expect (! p.isCurrentRecordKept(), u8 ("neuer Druck nach dem Loslassen wirkt"));
                editor->keyStateChanged (false);
                expect (editor->keyPressed (key ('k')) && p.isCurrentRecordKept());
                editor->focusLost (juce::Component::focusChangedDirectly);   // Fokus weg setzt ebenfalls zurück
                expect (editor->keyPressed (key ('k')) && ! p.isCurrentRecordKept());
                editor->keyStateChanged (false);
            }

            // Pad-Tasten sind keine Kürzel; Tooltips nennen die Kürzel
            for (int i = 0; i < dig::kNumPads; ++i)
                expect (! editor->handleShortcut (key (dig::kPadKeys[i])), u8 ("Pad-Taste ist kein Kürzel"));
            for (const char c : { 'n', 'k', 'p', ',', '.', '1', '7' })
                expectEquals (dig::padForKey (c), -1, u8 ("Kürzel ist keine Pad-Taste"));
            expect (! editor->handleShortcut (key ('[')) && ! editor->handleShortcut (key (']')), u8 ("[ ] sind keine Kürzel mehr"));
            // Kürzel rufen onClick() direkt – keine dieser Tasten darf selbst umschalten
            for (auto* b : { (juce::Button*) &editor->getNextButton(), (juce::Button*) &editor->getKeepButton(), (juce::Button*) &editor->getPickButton(),
                             (juce::Button*) &editor->getHalfButton(), (juce::Button*) &editor->getDoubleButton(),
                             (juce::Button*) &editor->getBackButton(), (juce::Button*) &editor->getForwardButton() })
                expect (! b->getClickingTogglesState(), b->getName());
            expect (editor->getNextButton().getTooltip().contains ("key N"), editor->getNextButton().getTooltip());
            expect (editor->getPickButton().getTooltip().contains ("key P"));
            expect (editor->getKeepButton().getTooltip().contains ("key K"));
            expect (editor->getHalfButton().getTooltip().contains ("key ,") && editor->getDoubleButton().getTooltip().contains ("key ."));
            expect (editor->getBackButton().getTooltip().contains (u8 ("key ←")) && editor->getForwardButton().getTooltip().contains (u8 ("key →")));
            expect (editor->getPad (2).getTooltip().contains ("number key 3"), editor->getPad (2).getTooltip());
            // U4: Tasten wie das Raster – Q W E R oben, A S D unten (Karte + Tooltip)
            const char* const rasterKeys[] = { "Q", "W", "E", "R", "A", "S", "D" };
            for (int i = 0; i < dig::kNumPads; ++i)
            {
                expectEquals (editor->getPad (i).getHeadLabels()[0], juce::String (rasterKeys[i]));
                expect (editor->getPad (i).getTooltip().contains (juce::String ("key ") + rasterKeys[i]), editor->getPad (i).getTooltip());
            }
        }

        beginTest (u8 ("⚙ ▸ Tap quantize – Haken am aktiven Raster, Wahl geht an den Prozessor"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto ticked = [&]
            {
                juce::StringArray on;
                int count = 0;
                const auto menu = editor->buildSettingsMenu();
                for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
                    if (const auto& item = it.getItem(); item.itemID >= DigAudioProcessorEditor::kTapMenuBase
                                                         && item.itemID < DigAudioProcessorEditor::kTapMenuBase + 4)
                    {
                        ++count;
                        if (item.isTicked)
                            on.add (item.text);
                    }
                expectEquals (count, 4);
                return on.joinIntoString ("|");
            };
            expectEquals (ticked(), juce::String ("1/16"));   // Standard
            editor->chooseSettingsItem (DigAudioProcessorEditor::kTapMenuBase + 0);
            expect (p.getTapQuantize() == dig::TapQuantize::quarter);
            expectEquals (ticked(), juce::String ("1/4"));
            editor->chooseSettingsItem (DigAudioProcessorEditor::kTapMenuBase + 3);
            expect (p.getTapQuantize() == dig::TapQuantize::off);
        }

        beginTest (u8 ("⚙ ▸ Keys listet jedes Kürzel, nicht wählbar"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            juce::StringArray lines;
            const auto menu = editor->buildSettingsMenu();
            for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
            {
                const auto& item = it.getItem();
                if (item.itemID >= DigAudioProcessorEditor::kKeysMenuBase && item.itemID < DigAudioProcessorEditor::kKeysMenuBase + 20)
                {
                    expect (! item.isEnabled, item.text);
                    lines.add (item.text);
                }
            }
            expect (lines == editor->getShortcutLines(), lines.joinIntoString (" | "));
            expectEquals (lines.size(), 8);
            // Tasten wie in triggerShortcut / den Tooltips („key N“ …); Pad-Tasten aus dig::kPadKeys
            const juce::String all = lines.joinIntoString ("\n");
            for (int i = 0; i < dig::kNumPads; ++i)
                expect (lines[0].containsChar (juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) dig::kPadKeys[i])), lines[0]);
            for (const auto* k : { "N –", "K –", "P –", "1–7 –", ", . –", "← → –", "Space –" })
                expect (all.contains (u8 (k)), u8 (k));
            const auto oldSpace = p.getSettings().spaceBar;
            p.setSpaceBar (AppSettings::SpaceBar::daw);
            expect (editor->getShortcutLines()[7].contains ("DAW"), editor->getShortcutLines()[7]);
            p.setSpaceBar (oldSpace);
        }

        beginTest (u8 ("Titel ohne Endung – nur echte Endungen (≤ 5 Zeichen, alphanumerisch)"));
        {
            using dig::ui::titleWithoutExtension;
            expectEquals (titleWithoutExtension ("Testplatte.wav"), juce::String ("Testplatte"));
            expectEquals (titleWithoutExtension ("Beat.flac"), juce::String ("Beat"));
            expectEquals (titleWithoutExtension ("Mr. Scruff"), juce::String ("Mr. Scruff"), u8 ("Punkt im Namen"));
            expectEquals (titleWithoutExtension ("Mr. Scruff - Get A Move On.aiff"), juce::String ("Mr. Scruff - Get A Move On"));
            expectEquals (titleWithoutExtension ("Vol.123456"), juce::String ("Vol.123456"), u8 ("zu lang"));
            expectEquals (titleWithoutExtension ("Track."), juce::String ("Track."));
            expectEquals (titleWithoutExtension (".wav"), juce::String (".wav"));
            expectEquals (titleWithoutExtension ("ohne Endung"), juce::String ("ohne Endung"));
        }

        beginTest (u8 ("ohne Tastaturfokus sind die Tasten-Plaketten gedimmt (Pads + SEQ), Tooltip sagt warum"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            const auto allDim = [&] (bool dim)
            {
                bool same = editor->getSeqView().areKeysDim() == dim;
                for (int i = 0; i < dig::kNumPads; ++i)
                    same = same && editor->getPad (i).areKeysDim() == dim;
                return same;
            };
            // frisch geöffnet ohne Tastaturfokus (Normalfall im Host) -> gedimmt, bis Crate Cat Fokus bekommt
            expect (! editor->hasKeyboardFocus (true));
            expect (allDim (true), u8 ("beim Öffnen ohne Fokus gedimmt"));
            editor->focusGained (juce::Component::focusChangedByMouseClick);
            expect (allDim (false), u8 ("Fokus: hell"));
            editor->focusLost (juce::Component::focusChangedByMouseClick);
            expect (allDim (true), u8 ("DAW angeklickt: gedimmt"));
            expect (editor->getPad (0).getTooltip().contains ("click Crate Cat to play the pads"), editor->getPad (0).getTooltip());
            expect (editor->getPad (0).getTooltip().contains ("key Q"));
            editor->focusGained (juce::Component::focusChangedByMouseClick);
            expect (allDim (false), u8 ("wieder bei Crate Cat: hell"));
            expect (! editor->getPad (0).getTooltip().contains ("click Crate Cat"));
        }

        beginTest (u8 ("⚙ ▸ Show export folder öffnet den Export-Ordner (legt ihn vorher an)"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            bool listed = false;
            const auto menu = editor->buildSettingsMenu();
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                listed = listed || (it.getItem().itemID == 51 && it.getItem().text == "Show export folder" && it.getItem().isEnabled);
            expect (listed);
            testing::TempDir tmp;
            dig::exporter::directory = tmp.dir.getChildFile ("Export");
            juce::File shown;
            {
                testing::ScopedHook hook (DigAudioProcessorEditor::testShowFolder, [&shown] (const juce::File& f) { shown = f; return true; });
                editor->chooseSettingsItem (51);
            }
            expect (shown == tmp.dir.getChildFile ("Export"), shown.getFullPathName());
            expect (shown.isDirectory(), u8 ("Ordner angelegt"));
            expect (! editor->getInfoLine().contains ("couldn't"), editor->getInfoLine());

            // Fehler beim Anlegen oder Öffnen -> Hinweis im Display statt stumm nichts
            {
                testing::ScopedHook hook (DigAudioProcessorEditor::testShowFolder, [] (const juce::File&) { return false; });
                editor->chooseSettingsItem (51);
            }
            expect (editor->getInfoLine().contains ("Export folder couldn't be opened"), editor->getInfoLine());
            editor->refreshFromProcessor();
            expect (editor->getInfoLine().contains ("couldn't"), u8 ("bleibt beim Refresh"));
            const auto blocker = tmp.dir.getChildFile ("Datei");
            blocker.replaceWithText ("x");
            dig::exporter::directory = blocker.getChildFile ("Export");
            bool called = false;
            {
                testing::ScopedHook hook (DigAudioProcessorEditor::testShowFolder, [&called] (const juce::File&) { called = true; return true; });
                editor->chooseSettingsItem (51);
            }
            dig::exporter::directory = juce::File();
            expect (! called, u8 ("Ordner nicht anlegbar: nicht öffnen"));
            expect (editor->getInfoLine().contains ("couldn't"), editor->getInfoLine());
        }

        beginTest (u8 ("⌘/Strg/Alt-Kombinationen gehören dem Host – auch bei offenem Sheet; ⌘S spielt kein Pad"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            p.prepareToPlay (44100.0, 512);
            std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
            auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
            expect (editor != nullptr);
            if (editor == nullptr)
                return;
            editor->refreshFromProcessor();
            const auto press = [] (juce::juce_wchar c, int mods) { return juce::KeyPress ((int) c, juce::ModifierKeys (mods), c); };
            const auto midiCount = [&p]
            {
                juce::MidiBuffer midi;
                p.keyboardState.processNextMidiBuffer (midi, 0, 512, true);   // true: auch per noteOn/noteOff eingetragene
                return midi.getNumEvents();
            };
            const int hostMods[] = { juce::ModifierKeys::commandModifier, juce::ModifierKeys::ctrlModifier, juce::ModifierKeys::altModifier };
            const auto checkHostKeys = [&] (const juce::String& where)
            {
                for (int i = 0; i < dig::kNumPads; ++i)
                    for (const int m : hostMods)
                        expect (! editor->keyPressed (press ((juce::juce_wchar) dig::kPadKeys[i], m)),
                                where + ": Pad-Taste " + juce::String::charToString ((juce::juce_wchar) dig::kPadKeys[i]) + " mit Modifier");
                for (const char c : { 's', 'w', 'a', 'd', 'q', 'n', 'k' })
                    expect (! editor->keyPressed (press ((juce::juce_wchar) c, juce::ModifierKeys::commandModifier)), where + u8 (": ⌘") + juce::String::charToString (c));
                expect (! editor->keyPressed (press ('s', juce::ModifierKeys::ctrlModifier)), where + u8 (": Strg+S"));
                expect (! editor->keyPressed (press (' ', juce::ModifierKeys::commandModifier)), where + u8 (": ⌘Leertaste"));
            };

            checkHostKeys (u8 ("Hauptansicht"));
            for (int i = 0; i < dig::kNumPads; ++i)
                expect (editor->keyPressed (press ((juce::juce_wchar) dig::kPadKeys[i], 0)), u8 ("ohne Modifier bleibt die Pad-Taste bei Crate Cat"));

            // keyStateChanged: ⌘S gedrückt -> keine Note, auch nicht, wenn ⌘ vor S losgelassen wird
            std::atomic<bool> sDown { false }, cmdDown { false };
            {
                const testing::ScopedHook<std::function<bool (int)>> keys (DigAudioProcessorEditor::testKeyDown, [&] (int code)
                    { return sDown.load() && (code == 's' || code == 'S'); });
                const testing::ScopedHook<std::function<juce::ModifierKeys()>> mods (DigAudioProcessorEditor::testModifiers, [&]
                    { return juce::ModifierKeys (cmdDown.load() ? juce::ModifierKeys::commandModifier : 0); });
                midiCount();
                cmdDown = true; sDown = true;
                editor->keyStateChanged (true);
                expectEquals (midiCount(), 0, u8 ("⌘S spielt kein Pad"));
                cmdDown = false;
                editor->keyStateChanged (false);
                expectEquals (midiCount(), 0, u8 ("⌘ zuerst losgelassen: S bleibt stumm"));
                sDown = false;
                editor->keyStateChanged (false);
                expectEquals (midiCount(), 0);
                sDown = true;
                editor->keyStateChanged (true);
                expectEquals (midiCount(), 1, u8 ("S allein spielt wieder"));
                cmdDown = true;
                sDown = false;
                editor->keyStateChanged (false);
                expectEquals (midiCount(), 1, u8 ("Loslassen wirkt auch mit gedrücktem ⌘ (keine hängende Note)"));
                cmdDown = false;
            }

            // Leertaste bei offenem Sheet: wie eingestellt, aber ohne Pad
            const auto oldSpace = p.getSettings().spaceBar;
            const auto spaceId = [] (AppSettings::SpaceBar s)
            { return s == AppSettings::SpaceBar::stop ? 11 : s == AppSettings::SpaceBar::lastPad ? 12 : 13; };
            const auto space = juce::KeyPress (juce::KeyPress::spaceKey);
            for (int sheet = 0; sheet < 2; ++sheet)
            {
                const juce::String where = sheet == 0 ? juce::String ("Filter-Sheet") : juce::String ("Setup-Sheet");
                if (sheet == 0)
                    editor->getFilterSheet().open (p.getDigSelection());
                else
                    editor->openSetup();
                expect (sheet == 0 ? editor->getFilterSheet().isVisible() : editor->getSetupSheet().isVisible(), where);
                checkHostKeys (where);
                expect (editor->keyPressed (press ('s', 0)), where + u8 (": S ohne Modifier verbraucht (spielt nicht)"));
                editor->chooseSettingsItem (13);
                expect (! editor->keyPressed (space), where + u8 (": Leertaste = DAW -> an den Host"));
                expect (! (sheet == 0 ? editor->getFilterSheet().keyPressed (space) : editor->getSetupSheet().keyPressed (space)),
                        where + u8 (": Sheet selbst gibt die Leertaste weiter"));
                editor->chooseSettingsItem (12);
                midiCount();
                expect (editor->keyPressed (space), where + u8 (": Leertaste = Pad -> verbraucht"));
                expectEquals (midiCount(), 0, where + u8 (": Leertaste spielt bei offenem Sheet kein Pad"));
                editor->chooseSettingsItem (11);
                expect (editor->keyPressed (space), where + u8 (": Leertaste = Stop -> verbraucht"));
                expect (editor->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)), where + u8 (": Esc schließt"));
                expect (! editor->getFilterSheet().isVisible() && ! editor->getSetupSheet().isVisible(), where + u8 (": zu"));
            }
            editor->chooseSettingsItem (spaceId (oldSpace));
        }

        beginTest (u8 ("Pixelschrift liegt bei 125 % / 175 % auf ganzen Gerätepixeln (scharf, auch in Kind-Komponenten)"));
        {
            for (const float scale : { 1.0f, 1.25f, 1.5f, 1.75f, 0.75f })
            {
                juce::Image img (juce::Image::ARGB, 200, 40, true);
                {
                    juce::Graphics g (img);
                    g.addTransform (juce::AffineTransform::scale (scale));
                    dig::theme::drawPixelText (g, "HOLD 3 BARS", { 2, 2, 140, 20 }, 1, juce::Colours::white);
                    dig::theme::drawPixelIcon (g, { "#.#", ".#.", "#.#" }, 2, 14, 2, juce::Colours::white);
                }
                int partial = 0, lit = 0;
                for (int y = 0; y < img.getHeight(); ++y)
                    for (int x = 0; x < img.getWidth(); ++x)
                    {
                        const auto a = img.getPixelAt (x, y).getAlpha();
                        lit += a == 255 ? 1 : 0;
                        partial += (a > 0 && a < 255) ? 1 : 0;
                    }
                expect (lit > 0);
                expectEquals (partial, 0, u8 ("halbe (verwaschene) Gerätepixel bei ") + juce::String (scale));
            }

            const auto countPixels = [] (const juce::Image& img, int& lit, int& partial)
            {
                lit = partial = 0;
                for (int y = 0; y < img.getHeight(); ++y)
                    for (int x = 0; x < img.getWidth(); ++x)
                    {
                        const auto a = img.getPixelAt (x, y).getAlpha();
                        lit += a == 255 ? 1 : 0;
                        partial += (a > 0 && a < 255) ? 1 : 0;
                    }
            };
            // Ursprung ≠ 0 (wie eine Kind-Komponente bei x = 37 -> 46,25 Gerätepixel) – mit PixelGrid scharf
            for (const float scale : { 1.25f, 1.75f, 2.5f })
            {
                juce::Image img (juce::Image::ARGB, 300, 80, true);
                {
                    juce::Graphics g (img);
                    g.addTransform (juce::AffineTransform::scale (scale));
                    g.setOrigin ({ 37, 5 });
                    const dig::theme::PixelGrid grid ({ 37.0f * scale - std::round (37.0f * scale), 5.0f * scale - std::round (5.0f * scale) });
                    dig::theme::drawPixelText (g, "HOLD 3 BARS", { 2, 2, 140, 20 }, 1, juce::Colours::white);
                    dig::theme::drawPixelIcon (g, { "#.#", ".#.", "#.#" }, 2, 14, 2, juce::Colours::white);
                }
                int lit = 0, partial = 0;
                countPixels (img, lit, partial);
                expect (lit > 0);
                expectEquals (partial, 0, u8 ("Ursprung (37, 5): verwaschene Gerätepixel bei ") + juce::String (scale));
            }

            // … und mit einer echten Kind-Komponente (BPM-Ziffern) in einem skalierten Inhalt wie im Fenster
            for (const float scale : { 1.25f, 1.75f })
            {
                juce::Component window, inner;
                BpmField bpm;
                window.setSize (400, 200);
                inner.setBounds (0, 0, 300, 150);
                inner.setTransform (juce::AffineTransform::scale (scale));
                window.addAndMakeVisible (inner);
                bpm.setValueText ("120");
                bpm.setEditable (true);
                bpm.setBounds (37, 5, 120, 40);
                inner.addAndMakeVisible (bpm);
                const auto offset = dig::theme::devicePixelOffset (bpm, scale);
                expectWithinAbsoluteError (std::abs (offset.x), std::abs (37.0f * scale - std::round (37.0f * scale)), 1.0e-4f);
                int lit = 0, partial = 0;
                countPixels (window.createComponentSnapshot (window.getLocalBounds(), true, 1.0f), lit, partial);
                expect (lit > 0);
                expectEquals (partial, 0, u8 ("BPM-Feld bei (37, 5): verwaschene Gerätepixel bei ") + juce::String (scale));
            }
        }

        beginTest (u8 ("Fenstergröße (8.2): an der Ecke ziehbar, Seitenverhältnis fest, alles skaliert mit, Größe bleibt gemerkt"));
        {
            DigAudioProcessor p;
            p.setStemsEnabled (false);
            expectEquals (p.getSettings().windowScale, 1.0f);
            {
                std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
                auto* editor = dynamic_cast<DigAudioProcessorEditor*> (base.get());
                expect (editor != nullptr);
                if (editor == nullptr)
                    return;
                expectEquals (editor->getWidth(), DigAudioProcessorEditor::kWidth);
                expectEquals (editor->getHeight(), DigAudioProcessorEditor::kHeight);
                // der Host darf NICHT frei ziehen. JUCEs VST3-Wrapper fragt in checkSizeConstraint nur
                // Min/Max/Seitenverhältnis ab (nicht checkBounds) -> der Host bekäme z. B. 123 % bestätigt, der Editor rastet
                // auf eine Stufe und Fenster und Inhalt passen nicht mehr. Mit isResizable() == false meldet der Wrapper
                // canResize = false und gibt in checkSizeConstraint die aktuelle Editor-Größe zurück (auch für Live).
                expect (! editor->isResizable(), u8 ("Host zieht nicht frei, nur Stufen"));
                {
                    int corners = 0;
                    for (auto* child : editor->getChildren())
                        corners += dynamic_cast<juce::ResizableCornerComponent*> (child) != nullptr ? 1 : 0;
                    expectEquals (corners, 1, u8 ("Ecken-Griff bleibt (Größe über resizeView an den Host)"));
                }
                // Host-Weg onSize -> setBoundsConstrained: zwingt ein Host doch eine krumme Größe auf, rastet der Editor ein
                editor->setBoundsConstrained ({ 0, 0, 1085, 868 });
                expectEquals (editor->getWidth(), 880, u8 ("123 % -> 100 %"));
                editor->setBoundsConstrained ({ 0, 0, 1300, 1040 });
                expectEquals (editor->getWidth(), 1320, u8 ("148 % -> 150 %"));
                editor->setSize (DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight);
                auto* c = editor->getConstrainer();
                expect (c != nullptr);
                if (c != nullptr)
                {
                    expectWithinAbsoluteError (c->getFixedAspectRatio(), 880.0 / 704.0, 1.0e-9);
                    expectEquals (c->getMinimumWidth(), 880, u8 ("kein 75 % mehr"));
                    expectEquals (c->getMaximumWidth(), 1760);
                    // Ziehen auf 1200 × 600 -> Seitenverhältnis bleibt
                    juce::Rectangle<int> r (0, 0, 1200, 600);
                    c->checkBounds (r, editor->getBounds(), { 0, 0, 4000, 4000 }, false, false, true, true);
                    expectWithinAbsoluteError ((double) r.getWidth() / (double) r.getHeight(), 880.0 / 704.0, 0.01);
                    // U3: der Griff rastet auf 100 / 150 / 200 % ein (genau dazwischen: die kleinere Stufe)
                    const std::pair<int, int> drags[] = { { 700, 880 }, { 1000, 880 }, { 1100, 880 }, { 1150, 1320 }, { 1320, 1320 },
                                                          { 1500, 1320 }, { 1600, 1760 }, { 2400, 1760 } };
                    for (const auto& [dragged, snapped] : drags)
                    {
                        juce::Rectangle<int> d (100, 50, dragged, juce::roundToInt (dragged * 0.8));
                        c->checkBounds (d, editor->getBounds(), { 0, 0, 4000, 4000 }, false, false, true, true);
                        expectEquals (d.getWidth(), snapped, juce::String (dragged));
                        expectEquals (d.getHeight(), snapped * 704 / 880);
                        expect (d.getPosition() == juce::Point<int> (100, 50), u8 ("Ecke unten rechts: oben links bleibt"));
                    }
                    juce::Rectangle<int> fromLeft (0, 0, 1300, 1040);
                    c->checkBounds (fromLeft, { 300, 240, 1000, 800 }, { 0, 0, 4000, 4000 }, true, true, false, false);
                    expect (fromLeft.getBottomRight() == juce::Point<int> (1300, 1040) && fromLeft.getWidth() == 1320,
                            u8 ("von oben links gezogen: unten rechts bleibt"));
                }
                // ⚙ ▸ Size ▸ 100 / 150 / 200 %
                editor->chooseSettingsItem (43);
                expectEquals (editor->getWidth(), 1760);
                editor->chooseSettingsItem (41);
                expectEquals (editor->getWidth(), 880);

                editor->setSize (1320, 1056);   // 150 %
                expectWithinAbsoluteError (editor->getContentScale(), 1.5f, 1.0e-6f);
                auto& next = editor->getNextButton();
                const auto onScreen = editor->getLocalArea (&next, next.getLocalBounds());
                expectWithinAbsoluteError ((double) onScreen.getWidth(), next.getWidth() * 1.5, 1.01);
                expect (editor->getLocalBounds().contains (onScreen), u8 ("bleibt im Fenster"));
                // Klick auf die vergrößerte Taste trifft die Taste
                {
                    editor->setVisible (true);   // (ohne Fenster auf dem Bildschirm sucht JUCE sonst gar nicht)
                    editor->showSamplesHint (false);   // liegt im frischen Test-Profil über allem
                    auto* hit = editor->getComponentAt (onScreen.getCentre());
                    expect (hit == &next, onScreen.toString() + " -> " + (hit == nullptr ? juce::String ("nichts")
                                                                                         : juce::String (typeid (*hit).name()) + " " + hit->getBounds().toString()));
                }
                // Filter-Sheet und Hinweis decken auch vergrößert das ganze Fenster
                const auto sheet = editor->getLocalArea (&editor->getFilterSheet(), editor->getFilterSheet().getLocalBounds());
                expect (sheet == editor->getLocalBounds(), sheet.toString());
                expectWithinAbsoluteError (p.getSettings().windowScale, 1.5f, 1.0e-6f);
            }
            {
                // neu geöffnet: gemerkte Größe
                std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
                expectEquals (base->getWidth(), 1320);
                expectEquals (base->getHeight(), 1056);
                base->setSize (DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight);   // für die anderen Tests zurück
            }
            expectEquals (p.getSettings().windowScale, 1.0f);
            DigAudioProcessor q;
            expectEquals (q.getSettings().windowScale, 1.0f, u8 ("aus der Datei"));

            // U3: alter gespeicherter Faktor (stufenlos, auch 75 %) → nächste Stufe
            for (const auto& [stored, step] : { std::pair<float, float> { 0.75f, 1.0f }, { 0.85f, 1.0f }, { 1.2f, 1.0f },
                                                { 1.25f, 1.0f }, { 1.3f, 1.5f }, { 1.6f, 1.5f }, { 1.8f, 2.0f }, { 3.0f, 2.0f } })
            {
                expectEquals (AppSettings::nearestScaleStep (stored), step, juce::String (stored));
                juce::XmlElement xml ("DIGSETTINGS");
                xml.setAttribute ("windowScale", (double) stored);
                expect (xml.writeTo (AppSettings::file()));
                expectEquals (AppSettings::load().windowScale, step, u8 ("beim Laden gerundet: ") + juce::String (stored));
            }
            {
                DigAudioProcessor r;   // liest 3.0 → 200 %
                std::unique_ptr<juce::AudioProcessorEditor> base (r.createEditor());
                expectEquals (base->getWidth(), 1760);
                base->setSize (DigAudioProcessorEditor::kWidth, DigAudioProcessorEditor::kHeight);   // für die anderen Tests zurück
            }
            expectEquals (AppSettings::nearestScaleStep (std::numeric_limits<float>::quiet_NaN()), 1.0f);
        }
    }
};

static UiTests uiTests;
