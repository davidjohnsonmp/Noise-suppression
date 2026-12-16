// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Works out how a room rings on, and how much of each moment is the room.
//
// When a voice stops, the sound can't fall faster than the room lets it. So the fastest
// falls in a recording show the room: how much is left a moment after the voice stops,
// and how quickly that fades. With those two numbers per band, what was sung a moment
// ago predicts the echo under what is being sung now. Held notes are safe, because only
// the predicted echo is turned down, never sound for being steady.
#pragma once

#include <array>
#include <vector>

namespace ns
{
class RoomEcho
{
public:
    static constexpr int bands = 12;
    struct Room { std::array<float, bands> left {}, fade {}; };   // both in dB; fade is per frame

    void prepare (double binWidth, int numBins);
    void clearAudio();
    void forget();

    // voice: power of the moment with the steady noise already taken off.
    void listen (const float* voice, const float* noise);
    // Fills gain for the moment. around is the same power, smoothed, with the noise in it.
    void apply (const float* voice, const float* around, float amount, float* gain);

    // 0 in a dry recording, about 1 in a very live room.
    float strength() const noexcept { return found; }
    bool known() const noexcept { return current.left[0] > -59.0f; }
    const Room& room() const noexcept { return current; }
    void setRoom (const Room&);

private:
    void judge();

    static constexpr int gap = 5, lags = 4, lagStep = 6, histLen = gap + lagStep * (lags - 1) + 1, levels = 64;
    int count = 0, pastPos = 0, histPos = 0, heard = 0, turn = 0;
    std::vector<int> bandOf;
    std::vector<float> past, build, raw;
    std::array<std::array<float, histLen>, bands> history {};
    std::array<float, bands> loudest {}, bandNoise {}, binsIn {}, leftPower {}, fadePower {};
    std::array<std::array<std::array<float, levels>, lags>, bands> falls {};
    std::array<std::array<float, lags>, bands> total {};
    Room current;
    float found = 0.0f;
};
} // namespace ns
