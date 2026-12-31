#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"

namespace bgvl::ui
{

/// Puts doubles, backing vocals and ad-libs in time with the lead.
class SyncView final : public juce::Component
{
public:
    explicit SyncView (PluginProcessor&);

    void refresh(); ///< Ten times a second while visible.
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    juce::Rectangle<int> row (int number) const;

    PluginProcessor& processor;
    juce::TextButton off { "Off" }, lead { "Lead" }, follow { "Follow" }, listen { "Listen" }, original { "Original" }, synced { "Synced" };
    juce::Slider tightness { juce::Slider::LinearBar, juce::Slider::TextBoxBelow };
    juce::String says, found;
    bool warns = false;
};

} // namespace bgvl::ui
