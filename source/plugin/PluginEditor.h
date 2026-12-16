// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

// The typeface, shared by every open window.
struct Faces
{
    Faces();
    juce::Typeface::Ptr regular, bold;
};

// The look: black on white, square boxes, wide-set capitals, and nothing else.
class Look final : public juce::LookAndFeel_V4
{
public:
    Look();
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool, bool) override;
    void fillTextEditorBackground (juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int, int, juce::TextEditor&) override {}
    juce::Rectangle<int> getTooltipBounds (const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;
    void drawTooltip (juce::Graphics&, const juce::String&, int, int) override;
};

// One number you drag. Double-click to type, Option-click for the default, scroll or
// use the arrow keys for small steps.
class Amount final : public juce::Slider
{
public:
    Amount (juce::AudioProcessorValueTreeState&, const char* id, juce::String title, juce::String unit);
    ~Amount() override;

    void setNote (const juce::String&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    bool keyPressed (const juce::KeyPress&) override;
    void startTyping();
    juce::TextEditor* typing() const noexcept { return entry.get(); }

private:
    void finishTyping (bool keep);
    juce::Rectangle<float> numberArea() const;

    juce::String title, unit, note;
    float defaultValue = 0.0f;
    bool ignoreGesture = false;
    std::unique_ptr<juce::TextEditor> entry;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
};

// One smooth line: the sound you are hearing. Normally the cleaned voice, and with Hear
// noise on, what is being taken away.
class Line final : public juce::Component
{
public:
    explicit Line (const Display&);
    bool advance();     // false once playback has stopped
    void paint (juce::Graphics&) override;
    void setShowsNoise (bool b) { if (showsNoise != b) { showsNoise = b; repaint(); } }
    void setDimmed (bool b) { if (dimmed != b) { dimmed = b; repaint(); } }
    void setMessage (const juce::String& m) { if (message != m) { message = m; repaint(); } }

private:
    const Display& source;
    std::array<float, Display::points> level {};
    int lastFrame = -1, idle = 0;
    bool showsNoise = false, dimmed = false;
    juce::String message;
};

class Panel final : public juce::Component, private juce::Timer
{
public:
    explicit Panel (Processor&);
    ~Panel() override;

    static constexpr int width = 1000, height = 600;
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    void timerCallback() override { refresh(); }
    void learnClicked();

    Processor& processor;
    juce::SharedResourcePointer<Faces> faces;
    Look look;
    Line line;
    Amount hiss, hum, pops, echo, protect;
    juce::TextButton hear { "Hear noise" }, bypass { "Bypass" }, automatic { "Automatic" }, learned { "Learned" }, learn { "Learn" }, startOver { "Start over" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;
    juce::String learnNote;
    int learnNoteTicks = 0;
    juce::TooltipWindow tips;
};

class Editor final : public juce::AudioProcessorEditor
{
public:
    explicit Editor (Processor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    Panel& content() noexcept { return panel; }

private:
    Processor& owner;
    Panel panel;
    juce::ComponentBoundsConstrainer limits;
};
