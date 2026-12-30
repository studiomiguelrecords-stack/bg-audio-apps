#pragma once

#include "../DSP/Smoothing.h"
#include "../Modules/Module.h"
#include "ExternalProcessor.h"

namespace bgvl
{

enum class ModuleType { input, cleanup, eq, fet, deEsser, output, reverb, hosted, tune, lane, smooth, saturator, air, delay, doubler };

struct SlotInfo
{
    ModuleType  type;
    std::string id;      ///< Permanent, e.g. "fet.1". Prefix of every parameter ID.
    std::string name;    ///< For display.
    bool        movable; ///< False for the fixed first and last stage.
};

/// One module instance together with its click-free on/off switch.
///
/// Switching off keeps the module's latency by routing the signal through a
/// delay of the same length, so the total latency never moves.
class Slot
{
public:
    Slot (SlotInfo slotInfo, std::unique_ptr<Module> slotModule);

    const SlotInfo& info() const noexcept { return details; }
    Module& module() noexcept             { return *processor; }
    const Module& module() const noexcept { return *processor; }

    /// Every movable module exposes its switch as parameter 0.
    static constexpr int kSwitchParam = 0;
    bool isOn() const noexcept { return ! details.movable || processor->get (kSwitchParam) >= 0.5f; }

    int  latencySamples (Quality q) const noexcept { return processor->latencySamples (q); }

    void prepare (double sampleRate);
    void reset() noexcept;
    void setQuality (Quality) noexcept;
    void process (AudioBlock& block) noexcept;

    /// Audio thread, when a plan is adopted. Null: the slot passes audio through.
    void setExternal (ExternalProcessor* processorToUse, int externalLatency) noexcept;

    void setFeed (bool open) noexcept { processor->setFeed (open); feedFade.setTarget (open); }
    /// Audio thread, when a plan is adopted. Switched off, such a slot is silent.
    void setInParallel (bool parallel) noexcept
    {
        wetOnly = parallel && processor->addsToVoice();
        processor->setWetOnly (wetOnly);
    }

    void closeFeed() noexcept         { processor->closeFeed(); feedFade.snapTo (false); }

    /// Runs the external processor on a whole segment. `phase` is the position
    /// of the first sample within its control period.
    void processSegment (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples, int phase) noexcept;

    MeterTrack track; ///< For the interface.

private:
    void run (AudioBlock& block) noexcept;
    bool updateSwitch() noexcept;

    SlotInfo details;
    std::unique_ptr<Module> processor;

    DelayLine  dryLine;
    SmoothFade fade, feedFade; ///< On/off, and the input of an external processor.
    Quality    quality = Quality::live;
    ExternalProcessor* external = nullptr;
    std::array<std::unique_ptr<float[]>, kMaxChannels> segmentDry; ///< Hosted slots only.
    int  latency = 0, settleSamples = 0, warmUpLeft = 0;
    bool running = false, wetOnly = false;
};

/// All module instances the plugin will ever use, created once.
///
/// "Adding" a module to the chain activates one of these. The set and the
/// parameter IDs are fixed, which is what lets a host automate modules that
/// the user can add, remove and reorder. New instances may be appended in
/// later versions; existing ones may never be removed or renamed.
class ModulePool
{
public:
    static constexpr int kHostedSlots = 6; ///< Places for other makers' plugins.
    static constexpr int kLanes = 4;       ///< Parallel lanes beside the main one.

    ModulePool();

    int size() const noexcept { return static_cast<int> (slots.size()); }
    Slot&       operator[] (int i) noexcept       { return *slots[static_cast<std::size_t> (i)]; }
    const Slot& operator[] (int i) const noexcept { return *slots[static_cast<std::size_t> (i)]; }

    int find (std::string_view slotId) const noexcept; ///< -1 when unknown.
    int inputIndex() const noexcept  { return 0; }
    int outputIndex() const noexcept { return output; }
    int laneIndex (int lane) const noexcept { return firstLane + lane; } ///< The slot with the lane's level, pan and so on.

    void prepare (double sampleRate);
    int  maxTotalLatency() const noexcept;

    /// Typed access for the interface and tests. Null when the type differs.
    template <typename ModuleClass>
    ModuleClass* as (int i) noexcept { return dynamic_cast<ModuleClass*> (&(*this)[i].module()); }

private:
    std::vector<std::unique_ptr<Slot>> slots;
    int output = 0, firstLane = 0;
};

} // namespace bgvl
