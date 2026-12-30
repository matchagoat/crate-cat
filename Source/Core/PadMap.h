#pragma once

#include <cstdint>

// Zuordnung Pads <-> MIDI-Noten <-> Computertasten <-> Farben.
// Reine Logik ohne JUCE, damit sie ohne Plugin-Hülle testbar ist.
namespace dig
{
    constexpr int kNumPads = 7;

    // Pads liegen chromatisch ab MIDI-Note 60 (Ableton: C3, FL Studio: C5).
    constexpr int kFirstPadNote = 60;

    constexpr int padForNote (int note) noexcept
    {
        return (note >= kFirstPadNote && note < kFirstPadNote + kNumPads) ? note - kFirstPadNote : -1;
    }

    constexpr int noteForPad (int pad) noexcept { return kFirstPadNote + pad; }

    // Computertastatur wie das Pad-Raster: obere Reihe Q W E R = Pads 1–4, darunter A S D = Pads 5–7
    // (Noten C3 … F#3 bleiben). Kürzel N, K, P, 1–7, , . und ← → liegen daneben.
    inline constexpr char kPadKeys[kNumPads] = { 'q', 'w', 'e', 'r', 'a', 's', 'd' };

    constexpr int padForKey (char c) noexcept
    {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char> (c - 'A' + 'a');

        for (int i = 0; i < kNumPads; ++i)
            if (kPadKeys[i] == c)
                return i;

        return -1;
    }

    // Notennamen in Ableton-Schreibweise (Note 60 = C3).
    inline constexpr const char* kPadNoteNames[kNumPads] = { "C3", "C#3", "D3", "D#3", "E3", "F3", "F#3" };

    // Farbstreifen: 1 rot, 2 blau, 3 grün, 4 lila, 5 petrol, 6 braun-orange, 7 magenta (ARGB).
    inline constexpr std::uint32_t kPadColours[kNumPads] = {
        0xffB23A2C, 0xff3C68B0, 0xff3F8A3A, 0xff7D4AA6, 0xff2E8A8A, 0xff9A5A1E, 0xffA23C7A
    };

    // Pads 1–5 sind Loops, 6 = Drum-Break, 7 = Wild Card.
    constexpr bool isLoopPad (int pad) noexcept { return pad >= 0 && pad < 5; }
}
