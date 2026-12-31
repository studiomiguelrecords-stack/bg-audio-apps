#include "VoiceCard.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kPad = 16, kHeader = 58, kRow = 46, kSmooth = 40, kFooter = 46;
}

VoiceCard::Row::Row (VoiceCard& c, std::size_t i) : card (c), item (i)
{
    lamp.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    lamp.setTitle (card.processor.voiceCheck().items()[item].title + " on or off");
    lamp.setTooltip ("Hear it with and without this change.");
    lamp.onClick = [this] { auto& check = card.processor.voiceCheck(); if (item < check.items().size()) check.setOn (item, ! check.isOn (item)); card.refresh(); };
    addAndMakeVisible (lamp);
}

void VoiceCard::Row::resized() { lamp.setBounds (getLocalBounds().removeFromLeft (46).withSizeKeepingCentre (46, 26)); }

void VoiceCard::Row::paint (juce::Graphics& g)
{
    const auto& items = card.processor.voiceCheck().items();
    if (item >= items.size()) return;
    const bool on = lamp.getToggleState();
    auto area = getLocalBounds().withTrimmedLeft (58);
    g.setColour (on ? colour::text : colour::textDim);
    g.setFont (font (15.0f, true));
    g.drawText (items[item].title, area.removeFromLeft (86), juce::Justification::centredLeft);
    g.setColour (colour::textDim.withAlpha (on ? 1.0f : 0.6f));
    g.setFont (font (13.5f));
    g.drawFittedText (items[item].detail, area, juce::Justification::centredLeft, 2, 0.9f);
}

VoiceCard::VoiceCard (PluginProcessor& p)
    : processor (p), smooth (p.voiceParameter (VoiceFit::smooth), "Smooth", colour::gold, "Turns harsh spots down only while they stick out. It belongs to the voice, so the styles leave it alone.")
{
    close.onClick = [this] { setVisible (false); };
    close.setTitle ("Close Voice Check");
    again.setTooltip ("Measures the voice anew. The present changes are taken back first.");
    again.onClick = [this] { processor.voiceCheck().start(); refresh(); };
    stop.onClick = [this]
    {
        auto& check = processor.voiceCheck();
        if (check.canFinish()) check.finish(); else { check.cancel(); setVisible (check.now() == VoiceCheck::State::done); }
        refresh();
    };
    for (juce::Component* c : std::initializer_list<juce::Component*> { &close, &again, &stop, &smooth }) addChildComponent (c);
    refresh();
}

int VoiceCard::neededHeight() const
{
    return kHeader + (int) rows.size() * kRow + (smooth.isVisible() ? kSmooth : 0) + kFooter + 6;
}

void VoiceCard::refresh()
{
    auto& check = processor.voiceCheck();
    const bool busy = check.isBusy();
    juce::String now = juce::String ((int) check.now()) + check.text() + juce::String (juce::roundToInt (200.0f * check.progress())) + (check.canFinish() ? "f" : "");
    if (! busy) for (std::size_t i = 0; i < check.items().size(); ++i) now << check.items()[i].title << check.items()[i].detail << (check.isOn (i) ? "+" : "-");
    if (const float db = processor.voiceFit().smoothingDb(); std::abs (db - shownDb) > 0.05f) { shownDb = db; repaint(); }
    if (now == shown) return;
    shown = now;

    const int before = neededHeight();
    const auto wanted = busy ? std::size_t (0) : check.items().size();
    rows.clear();
    for (std::size_t i = 0; i < wanted; ++i)
    {
        rows.push_back (std::make_unique<Row> (*this, i));
        rows.back()->lamp.setToggleState (check.isOn (i), juce::dontSendNotification);
        rows.back()->lamp.setButtonText (check.isOn (i) ? "On" : "Off");
        addAndMakeVisible (*rows.back());
    }
    close.setVisible (! busy);
    again.setVisible (! busy);
    stop.setVisible (check.now() == VoiceCheck::State::listening);
    stop.setButtonText (check.canFinish() ? "That is enough" : "Cancel");
    smooth.setVisible (! busy);
    if (before != neededHeight() && onHeightChanged) onHeightChanged();
    resized();
    repaint();
}

void VoiceCard::resized()
{
    auto area = getLocalBounds().reduced (kPad, 0);
    area.removeFromTop (kHeader);
    for (auto& r : rows) r->setBounds (area.removeFromTop (kRow));
    if (smooth.isVisible()) smooth.setBounds (area.removeFromTop (kSmooth).withTrimmedRight (120).withSizeKeepingCentre (area.getWidth() - 120, 28));
    auto bottom = area.removeFromTop (kFooter);
    close.setBounds (bottom.removeFromRight (90).withSizeKeepingCentre (90, 30));
    again.setBounds (bottom.removeFromLeft (120).withSizeKeepingCentre (120, 30));
    stop.setBounds (getLocalBounds().withTrimmedTop (kHeader).withSizeKeepingCentre (130, 30));
}

void VoiceCard::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    g.setColour (colour::panel.brighter (0.06f));
    g.fillRoundedRectangle (area, 12.0f);
    g.setColour (colour::gold.withAlpha (0.55f));
    g.drawRoundedRectangle (area.reduced (0.75f), 12.0f, 1.5f);

    const auto& check = processor.voiceCheck();
    auto header = getLocalBounds().reduced (kPad, 0).removeFromTop (kHeader).withTrimmedTop (9);
    g.setColour (colour::text);
    g.setFont (font (18.0f, true));
    g.drawText ("Voice Check", header.removeFromTop (22), juce::Justification::centredLeft);
    g.setColour (check.now() == VoiceCheck::State::failed ? colour::warning : colour::textDim);
    g.setFont (font (14.0f));
    const auto line = check.text().isNotEmpty() ? check.text() : juce::String (processor.voiceProfile().checked ? "This voice was fitted when the project was open before." : "Listens to ten seconds of the vocal and fits the chain to it.");
    g.drawFittedText (line, header.removeFromTop (20), juce::Justification::centredLeft, 1, 0.8f);

    if (check.now() == VoiceCheck::State::listening)
    {
        const auto bar = juce::Rectangle<float> ((float) kPad, (float) kHeader - 3.0f, area.getWidth() - 2.0f * kPad, 5.0f);
        g.setColour (colour::line);
        g.fillRoundedRectangle (bar, 2.5f);
        g.setColour (colour::gold);
        g.fillRoundedRectangle (bar.withWidth (std::max (5.0f, bar.getWidth() * check.progress())), 2.5f);
    }
    if (smooth.isVisible())
    {
        g.setColour (shownDb > 0.05f ? colour::gold : colour::textDim);
        g.setFont (font (13.5f));
        g.drawText (shownDb > 0.05f ? "now -" + juce::String (shownDb, 1) + " dB" : juce::String ("resting"), smooth.getBounds().withX (smooth.getRight() + 10).withWidth (104), juce::Justification::centredLeft);
    }
}

} // namespace bgvl::ui
