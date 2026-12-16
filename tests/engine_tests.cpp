// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Runs the engine on made-up recordings whose clean version is known.
#include "../source/engine/Engine.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

namespace
{
using Signal = std::vector<float>;
constexpr double twoPi = 6.283185307179586;
int failures = 0;

void check (bool ok, const std::string& what, double value)
{
    std::printf ("%s  %-72s %9.2f\n", ok ? "ok  " : "FAIL", what.c_str(), value);
    failures += ok ? 0 : 1;
}

double level (const Signal& x, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) x[i] * x[i];
    return 10.0 * std::log10 (s / (double) (to - from) + 1.0e-20);
}

double errorLevel (const Signal& a, const Signal& b, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += ((double) a[i] - b[i]) * ((double) a[i] - b[i]);
    return 10.0 * std::log10 (s / (double) (to - from) + 1.0e-20);
}

// Two-second phrases with vibrato and moving vowels, one-second rests.
Signal voice (double fs, double seconds)
{
    Signal x ((size_t) (fs * seconds));
    double ph = 0.0;
    const double notes[] = { 196.0, 246.9, 220.0, 293.7, 174.6 };
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = (double) i / fs, bar = std::fmod (t, 3.0) - 1.0;
        const double f = notes[(size_t) (t / 3.0) % 5] * (1.0 + 0.012 * std::sin (twoPi * 5.5 * t));
        ph = std::fmod (ph + twoPi * f / fs, twoPi);
        if (bar < 0.0)
            continue;
        const double env = std::min (1.0, bar / 0.03) * std::min (1.0, (2.0 - bar) / 0.15);
        const double f1 = 550.0 + 200.0 * std::sin (twoPi * 0.7 * t), f2 = 1500.0 + 500.0 * std::sin (twoPi * 0.43 * t);
        double s = 0.0;
        for (int k = 1; k * f < std::min (9000.0, fs * 0.45); ++k)
        {
            const double h = k * f;
            s += std::sin (k * ph) / k * (0.15 + std::exp (-std::pow ((h - f1) / 180.0, 2)) + 0.8 * std::exp (-std::pow ((h - f2) / 260.0, 2)) + 0.5 * std::exp (-std::pow ((h - 2900.0) / 400.0, 2)));
        }
        x[i] = (float) (0.35 * env * s);
    }
    return x;
}

Signal hiss (size_t n, double db, unsigned seed = 1)
{
    std::mt19937 r (seed);
    std::normal_distribution<float> d (0.0f, (float) std::pow (10.0, db / 20.0));
    Signal x (n);
    for (auto& v : x)
        v = d (r);
    return x;
}

Signal buzz (size_t n, double fs, double hz, double db, double offset = 0.0)
{
    Signal x (n);
    for (size_t i = 0; i < n; ++i)
    {
        const double p = twoPi * hz * ((double) i / fs + offset);
        double s = 0.0;
        for (int k = 1; k <= 40; ++k)
            s += std::cos (k * p + 1.7 * k * k) / std::pow (k, 0.9) * (k % 2 ? 1.0 : 0.5);
        x[i] = (float) s;
    }
    const double g = std::pow (10.0, (db - level (x, 0, n)) / 20.0);
    for (auto& v : x)
        v = (float) (v * g);
    return x;
}

Signal operator+ (Signal a, const Signal& b)
{
    for (size_t i = 0; i < a.size(); ++i)
        a[i] += b[i];
    return a;
}

Signal run (ns::Engine& e, const Signal& in, const ns::Settings& s, int block = 512)
{
    const size_t lat = (size_t) e.latency();
    Signal x (in);
    x.resize (in.size() + lat, 0.0f);
    for (size_t i = 0; i < x.size(); i += (size_t) block)
    {
        float* p[1] = { x.data() + i };
        e.process (p, (int) std::min ((size_t) block, x.size() - i), s);
    }
    return Signal (x.begin() + (long) lat, x.end());
}

// The last half second of every rest after `from`.
double restLevel (const Signal& x, double fs, double from)
{
    double s = 0.0;
    int n = 0;
    for (double t = 3.0; (t + 0.85) * fs < (double) x.size(); t += 3.0)
        if (t >= from)
        {
            s += std::pow (10.0, level (x, (size_t) ((t + 0.35) * fs), (size_t) ((t + 0.85) * fs)) / 10.0);
            ++n;
        }
    return 10.0 * std::log10 (s / n);
}
} // namespace

int main()
{
    for (const double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const std::string at = " at " + std::to_string ((int) (fs / 1000.0)) + "k";
        const double seconds = fs > 50000.0 ? 12.0 : 24.0;
        const Signal clean = voice (fs, seconds);
        const size_t n = clean.size(), half = n / 2;

        {
            ns::Engine e;
            e.prepare (fs, 1);
            ns::Settings off;
            off.hissDb = off.hum = off.crackle = off.echo = 0.0f;
            const Signal in = clean + hiss (n, -50.0) + buzz (n, fs, 60.0, -35.0);
            const Signal out = run (e, in, off);
            check (errorLevel (in, out, (size_t) fs, n) < -110.0, "everything at zero changes nothing (error, dB)" + at, errorLevel (in, out, (size_t) fs, n));
        }
        {
            ns::Engine e;
            e.prepare (fs, 1);
            ns::Settings s;
            s.echo = 0.0f;
            const Signal in = clean + hiss (n, -48.0);
            run (e, in, s);
            e.reset();
            const Signal out = run (e, in, s);
            const double drop = restLevel (out, fs, 0.0) - restLevel (in, fs, 0.0);
            check (drop < -18.0 && drop > -24.0, "hiss between phrases falls by about the 20 dB asked for" + at, drop);
            const double before = errorLevel (clean, in, 0, n), after = errorLevel (clean, out, 0, n);
            check (after < before - 6.0, "the sung parts end up closer to the clean voice (dB gained)" + at, before - after);
        }
        {
            ns::Engine e;
            e.prepare (fs, 1);
            ns::Settings s;
            s.hissDb = 0.0f;
            s.crackle = s.echo = 0.0f;
            const Signal in = clean + buzz (n, fs, 59.97, -30.0) + hiss (n, -80.0);
            const Signal out = run (e, in, s);
            check (std::abs (e.humRemover().currentFrequency() - 59.97f) < 0.02f, "finds the hum (Hz)" + at, e.humRemover().currentFrequency());
            const double gained = errorLevel (clean, in, half, n) - errorLevel (clean, out, half, n);
            check (gained > 18.0, "hum is subtracted with the voice left in place (dB gained)" + at, gained);
        }
    }

    const double fs = 48000.0;
    const Signal clean = voice (fs, 30.0);
    const size_t n = clean.size();
    ns::Settings humOnly;
    humOnly.hissDb = humOnly.crackle = humOnly.echo = 0.0f;

    {
        ns::Engine e;
        e.prepare (fs, 1);
        run (e, clean, humOnly);
        check (e.humRemover().currentFrequency() == 0.0f, "no hum is imagined in a clean voice (Hz)", e.humRemover().currentFrequency());
    }
    {
        // Hiss has ripples, and some of them line up with a comb by chance.
        double worst = 0.0;
        for (unsigned seed = 20; seed < 26; ++seed)
        {
            ns::Engine e;
            e.prepare (fs, 1);
            const Signal in = clean + hiss (n, seed % 2 ? -40.0 : -60.0, seed);
            for (size_t i = 0; i < 3; ++i)
            {
                run (e, in, humOnly);
                worst = std::max (worst, (double) e.humRemover().currentFrequency());
            }
        }
        check (worst == 0.0, "or in hiss, over nine minutes of it (Hz)", worst);
    }
    {
        // A lone 60 Hz tone, with none of the multiples that usually come with it.
        Signal tone (n);
        for (size_t i = 0; i < n; ++i)
            tone[i] = (float) (0.02 * std::sin (twoPi * 60.01 * (double) i / fs));
        ns::Engine e;
        e.prepare (fs, 1);
        const Signal in = clean + tone + hiss (n, -70.0);
        const Signal out = run (e, in, humOnly);
        const double gained = errorLevel (clean, in, n / 2, n) - errorLevel (clean, out, n / 2, n);
        check (gained > 18.0, "a bare 60 Hz tone counts as hum (dB gained)", gained);
    }
    {
        // A note held for six seconds on the hum's own fourth multiple.
        Signal drone (n);
        for (size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / fs;
            if (t > 14.0 && t < 20.0)
                drone[i] = (float) (0.2 * std::sin (twoPi * 240.0 * t + 0.4) * std::min (1.0, std::min (t - 14.0, 20.0 - t) / 0.05));
        }
        ns::Engine e;
        e.prepare (fs, 1);
        const Signal in = drone + buzz (n, fs, 50.0, -35.0) + hiss (n, -80.0);
        const Signal out = run (e, in, humOnly);
        check (std::abs (e.humRemover().currentFrequency() - 50.0f) < 0.02f, "finds 50 Hz hum too", e.humRemover().currentFrequency());
        const Signal in60 = drone + buzz (n, fs, 60.0, -35.0) + hiss (n, -80.0);
        ns::Engine e60;
        e60.prepare (fs, 1);
        const Signal out60 = run (e60, in60, humOnly);
        const size_t a = (size_t) (15.0 * fs), b = (size_t) (16.5 * fs);
        const double lost = level (out60, a, b) - level (drone, a, b);
        check (std::abs (lost) < 0.5, "a long note exactly on a hum multiple keeps its level (dB)", lost);
    }
    {
        // Two takes joined at 15 s: the hum jumps to a new phase.
        Signal noise = buzz (n, fs, 60.02, -30.0);
        const Signal other = buzz (n, fs, 60.02, -30.0, 0.0061);
        std::copy (other.begin() + (long) (n / 2), other.end(), noise.begin() + (long) (n / 2));
        ns::Engine e;
        e.prepare (fs, 1);
        const Signal in = clean + noise + hiss (n, -80.0);
        const Signal out = run (e, in, humOnly);
        const size_t a = n / 2 + (size_t) (0.5 * fs), b = n / 2 + (size_t) (2.9 * fs);
        check (errorLevel (clean, in, a, b) - errorLevel (clean, out, a, b) > 12.0, "hum is caught again within half a second of an edit (dB gained)", errorLevel (clean, in, a, b) - errorLevel (clean, out, a, b));
    }
    {
        // Silent gap, as between regions.
        Signal in = clean + buzz (n, fs, 60.0, -30.0) + hiss (n, -50.0);
        const size_t a = (size_t) (12.0 * fs), b = (size_t) (24.0 * fs);
        std::fill (in.begin() + (long) a, in.begin() + (long) b, 0.0f);
        ns::Engine e;
        e.prepare (fs, 1);
        ns::Settings s;
        const Signal out = run (e, in, s);
        check (level (out, a + 4800, b - 4800) < -110.0, "a gap between regions stays silent (dB)", level (out, a + 4800, b - 4800));
        const size_t rest = (size_t) (27.35 * fs);
        check (level (out, rest, rest + 24000) - level (in, rest, rest + 24000) < -18.0, "the noise is still known after the gap (dB)", level (out, rest, rest + 24000) - level (in, rest, rest + 24000));
    }
    {
        // Save, reopen, play: the first second should already be clean.
        const Signal in = clean + buzz (n, fs, 60.0, -34.0) + hiss (n, -48.0);
        ns::Settings s;
        ns::Engine first;
        first.prepare (fs, 1);
        run (first, in, s);
        ns::Memory m;
        first.getMemory (m);
        for (const double rate : { 48000.0, 96000.0 })
        {
            ns::Engine second;
            second.prepare (rate, 1);
            second.setMemory (m);
            Signal intro = buzz ((size_t) rate, rate, 60.0, -34.0, 0.37) + hiss ((size_t) rate, rate > 50000.0 ? -45.0 : -48.0, 9);
            const Signal out = run (second, intro, s);
            const size_t a = (size_t) (0.45 * rate), b = (size_t) (0.95 * rate);
            check (level (out, a, b) - level (intro, a, b) < -16.0, "a reopened project is clean from the start, " + std::to_string ((int) rate) + " Hz (dB)", level (out, a, b) - level (intro, a, b));
        }
    }
    {
        // LEARN on a noise-only second, then a song with no rests at all.
        ns::Engine e;
        e.prepare (fs, 1);
        ns::Settings s;
        e.steadyNoise().startLearning();
        run (e, hiss (48000, -45.0, 3), s);
        check (e.steadyNoise().finishLearning() && e.steadyNoise().usingLearned(), "LEARN accepts one second of noise (s)", e.steadyNoise().learningSeconds());
        e.reset();
        const Signal in = hiss (48000 * 3, -45.0, 4);
        const Signal out = run (e, in, s);
        check (std::abs (level (out, 48000, 48000 * 3) - level (in, 48000, 48000 * 3) + 20.0) < 2.0, "and then takes off the 20 dB asked for", level (out, 48000, 48000 * 3) - level (in, 48000, 48000 * 3));
        e.steadyNoise().startLearning();
        check (! e.steadyNoise().finishLearning() && e.steadyNoise().usingLearned(), "an empty LEARN leaves the old one alone", 0.0);
    }
    {
        // Pops in a rest, where they are heard.
        Signal pops (n);
        std::mt19937 r (7);
        std::normal_distribution<float> d (0.0f, 1.0f);
        std::vector<size_t> spots;
        for (double t = 3.2; t < 29.0; t += 3.0)
            for (int j = 0; j < 3; ++j)
                spots.push_back ((size_t) ((t + 0.2 * j) * fs));
        for (const size_t at : spots)
            for (size_t i = 0; i < 30; ++i)
                pops[at + i] = 0.1f * d (r) * std::exp (-(float) i / 8.0f);
        ns::Engine e;
        e.prepare (fs, 1);
        ns::Settings s;
        s.hissDb = s.hum = s.echo = 0.0f;
        const Signal in = clean + pops + hiss (n, -70.0);
        const Signal out = run (e, in, s);
        int fixed = 0;
        for (const size_t at : spots)
            fixed += level (out, at - 8, at + 60) < level (in, at - 8, at + 60) - 15.0 ? 1 : 0;
        check (fixed == (int) spots.size(), "pops between phrases are gone (of 27)", fixed);
        ns::Engine c;
        c.prepare (fs, 1);
        run (c, clean + hiss (n, -70.0), s);
        check (c.takeRepairCount() == 0, "and none are imagined in clean singing", 0.0);
    }
    {
        // The same phrases in a dry room and in one that rings for 0.6 s.
        const size_t m = (size_t) (15.0 * fs), ring = (size_t) (0.45 * fs);
        std::mt19937 r (5);
        std::normal_distribution<float> d (0.0f, 1.0f);
        Signal room (ring);
        for (size_t i = (size_t) (0.004 * fs); i < ring; ++i)
            room[i] = 0.016f * d (r) * (float) std::pow (10.0, -3.0 * (double) i / fs / 0.6);
        const Signal dry (clean.begin(), clean.begin() + (long) m);
        Signal wet (dry);
        for (size_t i = 0; i < m; ++i)
            if (dry[i] != 0.0f)
            {
                const float v = dry[i];
                const size_t len = std::min (ring, m - i);
                float* to = wet.data() + i;
                for (size_t j = 0; j < len; ++j)
                    to[j] += v * room[j];
            }
        wet = wet + hiss (m, -85.0);
        ns::Settings s;
        s.hissDb = s.hum = s.crackle = 0.0f;
        const auto tail = [&] (const Signal& x)
        {
            double sum = 0.0;
            for (const double t : { 6.0, 9.0, 12.0 })
                sum += level (x, (size_t) ((t + 0.07) * fs), (size_t) ((t + 0.3) * fs)) / 3.0;
            return sum;
        };
        const auto sung = [&] (const Signal& x) { return level (x, (size_t) (7.5 * fs), (size_t) (8.7 * fs)); };
        for (const float amount : { 0.5f, 1.0f })
        {
            s.echo = amount;
            ns::Engine e;
            e.prepare (fs, 1);
            run (e, wet, s);
            e.reset();
            const Signal out = run (e, wet, s);
            const std::string at = amount < 0.9f ? " at 50%" : " at 100%";
            check (tail (out) - tail (wet) < (amount < 0.9f ? -8.0 : -14.0), "echo after a phrase is turned down" + at + " (dB)", tail (out) - tail (wet));
            check (std::abs (sung (out) - sung (wet)) < (amount < 0.9f ? 2.0 : 4.0), "while the phrase itself stays" + at + " (dB)", sung (out) - sung (wet));
            if (amount < 0.9f)
            {
                ns::Memory memory;
                e.getMemory (memory);
                ns::Engine again;
                again.prepare (fs, 1);
                again.setMemory (memory);
                check (memory.roomKnown && std::abs (again.steadyNoise().roomEcho().strength() - e.steadyNoise().roomEcho().strength()) < 0.01f, "and the room is remembered (strength)", again.steadyNoise().roomEcho().strength());
            }
        }
        s.echo = 0.5f;
        ns::Engine e;
        e.prepare (fs, 1);
        const Signal in = dry + hiss (m, -85.0);
        const Signal out = run (e, in, s);
        check (std::abs (sung (out) - sung (in)) < 1.0, "a dry voice is left alone (dB)", sung (out) - sung (in));
    }
    {
        // The host may hand over any number of samples at a time.
        const Signal in = clean + buzz (n, fs, 60.0, -34.0) + hiss (n, -48.0);
        ns::Settings s;
        ns::Engine a, b;
        a.prepare (fs, 1);
        b.prepare (fs, 1);
        const Signal x = run (a, in, s, 1024), y = run (b, in, s, 37);
        check (errorLevel (x, y, 0, n) < -70.0, "block size makes no audible difference (dB)", errorLevel (x, y, 0, n));
    }
    {
        // Stereo: same treatment on both sides, and identical sides stay identical.
        ns::Engine e;
        e.prepare (fs, 2);
        ns::Settings s;
        Signal l = clean + buzz (n, fs, 60.0, -34.0) + hiss (n, -48.0), r = l;
        for (size_t i = 0; i < n; i += 480)
        {
            float* p[2] = { l.data() + i, r.data() + i };
            e.process (p, (int) std::min ((size_t) 480, n - i), s);
        }
        check (errorLevel (l, r, 0, n) < -100.0 && level (l, n / 2, n) > -60.0, "matching stereo sides stay matched (dB)", errorLevel (l, r, 0, n));
    }
    {
        // Broken input must not poison what follows.
        ns::Engine e;
        e.prepare (fs, 1);
        ns::Settings s;
        Signal in = clean + hiss (n, -48.0);
        in[100000] = std::nanf ("");
        in[100001] = INFINITY;
        const Signal out = run (e, in, s);
        bool fine = true;
        for (const float v : out)
            fine = fine && std::isfinite (v) && std::abs (v) < 4.0f;
        check (fine, "bad samples from upstream are contained", 0.0);
    }
    {
        // "Hear noise" plus the normal output adds back up to the recording.
        const Signal in = clean + buzz (n, fs, 60.0, -34.0) + hiss (n, -48.0);
        ns::Settings s, only;
        only.noiseOnly = true;
        ns::Engine a, b;
        a.prepare (fs, 1);
        b.prepare (fs, 1);
        const Signal sum = run (a, in, s) + run (b, in, only);
        check (errorLevel (sum, in, (size_t) fs, n) < -100.0, "what is kept and what is removed add up to the original (dB)", errorLevel (sum, in, (size_t) fs, n));
    }

    std::printf ("\n%s\n", failures == 0 ? "All good." : (std::to_string (failures) + " failed.").c_str());
    return failures == 0 ? 0 : 1;
}
