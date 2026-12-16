// Noise Suppression by Hiccup Audio
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PluginEditor.h"

#include "BinaryData.h"

namespace
{
const juce::Colour white { 0xffffffff };
const juce::Colour box { 0xfff4f4f4 };
const juce::Colour rule { 0xffcfcfcf };
const juce::Colour black { 0xff000000 };
const juce::Colour grey { 0xff606060 };
const juce::Colour faint { 0xff8a8a8a };

juce::Font font (float size, bool bold = false)
{
    const juce::SharedResourcePointer<Faces> faces;
    return juce::Font (juce::FontOptions (bold ? faces->bold : faces->regular).withHeight (size));
}
juce::Font spaced (float size, bool bold, float tracking) { return font (size, bold).withExtraKerningFactor (tracking); }

// The face sits high in its line, so capitals and figures need a nudge to look centred.
float nudge (float size) { return size * 0.09f; }

void text (juce::Graphics& g, const juce::String& t, juce::Rectangle<float> area, const juce::Font& f, juce::Justification j)
{
    g.setFont (f);
    g.drawText (t, area.translated (0.0f, nudge (f.getHeight())), j, false);
}
} // namespace

Faces::Faces()
    : regular (juce::Typeface::createSystemTypefaceFor (NsData::FaceRegular_ttf, NsData::FaceRegular_ttfSize)),
      bold (juce::Typeface::createSystemTypefaceFor (NsData::FaceBold_ttf, NsData::FaceBold_ttfSize))
{
}

// Look ----------------------------------------------------------------------

Look::Look()
{
    setColour (juce::TextEditor::textColourId, black);
    setColour (juce::TextEditor::highlightColourId, rule);
    setColour (juce::TextEditor::highlightedTextColourId, black);
    setColour (juce::CaretComponent::caretColourId, black);
}

void Look::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    const auto area = b.getLocalBounds().toFloat();
    const bool on = b.getToggleState();
    g.setColour (on ? black : (b.isEnabled() && (over || down) ? (down ? rule : box) : white));
    g.fillRect (area);
    g.setColour (b.isEnabled() || on ? black : rule);
    g.drawRect (area, 1.0f);
    if (b.hasKeyboardFocus (false))
    {
        g.setColour (on ? white : black);
        g.drawRect (area.reduced (4.0f), 1.0f);
    }
}

void Look::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    g.setColour (b.getToggleState() ? white : (b.isEnabled() ? black : faint));
    text (g, b.getButtonText().toUpperCase(), b.getLocalBounds().toFloat(), spaced (13.5f, true, 0.05f), juce::Justification::centred);
}

void Look::fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor&)
{
    g.setColour (white);
    g.fillRect (0, 0, w, h);
    g.setColour (black);
    g.drawRect (0, 0, w, h);
}

juce::Rectangle<int> Look::getTooltipBounds (const juce::String& text, juce::Point<int> at, juce::Rectangle<int> parent)
{
    juce::GlyphArrangement glyphs;
    glyphs.addJustifiedText (font (16.0f), text, 0.0f, 0.0f, 250.0f, juce::Justification::left);
    const auto size = glyphs.getBoundingBox (0, -1, true).getSmallestIntegerContainer();
    return juce::Rectangle<int> (at.x + 12, at.y + 18, size.getWidth() + 22, size.getHeight() + 16).constrainedWithin (parent);
}

void Look::drawTooltip (juce::Graphics& g, const juce::String& text, int w, int h)
{
    g.fillAll (black);
    g.setColour (white);
    juce::GlyphArrangement glyphs;
    const auto f = font (16.0f);
    glyphs.addJustifiedText (f, text, 10.0f, 8.0f + f.getAscent(), 250.0f, juce::Justification::left);
    juce::ignoreUnused (w, h);
    glyphs.draw (g);
}

// Amount --------------------------------------------------------------------

Amount::Amount (juce::AudioProcessorValueTreeState& state, const char* id, juce::String t, juce::String u)
    : title (std::move (t)), unit (std::move (u))
{
    setSliderStyle (LinearHorizontal);
    setTextBoxStyle (NoTextBox, false, 0, 0);
    setSliderSnapsToMousePosition (false);   // the number moves by how far you drag, it never jumps to the pointer
    setWantsKeyboardFocus (true);
    setTitle (title);
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, id, *this);
    if (auto* p = state.getParameter (id))
        defaultValue = p->convertFrom0to1 (p->getDefaultValue());
}

Amount::~Amount()
{
    entry.reset();
    attachment.reset();
}

void Amount::setNote (const juce::String& n)
{
    if (note != n)
    {
        note = n;
        repaint();
    }
}

juce::Rectangle<float> Amount::numberArea() const { return { 16.0f, 44.0f, (float) getWidth() - 32.0f, 48.0f }; }

void Amount::paint (juce::Graphics& g)
{
    const float left = 16.0f, w = (float) getWidth() - 32.0f;
    g.setColour (box);
    g.fillRect (getLocalBounds());
    if (hasKeyboardFocus (true) && entry == nullptr)
    {
        g.setColour (black);
        g.drawRect (getLocalBounds(), 1);
    }

    g.setColour (black);
    text (g, title, { left, 14.0f, w, 22.0f }, font (17.0f, true), juce::Justification::centredLeft);

    if (entry == nullptr)
    {
        const double v = getValue();
        const juce::String number (v, std::abs (v - std::round (v)) < 0.05 ? 0 : 1);
        const auto big = font (43.0f);
        g.setColour (v > 0.0 ? black : faint);
        text (g, number, numberArea(), big, juce::Justification::centredLeft);
        const float used = juce::GlyphArrangement::getStringWidth (big, number);
        g.setColour (grey);
        text (g, unit, numberArea().withTrimmedLeft (used + 6.0f).translated (0.0f, 7.0f), font (19.0f), juce::Justification::centredLeft);
    }

    constexpr float y = 110.0f, thumb = 14.0f;
    const float at = left + (w - thumb) * (float) valueToProportionOfLength (getValue());
    g.setColour (rule);
    g.fillRect (left, y - 1.0f, w, 2.0f);
    g.setColour (black);
    g.fillRect (left, y - 1.0f, at - left, 2.0f);
    const float grow = isMouseOverOrDragging() ? 1.5f : 0.0f;
    g.fillRect (juce::Rectangle<float> (at, y - thumb * 0.5f, thumb, thumb).expanded (grow));

    g.setColour (grey);
    text (g, note, { left, 129.0f, w, 20.0f }, font (16.0f), juce::Justification::centredLeft);
}

void Amount::resized()
{
    Slider::resized();
    if (entry != nullptr)
        entry->setBounds (numberArea().toNearestInt().withWidth (110));
}

void Amount::mouseDown (const juce::MouseEvent& e)
{
    finishTyping (true);
    ignoreGesture = e.mods.isAltDown();
    if (ignoreGesture)
        setValue (defaultValue, juce::sendNotificationSync);
    else
        Slider::mouseDown (e);
}

void Amount::mouseDrag (const juce::MouseEvent& e)
{
    if (! ignoreGesture)
        Slider::mouseDrag (e);
}

void Amount::mouseUp (const juce::MouseEvent& e)
{
    if (! ignoreGesture)
        Slider::mouseUp (e);
    ignoreGesture = false;
}

void Amount::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! e.mods.isAltDown())
        startTyping();
}

bool Amount::keyPressed (const juce::KeyPress& key)
{
    const double step = key.getModifiers().isShiftDown() ? 0.1 : 1.0;
    if (key.isKeyCode (juce::KeyPress::upKey) || key.isKeyCode (juce::KeyPress::rightKey))
        setValue (getValue() + step, juce::sendNotificationSync);
    else if (key.isKeyCode (juce::KeyPress::downKey) || key.isKeyCode (juce::KeyPress::leftKey))
        setValue (getValue() - step, juce::sendNotificationSync);
    else if (key == juce::KeyPress::returnKey)
        startTyping();
    else
        return false;
    return true;
}

void Amount::startTyping()
{
    if (entry != nullptr)
        return;
    entry = std::make_unique<juce::TextEditor>();
    entry->setFont (font (34.0f));
    entry->setJustification (juce::Justification::centredLeft);
    entry->setIndents (8, 0);
    entry->setInputRestrictions (6, "0123456789.,");
    entry->setText (juce::String (getValue(), std::abs (getValue() - std::round (getValue())) < 0.05 ? 0 : 1), false);
    entry->setSelectAllWhenFocused (true);
    entry->onReturnKey = [this] { finishTyping (true); };
    entry->onEscapeKey = [this] { finishTyping (false); };
    entry->onFocusLost = [this] { finishTyping (true); };
    addAndMakeVisible (*entry);
    resized();
    entry->grabKeyboardFocus();
    entry->selectAll();
    repaint();
}

void Amount::finishTyping (bool keep)
{
    if (entry == nullptr)
        return;
    const auto text = entry->getText().replaceCharacter (',', '.').trim();
    entry->onFocusLost = nullptr;
    removeChildComponent (entry.get());
    // The editor may be what called this, so let it finish before it goes.
    juce::MessageManager::callAsync ([old = std::shared_ptr<juce::TextEditor> (entry.release())] {});
    if (keep && text.containsAnyOf ("0123456789"))
        setValue (text.getDoubleValue(), juce::sendNotificationSync);
    repaint();
}

// Line ----------------------------------------------------------------------

Line::Line (const Display& d) : source (d)
{
    setInterceptsMouseClicks (false, false);
    setTitle ("What you are hearing");
    level.fill (-140.0f);
}

bool Line::advance()
{
    const int frame = source.frames.load (std::memory_order_acquire);
    if (frame == lastFrame)
    {
        // Playback has stopped: let the line settle rather than freeze.
        if (++idle > 120)
            return false;
        if (idle > 12)
        {
            for (auto& v : level)
                v = juce::jmax (-140.0f, v - 1.5f);
            repaint();
        }
        return idle <= 12;
    }
    lastFrame = frame;
    idle = 0;
    const auto& from = showsNoise ? source.removed : source.out;
    for (size_t i = 0; i < level.size(); ++i)
    {
        const float target = from[i].load (std::memory_order_relaxed);
        level[i] += (target > level[i] ? 0.35f : 0.12f) * (target - level[i]);
    }
    repaint();
    return true;
}

void Line::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    const float left = 18.0f, w = area.getWidth() - 36.0f, base = area.getBottom() - 34.0f, top = 58.0f;
    g.setColour (box);
    g.fillRect (area);

    g.setColour (black);
    text (g, showsNoise ? "Noise" : "Voice", { left, 12.0f, 200.0f, 22.0f }, font (17.0f, true), juce::Justification::centredLeft);
    g.setColour (grey);
    text (g, message, { area.getWidth() - 618.0f, 12.0f, 600.0f, 22.0f }, font (16.0f), juce::Justification::centredRight);
    for (const auto& [hz, name] : { std::pair<float, const char*> { 100.0f, "100" }, { 200.0f, "200" }, { 500.0f, "500" }, { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" } })
    {
        const float x = left + w * std::log (hz / Display::lowHz) / std::log (Display::highHz / Display::lowHz);
        text (g, name, { x - 25.0f, base + 8.0f, 50.0f, 18.0f }, font (14.5f), juce::Justification::centred);
    }

    // Round off the spikes between harmonics, then join a few points with curves.
    constexpr int reach = 7, knots = 46;
    const auto smooth = [this] (float at)
    {
        float sum = 0.0f, weight = 0.0f;
        for (int d = -reach; d <= reach; ++d)
        {
            const int i = juce::jlimit (0, Display::points - 1, juce::roundToInt (at) + d);
            const float k = 0.5f + 0.5f * std::cos (juce::MathConstants<float>::pi * (float) d / (float) (reach + 1));
            sum += k * level[(size_t) i];
            weight += k;
        }
        return sum / weight;
    };
    std::array<juce::Point<float>, knots> p;
    for (size_t k = 0; k < p.size(); ++k)
    {
        const float t = (float) k / (float) (knots - 1);
        const float db = juce::jlimit (-104.0f, -24.0f, smooth (t * (float) (Display::points - 1)));
        p[k] = { left + w * t, juce::jmap (db, -104.0f, -24.0f, base, top) };
    }
    juce::Path path;
    path.startNewSubPath (p[0]);
    for (size_t k = 0; k + 1 < p.size(); ++k)
    {
        const auto before = p[k == 0 ? 0 : k - 1], after = p[juce::jmin (p.size() - 1, k + 2)];
        path.cubicTo (p[k] + (p[k + 1] - before) / 6.0f, p[k + 1] - (after - p[k]) / 6.0f, p[k + 1]);
    }
    g.setColour (dimmed ? rule : black);
    g.strokePath (path, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// Panel ---------------------------------------------------------------------

Panel::Panel (Processor& p)
    : processor (p),
      line (p.display()),
      hiss (p.parameters(), ids::hiss, "Hiss & fan", "dB"),
      hum (p.parameters(), ids::hum, "Hum & buzz", "%"),
      pops (p.parameters(), ids::pops, "Pops", "%"),
      echo (p.parameters(), ids::echo, "Echo", "%"),
      protect (p.parameters(), ids::protect, "Protect voice", "%"),
      tips (this, 600)
{
    setLookAndFeel (&look);
    tips.setLookAndFeel (&look);
    setSize (width, height);
    addAndMakeVisible (line);
    for (auto* a : { &hiss, &hum, &pops, &echo, &protect })
        addAndMakeVisible (*a);
    for (auto* b : { &hear, &bypass, &automatic, &learned, &learn, &startOver })
    {
        b->setWantsKeyboardFocus (true);
        addAndMakeVisible (*b);
    }

    hiss.setTooltip ("How far to turn down hiss, fans, air conditioning and whine. 15 to 25 dB sounds natural; more starts to sound processed.");
    hum.setTooltip ("How much mains hum and electrical buzz to subtract. The voice isn't touched, so 100% is safe.");
    pops.setTooltip ("How eagerly to repair electrical clicks and crackle. Lower it if a hard T or K loses its edge.");
    echo.setTooltip ("How much of the room to take away. Dry recordings are left alone. Above 60% the voice starts to sound closer and drier.");
    protect.setTooltip ("Higher keeps more breath and air. Lower removes more of the noise behind the words.");
    hear.setTooltip ("Play only what is being removed. If you can make out words, turn something down.");
    automatic.setTooltip ("Keeps working out the noise by itself while the track plays.");
    learned.setTooltip ("Uses the noise you captured with Learn, and holds it still.");
    learn.setTooltip ("Play a part where nobody is singing, click Learn, then click again after a second or two.");
    startOver.setTooltip ("Forget this recording's noise and listen afresh. Use it after swapping in a different recording.");

    hear.setClickingTogglesState (true);
    hear.onClick = [this] { processor.hearNoise = hear.getToggleState(); };
    bypass.setClickingTogglesState (true);
    bypassAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.parameters(), ids::bypass, bypass);
    automatic.setConnectedEdges (juce::Button::ConnectedOnRight);
    learned.setConnectedEdges (juce::Button::ConnectedOnLeft);
    automatic.onClick = [this] { processor.useLearned (false); refresh(); };
    learned.onClick = [this] { processor.useLearned (true); refresh(); };
    learn.onClick = [this] { learnClicked(); };
    startOver.onClick = [this]
    {
        processor.startOver();
        learnNote = {};
        refresh();
    };

    refresh();
    startTimerHz (30);
}

Panel::~Panel()
{
    processor.hearNoise = false;   // nobody is left to see that it's on
    if (processor.isLearning())
        processor.finishLearning();
    tips.setLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void Panel::learnClicked()
{
    if (! processor.isLearning())
    {
        learnNote = {};
        processor.startLearning();
    }
    else if (! processor.finishLearning())
    {
        learnNote = "Too short. Press play first, then Learn.";
        learnNoteTicks = 150;
    }
    refresh();
}

void Panel::refresh()
{
    const auto& d = processor.display();
    const bool moving = line.advance();
    const bool off = bypass.getToggleState();
    const bool learning = processor.isLearning();

    if (hiss.getValue() <= 0.0)
        hiss.setNote ("Off");
    else if (off || ! moving || d.frames.load() == 0)
        hiss.setNote ("Waiting for sound");
    else
        hiss.setNote (juce::String (juce::roundToInt (d.hissNow.load())) + " dB off");
    const float hz = d.humHz.load();
    hum.setNote (hum.getValue() <= 0.0 ? "Off" : (hz > 0.0f ? juce::String (hz, 2) + " Hz found" : "None found"));
    const int fixed = d.popsFixed.load();
    pops.setNote (pops.getValue() <= 0.0 ? "Off" : (fixed == 0 ? "None found" : juce::String (fixed) + " repaired"));
    const float room = d.room.load();
    echo.setNote (echo.getValue() <= 0.0 ? "Off" : (room < 0.0f ? "Waiting for sound" : (room > 0.015f ? "Room found" : "Dry, left alone")));
    protect.setNote (protect.getValue() >= 70.0 ? "Keeps more air" : (protect.getValue() <= 30.0 ? "Cleans harder" : "Balanced"));

    const bool usingLearned = processor.usingLearned();
    automatic.setToggleState (! usingLearned, juce::dontSendNotification);
    learned.setToggleState (usingLearned, juce::dontSendNotification);
    learned.setEnabled (processor.hasLearned());
    learn.setToggleState (learning, juce::dontSendNotification);
    learn.setButtonText (learning ? "Stop  " + juce::String (d.learnSeconds.load(), 1) : "Learn");

    if (learnNoteTicks > 0 && --learnNoteTicks == 0)
        learnNote = {};
    juce::String message;
    if (learning)
        message = "Learning. Play a part with noise only, then click Stop.";
    else if (learnNote.isNotEmpty())
        message = learnNote;
    else if (off)
        message = "Bypassed";
    else if (hear.getToggleState())
        message = "You are hearing the noise only";
    else if (! usingLearned && d.confidence.load() < 1.0f)
        message = d.confidence.load() <= 0.0f ? "Play the track once, so it can hear the noise" : "Getting to know the noise";
    else
        message = usingLearned ? "Using learned noise" : "Noise found";
    line.setMessage (message);
    line.setDimmed (off);
    line.setShowsNoise (hear.getToggleState() && ! off);
}

void Panel::paint (juce::Graphics& g)
{
    g.fillAll (white);
    const auto wordmark = spaced (23.5f, true, 0.27f);
    g.setColour (black);
    text (g, "NOISE SUPPRESSION", { 28.0f, 20.0f, 480.0f, 34.0f }, wordmark, juce::Justification::centredLeft);
    const float used = juce::GlyphArrangement::getStringWidth (wordmark, "NOISE SUPPRESSION");
    g.setColour (grey);
    text (g, "by hiccup audio", { 28.0f + used + 12.0f, 21.5f, 200.0f, 34.0f }, font (17.0f), juce::Justification::centredLeft);
    g.setColour (black);
    text (g, "Noise source", { 28.0f, 540.0f, 110.0f, 36.0f }, font (17.0f), juce::Justification::centredLeft);
}

void Panel::resized()
{
    bypass.setBounds (width - 28 - 92, 19, 92, 36);
    hear.setBounds (width - 28 - 92 - 10 - 126, 19, 126, 36);
    line.setBounds (28, 74, width - 56, 282);
    int x = 28;
    for (auto* a : { &hiss, &hum, &pops, &echo, &protect })
    {
        a->setBounds (x, 368, 179, 160);
        x += 191;
    }
    automatic.setBounds (138, 540, 120, 36);
    learned.setBounds (257, 540, 108, 36);
    learn.setBounds (377, 540, 118, 36);
    startOver.setBounds (width - 28 - 124, 540, 124, 36);
}

// Editor --------------------------------------------------------------------

Editor::Editor (Processor& p) : AudioProcessorEditor (p), owner (p), panel (p)
{
    addAndMakeVisible (panel);
    limits.setFixedAspectRatio ((double) Panel::width / Panel::height);
    limits.setSizeLimits (Panel::width * 3 / 4, Panel::height * 3 / 4, Panel::width * 2, Panel::height * 2);
    setConstrainer (&limits);
    setResizable (true, true);
    const float scale = owner.windowScale.load();
    setSize (juce::roundToInt ((float) Panel::width * scale), juce::roundToInt ((float) Panel::height * scale));
}

void Editor::paint (juce::Graphics& g) { g.fillAll (white); }

void Editor::resized()
{
    const float scale = (float) getWidth() / (float) Panel::width;
    panel.setTransform (juce::AffineTransform::scale (scale));
    panel.setBounds (0, 0, Panel::width, Panel::height);
    owner.windowScale = scale;
}
