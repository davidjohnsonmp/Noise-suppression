// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Engine.h"

#include <algorithm>
#include <cmath>

namespace ns
{
void Engine::prepare (double sampleRate, int channels)
{
    fs = sampleRate;
    numCh = std::min (2, std::max (1, channels));
    for (auto& c : clicks)
        c.prepare (fs);
    hums.prepare (fs, numCh);
    steady.prepare (fs, numCh);
    for (int c = 0; c < 2; ++c)
    {
        dry[c].prepare (latency());
        humDelay[c].prepare (steady.latency());
        humBuffer[c].assign (chunk, 0.0f);
        dryBuffer[c].assign (chunk, 0.0f);
    }
}

void Engine::reset()
{
    for (int c = 0; c < 2; ++c)
    {
        clicks[c].reset();
        dry[c].prepare (latency());
        humDelay[c].prepare (steady.latency());
    }
    steady.clearAudio();
    hums.transportJumped();
}

void Engine::transportJumped() { hums.transportJumped(); }

int Engine::takeRepairCount() noexcept
{
    const int a = clicks[0].takeRepairCount(), b = clicks[1].takeRepairCount();
    return std::max (a, b);
}

void Engine::getMemory (Memory& m) const
{
    m.sampleRate = fs;
    m.automatic = steady.automaticNoise();
    m.taught = steady.learnedNoise();
    m.useTaught = steady.usingLearned();
    hums.getPrint (m.hum);
    m.room = steady.roomEcho().room();
    m.roomKnown = steady.roomEcho().known();
}

void Engine::setMemory (const Memory& m)
{
    // The hum is stored in hertz and fits any sample rate. The noise picture is stored per
    // bin, so move it to this rate's bins.
    const auto convert = [this, &m] (const std::vector<float>& from)
    {
        std::vector<float> to;
        if (from.size() < 2 || m.sampleRate <= 0.0)
            return to;
        const double fromWidth = m.sampleRate / (2.0 * (double) (from.size() - 1));
        const double sizeRatio = (double) (steady.bins() - 1) / (double) (from.size() - 1);
        to.resize ((size_t) steady.bins());
        for (size_t b = 0; b < to.size(); ++b)
        {
            const double at = std::min ((double) b * steady.binWidth() / fromWidth, (double) from.size() - 1.0);
            const size_t i = std::min ((size_t) at, from.size() - 2);
            const float t = (float) (at - (double) i);
            to[b] = (float) sizeRatio * ((1.0f - t) * from[i] + t * from[i + 1]);
        }
        return to;
    };
    steady.setNoise (convert (m.automatic), convert (m.taught));
    steady.useLearned (m.useTaught);
    hums.setPrint (m.hum);
    if (m.roomKnown)
        steady.roomEcho().setRoom (m.room);
}

void Engine::process (float* const* x, int n, const Settings& s)
{
    const float glide = 1.0f - std::exp (-1.0f / (0.02f * (float) fs));
    for (int start = 0; start < n; start += chunk)
    {
        const int len = std::min (chunk, n - start);
        float* block[2] = { x[0] + start, numCh > 1 ? x[1] + start : x[0] + start };
        float* hum[2] = { humBuffer[0].data(), humBuffer[1].data() };

        for (int c = 0; c < numCh; ++c)
        {
            for (int i = 0; i < len; ++i)
            {
                if (! std::isfinite (block[c][i]))
                    block[c][i] = 0.0f;
                dryBuffer[c][(size_t) i] = dry[c].push (block[c][i]);
            }
            clicks[c].process (block[c], len, s.crackle);
        }
        // The hum always comes out in full, so the noise picture never contains it. Whatever
        // the knob wants to keep goes back in at the end.
        hums.process (block, hum, len);
        steady.process (block, len, s.hissDb, s.protect, s.echo);

        for (int i = 0; i < len; ++i)
        {
            humMix += glide * (s.hum - humMix);
            soloMix += glide * ((s.noiseOnly ? 1.0f : 0.0f) - soloMix);
            bypassMix += glide * ((s.bypass ? 1.0f : 0.0f) - bypassMix);
            for (int c = 0; c < numCh; ++c)
            {
                const float clean = block[c][i] + (1.0f - humMix) * humDelay[c].push (hum[c][i]);
                const float original = dryBuffer[c][(size_t) i];
                const float wanted = clean + soloMix * (original - 2.0f * clean);
                block[c][i] = wanted + bypassMix * (original - wanted);
            }
        }
    }
}
} // namespace ns
