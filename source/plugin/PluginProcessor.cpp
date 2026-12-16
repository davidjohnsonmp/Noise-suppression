// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PluginProcessor.h"
#include "PluginEditor.h"

// The plug-in's noise picture is touched by the audio thread and, on rare occasions, by
// the window or the host (LEARN, saving, loading). Hosts hold the callback lock while
// audio runs, so those rare visitors take the same lock, for microseconds.

juce::AudioProcessorValueTreeState::ParameterLayout Processor::createLayout()
{
    using namespace juce;
    const auto number = [] (const char* id, const char* name, float high, float initial, const char* unit)
    {
        const String label (unit);
        return std::make_unique<AudioParameterFloat> (
            ParameterID { id, 1 }, name, NormalisableRange<float> (0.0f, high, 0.1f), initial,
            AudioParameterFloatAttributes()
                .withLabel (label)
                .withStringFromValueFunction ([label] (float v, int) { return String (v, 1) + " " + label; })
                .withValueFromStringFunction ([] (const String& s) { return s.getFloatValue(); }));
    };
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (number (ids::hiss, "Hiss and Fan", 40.0f, 20.0f, "dB"));
    layout.add (number (ids::hum, "Hum and Buzz", 100.0f, 100.0f, "%"));
    layout.add (number (ids::pops, "Pops", 100.0f, 40.0f, "%"));
    layout.add (number (ids::echo, "Echo", 100.0f, 50.0f, "%"));
    layout.add (number (ids::protect, "Protect Voice", 100.0f, 50.0f, "%"));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { ids::bypass, 1 }, "Bypass", false));
    return layout;
}

Processor::Processor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      state (*this, nullptr, "NoiseSuppression", createLayout())
{
    hiss = state.getRawParameterValue (ids::hiss);
    hum = state.getRawParameterValue (ids::hum);
    pops = state.getRawParameterValue (ids::pops);
    echo = state.getRawParameterValue (ids::echo);
    protect = state.getRawParameterValue (ids::protect);
    bypass = state.getRawParameterValue (ids::bypass);
    bypassParameter = dynamic_cast<juce::AudioParameterBool*> (state.getParameter (ids::bypass));
    for (int i = 0; i < Display::points; ++i)
        shown.in[(size_t) i] = shown.out[(size_t) i] = shown.removed[(size_t) i] = -140.0f;

    engine.prepare (48000.0, 2);
    rate = 48000.0;
    setLatencySamples (engine.latency());
}

bool Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    return in == layouts.getMainOutputChannelSet() && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

void Processor::prepareToPlay (double sampleRate, int)
{
    const juce::ScopedLock lock (getCallbackLock());
    // Hosts call this for all sorts of reasons. What was learnt survives every one of them.
    ns::Memory memory;
    engine.getMemory (memory);
    rate = sampleRate;
    engine.prepare (sampleRate, juce::jlimit (1, 2, getMainBusNumInputChannels()));
    engine.setMemory (memory);
    expectedPosition = -1;
    setLatencySamples (engine.latency());
}

void Processor::reset()
{
    const juce::ScopedLock lock (getCallbackLock());
    engine.reset();
    expectedPosition = -1;
}

void Processor::render (juce::AudioBuffer<float>& buffer, bool forceBypass)
{
    juce::ScopedNoDenormals noDenormals;
    const int total = buffer.getNumSamples();
    const int channels = juce::jmin (2, getMainBusNumInputChannels(), buffer.getNumChannels());
    for (int c = channels; c < buffer.getNumChannels(); ++c)
        buffer.clear (c, 0, total);
    if (channels == 0 || total == 0)
        return;

    // After a jump the hum is at another point of its cycle. Saying so saves it the guess.
    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
            if (const auto now = position->getTimeInSamples())
            {
                if (position->getIsPlaying() && expectedPosition >= 0 && *now != expectedPosition)
                    engine.transportJumped();
                expectedPosition = position->getIsPlaying() ? *now + total : -1;
            }

    ns::Settings s;
    s.hissDb = hiss->load (std::memory_order_relaxed);
    s.hum = hum->load (std::memory_order_relaxed) * 0.01f;
    s.crackle = pops->load (std::memory_order_relaxed) * 0.01f;
    s.echo = echo->load (std::memory_order_relaxed) * 0.01f;
    s.protect = protect->load (std::memory_order_relaxed) * 0.01f;
    s.bypass = forceBypass || bypass->load (std::memory_order_relaxed) > 0.5f;
    s.noiseOnly = hearNoise.load (std::memory_order_relaxed) && ! isNonRealtime();

    float* pointers[2] = { buffer.getWritePointer (0), channels > 1 ? buffer.getWritePointer (1) : nullptr };
    engine.process (pointers, total, s);
    refreshDisplay();
}

void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) { render (buffer, false); }
void Processor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) { render (buffer, true); }

void Processor::refreshDisplay()
{
    auto& steady = engine.steadyNoise();
    shown.popsFixed.fetch_add (engine.takeRepairCount(), std::memory_order_relaxed);
    shown.humHz.store (engine.humRemover().currentFrequency(), std::memory_order_relaxed);
    const auto& room = steady.roomEcho();
    shown.room.store (room.known() ? room.strength() : -1.0f, std::memory_order_relaxed);
    shown.confidence.store (steady.confidence(), std::memory_order_relaxed);
    shown.learnSeconds.store (steady.learningSeconds(), std::memory_order_relaxed);
    if (! steady.takeNewFrame())
        return;

    const auto& in = steady.inputPower();
    const auto& out = steady.outputPower();
    const float scale = steady.scale(), binWidth = (float) steady.binWidth();
    const int last = steady.bins() - 1;
    static const float step = std::pow (Display::highHz / Display::lowHz, 1.0f / (float) (Display::points - 1));
    const float half = std::sqrt (step);

    const auto decibels = [scale] (float power) { return 10.0f * std::log10 (power * scale + 1.0e-14f); };
    float hz = Display::lowHz;
    for (int i = 0; i < Display::points; ++i, hz *= step)
    {
        const float from = hz / half / binWidth, to = hz * half / binWidth;
        const auto read = [&] (const std::vector<float>& v)
        {
            if (to - from < 2.0f)
            {
                const float at = juce::jmin (hz / binWidth, (float) last - 0.001f);
                const int b = (int) at;
                const float t = at - (float) b;
                return (1.0f - t) * decibels (v[(size_t) b]) + t * decibels (v[(size_t) (b + 1)]);
            }
            float peak = 0.0f;
            for (int b = juce::jmin (last, (int) from); b <= juce::jmin (last, (int) to); ++b)
                peak = juce::jmax (peak, v[(size_t) b]);
            return decibels (peak);
        };
        const float before = read (in), after = read (out);
        shown.in[(size_t) i].store (before, std::memory_order_relaxed);
        shown.out[(size_t) i].store (after, std::memory_order_relaxed);
        // What is missing from the output, as Hear noise plays it.
        const float missing = std::sqrt (std::pow (10.0f, before / 10.0f)) - std::sqrt (std::pow (10.0f, after / 10.0f));
        shown.removed[(size_t) i].store (20.0f * std::log10 (juce::jmax (1.0e-7f, missing)), std::memory_order_relaxed);
    }

    // Averaged across pitch, as the picture is. A plain level difference would read zero
    // whenever a note is louder than the noise, however much noise was coming off around it.
    float sum = 0.0f;
    int counted = 0;
    for (size_t i = 0; i < (size_t) Display::points; ++i)
    {
        const float before = shown.in[i].load (std::memory_order_relaxed);
        if (before > -115.0f)
        {
            sum += before - shown.out[i].load (std::memory_order_relaxed);
            ++counted;
        }
    }
    const float off = counted > 0 ? sum / (float) counted : 0.0f;
    const float old = shown.hissNow.load (std::memory_order_relaxed);
    shown.hissNow.store (old + 0.08f * (off - old), std::memory_order_relaxed);
    shown.frames.fetch_add (1, std::memory_order_release);
}

void Processor::startLearning()
{
    const juce::ScopedLock lock (getCallbackLock());
    engine.steadyNoise().startLearning();
}

bool Processor::finishLearning()
{
    bool ok;
    {
        const juce::ScopedLock lock (getCallbackLock());
        ok = engine.steadyNoise().finishLearning();
    }
    if (ok)
        updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    return ok;
}

bool Processor::isLearning() { return engine.steadyNoise().isLearning(); }

void Processor::useLearned (bool on)
{
    {
        const juce::ScopedLock lock (getCallbackLock());
        engine.steadyNoise().useLearned (on);
    }
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

bool Processor::usingLearned() { return engine.steadyNoise().usingLearned(); }
bool Processor::hasLearned() { return ! engine.steadyNoise().learnedNoise().empty(); }

void Processor::startOver()
{
    {
        const juce::ScopedLock lock (getCallbackLock());
        engine.steadyNoise().forget();
        engine.humRemover().forget();
    }
    shown.popsFixed.store (0, std::memory_order_relaxed);
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

namespace
{
juce::String pack (const void* data, size_t bytes) { return juce::Base64::toBase64 (data, bytes); }

template <typename T>
std::vector<T> unpack (const juce::String& text)
{
    juce::MemoryOutputStream bytes;
    std::vector<T> v;
    if (text.isNotEmpty() && juce::Base64::convertFromBase64 (bytes, text) && bytes.getDataSize() % sizeof (T) == 0 && bytes.getDataSize() < (1 << 20))
    {
        v.resize (bytes.getDataSize() / sizeof (T));
        if (! v.empty())
            std::memcpy (v.data(), bytes.getData(), bytes.getDataSize());
    }
    return v;
}

bool sane (const std::vector<float>& v)
{
    for (const float x : v)
        if (! std::isfinite (x) || x < 0.0f)
            return false;
    return true;
}
} // namespace

void Processor::getStateInformation (juce::MemoryBlock& destination)
{
    ns::Memory m;
    {
        const juce::ScopedLock lock (getCallbackLock());
        engine.getMemory (m);
    }
    auto tree = state.copyState();
    tree.setProperty ("windowScale", windowScale.load(), nullptr);
    juce::ValueTree picture ("NoisePicture");
    picture.setProperty ("sampleRate", m.sampleRate, nullptr);
    picture.setProperty ("automatic", pack (m.automatic.data(), m.automatic.size() * sizeof (float)), nullptr);
    picture.setProperty ("learned", pack (m.taught.data(), m.taught.size() * sizeof (float)), nullptr);
    picture.setProperty ("useLearned", m.useTaught, nullptr);
    if (m.roomKnown)
    {
        picture.setProperty ("roomLeft", pack (m.room.left.data(), sizeof (m.room.left)), nullptr);
        picture.setProperty ("roomFade", pack (m.room.fade.data(), sizeof (m.room.fade)), nullptr);
    }
    picture.setProperty ("humHz", m.hum.frequency, nullptr);
    for (int c = 0; c < 2; ++c)
        picture.setProperty (c == 0 ? "humLeft" : "humRight", pack (m.hum.harmonics[c].data(), m.hum.harmonics[c].size() * sizeof (std::complex<float>)), nullptr);
    tree.removeChild (tree.getChildWithName ("NoisePicture"), nullptr);
    tree.appendChild (picture, nullptr);
    if (const auto xml = tree.createXml())
        copyXmlToBinary (*xml, destination);
}

void Processor::setStateInformation (const void* data, int size)
{
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (state.state.getType()))
        return;
    auto tree = juce::ValueTree::fromXml (*xml);
    const auto picture = tree.getChildWithName ("NoisePicture");
    windowScale = juce::jlimit (0.75f, 2.0f, (float) tree.getProperty ("windowScale", 1.0f));
    tree.removeChild (picture, nullptr);
    state.replaceState (tree);

    ns::Memory m;
    m.sampleRate = picture.getProperty ("sampleRate", 0.0);
    m.automatic = unpack<float> (picture.getProperty ("automatic"));
    m.taught = unpack<float> (picture.getProperty ("learned"));
    m.useTaught = picture.getProperty ("useLearned", false);
    m.hum.frequency = picture.getProperty ("humHz", 0.0f);
    for (int c = 0; c < 2; ++c)
    {
        m.hum.harmonics[c] = unpack<std::complex<float>> (picture.getProperty (c == 0 ? "humLeft" : "humRight"));
        for (const auto& h : m.hum.harmonics[c])
            if (! std::isfinite (h.real()) || ! std::isfinite (h.imag()))
                m.hum.frequency = 0.0f;
    }
    const auto left = unpack<float> (picture.getProperty ("roomLeft")), fade = unpack<float> (picture.getProperty ("roomFade"));
    if (left.size() == m.room.left.size() && fade.size() == m.room.fade.size())
    {
        m.roomKnown = true;
        for (size_t b = 0; b < left.size(); ++b)
        {
            m.roomKnown = m.roomKnown && std::isfinite (left[b]) && std::isfinite (fade[b]);
            m.room.left[b] = left[b];
            m.room.fade[b] = fade[b];
        }
    }
    if (! sane (m.automatic) || ! sane (m.taught) || ! std::isfinite (m.sampleRate) || m.sampleRate < 8000.0)
        m.automatic.clear(), m.taught.clear(), m.useTaught = false;

    const juce::ScopedLock lock (getCallbackLock());
    engine.steadyNoise().forget();
    engine.humRemover().forget();
    engine.setMemory (m);
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
