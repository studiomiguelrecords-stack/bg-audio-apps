#pragma once

#include "../Modules/Stages.h"
#include "../Voice/LoudnessMatch.h"
#include "Plan.h"

#include <mutex>

namespace bgvl
{

/// Single-producer, single-consumer ring of pointers. Neither side ever waits.
template <typename T, std::uint32_t Capacity>
class PointerRing
{
    static_assert ((Capacity & (Capacity - 1)) == 0);

public:
    std::uint32_t freeSpace() const noexcept
    {
        return Capacity - (head.load (std::memory_order_relaxed) - tail.load (std::memory_order_acquire));
    }
    void push (T* item) noexcept // Producer. Check freeSpace() first.
    {
        const auto h = head.load (std::memory_order_relaxed);
        items[h & (Capacity - 1)] = item;
        head.store (h + 1, std::memory_order_release);
    }
    T* pop() noexcept // Consumer. Null when empty.
    {
        const auto t = tail.load (std::memory_order_relaxed);
        if (t == head.load (std::memory_order_acquire)) return nullptr;
        T* const item = items[t & (Capacity - 1)];
        tail.store (t + 1, std::memory_order_release);
        return item;
    }

private:
    std::array<T*, Capacity> items {};
    std::atomic<std::uint32_t> head { 0 }, tail { 0 };
};

/// Executes plans on the audio thread.
///
/// Exchange protocol: submit() places a plan in `incoming`. The audio thread
/// takes it at a control tick, fades the lane out, switches, lets the modules
/// settle in their new order, and fades back in. The old plan travels back
/// through `retired` and is deleted by whoever calls submit() or
/// collectRetired(). The audio thread never allocates, frees or waits.
///
/// While a hosted plugin is in the chain, each step of the plan runs over a
/// longer segment, so that the plugin gets buffers of an ordinary size. The
/// modules still work in the same short, aligned chunks as ever.
class Engine
{
public:
    explicit Engine (ModulePool& modulePool);
    ~Engine();

    Engine (const Engine&) = delete;
    Engine& operator= (const Engine&) = delete;

    /// Allocates. Must not run at the same time as process().
    void prepare (double sampleRate);

    /// Any thread. The next block starts from silence with every value in place.
    void restart() noexcept { startFresh.store (true, std::memory_order_release); }

    /// What runs next to the chain. Same length and channels as the main audio.
    struct Side
    {
        std::array<const float*, kMaxChannels> dry {};    ///< Heard on bypass instead of the chain's input.
        std::array<const float*, kMaxChannels> beside {}; ///< Added before the output stage, in time with the chain.
    };

    /// In place. Any block size from 1 upwards, one or two channels.
    void process (float* const* channels, int numChannels, int numSamples, const Side* side = nullptr) noexcept;

    /// Any thread except the audio thread.
    void submit (std::unique_ptr<const Plan> plan);
    void collectRetired();

    std::atomic<float> bypass { 0.0f }; ///< 0.5 and above: input delayed by the reported latency.
    /// Hear the untouched input as loud as the finished sound. For the ear only: a
    /// render must never run with it.
    std::atomic<bool> compare { false };
    std::atomic<float> matchGain { 1.0f }; ///< What the input is raised by for that. For the display.
    LevelMeter outputMeter;

private:
    void deleteRetired();
    void beginFresh() noexcept;
    void beginControlPeriod() noexcept;
    void takeIncomingPlan() noexcept;
    void adoptNextPlan() noexcept;
    void runChunk (AudioBlock& block, int offset) noexcept;
    void runPlan (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples) noexcept;
    void updateSolo() noexcept;
    void alignMain (AudioBlock& block) noexcept;
    void runSegment (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples, int offset) noexcept;
    void recoverIfBroken (AudioBlock& block) noexcept;
    void applyLaneFade (AudioBlock& block) noexcept;
    void mixWithDry (AudioBlock& block, int writtenSince = 0) noexcept;
    void resetChain() noexcept;
    void writeSide (const AudioBlock& block, int offset) noexcept;
    void addBeside (AudioBlock& block, int writtenSince) noexcept;

    ModulePool& pool;

    std::mutex callers; // Orders prepare(), submit() and collectRetired(). The audio thread never takes it.
    std::atomic<const Plan*> incoming { nullptr };
    PointerRing<const Plan, 64> retired;
    const Plan* current = nullptr;
    const Plan* next = nullptr;

    // Plan changes.
    SmoothFade laneFade;
    int settleSamples = 0, settleLeft = 0;

    // Parallel lanes.
    struct Lane
    {
        std::array<std::unique_ptr<float[]>, kMaxChannels> audio;
        DelayLine alignment;
        LaneStrip* strip = nullptr;
    };
    std::array<Lane, ModulePool::kLanes> lanes;
    DelayLine mainAlignment;
    ControlSmoother mainLevel; ///< Zero while a parallel lane is on solo.
    Plan::Timing timing;
    bool anySolo = false;

    // Tracks that go around the chain.
    const Side* side = nullptr; ///< During process() only.
    DelayLine besideLine;
    bool besideActive = false;

    // Global bypass.
    DelayLine  dryLine;
    SmoothFade wetFade, dryTapFade;
    LoudnessMatch match;
    ControlSmoother dryGain;
    float dryTarget = 1.0f;
    bool wantsRaw() const noexcept { return bypass.load (std::memory_order_relaxed) >= 0.5f || compare.load (std::memory_order_relaxed); }
    int  latency = 0, previousLatency = 0;
    int  warmUpLeft = 0;
    bool chainRunning = true;

    std::atomic<bool> startFresh { true };
    int controlPhase = 0;
};

} // namespace bgvl
