#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"

namespace bgvl::ui
{

/// Voice Check on screen: how far it has listened, then every change it made,
/// each with a switch, and Smooth to set by hand.
class VoiceCard final : public juce::Component
{
public:
    explicit VoiceCard (PluginProcessor&);

    std::function<void()> onHeightChanged;
    int neededHeight() const;
    void refresh(); ///< Ten times a second.

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Row final : juce::Component
    {
        Row (VoiceCard&, std::size_t);
        void paint (juce::Graphics&) override;
        void resized() override;
        VoiceCard& card;
        const std::size_t item;
        juce::TextButton lamp;
    };

    PluginProcessor& processor;
    std::vector<std::unique_ptr<Row>> rows;
    juce::TextButton close { "Close" }, again { "Listen again" }, stop { "Cancel" };
    ValueBar smooth;
    juce::String shown;
    float shownDb = 0.0f;
};

} // namespace bgvl::ui
