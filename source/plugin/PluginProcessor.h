// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Engine.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>

namespace ids
{
inline constexpr auto hiss = "hiss";
inline constexpr auto hum = "hum";
inline constexpr auto pops = "pops";
inline constexpr auto echo = "echo";
inline constexpr auto protect = "protect";
inline constexpr auto bypass = "bypass";
} // namespace ids

// What the window shows. Written by the audio thread, read by the window.
struct Display
{
    static constexpr int points = 180;
    static constexpr float lowHz = 40.0f, highHz = 20000.0f;
    std::array<std::atomic<float>, points> in {}, out {}, removed {};   // dB
    std::atomic<float> hissNow { 0.0f };      // dB, what is coming off at this moment
    std::atomic<float> humHz { 0.0f };
    std::atomic<int> popsFixed { 0 };
    std::atomic<float> room { -1.0f };        // below 0 until it knows, then 0 (dry) to 1 (very live)
    std::atomic<float> confidence { 0.0f };
    std::atomic<float> learnSeconds { 0.0f };
    std::atomic<int> frames { 0 };            // goes up with every new picture
};

class Processor final : public juce::AudioProcessor
{
public:
    Processor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;

    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Noise Suppression"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParameter; }

    juce::AudioProcessorValueTreeState& parameters() noexcept { return state; }
    const Display& display() const noexcept { return shown; }

    // From the window. LEARN listens from start to finish; finish returns false when there
    // was too little noise to go on.
    void startLearning();
    bool finishLearning();
    bool isLearning();
    void useLearned (bool);
    bool usingLearned();
    bool hasLearned();
    void startOver();          // forget this recording altogether

    std::atomic<bool> hearNoise { false };     // never saved, and ignored in a bounce
    std::atomic<float> windowScale { 1.0f };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void render (juce::AudioBuffer<float>&, bool forceBypass);
    void refreshDisplay();

    juce::AudioProcessorValueTreeState state;
    std::atomic<float>* hiss = nullptr;
    std::atomic<float>* hum = nullptr;
    std::atomic<float>* pops = nullptr;
    std::atomic<float>* echo = nullptr;
    std::atomic<float>* protect = nullptr;
    std::atomic<float>* bypass = nullptr;
    juce::AudioParameterBool* bypassParameter = nullptr;

    ns::Engine engine;
    double rate = 0.0;
    juce::int64 expectedPosition = -1;
    Display shown;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Processor)
};
