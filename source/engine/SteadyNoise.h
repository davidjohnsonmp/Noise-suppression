// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Turns down hiss, fans, air conditioning and whine: anything that holds still.
//
// It keeps a running picture of how loud the noise is at every frequency, then works
// out, for each moment and frequency, how likely it is that the singer is there, and
// turns down the rest. It sees a few frames into the future, so the start of a word
// isn't clipped and stray sparkles in the noise aren't mistaken for voice.
#pragma once

#include <hiccup/Fft.h>

#include "RoomEcho.h"

#include <vector>

namespace ns
{
using hiccup::SplitFft;

class SteadyNoise
{
public:
    void prepare (double sampleRate, int channels);
    void clearAudio();   // forgets the sound in flight, keeps the noise picture
    void forget();       // forgets the noise picture too

    void process (float* const* x, int n, float reductionDb, float protect, float echo);
    int latency() const noexcept { return size + lookAhead * hop; }

    void startLearning();
    bool finishLearning();              // false when it heard too little to go on
    bool isLearning() const noexcept { return learning; }
    float learningSeconds() const noexcept { return (float) (learnFrames * hop / fs); }
    void useLearned (bool b) noexcept { held = b && ! learned.empty(); }
    bool usingLearned() const noexcept { return held; }

    float confidence() const noexcept { return kept >= 190 ? 1.0f : (float) kept / 190.0f; }   // 1 after about 4 s of sound

    int bins() const noexcept { return numBins; }
    double binWidth() const noexcept { return fs / size; }
    const std::vector<float>& noise() const noexcept { return current; }
    const std::vector<float>& learnedNoise() const noexcept { return learned; }
    void setNoise (const std::vector<float>& automatic, const std::vector<float>& taught);
    const std::vector<float>& automaticNoise() const noexcept { return tracked; }

    // Power spectra of the newest finished frame, for the display.
    const std::vector<float>& inputPower() const noexcept { return shownIn; }
    const std::vector<float>& outputPower() const noexcept { return shownOut; }
    bool takeNewFrame() noexcept { const bool b = newFrame; newFrame = false; return b; }
    RoomEcho& roomEcho() noexcept { return room; }
    const RoomEcho& roomEcho() const noexcept { return room; }
    float scale() const noexcept { return powerScale; }

private:
    void frame (float reductionDb, float protect, float echo);
    void track (const float* power, bool usable);
    void updateCurrent (bool all);

    static constexpr int lookAhead = 3, ringLen = 2 * lookAhead + 1, keepFrames = 480, interleave = 16;
    double fs = 48000.0;
    int numCh = 1, size = 2048, hop = 512, numBins = 1025;
    int fill = 0, ringPos = 0;
    SplitFft fft;
    RoomEcho room;
    std::vector<float> window, re, im;
    std::vector<float> in[2], out[2];
    std::vector<float> ringRe[2], ringIm[2], ringPower;

    // Noise picture
    std::vector<float> smoothed, keep, tracked, learned, learnSum, current, peakiness, scratch, scratch2;
    int keepPos = 0, kept = 0, trackPhase = 0, learnFrames = 0, warm = 0;
    bool held = false, learning = false, seeded = false;

    // Gains
    std::vector<float> previousVoice, voiceSnr, localSnr, wideSnr, gain, voicePower, shownIn, shownOut;
    float presence = 0.0f;
    float powerScale = 1.0f;
    bool newFrame = false;
};
} // namespace ns
