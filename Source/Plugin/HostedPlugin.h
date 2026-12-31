#pragma once

#include "../Engine/ExternalProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <vector>

namespace bgvl
{

/// Passes the host's tempo and position on to hosted plugins. They may ask only
/// while a block is being processed, as with any host.
class PlayHeadRelay final : public juce::AudioPlayHead
{
public:
    std::atomic<juce::AudioPlayHead*> source { nullptr };

    juce::Optional<PositionInfo> getPosition() const override
    {
        if (auto* const s = source.load (std::memory_order_acquire)) return s->getPosition();
        return {};
    }
};

/// One of the user's own VST3 effects, running inside the chain.
class HostedPlugin final : public ExternalProcessor
{
public:
    /// Message thread. The plugin is also released there, whichever thread lets
    /// go of it last.
    static std::shared_ptr<HostedPlugin> wrap (std::unique_ptr<juce::AudioPluginInstance> instance,
                                               std::shared_ptr<PlayHeadRelay> relay, double sampleRate);

    /// Must not run at the same time as process().
    void prepare (double sampleRate);

    juce::AudioPluginInstance& instance() noexcept { return *plugin; }

    int  latencySamples() const noexcept override { return std::clamp (plugin->getLatencySamples(), 0, kMaxLatency); }
    void process (float* const* channels, int numChannels, int numSamples) noexcept override;

private:
    HostedPlugin (std::unique_ptr<juce::AudioPluginInstance>, std::shared_ptr<PlayHeadRelay>);

    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::shared_ptr<PlayHeadRelay> playHead;
    juce::AudioBuffer<float> work;
    juce::MidiBuffer midi;
    bool monoOnly = false;
};

/// Finds and opens VST3 effects on this computer.
///
/// Listing only looks at file names, so it is instant and no plugin code runs
/// until the user picks something.
class PluginCatalog
{
public:
    struct Entry { juce::String name, folder, path; };

    static std::vector<Entry> find();

    /// The effects inside one file. Empty with a reason in `problem` when there
    /// is nothing usable.
    std::vector<juce::PluginDescription> open (const juce::String& path, juce::String& problem);

    std::unique_ptr<juce::AudioPluginInstance> create (const juce::PluginDescription&, double sampleRate, juce::String& problem);

private:
    juce::VST3PluginFormat format;
};

} // namespace bgvl
