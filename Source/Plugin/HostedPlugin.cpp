#include "HostedPlugin.h"

namespace bgvl
{
namespace
{
    /// Asks for plain stereo without side-chains, then for whatever is closest.
    void chooseLayout (juce::AudioPluginInstance& plugin)
    {
        const auto attempt = [&plugin] (const juce::AudioChannelSet& main, bool extrasOff)
        {
            auto layout = plugin.getBusesLayout();
            for (auto* const buses : { &layout.inputBuses, &layout.outputBuses })
                for (int i = 0; i < buses->size(); ++i)
                {
                    if (i == 0)         buses->getReference (i) = main;
                    else if (extrasOff) buses->getReference (i) = juce::AudioChannelSet::disabled();
                }
            return plugin.setBusesLayout (layout);
        };
        for (const auto& main : { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::mono() })
            if (attempt (main, true) || attempt (main, false)) return;
    }
}

HostedPlugin::HostedPlugin (std::unique_ptr<juce::AudioPluginInstance> instanceToOwn, std::shared_ptr<PlayHeadRelay> relay)
    : plugin (std::move (instanceToOwn)), playHead (std::move (relay))
{
    plugin->setPlayHead (playHead.get());
}

std::shared_ptr<HostedPlugin> HostedPlugin::wrap (std::unique_ptr<juce::AudioPluginInstance> instance,
                                                  std::shared_ptr<PlayHeadRelay> relay, double sampleRate)
{
    const auto release = [] (HostedPlugin* p)
    {
        if (juce::MessageManager::existsAndIsCurrentThread()) delete p;
        else juce::MessageManager::callAsync ([p] { delete p; });
    };
    std::shared_ptr<HostedPlugin> hosted (new HostedPlugin (std::move (instance), std::move (relay)), release);
    chooseLayout (*hosted->plugin);
    hosted->prepare (sampleRate);
    return hosted;
}

void HostedPlugin::prepare (double sampleRate)
{
    plugin->releaseResources();
    plugin->setRateAndBufferSizeDetails (sampleRate, kMaxSegment);
    plugin->prepareToPlay (sampleRate, kMaxSegment);

    monoOnly = plugin->getMainBusNumInputChannels() == 1 || plugin->getMainBusNumOutputChannels() == 1;
    work.setSize (std::max ({ 2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels() }), kMaxSegment);
    midi.ensureSize (256);

    // Some plugins change their latency while running, so leave room.
    dryLine.prepare (std::min (kMaxLatency, std::max (8192, 2 * latencySamples())) + kMaxSegment);
}

void HostedPlugin::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    // A plugin that is being reconfigured by its own window is passed through.
    const juce::ScopedTryLock lock (plugin->getCallbackLock());
    if (! lock.isLocked() || plugin->isSuspended()) return;

    juce::AudioBuffer<float> block (work.getArrayOfWritePointers(), work.getNumChannels(), numSamples);
    block.clear();
    if (monoOnly && numChannels > 1)
    {
        block.copyFrom (0, 0, channels[0], numSamples, 0.5f);
        block.addFrom  (0, 0, channels[1], numSamples, 0.5f);
    }
    else
        for (int ch = 0; ch < 2; ++ch) block.copyFrom (ch, 0, channels[std::min (ch, numChannels - 1)], numSamples);

    midi.clear();
    plugin->processBlock (block, midi);

    for (int ch = 0; ch < numChannels; ++ch)
        juce::FloatVectorOperations::copy (channels[ch], block.getReadPointer (monoOnly ? 0 : ch), numSamples);
}

// ------------------------------------------------------------- PluginCatalog

std::vector<PluginCatalog::Entry> PluginCatalog::find()
{
    juce::VST3PluginFormat format;
    const auto places = format.getDefaultLocationsToSearch();
    std::vector<Entry> entries;
    for (const auto& path : format.searchPathsForPlugins (places, true, false))
    {
        const juce::File file (path);
        const auto name = file.getFileNameWithoutExtension();
        if (name == JucePlugin_Name) continue; // Not ourselves inside ourselves.

        juce::String folder;
        for (int i = 0; i < places.getNumPaths(); ++i)
            if (file.isAChildOf (places[i]))
                folder = file.getParentDirectory().getRelativePathFrom (places[i]).upToFirstOccurrenceOf (juce::File::getSeparatorString(), false, false);
        entries.push_back ({ name, folder == "." ? juce::String() : folder, path });
    }
    std::sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b)
    {
        if (a.folder != b.folder) return a.folder.compareNatural (b.folder) < 0;
        return a.name.compareNatural (b.name) < 0;
    });
    return entries;
}

std::vector<juce::PluginDescription> PluginCatalog::open (const juce::String& path, juce::String& problem)
{
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile (found, path);

    std::vector<juce::PluginDescription> effects;
    bool hasInstrument = false;
    for (const auto* d : found)
    {
        if (d->isInstrument) hasInstrument = true;
        else                 effects.push_back (*d);
    }
    if (effects.empty())
        problem = hasInstrument ? "This is an instrument. Only effects can go into a vocal chain."
                                : "This plugin could not be opened. It may need its own licence program, or it is not a 64-bit VST3.";
    return effects;
}

std::unique_ptr<juce::AudioPluginInstance> PluginCatalog::create (const juce::PluginDescription& description, double sampleRate, juce::String& problem)
{
    auto wanted = description;
    if (! juce::File::createFileWithoutCheckingPath (wanted.fileOrIdentifier).exists())
    {
        // The project may come from a computer with other folders.
        const auto name = juce::File::createFileWithoutCheckingPath (wanted.fileOrIdentifier).getFileNameWithoutExtension();
        for (const auto& e : find()) if (e.name == name) { wanted.fileOrIdentifier = e.path; break; }
    }
    juce::String details;
    auto instance = format.createInstanceFromDescription (wanted, sampleRate, kMaxSegment, details);
    if (instance == nullptr)
        problem = "\"" + description.name + "\" could not be loaded" + (details.isNotEmpty() ? ": " + details : juce::String (". Is it installed on this computer?"));
    return instance;
}

} // namespace bgvl
