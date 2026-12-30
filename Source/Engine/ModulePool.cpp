#include "ModulePool.h"

#include "../Modules/Air.h"
#include "../Modules/Cleanup.h"
#include "../Modules/DeEsser.h"
#include "../Modules/Delay.h"
#include "../Modules/Doubler.h"
#include "../Modules/FetCompressor.h"
#include "../Modules/ParametricEq.h"
#include "../Modules/Reverb.h"
#include "../Modules/Saturator.h"
#include "../Modules/SmoothCompressor.h"
#include "../Modules/Stages.h"
#include "../Modules/Tune.h"

namespace bgvl
{
namespace
{
    /// Stands for a hosted plugin in the parameter list. The sound comes from
    /// the slot's external processor.
    class HostedInsert final : public Module
    {
    public:
        HostedInsert() : Module ({ ParamSpec::toggle ("on", "On", true) }) {}
        void prepare (double) override {}
        void reset() noexcept override {}
        void process (AudioBlock&) noexcept override {}
    };
}

Slot::Slot (SlotInfo slotInfo, std::unique_ptr<Module> slotModule)
    : details (std::move (slotInfo)), processor (std::move (slotModule)) {}

void Slot::prepare (double sampleRate)
{
    processor->prepare (sampleRate);
    track.prepare (sampleRate);
    dryLine.prepare (processor->latencySamples (Quality::mix));
    if (details.type == ModuleType::hosted)
        for (auto& channel : segmentDry) channel = std::make_unique<float[]> (kMaxSegment);
    fade.prepare (sampleRate, 0.010);
    feedFade.prepare (sampleRate, 0.005);
    settleSamples = static_cast<int> (0.005 * sampleRate);
    latency = processor->latencySamples (quality);
    reset();
}

void Slot::reset() noexcept
{
    processor->reset();
    dryLine.reset();
    if (external != nullptr) external->dryLine.reset();
    running = isOn();
    fade.snapTo (running);
    feedFade.snapTo (true);
    warmUpLeft = 0;
}

void Slot::setQuality (Quality q) noexcept
{
    quality = q;
    processor->setQuality (q);
    latency = processor->latencySamples (q);
}

void Slot::process (AudioBlock& block) noexcept
{
    if (block.controlTick && track.tick())
        track.write ({ processor->detector.take(), processor->reductionDb.take() });
    run (block);
}

void Slot::run (AudioBlock& block) noexcept
{
    if (! details.movable)
    {
        processor->process (block);
        return;
    }

    if (block.controlTick && updateSwitch())
    {
        processor->reset();
        processor->closeFeed(); // Opens again at the next tick.
    }

    if (latency > 0) dryLine.write (block);

    if (running && fade.isFullyIn())
    {
        processor->process (block);
        return;
    }

    if (! running)
    {
        if (wetOnly)
            for (int ch = 0; ch < block.numChannels; ++ch) std::fill_n (block.channels[static_cast<std::size_t> (ch)], block.numSamples, 0.0f);
        else if (latency > 0) dryLine.read (block.channels, block.numChannels, block.numSamples, latency);
        return;
    }

    std::array<std::array<float, kControlInterval>, kMaxChannels> dry;
    const std::array<float*, kMaxChannels> dryPointers { dry[0].data(), dry[1].data() };
    if (wetOnly)
        dry = {};
    else if (latency > 0)
        dryLine.read (dryPointers, block.numChannels, block.numSamples, latency);
    else
        for (int ch = 0; ch < block.numChannels; ++ch)
            std::copy_n (block.channels[static_cast<std::size_t> (ch)], block.numSamples, dry[static_cast<std::size_t> (ch)].data());

    processor->process (block);

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float mix = fade.next();
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            float& x = block.channels[c][i];
            x = crossfade (dry[c][static_cast<std::size_t> (i)], x, mix);
        }
    }

    warmUpLeft = std::max (0, warmUpLeft - block.numSamples);
}

/// True when the module has just been switched on and starts from nothing.
bool Slot::updateSwitch() noexcept
{
    const bool wanted = isOn(), starting = wanted && ! running;
    if (starting)
    {
        // Let filters and oversampling fill up before anything is heard.
        running = true;
        warmUpLeft = latency + settleSamples;
    }
    else if (! wanted && running && fade.isFullyOut())
        running = false;

    fade.setTarget (wanted && warmUpLeft <= 0);
    return starting;
}

void Slot::setExternal (ExternalProcessor* processorToUse, int externalLatency) noexcept
{
    external = processorToUse;
    latency = externalLatency;
}

void Slot::processSegment (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples, int phase) noexcept
{
    if (external == nullptr) return;

    float before = 0.0f;
    AudioBlock block;
    block.numChannels = numChannels;
    for (int done = 0; done < numSamples; done += block.numSamples)
    {
        block.numSamples = std::min (numSamples - done, kControlInterval - (phase + done) % kControlInterval);
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            block.channels[c] = channels[c] + done;
            for (int i = 0; i < block.numSamples; ++i) before = std::max (before, std::abs (block.channels[c][i]));
        }
        external->dryLine.write (block);
        if ((phase + done) % kControlInterval == 0 && track.tick()) track.write ({ before, 0.0f });
    }
    updateSwitch();

    if (! feedFade.isFullyIn())
        for (int i = 0; i < numSamples; ++i)
        {
            const float gain = feedFade.next();
            for (int ch = 0; ch < numChannels; ++ch) channels[static_cast<std::size_t> (ch)][i] *= gain;
        }

    if (running && fade.isFullyIn())
    {
        external->process (channels.data(), numChannels, numSamples);
        return;
    }

    const std::array<float*, kMaxChannels> dry { segmentDry[0].get(), segmentDry[1].get() };
    external->dryLine.read (dry, numChannels, numSamples, latency);
    if (running) external->process (channels.data(), numChannels, numSamples);

    for (int i = 0; i < numSamples; ++i)
    {
        const float mix = running ? fade.next() : 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            channels[c][i] = crossfade (dry[c][i], channels[c][i], mix);
        }
    }
    warmUpLeft = std::max (0, warmUpLeft - numSamples);
}

ModulePool::ModulePool()
{
    const auto add = [this] (ModuleType type, std::string id, std::string name, bool movable, std::unique_ptr<Module> module)
    {
        slots.push_back (std::make_unique<Slot> (SlotInfo { type, std::move (id), std::move (name), movable }, std::move (module)));
    };

    add (ModuleType::input,   "input",     "Input",      false, std::make_unique<InputStage>());
    add (ModuleType::cleanup, "cleanup.1", "Cleanup",    true,  std::make_unique<Cleanup>());
    add (ModuleType::eq,      "eq.1",      "EQ 1",       true,  std::make_unique<ParametricEq>());
    add (ModuleType::eq,      "eq.2",      "EQ 2",       true,  std::make_unique<ParametricEq>());
    add (ModuleType::fet,     "fet.1",     "FET Comp 1", true,  std::make_unique<FetCompressor>());
    add (ModuleType::fet,     "fet.2",     "FET Comp 2", true,  std::make_unique<FetCompressor>());
    add (ModuleType::deEsser, "deess.1",   "De-Esser 1", true,  std::make_unique<DeEsser>());
    add (ModuleType::deEsser, "deess.2",   "De-Esser 2", true,  std::make_unique<DeEsser>());
    output = size();
    add (ModuleType::output,  "output",    "Output",     false, std::make_unique<OutputStage>());

    // Added after the first release. New slots go to the end.
    add (ModuleType::reverb,  "reverb.1",  "Reverb",     true,  std::make_unique<Reverb>());
    for (int i = 1; i <= kHostedSlots; ++i)
        add (ModuleType::hosted, "host." + std::to_string (i), "Plugin " + std::to_string (i), true, std::make_unique<HostedInsert>());
    add (ModuleType::tune,    "tune.1",    "Tune",       true,  std::make_unique<Tune>());

    // Version 0.2.
    add (ModuleType::smooth,    "smooth.1", "Smooth Comp", true, std::make_unique<SmoothCompressor>());
    add (ModuleType::saturator, "sat.1",    "Saturator 1", true, std::make_unique<Saturator>());
    add (ModuleType::saturator, "sat.2",    "Saturator 2", true, std::make_unique<Saturator>());
    add (ModuleType::air,       "air.1",    "Air",         true, std::make_unique<Air>());
    add (ModuleType::delay,     "delay.1",  "Delay",       true, std::make_unique<Delay>());
    add (ModuleType::doubler,   "double.1", "Doubler",     true, std::make_unique<Doubler>());
    add (ModuleType::reverb,    "reverb.2", "Reverb 2",    true, std::make_unique<Reverb>());
    add (ModuleType::eq,        "eq.3",     "EQ 3",        true, std::make_unique<ParametricEq>());
    firstLane = size();
    for (int i = 1; i <= kLanes; ++i)
        add (ModuleType::lane, "lane." + std::to_string (i), "Lane " + std::to_string (i), false, std::make_unique<LaneStrip>());
}

int ModulePool::find (std::string_view slotId) const noexcept
{
    for (int i = 0; i < size(); ++i)
        if ((*this)[i].info().id == slotId)
            return i;
    return -1;
}

void ModulePool::prepare (double sampleRate)
{
    for (auto& slot : slots) slot->prepare (sampleRate);
}

int ModulePool::maxTotalLatency() const noexcept
{
    int total = 0;
    for (const auto& slot : slots) total += slot->latencySamples (Quality::mix);
    return total;
}

} // namespace bgvl
