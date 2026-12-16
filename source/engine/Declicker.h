// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Finds electrical pops and crackle and redraws the few samples they damaged.
//
// A short linear predictor describes the sound around each moment. A click is a
// burst the predictor can't explain, that lasts under about 3 ms, and that has
// nothing like it nearby. The last condition is what spares the voice: the pulses
// of a sung note also surprise the predictor, but they come in a steady train.
#pragma once

#include <vector>

namespace ns
{
class Declicker
{
public:
    void prepare (double sampleRate);
    void reset();

    // In place, any block length. Output is delayed by latency() samples.
    void process (float* x, int n, float sensitivity);
    int latency() const noexcept { return contextLen + guard + hop; }
    int takeRepairCount() noexcept { const int c = repairs; repairs = 0; return c; }

private:
    void analyse (float sensitivity);
    bool fitPredictor();
    void repair (int start, int end);

    static constexpr int order = 24;
    int hop = 512, contextLen = 1024, guard = 64, total = 2560;
    int maxClick = 144, neighbour = 768, fill = 0, repairs = 0;
    std::vector<float> buffer, outBlock, residual, sorted, window, windowed;
    std::vector<double> chol, rhs;
    double a[order + 1] {}, b[order + 1] {};
};
} // namespace ns
