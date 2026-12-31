#include "SyncView.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kTitle = 56, kRow = 124, kGap = 12;
}

SyncView::SyncView (PluginProcessor& p) : processor (p)
{
    using Mode = VocalSync::Mode;
    auto& sync = p.vocalSync();
    const auto choice = [&] (juce::TextButton& b, Mode m, const char* help)
    {
        b.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        b.setTitle (b.getButtonText() == "Off" ? "Vocal sync off" : "Sync: " + b.getButtonText());
        b.setTooltip (help);
        b.onClick = [this, m] { processor.vocalSync().setMode (m); refresh(); };
        addAndMakeVisible (b);
    };
    choice (off, Mode::off, "This vocal has nothing to do with sync.");
    choice (lead, Mode::lead, "The main vocal. It is not moved, the others follow it.");
    choice (follow, Mode::follow, "A double, a backing vocal or an ad-lib. It is put in time with the lead.");
    off.setConnectedEdges (juce::Button::ConnectedOnRight);
    lead.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    follow.setConnectedEdges (juce::Button::ConnectedOnLeft);

    listen.setTitle ("Listen for sync");
    listen.setTooltip ("Press it on any of the vocals and play the song once from the start. All of them listen together.");
    listen.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    listen.onClick = [this]
    {
        auto& s = processor.vocalSync();
        switch (s.status().state)
        {
            case VocalSync::State::waiting: s.cancel(); break;
            case VocalSync::State::hearing: s.finish(); break;
            case VocalSync::State::idle:
            case VocalSync::State::working: s.listen(); break;
        }
        refresh();
    };
    addAndMakeVisible (listen);

    tightness.getProperties().set ("captioned", true);
    tightness.setTitle ("Sync tightness");
    tightness.setTooltip ("100 %: right on the lead. Lower: a part of the way, so that it still sounds like several people.");
    tightness.setColour (juce::Slider::trackColourId, colour::gold.withAlpha (0.30f));
    tightness.setColour (juce::Slider::backgroundColourId, colour::background);
    tightness.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    tightness.setRange (0.0, 100.0, 1.0);
    tightness.setDoubleClickReturnValue (true, 100.0);
    tightness.setTextValueSuffix (" %");
    tightness.setValue (100.0 * sync.tightness(), juce::dontSendNotification);
    tightness.setChangeNotificationOnlyOnRelease (true); // Each change makes the voice anew.
    tightness.onValueChange = [this] { processor.vocalSync().setTightness (static_cast<float> (0.01 * tightness.getValue())); };
    addAndMakeVisible (tightness);

    original.setTitle ("Hear the original timing");
    synced.setTitle ("Hear the synced timing");
    original.setConnectedEdges (juce::Button::ConnectedOnRight);
    synced.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &original, &synced })
    {
        b->setColour (juce::TextButton::buttonOnColourId, colour::text);
        b->onClick = [this, b] { processor.vocalSync().setOn (b == &synced); refresh(); };
        addAndMakeVisible (b);
    }
    refresh();
}

void SyncView::refresh()
{
    const auto& sync = processor.vocalSync();
    const auto now = sync.status();
    using Mode = VocalSync::Mode;
    using State = VocalSync::State;
    const auto mode = sync.mode();
    const bool isOn = sync.isOn();
    off.setToggleState (mode == Mode::off, juce::dontSendNotification);
    lead.setToggleState (mode == Mode::lead, juce::dontSendNotification);
    follow.setToggleState (mode == Mode::follow, juce::dontSendNotification);
    original.setToggleState (! isOn, juce::dontSendNotification);
    synced.setToggleState (isOn, juce::dontSendNotification);
    if (! tightness.isMouseButtonDown()) tightness.setValue (100.0 * sync.tightness(), juce::dontSendNotification);

    listen.setEnabled (mode != Mode::off);
    const bool records = now.state == State::waiting || now.state == State::hearing;
    listen.setToggleState (records, juce::dontSendNotification);
    listen.setButtonText (now.state == State::hearing ? "Done" : now.state == State::waiting ? "Cancel" : now.hasResult() ? "Listen again" : "Listen");

    juce::String text, result;
    bool warning = false;
    if (mode == Mode::off) text = "First say above what this vocal is.";
    else if (now.state == State::waiting) text = "Now play the song from the start.";
    else if (now.state == State::hearing) text = "Listening: " + juce::String (juce::roundToInt (now.seconds)) + " s. Stop the song when it is over.";
    else if (now.state == State::working) text = "Finding the timing...";
    else if (now.problem.isNotEmpty()) { text = now.problem; warning = true; }
    else if (now.changed) { text = "Vocal changed, listen again. Until then the changed parts play as they are."; warning = true; }
    else if (now.leads == 0) text = "No vocal in this song is the Lead yet.";
    else if (now.hasResult()) text = "Ready. Play the song to hear it.";
    else if (mode == Mode::lead && now.followers == 0) text = "Put BG Vocal Lab on the doubles too, and choose Follow there.";
    else text = "Press Listen and play the song once, on normal speed.";

    if (mode != Mode::off)
    {
        result << "In this song: " << now.leads << (now.leads == 1 ? " lead, " : " leads, ") << now.followers << (now.followers == 1 ? " follower." : " followers.");
        int phrases = 0, moved = 0;
        for (const auto& r : now.results) { phrases += r.phrases; moved += r.moved; }
        if (now.hasResult()) result << "  " << moved << " of " << phrases << (phrases == 1 ? " phrase here follows" : " phrases here follow") << " the lead" << (moved < phrases ? ". The others do not match it and stay where they are." : ".");
    }
    if (text != says || result != found || warning != warns) { says = text; found = result; warns = warning; repaint(); }
}

juce::Rectangle<int> SyncView::row (int number) const { return getLocalBounds().reduced (18, 0).withTop (kTitle + number * (kRow + kGap)).withHeight (kRow); }

void SyncView::paint (juce::Graphics& g)
{
    g.setColour (colour::gold);
    g.setFont (font (24.0f, true));
    g.drawText ("VOCAL SYNC", 18, 8, 300, 36, juce::Justification::centredLeft);
    g.setColour (colour::textDim);
    g.setFont (font (15.0f));
    g.drawText ("Puts doubles, backs and ad-libs in time with the lead. Adds no latency.", getLocalBounds().withTrimmedRight (18).withTop (8).withHeight (36), juce::Justification::centredRight);

    const char* const titles[] { "What is this vocal?", "Listen to the song once", "How close?" };
    for (int i = 0; i < 3; ++i)
    {
        const auto r = row (i);
        drawFaceplate (g, r.toFloat(), 8.0f, colour::text);
        const auto circle = juce::Rectangle<float> (26.0f, 26.0f).withPosition (r.getPosition().toFloat() + juce::Point<float> (16.0f, 14.0f));
        g.setColour (colour::gold);
        g.fillEllipse (circle);
        g.setColour (colour::background);
        g.setFont (font (16.0f, true));
        g.drawText (juce::String (i + 1), circle, juce::Justification::centred);
        g.setColour (colour::text);
        g.setFont (font (18.0f, true));
        g.drawText (titles[i], r.withTrimmedLeft (54).withHeight (54), juce::Justification::centredLeft);
    }
    g.setFont (font (16.0f));
    g.setColour (warns ? colour::warning : colour::text);
    g.drawFittedText (says, row (1).withTrimmedLeft (212).withTrimmedRight (16).withTrimmedTop (54).withHeight (44), juce::Justification::centredLeft, 2);
    g.setColour (colour::textDim);
    g.drawFittedText (found, row (3).withTrimmedLeft (4).withHeight (48), juce::Justification::topLeft, 2);
    g.setFont (font (15.0f));
    g.drawFittedText ("Lead stays. Follow moves to it.", row (0).withTrimmedLeft (412).withTrimmedRight (16).withTrimmedTop (54).withHeight (44), juce::Justification::centredLeft, 2);
}

void SyncView::paintOverChildren (juce::Graphics& g)
{
    g.setColour (colour::textDim);
    g.setFont (font (15.0f));
    g.drawText ("Tightness", tightness.getBounds().withTrimmedLeft (10), juce::Justification::centredLeft);
}

void SyncView::resized()
{
    auto a = row (0).withTrimmedLeft (16).withTrimmedTop (54).withHeight (44);
    for (auto* b : { &off, &lead, &follow }) b->setBounds (a.removeFromLeft (124));
    listen.setBounds (row (1).withTrimmedLeft (16).withTrimmedTop (54).withHeight (44).withWidth (180));
    a = row (2).withTrimmedLeft (16).withTrimmedTop (54).withHeight (44);
    tightness.setBounds (a.removeFromLeft (372));
    a.removeFromLeft (24);
    original.setBounds (a.removeFromLeft (124));
    synced.setBounds (a.removeFromLeft (124));
}

} // namespace bgvl::ui
