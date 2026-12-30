#include "Plugin/Ui/EditorLayout.h"
#include "Plugin/Ui/Drawing.h"

namespace dig::ui
{
    Layout computeLayout (juce::Rectangle<int> bounds)
    {
        Layout l;
        auto area = bounds.reduced (14, 12);

        // --- Kopfzeile „Holen“ (U2a): Crate Cat · Filter · ☆ · NEXT RECORD · LOAD … ‖ CRATE · Zahnrad · Build-Nummer ---
        // (wo graben → behalten → graben → eigene Datei; Q4: Build-Zeit + Host im Tooltip des Logos;
        //  U2c: PADS / SEQ sitzen in der Modusleiste von 03). Körper 32 hoch, darüber der LED-Raum.
        l.top = area.removeFromTop (40);
        {
            auto t = l.top;
            l.logo = t.removeFromLeft (64);
            t.removeFromLeft (8);
            const auto body = [] (juce::Rectangle<int> r) { return r.withTrimmedTop (r.getHeight() - 32); };
            l.buildBox = body (t.removeFromRight (40));
            t.removeFromRight (6);
            l.settingsButton = body (t.removeFromRight (34));
            t.removeFromRight (8);
            l.crateButton = body (t.removeFromRight (84));
            t.removeFromRight (16);   // trennt „Holen“ von „Gerät“
            l.loadButton = body (t.removeFromRight (56));
            t.removeFromRight (6);
            l.nextButton = body (t.removeFromRight (180));
            t.removeFromRight (6);
            l.keepButton = body (t.removeFromRight (36));
            t.removeFromRight (8);
            l.filterBar = body (t);   // Filterleiste „Choose where to dig“
        }
        area.removeFromTop (12);

        // --- 01 Anzeige | 02 Tempo -------------------------------------------------------------------
        // (U2c: 184 hoch, damit die Pads mit Modusleiste 202 × 123 bleiben; U2d: 02 schmal, Display 624 breit)
        auto row = area.removeFromTop (184);
        l.tempo = row.removeFromRight (216);
        row.removeFromRight (12);
        l.display = row;
        l.screen = l.display.reduced (8).withTrimmedTop (4);
        {
            auto in = l.screen.reduced (6).reduced (10, 8);
            l.titleRow = in.removeFromTop (14);
            in.removeFromTop (4);
            l.metaRow = in.removeFromTop (7);
            // ◀ ▶ (Verlauf) rechts neben Titel + Infozeile, darunter nichts (Klickfläche 22 × 25)
            {
                auto arrows = l.titleRow.getUnion (l.metaRow).removeFromRight (48);
                l.historyForward = arrows.removeFromRight (22);
                arrows.removeFromRight (4);
                l.historyBack = arrows.removeFromRight (22);
                l.titleRow.removeFromRight (56);
                l.metaRow.removeFromRight (56);
            }
            in.removeFromTop (7);
            l.statusRow = in.removeFromBottom (7);
            // Stem-Fortschritt rechts in der Statuszeile (dort liegt der Blick), nicht mehr am Mischpult
            l.stemBadge = { l.statusRow.getRight() - 170, l.statusRow.getY() - 4, 170, l.statusRow.getHeight() + 8 };
            in.removeFromBottom (8);
            l.overview = in;
        }
        {
            // BPM-Display 168 × 64, rechts daneben + / − übereinander (U2d)
            auto m = l.tempo.reduced (10).withTrimmedTop (8);
            auto bpm = m.removeFromTop (64);
            auto pm = bpm.removeFromRight (24);
            bpm.removeFromRight (4);
            l.bpmPlus = pm.removeFromTop (28);
            pm.removeFromTop (8);
            l.bpmMinus = pm.removeFromTop (28);
            l.bpmScreen = bpm;
            auto s = bpm.reduced (5).reduced (8, 4);
            l.tempoStatus = s.removeFromBottom (7);
            auto num = s.removeFromTop (28);
            l.bpmField = num.removeFromLeft (num.getWidth() - 24);
            l.bpmUnit = num;
            // U2b: Key gehört zum Tempo (Tonart der Platte / Key-Lock) – unter dem BPM-Display, Feld inkl. LED-Raum
            m.removeFromTop (22);
            // SYNC-Schalter links daneben, gleiche Höhe
            l.syncButton = m.removeFromLeft (56).withHeight (kLed + 34).withTrimmedTop (kLed);
            m.removeFromLeft (8);
            auto kc = m;
            l.keyField = kc.removeFromTop (kLed + 34);
            kc.removeFromTop (4);
            l.keyLabel = kc.removeFromTop (12);
        }
        area.removeFromTop (12);

        // --- 04 Mischpult | 05 Ton (unten) ------------------------------------------------------------
        auto bottom = area.removeFromBottom (100);   // U2a: 100 statt 104 (Kopfzeile ist 4 höher)
        area.removeFromBottom (12);
        l.ton = bottom.removeFromRight (228);   // U2b: Pitch · TAPE · Tilt (Key ist nach 02 gezogen), Mischpult breiter
        bottom.removeFromRight (12);
        l.mixer = bottom;
        {
            auto m = l.mixer.reduced (10).withTrimmedTop (14);
            // OUTPUT-Knopf rechts im Mischpult (volle Modulhöhe wie die Knöpfe in 05 Ton)
            {
                auto col = l.mixer.reduced (10, 6).withTrimmedTop (4).removeFromRight (70);
                m.removeFromRight (70 + 14);
                l.outputSlider = col.removeFromTop (58).withSizeKeepingCentre (58, 58);
                l.outputScale = col.removeFromTop (11);   // Skala in 9,5 px
                col.removeFromTop (1);
                l.outputLabel = col.removeFromTop (12).expanded (14, 0);
            }
            l.stemLock = m.removeFromLeft (60);
            m.removeFromLeft (12);
            const int w = (m.getWidth() - (dig::kNumStems - 1) * 10) / dig::kNumStems;
            for (int st = 0; st < dig::kNumStems; ++st)
            {
                l.stemChannels[(size_t) st] = st == dig::kNumStems - 1 ? m : m.removeFromLeft (w);
                m.removeFromLeft (10);
            }
        }
        {
            auto t = l.ton.reduced (10, 6).withTrimmedTop (4);
            t.removeFromLeft (5);
            auto pitchCol = t.removeFromLeft (64);
            t.removeFromLeft (8);
            auto tapeCol = t.removeFromLeft (54);
            t.removeFromLeft (8);
            auto tiltCol = t.removeFromLeft (64);
            const auto knob = [] (juce::Rectangle<int>& col, juce::Rectangle<int>& slider, juce::Rectangle<int>& scale,
                                  juce::Rectangle<int>& name)
            {
                slider = col.removeFromTop (58).withSizeKeepingCentre (58, 58);
                scale = col.removeFromTop (11);
                col.removeFromTop (1);
                name = col.removeFromTop (12);
            };
            knob (pitchCol, l.pitchSlider, l.pitchScale, l.pitchLabel);
            knob (tiltCol, l.tiltSlider, l.tiltScale, l.tiltLabel);
            l.tiltScale = l.tiltScale.expanded (10, 0);   // „dark … bright“ in 9,5 px braucht mehr Breite als der Knopf
            l.tapeButton = tapeCol.removeFromTop (kLed + 6 + 28).withTrimmedTop (kLed + 6);
            tapeCol.removeFromTop (6);
            l.pitchHint = tapeCol;
        }

        // --- 03 Pads (Mitte) ----------------------------------------------------------------------------
        l.padsModule = area;
        {
            // U2c: Modusleiste über den Pads – LOOP · TRIG · GATE · PICK links, PADS · SEQ rechts (LED-Raum darüber)
            auto in = area.reduced (10).withTrimmedTop (6);
            l.modeStrip = in.removeFromTop (kLed + 24);
            auto k = l.modeStrip.withTrimmedTop (kLed);
            l.seqPage = k.removeFromRight (52);
            k.removeFromRight (4);
            l.padsPage = k.removeFromRight (52);
            l.loopButton = k.removeFromLeft (76);
            k.removeFromLeft (6);
            l.trigButton = k.removeFromLeft (76);
            k.removeFromLeft (6);
            l.gateButton = k.removeFromLeft (76);
            k.removeFromLeft (12);
            l.pickButton = k.removeFromLeft (88);
            in.removeFromTop (8);
            l.padArea = in;
        }
        const int cellW = (l.padArea.getWidth() - 3 * 8) / 4;
        const int cellH = (l.padArea.getHeight() - 8) / 2;
        l.hintCell = { l.padArea.getX() + 3 * (cellW + 8), l.padArea.getY() + cellH + 8, cellW, cellH };
        {
            auto c = l.hintCell;
            auto keys = c.removeFromBottom (28);
            l.halfButton = keys.removeFromLeft ((keys.getWidth() - 8) / 2);
            keys.removeFromLeft (8);
            l.doubleButton = keys;
            c.removeFromBottom (8);
            l.lengthScreen = c;
            l.selectedPadText = c.reduced (5).reduced (8, 6).removeFromTop (14);   // „■ PAD 3“ in Maßstab 2 (U2e)
        }
        return l;
    }
}
