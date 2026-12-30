#pragma once

#include <cmath>

// Key-Lock (Schritt 3.5): rechnet Pitch-Regler, TAPE und Key-Lock in die zwei Stellgrößen des SamplePlayers um.
//   varispeed  = Geschwindigkeit wie eine schneller gedrehte Platte (ändert Tempo UND Tonhöhe)
//   transpose  = Tonhöhe per Time-Stretch in Halbtönen (Tempo bleibt)
// Key-Lock an: Die Tonart bleibt fest – TAPE ändert dann nur noch das Tempo (die Tonhöhe wird zurückgerechnet).
// Mit Ziel-Tonart wird die Platte auf dem kürzesten Weg (−6 … +5 st) dorthin gebracht und dabei auf 440 Hz gestimmt.
namespace dig
{
    // Wert des Parameters „Key-Lock“: 0 = aus, 1 = Tonart halten, 2 … 13 = Ziel-Tonart C … B
    constexpr int kKeyLockOff = 0;
    constexpr int kKeyLockHold = 1;
    constexpr int kKeyLockFirstTarget = 2;
    constexpr int kKeyLockChoices = 14;

    inline bool isKeyLocked (int choice) noexcept { return choice >= kKeyLockHold && choice < kKeyLockChoices; }

    // Ziel-Tonart 0 = C … 11 = B; -1 = keine (aus oder halten)
    inline int keyLockTarget (int choice) noexcept
    {
        return choice >= kKeyLockFirstTarget && choice < kKeyLockChoices ? choice - kKeyLockFirstTarget : -1;
    }

    // Kürzester Weg von Tonart from zu Tonart to in Halbtönen: −6 … +5 (Tritonus lieber nach unten)
    inline int keyShiftSemitones (int from, int to) noexcept
    {
        int d = ((to - from) % 12 + 12) % 12;   // 0 … 11
        return d >= 6 ? d - 12 : d;
    }

    struct PitchPlan
    {
        double varispeed = 1.0;   // für SamplePlayer::setVarispeed
        double transpose = 0.0;   // für SamplePlayer::setTranspose (Halbtöne)
        double keyShift = 0.0;    // so weit liegt die hörbare Tonart über dem Original (Halbtöne)
    };

    // pitch: Regler in Halbtönen · tape: TAPE an · lockChoice: Parameter „Key-Lock“
    // recordTonic: erkannte Tonart (0 = C … 11 = B, -1 = unbekannt) · tuningCents: Stimmung der Platte gegenüber 440 Hz
    inline PitchPlan planPitch (double pitch, bool tape, int lockChoice, int recordTonic, double tuningCents) noexcept
    {
        if (! std::isfinite (pitch))
            pitch = 0.0;
        if (! std::isfinite (tuningCents))
            tuningCents = 0.0;

        PitchPlan plan;
        plan.varispeed = tape ? std::pow (2.0, pitch / 12.0) : 1.0;
        const double tapeSemitones = tape ? pitch : 0.0;   // Tonhöhe, die TAPE nebenbei mitbringt

        if (! isKeyLocked (lockChoice))
        {
            plan.transpose = tape ? 0.0 : pitch;
            plan.keyShift = pitch;
            return plan;
        }

        // Key-Lock: hörbare Tonart = Original (halten) oder Ziel-Tonart. Der Regler wirkt dann nur noch über TAPE aufs Tempo.
        double target = 0.0;
        const int targetKey = keyLockTarget (lockChoice);
        if (targetKey >= 0 && recordTonic >= 0 && recordTonic < 12)
            target = keyShiftSemitones (recordTonic, targetKey) - tuningCents / 100.0;

        plan.keyShift = target;
        plan.transpose = target - tapeSemitones;
        if (std::abs (plan.transpose) < 1.0e-9)
            plan.transpose = 0.0;   // exakt 0 -> kein Stretcher im Signalweg
        return plan;
    }

    // Tonart, die gerade zu hören ist (0 … 11), oder -1, wenn die Platte keine erkannte Tonart hat.
    inline int soundingTonic (int recordTonic, double keyShift) noexcept
    {
        if (recordTonic < 0 || recordTonic >= 12 || ! std::isfinite (keyShift))
            return -1;
        const int shift = (int) std::lround (keyShift);
        return ((recordTonic + shift) % 12 + 12) % 12;
    }
}
