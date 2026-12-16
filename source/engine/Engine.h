// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The whole chain: pops, then hum, then steady noise and echo together. Plain C++, no framework.
#pragma once

#include "Declicker.h"
#include "HumRemover.h"
#include "SteadyNoise.h"

#include <vector>

namespace ns
{
struct Settings
{
    float hissDb = 20.0f;     // 0 to 40
    float hum = 1.0f;         // 0 to 1
    float crackle = 0.4f;     // 0 to 1
    float echo = 0.5f;        // 0 to 1
    float protect = 0.5f;     // 0 to 1
    bool noiseOnly = false;   // play what is being taken away
    bool bypass = false;      // the recording itself, still in time
};

struct Memory   // what the plug-in has learnt about a recording, for saving
{
    double sampleRate = 0.0;
    std::vector<float> automatic, taught;
    bool useTaught = false;
    HumPrint hum;
    RoomEcho::Room room;
    bool roomKnown = false;
};

class Engine
{
public:
    void prepare (double sampleRate, int channels);
    void reset();             // silence in the pipes; keeps what was learnt
    void transportJumped();
    void process (float* const* x, int n, const Settings&);
    int latency() const noexcept { return clicks[0].latency() + steady.latency(); }

    SteadyNoise& steadyNoise() noexcept { return steady; }
    HumRemover& humRemover() noexcept { return hums; }
    int takeRepairCount() noexcept;

    void getMemory (Memory&) const;
    void setMemory (const Memory&);

private:
    struct Delay
    {
        std::vector<float> data;
        size_t pos = 0;
        void prepare (int length) { data.assign ((size_t) length, 0.0f); pos = 0; }
        float push (float v) noexcept { const float o = data[pos]; data[pos] = v; if (++pos == data.size()) pos = 0; return o; }
    };
    double fs = 48000.0;
    int numCh = 1;
    Declicker clicks[2];
    HumRemover hums;
    SteadyNoise steady;
    Delay dry[2], humDelay[2];
    std::vector<float> humBuffer[2], dryBuffer[2];
    float humMix = 1.0f, soloMix = 0.0f, bypassMix = 0.0f;
    static constexpr int chunk = 256;
};
} // namespace ns
