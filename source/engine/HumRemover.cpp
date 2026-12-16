// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "HumRemover.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ns
{
namespace
{
constexpr double twoPi = 6.283185307179586476925;
constexpr int minFramesToSubtract = 10;

template <typename T>
T median (T* v, int n)
{
    std::nth_element (v, v + n / 2, v + n);
    return v[n / 2];
}
} // namespace

void HumRemover::prepare (double sampleRate, int channels)
{
    fs = sampleRate;
    numCh = channels;

    decimation = std::max (1, (int) std::floor (fs / 4000.0));
    decRate = fs / decimation;
    const double qs[3] = { 0.51763809, 0.70710678, 1.93185165 };  // 6th-order Butterworth
    for (int i = 0; i < 3; ++i)
    {
        const double w = twoPi * 1500.0 / fs, alpha = std::sin (w) / (2.0 * qs[i]), c = std::cos (w), a0 = 1.0 + alpha;
        lp[i] = { (1.0 - c) / 2.0 / a0, (1.0 - c) / a0, (1.0 - c) / 2.0 / a0, -2.0 * c / a0, (1.0 - alpha) / a0 };
    }
    decBuffer.assign ((size_t) searchSize, 0.0f);
    spectrumHistory.assign ((size_t) (searchKeep * searchBins), 0.0f);
    quantile.assign ((size_t) searchBins, 0.0f);
    fftRe.assign ((size_t) searchSize, 0.0f);
    fftIm.assign ((size_t) searchSize, 0.0f);
    searchWindow.resize ((size_t) searchSize);
    for (int i = 0; i < searchSize; ++i)
        searchWindow[(size_t) i] = (float) (0.5 - 0.5 * std::cos (twoPi * i / searchSize));
    searchFft.prepare (searchSize);

    const int r = fs > 128000.0 ? 4 : (fs > 64000.0 ? 2 : 1);
    frameLen = 8192 * r;
    frameHop = frameLen / overlaps;
    window.resize ((size_t) frameLen);
    for (int i = 0; i < frameLen; ++i)
        window[(size_t) i] = (float) ((0.5 - 0.5 * std::cos (twoPi * (i + 0.5) / frameLen)) * 4.0 / frameLen);
    for (int c = 0; c < 2; ++c)
    {
        accumRe[c].assign ((size_t) (overlaps * maxHarmonics), 0.0f);
        accumIm[c].assign ((size_t) (overlaps * maxHarmonics), 0.0f);
        measured[c].assign (maxHarmonics, {});
        past[c].assign ((size_t) (history * maxHarmonics), {});
        estimate[c].assign (maxHarmonics, {});
        shown[c].assign (maxHarmonics, {});
    }
    forget();
}

void HumRemover::forget()
{
    frequency = 0.0;
    haveHarmonics = false;
    needPhase = false;
    frames = histPos = disagree = pos = whole = silentRun = silentInFrame = silentInSpectrum = 0;
    gate = gateTarget = 0.0f;
    spectra = spectrumPos = decPos = decFilled = decCount = 0;
    searchBin = -1;
    for (int c = 0; c < 2; ++c)
    {
        std::fill (accumRe[c].begin(), accumRe[c].end(), 0.0f);
        std::fill (accumIm[c].begin(), accumIm[c].end(), 0.0f);
        std::fill (estimate[c].begin(), estimate[c].end(), std::complex<float> {});
        std::fill (shown[c].begin(), shown[c].end(), std::complex<float> {});
    }
}

void HumRemover::transportJumped()
{
    if (frequency <= 0.0)
        return;
    pos = whole = 0;
    disagree = 0;
    for (int c = 0; c < 2; ++c)
    {
        std::fill (accumRe[c].begin(), accumRe[c].end(), 0.0f);
        std::fill (accumIm[c].begin(), accumIm[c].end(), 0.0f);
    }
    gate = gateTarget = 0.0f;
    needPhase = haveHarmonics;
    if (! haveHarmonics)
        frames = histPos = 0;
}

void HumRemover::getPrint (HumPrint& p) const
{
    p.frequency = haveHarmonics ? (float) frequency : 0.0f;
    for (int c = 0; c < 2; ++c)
        p.harmonics[c].assign (estimate[c].begin(), estimate[c].end());
}

void HumRemover::setPrint (const HumPrint& p)
{
    if (p.frequency < 45.0f || p.frequency > 65.0f)
        return;
    startAt (p.frequency, true);
    for (int c = 0; c < 2; ++c)
    {
        for (size_t k = 0; k < std::min (p.harmonics[c].size(), (size_t) maxHarmonics); ++k)
            shown[c][k] = estimate[c][k] = p.harmonics[c][k];
        // Seed the history, so one new frame can't overturn what was known.
        for (int f = 0; f < history / 3; ++f)
            std::copy (estimate[c].begin(), estimate[c].end(), past[c].begin() + f * maxHarmonics);
    }
    frames = histPos = history / 3;
    haveHarmonics = needPhase = true;
}

void HumRemover::startAt (double f0, bool clear)
{
    frequency = f0;
    harmonics = std::min (maxHarmonics, (int) (std::min (5500.0, fs * 0.45) / f0));
    if (clear)
    {
        frames = histPos = pos = whole = disagree = 0;
        haveHarmonics = needPhase = false;
        gate = gateTarget = 0.0f;
        phase = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            std::fill (accumRe[c].begin(), accumRe[c].end(), 0.0f);
            std::fill (accumIm[c].begin(), accumIm[c].end(), 0.0f);
            std::fill (estimate[c].begin(), estimate[c].end(), std::complex<float> {});
            std::fill (shown[c].begin(), shown[c].end(), std::complex<float> {});
        }
    }
}

// Looks for a comb at 50 or 60 Hz in the quietest quarter of the last 12 seconds of
// spectra, where anything sung has dropped out and only what never stops is left.
void HumRemover::takeSpectrum()
{
    for (int i = 0; i < searchSize; ++i)
    {
        fftRe[(size_t) i] = decBuffer[(size_t) ((decPos + i) % searchSize)] * searchWindow[(size_t) i];
        fftIm[(size_t) i] = 0.0f;
    }
    searchFft.forward (fftRe.data(), fftIm.data());
    float* row = spectrumHistory.data() + spectrumPos * searchBins;
    for (int b = 0; b < searchBins; ++b)
        row[b] = 10.0f * std::log10 (fftRe[(size_t) b] * fftRe[(size_t) b] + fftIm[(size_t) b] * fftIm[(size_t) b] + 1.0e-12f);
    spectrumPos = (spectrumPos + 1) % searchKeep;
    spectra = std::min (spectra + 1, searchKeep);
    searchBin = frequency > 0.0 || spectra < 2 ? -1 : 0;
}

void HumRemover::continueSearch()
{
    if (searchBin < 0 || frequency > 0.0)
        return;
    float column[searchKeep];
    const int rank = spectra / 4, end = std::min (searchBins, searchBin + 48);
    for (int b = searchBin; b < end; ++b)
    {
        for (int s = 0; s < spectra; ++s)
            column[s] = spectrumHistory[(size_t) (s * searchBins + b)];
        std::nth_element (column, column + rank, column + spectra);
        quantile[(size_t) b] = column[rank];
    }
    searchBin = end;
    if (end == searchBins)
    {
        searchBin = -1;
        search();
    }
}

void HumRemover::search()
{
    const double binHz = decRate / searchSize;
    constexpr int maxK = 24;
    const auto floorNear = [&] (double hz)
    {
        float around[128];
        int count = 0;
        const int centre = (int) std::lround (hz / binHz);
        for (int d = -50; d <= 50; ++d)
            if (std::abs (d) > 4 && centre + d > 8 && centre + d < searchBins)
                around[count++] = quantile[(size_t) (centre + d)];
        return count > 10 ? median (around, count) : 0.0f;
    };

    double best = 0.0, bestHz = 0.0;
    int bestCount = 0;
    for (const double centre : { 50.0, 60.0 })
    {
        float floors[maxK + 1];
        for (int k = 1; k <= maxK; ++k)
            floors[k] = floorNear (centre * k);
        for (double f0 = centre - 0.6; f0 <= centre + 0.6; f0 += 0.01)
        {
            double score = 0.0;
            int count = 0;
            float lowest = 0.0f;
            for (int k = 1; k <= maxK; ++k)
            {
                const double at = k * f0 / binHz;
                const int b = (int) at;
                if (b + 1 >= searchBins)
                    break;
                const float t = (float) (at - b);
                const float rise = (1.0f - t) * quantile[(size_t) b] + t * quantile[(size_t) (b + 1)] - floors[k];
                if (k <= 3)
                    lowest = std::max (lowest, rise);
                score += std::max (0.0f, std::min (rise, 40.0f) - 5.0f);
                count += rise > 9.0f ? 1 : 0;
            }
            if (lowest > 12.0f && score > best)
            {
                best = score;
                bestHz = f0;
                bestCount = count;
            }
        }
    }
    // A best match at the very edge of the range is the slope of something else.
    const bool inside = std::abs (std::abs (bestHz - 55.0) - 5.0) < 0.55;
    if (inside && ((bestCount >= 4 && best > 45.0) || (bestCount >= 1 && best > 25.0 && spectra >= 8)))
        startAt (bestHz, true);
}

float HumRemover::agreement (const std::complex<float>* const* frame, double tau, int upTo) const
{
    const int count = std::min (harmonics, upTo);
    double match = 0.0, size = 0.0, all = 0.0;
    for (int c = 0; c < numCh; ++c)
        for (int k = 1; k <= count; ++k)
        {
            const auto e = estimate[c][(size_t) (k - 1)];
            const double power = std::norm (e);
            all += power;
            const auto x = frame[c][k - 1];
            if (std::norm (x) > 6.0 * power)
                continue;   // the voice is on top of this one
            size += power;
            const double turn = k * tau;
            match += (x * std::conj (e) * std::complex<float> ((float) std::cos (turn), (float) -std::sin (turn))).real();
        }
    return size > 0.25 * all && size > 0.0 ? (float) (match / size) : -10.0f;
}

void HumRemover::finishFrame (int slot)
{
    for (int c = 0; c < numCh; ++c)
        for (int k = 0; k < maxHarmonics; ++k)
            measured[c][(size_t) k] = { accumRe[c][(size_t) (slot * maxHarmonics + k)], accumIm[c][(size_t) (slot * maxHarmonics + k)] };
    const std::complex<float>* frame[2] = { measured[0].data(), measured[1].data() };

    bool keep = true;
    if (haveHarmonics)
    {
        const float now = needPhase ? -1.0f : agreement (frame, 0.0, maxHarmonics);
        if (now > -5.0f && now < 0.45f)
        {
            // Out of step: an edit in the recording, or a jump. Try every phase.
            double bestTau = 0.0;
            float bestMatch = -1.0f;
            const bool tryNow = disagree < 12 || disagree % 4 == 0;   // no hurry once it has been gone a while
            for (int i = 0; i < (tryNow ? 192 : 0); ++i)
            {
                const double tau = twoPi * i / 192.0;
                const float m = agreement (frame, tau, 24);
                if (m > bestMatch)
                {
                    bestMatch = m;
                    bestTau = tau;
                }
            }
            const double coarse = bestTau;
            bestMatch = -1.0f;
            for (int i = -10; i <= (tryNow ? 10 : -11); ++i)
            {
                const double tau = coarse + twoPi * i / 192.0 / 10.0;
                const float m = agreement (frame, tau, maxHarmonics);
                if (m > bestMatch)
                {
                    bestMatch = m;
                    bestTau = tau;
                }
            }
            keep = false;
            ++disagree;
            if (bestMatch > 0.7f && (needPhase || disagree >= 2))
            {
                phase = std::fmod (phase + bestTau, twoPi);
                // The frames in progress were measured against the old phase.
                for (int c = 0; c < numCh; ++c)
                    for (int k = 1; k <= harmonics; ++k)
                    {
                        const std::complex<float> turn ((float) std::cos (k * bestTau), (float) -std::sin (k * bestTau));
                        for (int o = 0; o < overlaps; ++o)
                            if (o != slot)
                            {
                                float& ar = accumRe[c][(size_t) (o * maxHarmonics + k - 1)];
                                float& ai = accumIm[c][(size_t) (o * maxHarmonics + k - 1)];
                                const std::complex<float> v = std::complex<float> (ar, ai) * turn;
                                ar = v.real();
                                ai = v.imag();
                            }
                    }
                needPhase = false;
                disagree = 0;
                gateTarget = 1.0f;
            }
            else if (disagree >= 2 && ! needPhase)
                gateTarget = 0.0f;

            if (disagree > 90)
            {
                // Four seconds without a trace of it. Start over.
                frequency = 0.0;
                haveHarmonics = needPhase = false;
                spectra = spectrumPos = 0;
                gateTarget = 0.0f;
                return;
            }
        }
        else if (now >= 0.45f)
        {
            disagree = 0;
            gateTarget = 1.0f;

            // Pull the phase and frequency in, trusting high harmonics the most: they turn
            // furthest for the same error.
            double turn = 0.0, weight = 0.0;
            for (int c = 0; c < numCh; ++c)
                for (int k = 1; k <= harmonics; ++k)
                {
                    const auto e = estimate[c][(size_t) (k - 1)];
                    const auto x = frame[c][k - 1];
                    if (std::norm (e) <= 0.0f || std::norm (x - e) > 0.5f * std::norm (e))
                        continue;
                    const double w = (double) k * k * std::norm (e);
                    turn += w * std::arg (x * std::conj (e)) / k;
                    weight += w;
                }
            if (weight > 0.0)
            {
                const double tau = turn / weight;
                phase += 0.12 * tau;
                frequency += 0.008 * tau * fs / frameHop / twoPi;
            }
        }
    }

    if (! keep)
        return;

    for (int c = 0; c < numCh; ++c)
        for (int k = 0; k < harmonics; ++k)
        {
            auto v = frame[c][k];
            if (haveHarmonics && frames >= history / 3)
            {
                // One multiple far above both its own past and its neighbours is a note landing
                // on it, however long it is held. Hum rises as a whole, and slowly.
                float around = 0.0f;
                int count = 0;
                for (int j = std::max (0, k - 6); j <= std::min (harmonics - 1, k + 6); ++j, ++count)
                    around += std::norm (estimate[c][(size_t) j]);
                const auto e = estimate[c][(size_t) k];
                if (std::norm (v - e) > 2.0f * std::norm (e) + 0.5f * around / (float) std::max (1, count))
                    v = e;
            }
            past[c][(size_t) (histPos * maxHarmonics + k)] = v;
        }
    histPos = (histPos + 1) % history;
    frames = std::min (frames + 1, history);
    if (frames < 4)
        return;

    float re[history], im[history], dev[history];
    int certain = 0;
    for (int c = 0; c < numCh; ++c)
        for (int k = 0; k < harmonics; ++k)
        {
            for (int f = 0; f < frames; ++f)
            {
                const auto v = past[c][(size_t) (f * maxHarmonics + k)];
                re[f] = v.real();
                im[f] = v.imag();
            }
            const float mr = median (re, frames), mi = median (im, frames);
            for (int f = 0; f < frames; ++f)
                dev[f] = std::norm (past[c][(size_t) (f * maxHarmonics + k)] - std::complex<float> (mr, mi));
            // How far the middle value itself can be trusted: spread over independent frames.
            const float spread = median (dev, frames) * 1.44f * 1.57f / std::max (1.0f, (float) frames / 2.5f);
            const float power = mr * mr + mi * mi;
            const float trust = power > 0.0f ? std::max (0.0f, 1.0f - 3.0f * spread / power) : 0.0f;
            estimate[c][(size_t) k] = std::complex<float> (mr, mi) * trust;
            if (trust > (k < 3 ? 0.8f : 0.6f))
                certain += k < 3 ? 2 : 1;
        }

    if (! haveHarmonics && frames >= minFramesToSubtract)
    {
        if (certain >= 2)
        {
            haveHarmonics = true;
            gateTarget = 1.0f;
        }
        else if (frames >= history)
        {
            frequency = 0.0;   // false alarm
            spectra = spectrumPos = 0;
        }
    }
    else if (haveHarmonics && frames >= history && (certain < 2 || std::abs (std::abs (frequency - 55.0) - 5.0) > 1.0))
    {
        frequency = 0.0;       // it was real once, or never; either way it has gone
        haveHarmonics = needPhase = false;
        spectra = spectrumPos = 0;
    }
}

void HumRemover::process (float* const* x, float* const* hum, int n)
{
    const float shownStep = 1.0f - std::exp (-1.0f / (0.02f * (float) fs / 64.0f));
    const float gateStep = 1.0f / (0.015f * (float) fs);

    alignas (32) float pr[maxHarmonics] {}, pi[maxHarmonics] {}, rr[maxHarmonics] {}, ri[maxHarmonics] {}, hr[2][maxHarmonics] {}, hi[2][maxHarmonics] {};
    static_assert (maxHarmonics % 8 == 0, "the loops below work in eights");

    for (int start = 0; start < n;)
    {
        const int len = std::min (64, n - start);

        for (int i = start; i < start + len; ++i)
        {
            double v = x[0][i];
            if (numCh > 1)
                v = 0.5 * (v + x[1][i]);
            silentRun = v == 0.0 ? std::min (silentRun + 1, 1 << 20) : 0;
            for (auto& f : lp)
                v = f.run (v);
            if (++decCount >= decimation)
            {
                decCount = 0;
                decBuffer[(size_t) decPos] = (float) v;
                decPos = (decPos + 1) % searchSize;
                // The hum search must not mistake the gap between two regions for a quiet room.
                silentInSpectrum = silentRun > 64 ? searchSize : std::max (0, silentInSpectrum - 1);
                if (decPos % 5 == 0)
                    continueSearch();
                if (++decFilled >= searchSize)
                {
                    decFilled = searchSize - (int) (decRate * 0.5);
                    if (silentInSpectrum == 0)
                        takeSpectrum();
                }
            }
        }

        if (frequency <= 0.0)
        {
            for (int c = 0; c < numCh; ++c)
                std::fill (hum[c] + start, hum[c] + start + len, 0.0f);
            start += len;
            continue;
        }

        const int padded = (harmonics + 7) / 8 * 8;
        const double w = twoPi * frequency / fs;
        for (int k = 0; k < harmonics; ++k)
        {
            pr[k] = (float) std::cos ((k + 1) * phase);
            pi[k] = (float) std::sin ((k + 1) * phase);
            rr[k] = (float) std::cos ((k + 1) * w);
            ri[k] = (float) std::sin ((k + 1) * w);
            for (int c = 0; c < numCh; ++c)
            {
                shown[c][(size_t) k] += shownStep * (estimate[c][(size_t) k] - shown[c][(size_t) k]);
                hr[c][k] = shown[c][(size_t) k].real();
                hi[c][k] = shown[c][(size_t) k].imag();
            }
        }

        int done = 0;
        for (; done < len; ++done)
        {
            const int i = start + done;
            bool silent = true;
            for (int c = 0; c < numCh; ++c)
                silent = silent && x[c][i] == 0.0f;
            silentInFrame = silent ? frameLen : std::max (0, silentInFrame - 1);
            gate += std::max (-gateStep, std::min (gateStep, gateTarget - gate));
            for (int c = 0; c < numCh; ++c)
            {
                const float in = x[c][i];
                float part[8] {};
                for (int k = 0; k < padded; k += 8)
                    for (int j = 0; j < 8; ++j)
                        part[j] += hr[c][k + j] * pr[k + j] - hi[c][k + j] * pi[k + j];
                float sum = 0.0f;
                for (const float v : part)
                    sum += v;
                // Between regions the host sends exact silence, and there is no hum in that.
                const float h = in == 0.0f ? 0.0f : sum * gate;
                hum[c][i] = h;
                x[c][i] = in - h;

                for (int o = 0; o < overlaps; ++o)
                {
                    const float g = in * window[(size_t) ((pos + o * frameHop) % frameLen)];
                    float* __restrict ar = accumRe[c].data() + o * maxHarmonics;
                    float* __restrict ai = accumIm[c].data() + o * maxHarmonics;
                    for (int k = 0; k < padded; ++k)
                    {
                        ar[k] += g * pr[k];
                        ai[k] -= g * pi[k];
                    }
                }
            }
            for (int k = 0; k < padded; ++k)
            {
                const float t = pr[k] * rr[k] - pi[k] * ri[k];
                pi[k] = pr[k] * ri[k] + pi[k] * rr[k];
                pr[k] = t;
            }
            ++pos;
            whole = std::min (whole + 1, frameLen);
            if (pos % frameHop == 0)
            {
                ++done;
                break;   // a window is complete; finish it outside the sample loop
            }
        }

        phase = std::fmod (phase + w * done, twoPi);
        start += done;

        if (pos % frameHop == 0)
        {
            const int slot = (overlaps - pos / frameHop) % overlaps;   // the window that just reached its end
            if (pos >= frameLen)
                pos = 0;
            // Windows cut short by a restart carry too little to judge by.
            if (silentInFrame > frameLen - 64)
            {
                // Inside a gap. Whatever comes next may have been recorded at another time.
                needPhase = haveHarmonics;
                gateTarget = 0.0f;
            }
            else if (silentInFrame == 0 && whole >= frameLen)
                finishFrame (slot);
            for (int c = 0; c < numCh; ++c)
            {
                std::fill_n (accumRe[c].begin() + slot * maxHarmonics, maxHarmonics, 0.0f);
                std::fill_n (accumIm[c].begin() + slot * maxHarmonics, maxHarmonics, 0.0f);
            }
        }
    }
}
} // namespace ns
