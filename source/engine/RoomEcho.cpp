// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "RoomEcho.h"

#include <algorithm>
#include <cmath>

namespace ns
{
namespace
{
constexpr float edges[RoomEcho::bands] = { 0.0f, 200.0f, 400.0f, 700.0f, 1100.0f, 1600.0f, 2300.0f, 3200.0f, 4500.0f, 6500.0f, 9000.0f, 12500.0f };
constexpr float fastest = 0.08f;        // the share of falls that count as "the voice stopped"
constexpr float dryLeft = 0.10f;        // even without a room, this much is left: mouths don't stop dead either
constexpr float forgetting = 0.99975f;  // about 45 s
} // namespace

void RoomEcho::prepare (double binWidth, int numBins)
{
    count = numBins;
    bandOf.resize ((size_t) count);
    binsIn.fill (0.0f);
    for (int b = 0; b < count; ++b)
    {
        int at = 0;
        while (at + 1 < bands && b * binWidth >= edges[at + 1])
            ++at;
        bandOf[(size_t) b] = at;
        binsIn[(size_t) at] += 1.0f;
    }
    past.assign ((size_t) (count * gap), 0.0f);
    build.assign ((size_t) count, 0.0f);
    raw.assign ((size_t) count, 1.0f);
    forget();
    clearAudio();
}

void RoomEcho::clearAudio()
{
    std::fill (past.begin(), past.end(), 0.0f);
    std::fill (build.begin(), build.end(), 0.0f);
    std::fill (raw.begin(), raw.end(), 1.0f);
    for (auto& h : history)
        h.fill (0.0f);
    pastPos = histPos = heard = 0;
}

void RoomEcho::forget()
{
    for (auto& band : falls)
        for (auto& lag : band)
            lag.fill (0.0f);
    for (auto& t : total)
        t.fill (0.0f);
    loudest.fill (0.0f);
    current.left.fill (-60.0f);
    current.fade.fill (-3.0f);
    leftPower.fill (0.0f);
    fadePower.fill (0.5f);
    found = 0.0f;
    turn = 0;
}

void RoomEcho::setRoom (const Room& r)
{
    float sum = 0.0f;
    for (size_t b = 0; b < bands; ++b)
    {
        current.left[b] = std::min (-1.0f, std::max (-60.0f, r.left[b]));
        current.fade[b] = std::min (-0.05f, std::max (-6.0f, r.fade[b]));
        // A singer's own soft ending falls slowly at first and then stops for good. A room
        // keeps fading at one rate, and never faster than about a quarter second to silence.
        const float believable = std::min (1.0f, std::max (0.0f, (current.fade[b] + 2.4f) / 0.6f));
        leftPower[b] = believable * std::min (0.45f, std::max (0.0f, std::pow (10.0f, current.left[b] / 10.0f) - dryLeft));
        fadePower[b] = std::pow (10.0f, current.fade[b] / 10.0f);
        if (b >= 2 && b < 9)
            sum += leftPower[b] / 7.0f;
    }
    found = std::min (1.0f, sum / 0.3f);
}

void RoomEcho::listen (const float* voice, const float* noise)
{
    std::array<float, bands> now {};
    bandNoise.fill (0.0f);
    for (int b = 0; b < count; ++b)
    {
        now[(size_t) bandOf[(size_t) b]] += voice[b];
        bandNoise[(size_t) bandOf[(size_t) b]] += noise[b];
    }
    for (size_t b = 0; b < bands; ++b)
    {
        loudest[b] = std::max (loudest[b] * 0.9995f, now[b]);
        history[b][(size_t) histPos] = now[b];
        if (heard < histLen)
            continue;
        const float longAgo = history[b][(size_t) ((histPos + 1) % histLen)];   // the oldest one kept
        // Only falls from well above the noise say anything about the room.
        if (longAgo < 0.01f * loudest[b] || longAgo < 12.0f * bandNoise[b] + 1.0e-12f)
            continue;
        for (int lag = 0; lag < lags; ++lag)
        {
            const int after = gap + lagStep * lag;
            const float later = history[b][(size_t) ((histPos + 1 + after) % histLen)];
            const float fall = 10.0f * std::log10 ((later + 0.05f * bandNoise[b] + 1.0e-14f) / longAgo);
            auto& bins = falls[b][(size_t) lag];
            auto& sum = total[b][(size_t) lag];
            for (auto& v : bins)
                v *= forgetting;
            sum = sum * forgetting + 1.0f;
            // Shared between the two nearest steps, so nothing jumps when a value sits on an edge.
            const float at = std::min ((float) levels - 1.001f, std::max (0.0f, -fall));
            const auto step = (size_t) at;
            bins[step] += 1.0f - (at - (float) step);
            bins[step + 1] += at - (float) step;
        }
    }
    histPos = (histPos + 1) % histLen;
    heard = std::min (heard + 1, histLen);
    if (++turn % 16 == 0)
        judge();
}

void RoomEcho::judge()
{
    Room r = current;
    std::array<bool, bands> heardEnough {};
    float leftSum = 0.0f, fadeSum = 0.0f, n = 0.0f;
    for (size_t b = 0; b < bands; ++b)
    {
        if (total[b][0] < 150.0f)
            continue;
        heardEnough[b] = true;
        float at[lags];
        for (size_t lag = 0; lag < lags; ++lag)
        {
            // Walk in from the steepest falls.
            const auto& bins = falls[b][lag];
            const float wanted = fastest * total[b][lag];
            float seen = 0.0f;
            int level = levels - 1;
            while (level > 0 && seen + bins[(size_t) level] < wanted)
                seen += bins[(size_t) level--];
            const float part = bins[(size_t) level] > 0.0f ? std::min (1.0f, (wanted - seen) / bins[(size_t) level]) : 0.0f;
            at[lag] = -((float) level + 0.5f - part);
        }
        // Straight line through the four.
        const float slope = (-3.0f * at[0] - at[1] + at[2] + 3.0f * at[3]) / (10.0f * (float) lagStep);
        const float target = at[0], previous = r.left[b];
        r.left[b] = previous <= -59.0f ? target : previous + 0.2f * (target - previous);
        r.fade[b] += previous <= -59.0f ? std::min (-0.15f, slope) - r.fade[b] : 0.2f * (std::min (-0.15f, slope) - r.fade[b]);
        leftSum += r.left[b];
        fadeSum += r.fade[b];
        n += 1.0f;
    }
    if (n < 3.0f)
        return;
    // Where noise hides a band, it gets what the others show. It's the same room.
    for (size_t b = 0; b < bands; ++b)
        if (! heardEnough[b])
        {
            r.left[b] = leftSum / n;
            r.fade[b] = fadeSum / n;
        }
    setRoom (r);
}

void RoomEcho::apply (const float* voice, const float* around, float amount, float* gain)
{
    float* slot = past.data() + pastPos * count;
    const float weight = amount * (1.8f + 7.0f * amount);   // gentle up to half way, then in earnest
    const float floorGain = std::pow (10.0f, -30.0f * amount / 20.0f);
    const float steadyFloor = std::max (floorGain * floorGain, 0.64f);
    for (int b = 0; b < count; ++b)
    {
        const auto band = (size_t) bandOf[(size_t) b];
        const float fade = fadePower[band];
        build[(size_t) b] = fade * build[(size_t) b] + (1.0f - fade) * slot[b];   // sung at least `gap` frames ago
        slot[b] = voice[b];
        const float echo = leftPower[band] * build[(size_t) b];
        const float share = weight * echo / (around[b] + 1.0e-16f);
        // Echo is only alone while the sound is falling. A note that holds or grows gives up
        // a decibel or two at the very most.
        const float falling = std::min (1.0f, std::max (0.0f, (0.75f - around[b] / (build[(size_t) b] + 1.0e-16f)) / 0.35f));
        const float lowest = steadyFloor + falling * (floorGain * floorGain - steadyFloor);
        raw[(size_t) b] = std::max (std::min (1.0f, lowest), 1.0f - share);
    }
    pastPos = (pastPos + 1) % gap;
    for (int b = 0; b < count; ++b)
    {
        const float l = raw[(size_t) std::max (0, b - 1)], r = raw[(size_t) std::min (count - 1, b + 1)];
        gain[b] *= std::sqrt (0.25f * l + 0.5f * raw[(size_t) b] + 0.25f * r);
    }
}
} // namespace ns
