// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Tests of the real plug-in class and its window.
//   ns_plugin_tests snapshot <folder> [recording.wav]   also renders the window to PNG files
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include <hiccup/WavFile.h>

#include <cstdio>
#include <random>

namespace
{
int failures = 0;
void check (bool ok, const char* what)
{
    failures += ok ? 0 : 1;
    std::printf ("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

void set (Processor& p, const char* id, float v)
{
    auto* q = p.parameters().getParameter (id);
    q->setValueNotifyingHost (q->convertTo0to1 (v));
}
float get (Processor& p, const char* id) { return p.parameters().getRawParameterValue (id)->load(); }

juce::AudioBuffer<float> noisy (double seconds, int channels, double rate = 48000.0)
{
    juce::AudioBuffer<float> b (channels, (int) (seconds * rate));
    std::mt19937 r (3);
    std::normal_distribution<float> d (0.0f, 0.004f);
    double ph = 0.0;
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double t = i / rate;
        ph += 6.283185307 * (220.0 + 3.0 * std::sin (t * 34.0)) / rate;
        float v = 0.0f;
        if (std::fmod (t, 3.0) > 1.0)
            for (int k = 1; k < 20; ++k)
                v += (float) (0.15 * std::sin (k * ph) / k);
        for (int k = 1; k < 30; ++k)
            v += (float) (0.01 * std::cos (6.283185307 * 60.0 * k * t + k * k) / k);
        v += d (r);
        for (int c = 0; c < channels; ++c)
            b.setSample (c, i, v);
    }
    return b;
}

void run (juce::AudioProcessor& p, juce::AudioBuffer<float>& audio, int block = 512)
{
    juce::MidiBuffer midi;
    for (int s = 0; s < audio.getNumSamples(); s += block)
    {
        juce::AudioBuffer<float> part (audio.getArrayOfWritePointers(), audio.getNumChannels(), s, juce::jmin (block, audio.getNumSamples() - s));
        p.processBlock (part, midi);
    }
}

float restLevel (const juce::AudioBuffer<float>& b, int latency)
{
    return juce::Decibels::gainToDecibels (b.getRMSLevel (0, (int) (9.4 * 48000) + latency, 20000));
}

template <typename T>
void findAll (juce::Component& root, std::vector<T*>& found)
{
    for (auto* c : root.getChildren())
    {
        if (auto* t = dynamic_cast<T*> (c))
            found.push_back (t);
        findAll (*c, found);
    }
}

juce::TextButton* button (juce::Component& root, const juce::String& text)
{
    std::vector<juce::TextButton*> all;
    findAll (root, all);
    for (auto* b : all)
        if (b->getButtonText() == text)
            return b;
    return nullptr;
}

juce::MouseEvent mouse (juce::Component& c, juce::Point<float> at, juce::ModifierKeys mods, int clicks = 1)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), at, mods, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, at, now, clicks, false };
}

void snapshot (juce::Component& c, const juce::File& file)
{
    const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat().writeImageToStream (image, out);
}
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;

    {
        Processor p;
        using Set = juce::AudioChannelSet;
        const auto layout = [] (Set in, Set out) { juce::AudioProcessor::BusesLayout l; l.inputBuses.add (in); l.outputBuses.add (out); return l; };
        check (p.isBusesLayoutSupported (layout (Set::stereo(), Set::stereo())), "stereo tracks");
        check (p.isBusesLayoutSupported (layout (Set::mono(), Set::mono())), "mono tracks");
        check (! p.isBusesLayoutSupported (layout (Set::create5point1(), Set::create5point1())), "no surround");
        check (p.getName() == "Noise Suppression", "is called Noise Suppression");
        check (p.getLatencySamples() > 0, "tells the host its delay");
    }

    juce::MemoryBlock saved;
    {
        Processor p;
        p.prepareToPlay (48000.0, 512);
        auto a = noisy (14.0, 2);
        const float before = restLevel (a, 0);
        run (p, a);
        const float after = restLevel (a, p.getLatencySamples());
        std::printf ("      rests: %.1f dB before, %.1f dB after\n", before, after);
        check (after < before - 18.0f, "cleans the rests while playing");
        check (std::abs (p.display().humHz.load() - 60.0f) < 0.05f, "reports the hum it found");
        p.startLearning();
        auto more = noisy (0.9, 2);
        run (p, more);
        check (p.finishLearning() && p.usingLearned(), "Learn works");
        set (p, ids::hiss, 27.0f);
        set (p, ids::protect, 65.0f);
        set (p, ids::echo, 35.0f);
        p.prepareToPlay (48000.0, 256);
        check (p.usingLearned() && p.hasLearned(), "a restart by the host keeps what was learnt");
        p.getStateInformation (saved);
        std::printf ("      saved state: %d kB\n", (int) (saved.getSize() / 1024));
    }
    {
        Processor p;
        p.setStateInformation (saved.getData(), (int) saved.getSize());
        p.prepareToPlay (44100.0, 512);
        check (std::abs (get (p, ids::hiss) - 27.0f) < 0.1f && std::abs (get (p, ids::protect) - 65.0f) < 0.1f && std::abs (get (p, ids::echo) - 35.0f) < 0.1f, "reopening restores the knobs");
        check (p.usingLearned(), "and the learnt noise, at another sample rate too");
        const char junk[] = "not a state at all";
        p.setStateInformation (junk, sizeof (junk));
        check (std::abs (get (p, ids::hiss) - 27.0f) < 0.1f, "a damaged state is ignored");
    }
    {
        Processor p;
        p.prepareToPlay (48000.0, 512);
        set (p, ids::bypass, 1.0f);
        const auto in = noisy (4.0, 2);
        juce::AudioBuffer<float> out;
        out.makeCopyOf (in);
        run (p, out);
        const int lat = p.getLatencySamples();
        float worst = 0.0f;
        for (int i = 48000 * 2; i < out.getNumSamples(); ++i)
            worst = juce::jmax (worst, std::abs (out.getSample (0, i) - in.getSample (0, i - lat)));
        check (worst < 1.0e-5f, "bypass is the untouched recording, in time");

        set (p, ids::bypass, 0.0f);
        p.hearNoise = true;
        p.setNonRealtime (true);
        auto a = noisy (14.0, 2);
        run (p, a);
        check (a.getRMSLevel (0, 48000 * 11, 48000) > 0.05f, "a bounce ignores Hear noise");
    }
    {
        Processor p;
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        std::vector<Amount*> amounts;
        findAll (*editor, amounts);
        check (amounts.size() == 5, "five amounts");
        auto& hiss = *amounts[0];
        hiss.mouseDoubleClick (mouse (hiss, { 40.0f, 50.0f }, juce::ModifierKeys::leftButtonModifier, 2));
        check (hiss.typing() != nullptr && hiss.typing()->getHighlightedText() == "20", "double-click selects the whole number for typing");
        if (hiss.typing() != nullptr)
        {
            hiss.typing()->setText ("12,5");
            hiss.typing()->onReturnKey();
        }
        check (std::abs (get (p, ids::hiss) - 12.5f) < 0.01f && hiss.typing() == nullptr, "typing a number sets it");
        hiss.mouseDown (mouse (hiss, { 40.0f, 50.0f }, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier)));
        hiss.mouseUp (mouse (hiss, { 40.0f, 50.0f }, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier)));
        check (std::abs (get (p, ids::hiss) - 20.0f) < 0.01f, "Option-click goes back to the default");
        hiss.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        check (std::abs (get (p, ids::hiss) - 21.0f) < 0.01f, "arrow keys step it");
        check (button (*editor, "Learned") != nullptr && ! button (*editor, "Learned")->isEnabled(), "Learned is off until something was learnt");
        button (*editor, "Learn")->onClick();
        check (p.isLearning(), "the Learn button starts listening");
        editor.reset();
        check (! p.isLearning(), "closing the window doesn't leave it listening");
    }

    if (argc > 2 && juce::String (argv[1]) == "snapshot")
    {
        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        folder.createDirectory();
        Processor p;
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            snapshot (*editor, folder.getChildFile ("fresh.png"));
        }
        auto a = noisy (14.0, 2);
        double rate = 48000.0;
        hiccup::wav::Audio file;
        if (argc > 3 && hiccup::wav::readWav (argv[3], file))
        {
            rate = file.rate;
            a.setSize (2, (int) file.samples[0].size());
            for (int c = 0; c < 2; ++c)
                a.copyFrom (c, 0, file.samples[(size_t) juce::jmin (c, file.channels - 1)].data(), a.getNumSamples());
        }
        p.prepareToPlay (rate, 512);
        run (p, a);
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto& panel = dynamic_cast<Editor*> (editor.get())->content();
        // Play on, with the window following, up to a sung moment and then to a rest.
        auto b = noisy (6.0, 2);
        if (file.rate > 0)
            for (int c = 0; c < 2; ++c)
                b.copyFrom (c, 0, file.samples[(size_t) juce::jmin (c, file.channels - 1)].data(), b.getNumSamples());
        const auto follow = [&] (double from, double to)
        {
            for (int s = (int) (from * rate); s + 1024 < (int) (to * rate); s += 1024)
            {
                juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), 2, s, 1024);
                run (p, part);
                panel.refresh();
            }
        };
        follow (0.0, 3.2);
        snapshot (*editor, folder.getChildFile ("singing.png"));
        button (*editor, "Hear noise")->setToggleState (true, juce::sendNotificationSync);
        follow (3.2, 3.4);
        snapshot (*editor, folder.getChildFile ("hear-noise.png"));
        button (*editor, "Hear noise")->setToggleState (false, juce::sendNotificationSync);
        follow (0.0, 1.0);
        snapshot (*editor, folder.getChildFile ("rest.png"));
        button (*editor, "Learn")->onClick();
        follow (0.1, 0.9);
        panel.refresh();
        std::vector<Amount*> amounts;
        findAll (*editor, amounts);
        amounts[2]->startTyping();
        snapshot (*editor, folder.getChildFile ("learning.png"));
        editor->setSize (Panel::width * 3 / 4, Panel::height * 3 / 4);
        snapshot (*editor, folder.getChildFile ("small.png"));
    }

    std::printf ("\n%s\n", failures == 0 ? "All good." : "There were failures.");
    return failures == 0 ? 0 : 1;
}
