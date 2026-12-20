// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Rebuilds mains hum and buzz, so it can be subtracted instead of filtered out.
//
// Mains hum is one 50 or 60 Hz tone with a stack of exact multiples, locked together
// in phase. This finds the frequency, measures the level and phase of each multiple,
// and takes the middle value of the last few seconds. Sung notes come and go, so they
// are outvoted. The result is a copy of the hum alone, and the voice at the same
// frequencies stays where it is.
#pragma once

#include <hiccup/Fft.h>

#include <complex>
#include <vector>

namespace ns
{
using hiccup::SplitFft;

struct HumPrint
{
    float frequency = 0.0f;
    std::vector<std::complex<float>> harmonics[2];
};

class HumRemover
{
public:
    void prepare (double sampleRate, int channels);
    void forget();                  // drops everything learnt
    void transportJumped();         // same recording, different place: keep the hum, find its phase again

    // Splits x into x (hum removed) and hum. No delay.
    void process (float* const* x, float* const* hum, int n);

    bool locked() const noexcept { return frequency > 0.0 && haveHarmonics; }
    float currentFrequency() const noexcept { return locked() ? (float) frequency : 0.0f; }

    void getPrint (HumPrint&) const;
    void setPrint (const HumPrint&);

private:
    void takeSpectrum();
    void continueSearch();   // a slice at a time, so no single block pays for all of it
    void search();
    void startAt (double f0, bool clear);
    void finishFrame (int slot);
    float agreement (const std::complex<float>* const* frame, double tau, int upTo) const;

    static constexpr int maxHarmonics = 96, history = 72, overlaps = 4;
    double fs = 48000.0;
    int numCh = 1;

    // Finding the frequency
    int decimation = 12, decCount = 0, decPos = 0, decFilled = 0, spectra = 0, spectrumPos = 0, searchBin = -1;
    double decRate = 4000.0;
    static constexpr int searchSize = 8192, searchKeep = 24, searchBins = 3400;
    struct Biquad { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double run (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    Biquad lp[3] {};
    std::vector<float> decBuffer, spectrumHistory, fftRe, fftIm, searchWindow, quantile;
    SplitFft searchFft;

    // Following it
    double frequency = 0.0, phase = 0.0;
    int harmonics = 0, frameLen = 8192, frameHop = 2048, pos = 0, frames = 0, histPos = 0, disagree = 0, silentRun = 0, whole = 0, silentInFrame = 0, silentInSpectrum = 0;
    bool haveHarmonics = false, needPhase = false;
    std::vector<float> window;
    std::vector<float> accumRe[2], accumIm[2];       // overlaps x maxHarmonics
    std::vector<std::complex<float>> measured[2];    // the window that just finished
    std::vector<std::complex<float>> past[2];        // history x maxHarmonics
    std::vector<std::complex<float>> estimate[2];    // what is being subtracted
    std::vector<std::complex<float>> shown[2];       // smoothed towards the estimate
    float gate = 0.0f, gateTarget = 0.0f;
};
} // namespace ns
