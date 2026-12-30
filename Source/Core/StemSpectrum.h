#pragma once

#include <JuceHeader.h>   // juce::dsp::FFT

#include <vector>

// STFT / iSTFT genau wie HTDemucs: Fenster 4096 (Hann), Schritt 1024, „normalisiert“, mit dem Rand-Polster von Demucs.
// Das Modell selbst (ONNX) bekommt nur das fertige Spektrum – diese Umrechnung muss bitnah zu PyTorch passen
// (geprüft gegen Referenzdaten aus dem Original, siehe Tests/StemTests.cpp).
namespace dig
{
    class StemSpectrum
    {
    public:
        static constexpr int kNfft = 4096;
        static constexpr int kHop = 1024;
        static constexpr int kBins = 2048;          // ohne Nyquist-Bin (wie Demucs)
        static constexpr int kSegment = 343980;     // 7,8 s bei 44,1 kHz – feste Abschnittslänge des Modells
        static constexpr int kFrames = 336;         // ceil (kSegment / kHop)

        StemSpectrum();

        // Ein Kanal, kSegment Samples -> Real-/Imaginärteil, jeweils [kBins][kFrames] (Zeile = Bin)
        void forward (const float* x, float* re, float* im);
        // Umkehrung: [kBins][kFrames] -> kSegment Samples
        void inverse (const float* re, const float* im, float* out);

    private:
        static constexpr int kPad = kHop / 2 * 3;                                  // 1536 (Demucs)
        static constexpr int kPadded = kHop * kFrames + 2 * kPad;                  // 347136
        static constexpr int kCentred = kPadded + kNfft;                           // + je 2048 (center = True)
        static constexpr int kAllFrames = kPadded / kHop + 1;                      // 340
        static constexpr int kOlaLength = kNfft + kHop * (kAllFrames - 1);         // 351232

        juce::dsp::FFT fft { 12 };
        std::vector<float> window, padded, centred, buffer, ola, envelope;
        float inverseScale = 1.0f;
    };
}
