// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "Declicker.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ns
{
void Declicker::prepare (double sampleRate)
{
    const int r = sampleRate > 128000.0 ? 4 : (sampleRate > 64000.0 ? 2 : 1);
    hop = 512 * r;
    contextLen = 1024 * r;
    guard = 64 * r;
    total = 2 * contextLen + hop;
    maxClick = (int) (0.003 * sampleRate);
    neighbour = (int) (0.016 * sampleRate);
    buffer.assign ((size_t) total, 0.0f);
    outBlock.assign ((size_t) hop, 0.0f);
    residual.assign ((size_t) total, 0.0f);
    sorted.assign ((size_t) total, 0.0f);
    windowed.assign ((size_t) total, 0.0f);
    window.resize ((size_t) total);
    for (int i = 0; i < total; ++i)
        window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (6.283185307179586 * (i + 0.5) / total));
    const size_t m = (size_t) (maxClick + 2 * guard);
    chol.assign (m * (size_t) (order + 1), 0.0);
    rhs.assign (m, 0.0);
    reset();
}

void Declicker::reset()
{
    std::fill (buffer.begin(), buffer.end(), 0.0f);
    std::fill (outBlock.begin(), outBlock.end(), 0.0f);
    fill = 0;
    repairs = 0;
}

void Declicker::process (float* x, int n, float sensitivity)
{
    for (int i = 0; i < n; ++i)
    {
        const float in = x[i];
        x[i] = outBlock[(size_t) fill];
        buffer[(size_t) (total - hop + fill)] = in;
        if (++fill == hop)
        {
            fill = 0;
            if (sensitivity > 0.0f)
                analyse (sensitivity);
            std::memcpy (outBlock.data(), buffer.data() + contextLen - guard, sizeof (float) * (size_t) hop);
            std::memmove (buffer.data(), buffer.data() + hop, sizeof (float) * (size_t) (total - hop));
        }
    }
}

bool Declicker::fitPredictor()
{
    for (int i = 0; i < total; ++i)
        windowed[(size_t) i] = buffer[(size_t) i] * window[(size_t) i];

    double r[order + 1];
    for (int k = 0; k <= order; ++k)
    {
        float s = 0.0f;
        const float* p = windowed.data();
        const float* q = p + k;
        const int len = total - k;
        float acc[8] {};
        int i = 0;
        for (; i + 8 <= len; i += 8)
            for (int j = 0; j < 8; ++j)
                acc[j] += p[i + j] * q[i + j];
        for (; i < len; ++i)
            s += p[i] * q[i];
        for (float v : acc)
            s += v;
        r[k] = s;
    }
    if (r[0] < 1.0e-9)
        return false;

    r[0] *= 1.0 + 1.0e-6;
    double err = r[0];
    std::fill (a, a + order + 1, 0.0);
    a[0] = 1.0;
    for (int i = 1; i <= order; ++i)
    {
        double acc = r[i];
        for (int j = 1; j < i; ++j)
            acc += a[j] * r[i - j];
        const double k = -acc / err;
        double next[order + 1];
        std::copy (a, a + order + 1, next);
        for (int j = 1; j < i; ++j)
            next[j] = a[j] + k * a[i - j];
        next[i] = k;
        std::copy (next, next + order + 1, a);
        err *= 1.0 - k * k;
        if (err <= 0.0)
            return false;
    }
    for (int k = 0; k <= order; ++k)
    {
        b[k] = 0.0;
        for (int i = 0; i + k <= order; ++i)
            b[k] += a[i] * a[i + k];
    }
    return true;
}

void Declicker::analyse (float sensitivity)
{
    const float threshold = 16.0f - 9.0f * sensitivity;  // in medians of the residual
    const float isolation = 5.0f - 3.2f * sensitivity;   // how far it must stand above its surroundings
    const int longest = (int) ((0.25f + 0.75f * sensitivity) * (float) maxClick);   // a t or k lasts longer than a pop
    const int joinGap = std::max (8, maxClick / 8);

    for (int pass = 0; pass < 2; ++pass)
    {
        if (! fitPredictor())
            return;

        float af[order + 1];
        for (int i = 0; i <= order; ++i)
            af[i] = (float) a[i];
        std::fill (residual.begin(), residual.begin() + order, 0.0f);
        for (int n = order; n < total; ++n)
        {
            float e = 0.0f;
            for (int i = 0; i <= order; ++i)
                e += af[i] * buffer[(size_t) (n - i)];
            residual[(size_t) n] = std::abs (e);
        }
        std::copy (residual.begin() + order, residual.end(), sorted.begin());
        const auto mid = sorted.begin() + (total - order) / 2;
        std::nth_element (sorted.begin(), mid, sorted.begin() + (total - order));
        const float scale = std::max (*mid * 1.4826f, 2.0e-6f);
        const float high = threshold * scale;

        bool any = false;
        const int coreEnd = contextLen + hop;
        for (int n = contextLen; n < coreEnd; ++n)
        {
            if (residual[(size_t) n] < high)
                continue;

            // The whole burst: out to where the residual has calmed down again.
            float peak = residual[(size_t) n];
            int end = n + 1, quiet = 0;
            const int limit = std::min (total - 1, n + 2 * maxClick);
            for (int m = n + 1; m < limit && quiet < joinGap; ++m)
            {
                peak = std::max (peak, residual[(size_t) m]);
                if (residual[(size_t) m] > std::max (3.0f * scale, 0.06f * peak))
                {
                    end = m + 1;
                    quiet = 0;
                }
                else
                    ++quiet;
            }
            int start = n;
            while (start > contextLen - guard / 2 && residual[(size_t) (start - 1)] > std::max (3.0f * scale, 0.06f * peak))
                --start;

            const int length = end - start;
            bool isolated = length <= longest;
            if (isolated)
            {
                const float allowed = peak / isolation;
                for (int m = std::max (order, start - neighbour); m < start - joinGap && isolated; ++m)
                    isolated = residual[(size_t) m] < allowed;
                for (int m = end + joinGap; m < std::min (total, end + neighbour) && isolated; ++m)
                    isolated = residual[(size_t) m] < allowed;
            }
            if (isolated)
            {
                repair (std::max (order, start - 2), std::min (total - order - 1, end + 2));
                any = true;
                if (pass == 0)
                    ++repairs;
            }
            n = std::max (n, end);
        }
        if (! any)
            return;
    }
}

// Least-squares autoregressive interpolation: picks the missing samples that leave
// the predictor with the least to be surprised by. The system is banded.
void Declicker::repair (int start, int end)
{
    const int m = end - start;
    if (m <= 0 || (size_t) m > rhs.size())
        return;
    const int w = order + 1;

    for (int i = 0; i < m; ++i)
    {
        double s = 0.0;
        for (int k = -order; k <= order; ++k)
        {
            const int pos = start + i + k;
            if (pos >= start && pos < end)
                continue;
            s -= b[std::abs (k)] * buffer[(size_t) pos];
        }
        rhs[(size_t) i] = s;
    }
    for (int i = 0; i < m; ++i)
        for (int k = std::min (order, i); k >= 0; --k)
        {
            // chol[i][k] holds L(i, i-k)
            double s = b[k] + (k == 0 ? b[0] * 1.0e-9 : 0.0);
            const int j = i - k;
            for (int q = k + 1; q <= std::min (order, i); ++q)
                if (q - k <= std::min (order, j))
                    s -= chol[(size_t) (i * w + q)] * chol[(size_t) (j * w + q - k)];
            chol[(size_t) (i * w + k)] = k == 0 ? std::sqrt (std::max (s, 1.0e-18)) : s / chol[(size_t) (j * w)];
        }
    for (int i = 0; i < m; ++i)
    {
        double s = rhs[(size_t) i];
        for (int k = 1; k <= std::min (order, i); ++k)
            s -= chol[(size_t) (i * w + k)] * rhs[(size_t) (i - k)];
        rhs[(size_t) i] = s / chol[(size_t) (i * w)];
    }
    for (int i = m - 1; i >= 0; --i)
    {
        double s = rhs[(size_t) i];
        for (int k = 1; k <= order && i + k < m; ++k)
            s -= chol[(size_t) ((i + k) * w + k)] * rhs[(size_t) (i + k)];
        rhs[(size_t) i] = s / chol[(size_t) (i * w)];
    }
    for (int i = 0; i < m; ++i)
        buffer[(size_t) (start + i)] = (float) rhs[(size_t) i];
}
} // namespace ns
