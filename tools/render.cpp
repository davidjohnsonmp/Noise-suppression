// noise-suppression-render in.wav out.wav [hiss dB] [hum] [crackle] [protect] [passes] [noise only] [echo]
#include "../source/engine/Engine.h"
#include <hiccup/WavFile.h>
#include <chrono>
#include <cstdlib>

int main (int argc, char** argv)
{
    hiccup::wav::Audio audio;
    if (argc < 3 || ! hiccup::wav::readWav (argv[1], audio))
        return std::fprintf (stderr, "usage: render in.wav out.wav [hiss] [hum] [crackle] [protect] [passes] [noise only] [echo]\n"), 1;
    const auto arg = [&] (int i, double d) { return argc > i ? std::atof (argv[i]) : d; };
    ns::Settings s;
    s.hissDb = (float) arg (3, s.hissDb);
    s.hum = (float) arg (4, s.hum);
    s.crackle = (float) arg (5, s.crackle);
    s.protect = (float) arg (6, s.protect);
    const int passes = (int) arg (7, 1);
    s.noiseOnly = arg (8, 0) > 0.5;
    s.echo = (float) arg (9, 0.0);
    ns::Engine e;
    const int ch = std::min (2, audio.channels);
    e.prepare (audio.rate, ch);
    const size_t len = audio.samples[0].size(), lat = (size_t) e.latency();
    hiccup::wav::Audio out { audio.rate, ch, {} };
    const auto t0 = std::chrono::steady_clock::now();
    int repairs = 0;
    double worst = 0.0;
    for (int p = 0; p < passes; ++p)
    {
        e.reset();
        repairs = 0;
        out.samples.assign ((size_t) ch, std::vector<float> (len + lat, 0.0f));
        for (int c = 0; c < ch; ++c)
            std::copy (audio.samples[(size_t) c].begin(), audio.samples[(size_t) c].end(), out.samples[(size_t) c].begin());
        for (size_t i = 0; i < len + lat; i += 512)
        {
            float* x[2] = { out.samples[0].data() + i, ch > 1 ? out.samples[1].data() + i : nullptr };
            const auto b0 = std::chrono::steady_clock::now();
            e.process (x, (int) std::min ((size_t) 512, len + lat - i), s);
            worst = std::max (worst, std::chrono::duration<double> (std::chrono::steady_clock::now() - b0).count());
            repairs += e.takeRepairCount();
        }
    }
    const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    for (auto& v : out.samples)
        v.erase (v.begin(), v.begin() + (long) lat);
    hiccup::wav::writeWav (argv[2], out);
    std::printf ("room %.2f (%.0f dB, %.2f dB/frame), ", e.steadyNoise().roomEcho().strength(), e.steadyNoise().roomEcho().room().left[4], e.steadyNoise().roomEcho().room().fade[4]);
    std::printf ("hum %.3f Hz, repairs %d, cpu %.2f%%, worst block %.2f ms, latency %.1f ms\n", e.humRemover().currentFrequency(), repairs,
                 100.0 * took / (passes * (double) (len + lat) / audio.rate), worst * 1000.0, 1000.0 * (double) lat / audio.rate);
}
