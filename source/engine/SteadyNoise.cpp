// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "SteadyNoise.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ns
{
namespace
{
// The exponential integral E1, as exp(0.5 E1(v)): the part of the log-spectral gain
// (Ephraim and Malah, 1985) that has no closed form.
struct HalfExpE1
{
    static constexpr int n = 512;
    float table[n + 1];
    HalfExpE1()
    {
        for (int i = 0; i <= n; ++i)
        {
            const double v = std::pow (10.0, -4.0 + 6.0 * i / n);
            double e1;
            if (v < 1.0)
            {
                e1 = -0.5772156649015329 - std::log (v);
                double term = -1.0;
                for (int k = 1; k < 30; ++k)
                {
                    term *= -v / k;
                    e1 += term / k;
                }
            }
            else
            {
                double f = 0.0;
                for (int k = 60; k > 0; --k)
                    f = k / (1.0 + k / (v + f));
                e1 = std::exp (-v) / (v + f);
            }
            table[i] = (float) std::exp (0.5 * e1);
        }
    }
    float operator() (float v) const noexcept
    {
        if (v >= 90.0f)
            return 1.0f;
        const float at = (std::log10 (std::max (v, 1.0e-4f)) + 4.0f) * (float) n / 6.0f;
        const int i = std::min (n - 1, (int) at);
        return table[i] + (at - (float) i) * (table[i + 1] - table[i]);
    }
};
const HalfExpE1 halfExpE1;

void smoothAcross (const float* in, float* out, int n, int radius)
{
    double sum = 0.0;
    for (int i = 0; i < std::min (radius, n); ++i)
        sum += in[i];
    for (int i = 0; i < n; ++i)
    {
        if (i + radius < n)
            sum += in[i + radius];
        if (i - radius - 1 >= 0)
            sum -= in[i - radius - 1];
        const int count = std::min (n - 1, i + radius) - std::max (0, i - radius) + 1;
        out[i] = (float) std::max (0.0, sum / count);
    }
}

// Reading a low rank out of a fluctuating level comes out under its average. This
// undoes that; measured on white noise with the smoothing used in track().
constexpr float rankFraction = 0.12f;
constexpr float rankCorrection = 1.36f;
constexpr float tinyPower = 1.0e-16f;
} // namespace

void SteadyNoise::prepare (double sampleRate, int channels)
{
    fs = sampleRate;
    numCh = channels;
    size = fs > 128000.0 ? 8192 : (fs > 64000.0 ? 4096 : 2048);
    hop = size / 4;
    numBins = size / 2 + 1;
    fft.prepare (size);

    window.resize ((size_t) size);
    double energy = 0.0;
    for (int i = 0; i < size; ++i)
    {
        window[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (6.283185307179586 * i / size));
        energy += window[(size_t) i] * window[(size_t) i];
    }
    powerScale = (float) (4.0 / (energy * size));   // a full-scale sine reads about 0 dB
    re.assign ((size_t) size, 0.0f);
    im.assign ((size_t) size, 0.0f);

    const auto nb = (size_t) numBins;
    for (int c = 0; c < 2; ++c)
    {
        in[c].assign ((size_t) size, 0.0f);
        out[c].assign ((size_t) size, 0.0f);
        ringRe[c].assign (nb * ringLen, 0.0f);
        ringIm[c].assign (nb * ringLen, 0.0f);
    }
    ringPower.assign (nb * ringLen, 0.0f);
    for (auto* v : { &smoothed, &tracked, &current, &scratch, &scratch2, &previousVoice, &voiceSnr, &localSnr, &wideSnr, &voicePower, &shownIn, &shownOut })
        v->assign (nb, 0.0f);
    peakiness.assign (nb, 1.0f);
    gain.assign (nb, 1.0f);
    learnSum.assign (nb, 0.0f);
    learned.clear();
    keep.assign (nb * keepFrames, 0.0f);
    room.prepare (binWidth(), numBins);
    forget();
    clearAudio();
}

void SteadyNoise::clearAudio()
{
    for (int c = 0; c < 2; ++c)
    {
        std::fill (in[c].begin(), in[c].end(), 0.0f);
        std::fill (out[c].begin(), out[c].end(), 0.0f);
        std::fill (ringRe[c].begin(), ringRe[c].end(), 0.0f);
        std::fill (ringIm[c].begin(), ringIm[c].end(), 0.0f);
    }
    std::fill (ringPower.begin(), ringPower.end(), 0.0f);
    std::fill (previousVoice.begin(), previousVoice.end(), 0.0f);
    room.clearAudio();
    fill = ringPos = 0;
    warm = 0;
    presence = 0.0f;
}

void SteadyNoise::forget()
{
    keepPos = kept = trackPhase = learnFrames = 0;
    held = learning = seeded = false;
    learned.clear();
    room.forget();
    std::fill (tracked.begin(), tracked.end(), 0.0f);
    updateCurrent (true);
}

void SteadyNoise::setNoise (const std::vector<float>& automatic, const std::vector<float>& taught)
{
    if ((int) automatic.size() == numBins)
    {
        tracked = automatic;
        seeded = *std::max_element (tracked.begin(), tracked.end()) > 0.0f;
        // Stands in for the missing history until enough new sound has been heard.
        for (int f = 0; seeded && f < keepFrames / 2; ++f)
            for (int b = 0; b < numBins; ++b)
                keep[(size_t) (b * keepFrames + f)] = tracked[(size_t) b] / rankCorrection;
        kept = seeded ? keepFrames / 2 : 0;
        keepPos = kept;
    }
    if ((int) taught.size() == numBins)
        learned = taught;
    updateCurrent (true);
}

void SteadyNoise::startLearning()
{
    std::fill (learnSum.begin(), learnSum.end(), 0.0f);
    learnFrames = 0;
    learning = true;
}

bool SteadyNoise::finishLearning()
{
    learning = false;
    if (learnFrames * hop < 0.25 * fs)
        return false;
    learned.resize ((size_t) numBins);
    for (int b = 0; b < numBins; ++b)
        learnSum[(size_t) b] /= (float) learnFrames;
    smoothAcross (learnSum.data(), learned.data(), numBins, learnFrames < 60 ? 1 : 0);
    held = true;
    updateCurrent (true);
    return true;
}

void SteadyNoise::track (const float* power, bool usable)
{
    trackPhase = (trackPhase + 1) % interleave;
    if (! usable)
    {
        warm = 0;
        return;
    }
    smoothAcross (power, scratch.data(), numBins, 1);
    if (warm == 0)
        std::copy (scratch.begin(), scratch.end(), smoothed.begin());
    else
        for (int b = 0; b < numBins; ++b)
            smoothed[(size_t) b] += 0.35f * (scratch[(size_t) b] - smoothed[(size_t) b]);

    if (learning)
    {
        for (int b = 0; b < numBins; ++b)
            learnSum[(size_t) b] += power[b];
        ++learnFrames;
    }
    if (++warm < 6)
        return;

    if ((warm & 1) == 0)
    {
        for (int b = 0; b < numBins; ++b)
            keep[(size_t) (b * keepFrames + keepPos)] = smoothed[(size_t) b];
        keepPos = (keepPos + 1) % keepFrames;
        kept = std::min (kept + 1, keepFrames);
    }
    if (kept < 4)
        return;

    float column[keepFrames];
    const int rank = std::min (kept - 1, (int) (rankFraction * (float) kept));
    // A short memory is refreshed whole; a long one in slices, to spread the work.
    const bool young = kept < 64;
    for (int b = young ? 0 : trackPhase; b < numBins; b += young ? 1 : interleave)
    {
        std::copy_n (keep.begin() + b * keepFrames, kept, column);
        std::nth_element (column, column + rank, column + kept);
        tracked[(size_t) b] = column[rank] * rankCorrection;
    }

    // In the first seconds there may have been nothing but singing so far. Noise fills the
    // gaps between a note's harmonics as well, so don't believe more than the gaps show.
    if (! seeded && kept < 190)
    {
        constexpr int reach = 12;
        float around[2 * reach + 1];
        scratch2 = tracked;
        for (int b = 0; b < numBins; ++b)
        {
            const int lo = std::max (0, b - reach), hi = std::min (numBins - 1, b + reach), count = hi - lo + 1;
            std::copy (scratch2.begin() + lo, scratch2.begin() + hi + 1, around);
            std::nth_element (around, around + count / 5, around + count);
            tracked[(size_t) b] = std::min (scratch2[(size_t) b], 1.6f * around[count / 5]);
        }
    }
}

void SteadyNoise::updateCurrent (bool all)
{
    const auto& from = held ? learned : tracked;
    if ((int) from.size() == numBins)
        std::copy (from.begin(), from.end(), current.begin());

    // A whine stands out as a spike in the noise. Turning it down only as far as the hiss
    // around it would leave it audible, so spikes get the extra distance.
    constexpr int reach = 10;
    float around[2 * reach + 1];
    for (int b = all ? 0 : trackPhase; b < numBins; b += all ? 1 : interleave)
    {
        const int lo = std::max (0, b - reach), hi = std::min (numBins - 1, b + reach), count = hi - lo + 1;
        std::copy (current.begin() + lo, current.begin() + hi + 1, around);
        std::nth_element (around, around + count / 2, around + count);
        const float ratio = current[(size_t) b] / (1.6f * around[count / 2] + tinyPower);
        peakiness[(size_t) b] = ratio > 1.0f ? 1.0f / std::sqrt (ratio) : 1.0f;
    }
}

void SteadyNoise::process (float* const* x, int n, float reductionDb, float protect, float echo)
{
    for (int i = 0; i < n; ++i)
    {
        for (int c = 0; c < numCh; ++c)
        {
            in[c][(size_t) (size - hop + fill)] = x[c][i];
            x[c][i] = out[c][(size_t) fill];
        }
        if (++fill == hop)
        {
            fill = 0;
            for (int c = 0; c < numCh; ++c)
            {
                std::memmove (out[c].data(), out[c].data() + hop, sizeof (float) * (size_t) (size - hop));
                std::fill (out[c].end() - hop, out[c].end(), 0.0f);
            }
            frame (reductionDb, protect, echo);
            for (int c = 0; c < numCh; ++c)
                std::memmove (in[c].data(), in[c].data() + hop, sizeof (float) * (size_t) (size - hop));
        }
    }
}

void SteadyNoise::frame (float reductionDb, float protect, float echo)
{
    const auto nb = (size_t) numBins;

    // Newest frame in. Both channels share one transform.
    int silent = 0;
    for (int i = 0; i < size; ++i)
    {
        const float l = in[0][(size_t) i], r = numCh > 1 ? in[1][(size_t) i] : 0.0f;
        silent += l == 0.0f && r == 0.0f ? 1 : 0;
        re[(size_t) i] = l * window[(size_t) i];
        im[(size_t) i] = r * window[(size_t) i];
    }
    fft.forward (re.data(), im.data());
    float* power = ringPower.data() + (size_t) ringPos * nb;
    float* xr[2] = { ringRe[0].data() + (size_t) ringPos * nb, ringRe[1].data() + (size_t) ringPos * nb };
    float* xi[2] = { ringIm[0].data() + (size_t) ringPos * nb, ringIm[1].data() + (size_t) ringPos * nb };
    for (int b = 0; b < numBins; ++b)
    {
        const int m = (size - b) & (size - 1);
        const float ar = re[(size_t) b], ai = im[(size_t) b], br = re[(size_t) m], bi = im[(size_t) m];
        xr[0][b] = 0.5f * (ar + br);
        xi[0][b] = 0.5f * (ai - bi);
        float p = xr[0][b] * xr[0][b] + xi[0][b] * xi[0][b];
        if (numCh > 1)
        {
            xr[1][b] = 0.5f * (ai + bi);
            xi[1][b] = 0.5f * (br - ar);
            p = 0.5f * (p + xr[1][b] * xr[1][b] + xi[1][b] * xi[1][b]);
        }
        power[b] = p;
    }

    // Gaps between regions are not quiet rooms: they must not pull the picture down.
    track (power, silent < size / 64);
    updateCurrent (false);

    // The frame being decided on has lookAhead frames after it and as many before.
    const int at = (ringPos + ringLen - lookAhead) % ringLen;
    const float* p0 = ringPower.data() + (size_t) at * nb;

    const float floorGain = std::pow (10.0f, -reductionDb / 20.0f);
    if (reductionDb > 0.0f)
    {
        const float over = 2.2f - 0.9f * protect;   // how much louder than measured to assume the noise is

        static constexpr float weights[ringLen] = { 0.05f, 0.12f, 0.2f, 0.26f, 0.2f, 0.12f, 0.05f };
        std::fill (scratch.begin(), scratch.end(), 0.0f);
        for (int d = 0; d < ringLen; ++d)
        {
            const float* p = ringPower.data() + (size_t) ((at + d - lookAhead + ringLen) % ringLen) * nb;
            for (int b = 0; b < numBins; ++b)
                scratch[(size_t) b] += weights[d] * p[b];
        }
        smoothAcross (scratch.data(), scratch2.data(), numBins, 1);

        for (int b = 0; b < numBins; ++b)
        {
            const float noisePower = over * current[(size_t) b] + tinyPower;
            localSnr[(size_t) b] = std::max (0.0f, scratch2[(size_t) b] / noisePower - 1.0f);
            const float instant = std::max (0.0f, p0[b] / noisePower - 1.0f);
            const float before = previousVoice[(size_t) b] / noisePower;
            voiceSnr[(size_t) b] = std::max (0.0025f, 0.82f * before + 0.13f * localSnr[(size_t) b] + 0.05f * instant);
        }
        for (int b = 0; b < numBins; ++b)
            scratch[(size_t) b] = std::min (localSnr[(size_t) b], 30.0f);
        smoothAcross (scratch.data(), wideSnr.data(), numBins, 10);

        // Is anyone singing at all right now?
        const int lowBin = (int) (150.0 / binWidth()), highBin = std::min (numBins - 1, (int) (7000.0 / binWidth()));
        float sung = 0.0f;
        for (int b = lowBin; b < highBin; ++b)
            sung += localSnr[(size_t) b] > 1.5f ? 1.0f : 0.0f;
        sung /= (float) std::max (1, highBin - lowBin);
        const float wanted = std::min (1.0f, std::max (0.0f, (sung - 0.01f) / 0.06f));
        presence = wanted > presence ? wanted : presence + 0.25f * (wanted - presence);

        const auto likelihood = [] (float snr, float low, float high)
        {
            return std::min (1.0f, std::max (0.0f, (std::log (snr + 1.0e-6f) - low) / (high - low)));
        };
        for (int b = 0; b < numBins; ++b)
        {
            const float noisePower = over * current[(size_t) b] + tinyPower;
            const float xi0 = voiceSnr[(size_t) b], post = std::min (p0[b] / noisePower, 1.0e4f);
            const float v = post * xi0 / (1.0f + xi0);

            // Evidence here, around here, and overall. All three have to agree for silence.
            const float here = likelihood (localSnr[(size_t) b], -1.4f, -0.1f);
            const float around = likelihood (wideSnr[(size_t) b], -0.9f, 1.0f);
            const float prior = std::min (0.97f, std::max (0.01f, here * (0.15f + 0.85f * around) * (0.3f + 0.7f * presence)));
            const float ratio = (1.0f - prior) / prior * (1.0f + xi0) * std::exp (-std::min (v, 40.0f));
            const float speech = 1.0f / (1.0f + ratio);

            const float open = std::min (1.0f, xi0 / (1.0f + xi0) * halfExpE1 (v));
            previousVoice[(size_t) b] = open * open * p0[b] * speech;

            const float shut = floorGain * std::pow (peakiness[(size_t) b], std::min (1.0f, reductionDb / 12.0f));
            gain[(size_t) b] = std::max (shut, std::exp (speech * std::log (std::max (open, shut)) + (1.0f - speech) * std::log (shut)));
        }
    }
    else
        std::fill (gain.begin(), gain.end(), 1.0f);

    // Echo, from the same picture. It listens even while turned off, so it is ready.
    const float* before = ringPower.data() + (size_t) ((at + ringLen - 1) % ringLen) * nb;
    const float* after = ringPower.data() + (size_t) ((at + 1) % ringLen) * nb;
    for (int b = 0; b < numBins; ++b)
    {
        voicePower[(size_t) b] = std::max (0.0f, p0[b] - 1.5f * current[(size_t) b]);
        scratch[(size_t) b] = 0.25f * before[b] + 0.5f * p0[b] + 0.25f * after[b];
    }
    room.listen (voicePower.data(), current.data());
    if (echo > 0.0f)
    {
        smoothAcross (scratch.data(), scratch2.data(), numBins, 1);
        room.apply (voicePower.data(), scratch2.data(), echo, gain.data());
    }

    for (int b = 0; b < numBins; ++b)
    {
        shownIn[(size_t) b] = p0[b];
        shownOut[(size_t) b] = p0[b] * gain[(size_t) b] * gain[(size_t) b];
    }
    newFrame = true;

    // Back to sound, both channels at once again.
    const float* yr[2] = { ringRe[0].data() + (size_t) at * nb, ringRe[1].data() + (size_t) at * nb };
    const float* yi[2] = { ringIm[0].data() + (size_t) at * nb, ringIm[1].data() + (size_t) at * nb };
    for (int b = 0; b < numBins; ++b)
    {
        const float g = gain[(size_t) b];
        const float lr = yr[0][b] * g, li = yi[0][b] * g;
        const float rr = numCh > 1 ? yr[1][b] * g : 0.0f, ri = numCh > 1 ? yi[1][b] * g : 0.0f;
        re[(size_t) b] = lr - ri;
        im[(size_t) b] = li + rr;
        if (b > 0 && b < numBins - 1)
        {
            re[(size_t) (size - b)] = lr + ri;
            im[(size_t) (size - b)] = rr - li;
        }
    }
    fft.forward (im.data(), re.data());
    const float norm = 0.5f / (float) size;
    for (int i = 0; i < size; ++i)
    {
        out[0][(size_t) i] += re[(size_t) i] * window[(size_t) i] * norm;
        if (numCh > 1)
            out[1][(size_t) i] += im[(size_t) i] * window[(size_t) i] * norm;
    }
    ringPos = (ringPos + 1) % ringLen;
}
} // namespace ns
