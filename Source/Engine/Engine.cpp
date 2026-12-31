#include "Engine.h"

namespace bgvl
{
namespace
{
    /// Cuts a run of audio at the control ticks.
    template <typename Work>
    void forEachChunk (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples, int phase, Work&& work) noexcept
    {
        for (int done = 0; done < numSamples;)
        {
            AudioBlock block;
            const int at = (phase + done) % kControlInterval;
            block.numChannels = numChannels;
            block.numSamples  = std::min (numSamples - done, kControlInterval - at);
            block.controlTick = at == 0;
            for (int ch = 0; ch < numChannels; ++ch)
                block.channels[static_cast<std::size_t> (ch)] = channels[static_cast<std::size_t> (ch)] + done;
            done += block.numSamples;
            work (block, numSamples - done);
        }
    }

    void silenceBadSamples (AudioBlock& block) noexcept
    {
        for (int ch = 0; ch < block.numChannels; ++ch)
            for (int i = 0; i < block.numSamples; ++i)
                if (float& x = block.channels[static_cast<std::size_t> (ch)][i]; ! std::isfinite (x))
                    x = 0.0f;
    }

    bool isAllFinite (const AudioBlock& block) noexcept
    {
        float probe = 0.0f; // Stays 0 unless a sample is NaN or infinite.
        for (int ch = 0; ch < block.numChannels; ++ch)
            for (int i = 0; i < block.numSamples; ++i)
                probe += block.channels[static_cast<std::size_t> (ch)][i] * 0.0f;
        return probe == 0.0f;
    }
} // namespace

Engine::Engine (ModulePool& modulePool) : pool (modulePool)
{
    laneFade.snapTo (true);
    wetFade.snapTo (true);
    dryTapFade.snapTo (true);
    for (int i = 0; i < ModulePool::kLanes; ++i)
        lanes[static_cast<std::size_t> (i)].strip = pool.as<LaneStrip> (pool.laneIndex (i));
}

Engine::~Engine()
{
    deleteRetired();
    delete incoming.exchange (nullptr);
    delete next;
    delete current;
}

void Engine::prepare (double sampleRate)
{
    const std::scoped_lock guard (callers);
    pool.prepare (sampleRate);
    const int longest = pool.maxTotalLatency() + ExternalProcessor::kMaxLatency + kMaxSegment;
    dryLine.prepare (longest);
    mainAlignment.prepare (longest);
    besideLine.prepare (longest);
    for (auto& lane : lanes)
    {
        lane.alignment.prepare (longest);
        for (auto& channel : lane.audio) channel = std::make_unique<float[]> (kMaxSegment);
    }
    mainLevel.prepare (sampleRate);
    outputMeter.prepare (sampleRate);
    match.prepare (sampleRate);
    dryGain.prepare (sampleRate);

    laneFade.prepare (sampleRate, 0.006);
    wetFade.prepare (sampleRate, 0.010);
    dryTapFade.prepare (sampleRate, 0.010);
    settleSamples = static_cast<int> (0.005 * sampleRate);

    if (const Plan* plan = incoming.exchange (nullptr, std::memory_order_acq_rel))
    {
        delete next;
        next = plan;
    }
    if (next != nullptr) adoptNextPlan();
    deleteRetired();

    // Latency depends on the sample rate even when the plan stays the same.
    timing = current != nullptr ? current->timing (pool) : Plan::Timing {};
    latency = previousLatency = timing.total;
    restart();
}

void Engine::submit (std::unique_ptr<const Plan> plan)
{
    if (plan == nullptr) return;
    const std::scoped_lock guard (callers);
    deleteRetired();
    delete incoming.exchange (plan.release(), std::memory_order_acq_rel); // Superseded before it was ever used.
}

void Engine::collectRetired()
{
    const std::scoped_lock guard (callers);
    deleteRetired();
}

void Engine::deleteRetired()
{
    while (const Plan* old = retired.pop()) delete old;
}

void Engine::resetChain() noexcept
{
    updateSolo();
    for (int i = 0; i < pool.size(); ++i) pool[i].reset();
    mainLevel.snapTo (anySolo ? 0.0f : 1.0f);
}

/// Solo silences every lane that is not on solo itself, the main one included.
void Engine::updateSolo() noexcept
{
    anySolo = false;
    if (current == nullptr) return;
    for (const auto& op : current->ops())
        if (op.kind == PlanOp::Kind::mix && lanes[static_cast<std::size_t> (op.lane)].strip->isSoloed()) anySolo = true;
    for (auto& lane : lanes) lane.strip->setSilenced (anySolo && ! lane.strip->isSoloed());
}

void Engine::process (float* const* channels, int numChannels, int numSamples, const Side* sideAudio) noexcept
{
    const ScopedFlushDenormals flushDenormals;
    side = sideAudio;
    numChannels = std::min (numChannels, kMaxChannels);
    if (numChannels <= 0 || numSamples <= 0) return;

    if (startFresh.load (std::memory_order_relaxed) && startFresh.exchange (false, std::memory_order_acquire))
        beginFresh();

    const auto needsSegments = [this] { return current != nullptr && current->hasExternals() && chainRunning; };

    for (int done = 0; done < numSamples;)
    {
        if (needsSegments())
        {
            beginControlPeriod(); // May bring in a plan without hosted plugins.
            if (needsSegments())
            {
                std::array<float*, kMaxChannels> pointers {};
                for (int ch = 0; ch < numChannels; ++ch) pointers[static_cast<std::size_t> (ch)] = channels[ch] + done;
                const int length = std::min (numSamples - done, kMaxSegment);
                runSegment (pointers, numChannels, length, done);
                done += length;
                controlPhase = (controlPhase + length) % kControlInterval;
                continue;
            }
        }

        AudioBlock block;
        block.numChannels = numChannels;
        block.numSamples  = std::min (numSamples - done, kControlInterval - controlPhase);
        block.controlTick = controlPhase == 0;
        for (int ch = 0; ch < numChannels; ++ch)
            block.channels[static_cast<std::size_t> (ch)] = channels[ch] + done;

        if (block.controlTick) beginControlPeriod();
        runChunk (block, done);

        done += block.numSamples;
        controlPhase = (controlPhase + block.numSamples) % kControlInterval;
    }
}

/// Runs with the first block, not in prepare(): a loaded session or the
/// automation at the playback position arrives in between, and has to hold from
/// the first sample instead of gliding in.
void Engine::beginFresh() noexcept
{
    takeIncomingPlan();
    if (next != nullptr) adoptNextPlan();

    resetChain();
    dryLine.reset();
    besideLine.reset();
    if (timing.mainDelay > 0) mainAlignment.reset();
    for (std::size_t i = 0; i < lanes.size(); ++i)
        if (timing.laneDelay[i] > 0) lanes[i].alignment.reset();
    previousLatency = latency;
    laneFade.snapTo (true);
    chainRunning = ! wantsRaw();
    dryTarget = 1.0f;
    dryGain.snapTo (1.0f);
    wetFade.snapTo (chainRunning);
    dryTapFade.snapTo (true);
    settleLeft = warmUpLeft = 0;
    controlPhase = 0;
}

void Engine::takeIncomingPlan() noexcept
{
    // Only accept a plan when the replaced ones can certainly be handed back.
    if (retired.freeSpace() < 2) return;
    if (const Plan* plan = incoming.exchange (nullptr, std::memory_order_acq_rel))
    {
        if (next != nullptr) retired.push (next);
        next = plan;
    }
}

void Engine::beginControlPeriod() noexcept
{
    takeIncomingPlan();

    if (next != nullptr && (current == nullptr || ! chainRunning || laneFade.isFullyOut()))
        adoptNextPlan();

    updateSolo();

    const bool steady = next == nullptr && settleLeft <= 0;
    laneFade.setTarget (steady);
    for (int i = 0; i < pool.size(); ++i) pool[i].setFeed (steady);

    // The bypass is exact. Only the comparison is brought to the same loudness, and
    // the raw sound keeps its level until it has faded out.
    if (bypass.load (std::memory_order_relaxed) >= 0.5f) dryTarget = 1.0f;
    else if (compare.load (std::memory_order_relaxed)) dryTarget = match.gain();
    if (wetFade.isFullyIn())
    {
        dryGain.snapTo (dryTarget);
        matchGain.store (match.gain(), std::memory_order_relaxed);
    }

    const bool wantWet = ! wantsRaw();
    if (wantWet && ! chainRunning)
    {
        resetChain();
        for (int i = 0; i < pool.size(); ++i) pool[i].closeFeed();
        laneFade.snapTo (true);
        settleLeft = 0;
        warmUpLeft = latency + settleSamples;
        chainRunning = true;
    }
    else if (! wantWet && chainRunning && wetFade.isFullyOut())
        chainRunning = false;

    wetFade.setTarget (wantWet && warmUpLeft <= 0);
}

void Engine::adoptNextPlan() noexcept
{
    for (int i = 0; i < pool.size(); ++i)
        pool[i].setQuality (next->quality());
    for (int i = 0; i < pool.size(); ++i)
        if (pool[i].info().type == ModuleType::hosted) pool[i].setExternal (nullptr, 0);
    for (const auto& op : next->ops())
        if (op.external != nullptr) pool[op.slot].setExternal (op.external, op.externalLatency);

    for (const auto& op : next->ops())
        if (op.kind == PlanOp::Kind::module) pool[op.slot].setInParallel (op.lane >= 0);

    // Modules that were not playing hold stale history.
    for (const auto& op : next->ops())
        if ((op.kind == PlanOp::Kind::module || op.kind == PlanOp::Kind::mix) && (current == nullptr || ! current->contains (op.slot)))
        {
            pool[op.slot].reset();
            pool[op.slot].closeFeed();
        }

    if (current != nullptr) retired.push (current);
    current = next;
    next = nullptr;

    // The alignment lines still hold sound from before. It has passed by the
    // time the chain has settled, because no line is longer than the latency.
    timing = current->timing (pool);
    if (const int newLatency = timing.total; newLatency != latency)
    {
        previousLatency = latency;
        latency = newLatency;
        dryTapFade.snapTo (false);
        dryTapFade.setTarget (true);
    }
    settleLeft = latency + settleSamples;
    controlPhase = 0; // Already there, unless hosted plugins made the previous run end between two ticks.
}

void Engine::runSegment (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples, int offset) noexcept
{
    const auto chunks = [&] (auto&& work) { forEachChunk (channels, numChannels, numSamples, controlPhase, work); };

    chunks ([&] (AudioBlock& block, int left)
    {
        if (! isAllFinite (block)) silenceBadSamples (block);
        writeSide (block, offset + numSamples - left - block.numSamples);
    });

    runPlan (channels, numChannels, numSamples);
    settleLeft = std::max (0, settleLeft - numSamples);
    warmUpLeft = std::max (0, warmUpLeft - numSamples);
    chunks ([this] (AudioBlock& block, int writtenSince)
    {
        recoverIfBroken (block);
        if (wetFade.isFullyIn()) { dryTapFade.snapTo (true); match.hearFinished (block); }
        else                     mixWithDry (block, writtenSince);
        outputMeter.measure (block);
    });
}

void Engine::runChunk (AudioBlock& block, int offset) noexcept
{
    if (! isAllFinite (block)) silenceBadSamples (block);

    writeSide (block, offset);

    if (current != nullptr && chainRunning)
    {
        runPlan (block.channels, block.numChannels, block.numSamples);
        recoverIfBroken (block);
        settleLeft = std::max (0, settleLeft - block.numSamples);
        warmUpLeft = std::max (0, warmUpLeft - block.numSamples);
    }

    if (wetFade.isFullyIn()) { dryTapFade.snapTo (true); match.hearFinished (block); } // The dry path is not audible.
    else                     mixWithDry (block);

    outputMeter.measure (block);
}

void Engine::runPlan (const std::array<float*, kMaxChannels>& channels, int numChannels, int numSamples) noexcept
{
    for (const auto& op : current->ops())
    {
        const auto index = static_cast<std::size_t> (std::max<int> (0, op.lane));
        auto& lane = lanes[index];
        auto audio = channels;
        if (op.lane >= 0)
            for (std::size_t ch = 0; ch < audio.size(); ++ch) audio[ch] = lane.audio[ch].get();
        const auto chunks = [&] (auto&& work) { forEachChunk (audio, numChannels, numSamples, controlPhase, [&] (AudioBlock& block, int) { work (block); }); };

        switch (op.kind)
        {
            case PlanOp::Kind::module:
                if (op.external != nullptr) pool[op.slot].processSegment (audio, numChannels, numSamples, controlPhase);
                else                        chunks ([&] (AudioBlock& block) { pool[op.slot].process (block); });
                break;

            case PlanOp::Kind::tap:
                for (int ch = 0; ch < numChannels; ++ch)
                    std::copy_n (channels[static_cast<std::size_t> (ch)], numSamples, audio[static_cast<std::size_t> (ch)]);
                chunks ([&] (AudioBlock& block) { lane.strip->feed (block); });
                break;

            case PlanOp::Kind::align:
                chunks ([this] (AudioBlock& block) { alignMain (block); });
                break;

            case PlanOp::Kind::mix:
                chunks ([&] (AudioBlock& block)
                {
                    if (const int delay = timing.laneDelay[index]; delay > 0) lane.alignment.process (block, block.channels, delay);
                    pool[op.slot].process (block);
                });
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    float* const out = channels[static_cast<std::size_t> (ch)];
                    const float* const in = audio[static_cast<std::size_t> (ch)];
                    for (int i = 0; i < numSamples; ++i) out[i] += in[i];
                }
                break;

            case PlanOp::Kind::laneFade:
                if (besideActive) forEachChunk (audio, numChannels, numSamples, controlPhase, [this] (AudioBlock& block, int writtenSince) { addBeside (block, writtenSince); });
                chunks ([this] (AudioBlock& block) { applyLaneFade (block); });
                break;
        }
    }
}

/// Keeps the history of the untouched signal and of everything that goes around the chain.
void Engine::writeSide (const AudioBlock& block, int offset) noexcept
{
    if (side == nullptr)
    {
        dryLine.write (block);
        if (wetFade.isFullyIn()) match.hearRaw (block);
        besideActive = false;
        return;
    }
    AudioBlock around = block;
    const auto pick = [&] (const std::array<const float*, kMaxChannels>& source)
    {
        // The delay lines only read from the block they are given.
        for (int ch = 0; ch < block.numChannels; ++ch) around.channels[static_cast<std::size_t> (ch)] = const_cast<float*> (source[static_cast<std::size_t> (ch)]) + offset;
    };
    pick (side->dry);
    dryLine.write (around);
    if (wetFade.isFullyIn()) match.hearRaw (around);
    if (! besideActive) besideLine.reset();
    besideActive = true;
    pick (side->beside);
    besideLine.write (around);
}

void Engine::addBeside (AudioBlock& block, int writtenSince) noexcept
{
    std::array<std::array<float, kControlInterval>, kMaxChannels> late;
    besideLine.read ({ late[0].data(), late[1].data() }, block.numChannels, block.numSamples, timing.total + writtenSince);
    for (int ch = 0; ch < block.numChannels; ++ch)
        for (int i = 0; i < block.numSamples; ++i)
            block.channels[static_cast<std::size_t> (ch)][i] += late[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)];
}

void Engine::alignMain (AudioBlock& block) noexcept
{
    if (timing.mainDelay > 0) mainAlignment.process (block, block.channels, timing.mainDelay);
    if (block.controlTick) mainLevel.tick (anySolo ? 0.0f : 1.0f);
    if (! mainLevel.isMoving() && mainLevel.current() == 1.0f) return;
    for (int i = 0; i < block.numSamples; ++i)
    {
        const float g = mainLevel.next();
        for (int ch = 0; ch < block.numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)][i] *= g;
    }
}

void Engine::recoverIfBroken (AudioBlock& block) noexcept
{
    // Nothing here should ever produce this, but a stuck NaN would silence the
    // user's track until reload, so recover instead.
    if (! isAllFinite (block))
    {
        for (int ch = 0; ch < block.numChannels; ++ch)
            std::fill_n (block.channels[static_cast<std::size_t> (ch)], block.numSamples, 0.0f);
        resetChain();
        laneFade.snapTo (false);
        settleLeft = latency + settleSamples;
    }
}

void Engine::applyLaneFade (AudioBlock& block) noexcept
{
    if (laneFade.isFullyIn()) return;

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float gain = laneFade.next();
        for (int ch = 0; ch < block.numChannels; ++ch)
            block.channels[static_cast<std::size_t> (ch)][i] *= gain;
    }
}

void Engine::mixWithDry (AudioBlock& block, int writtenSince) noexcept
{
    std::array<std::array<float, kControlInterval>, kMaxChannels> dry, older;
    const std::array<float*, kMaxChannels> dryPointers { dry[0].data(), dry[1].data() };
    dryLine.read (dryPointers, block.numChannels, block.numSamples, latency + writtenSince);

    if (! dryTapFade.isFullyIn())
    {
        const std::array<float*, kMaxChannels> olderPointers { older[0].data(), older[1].data() };
        dryLine.read (olderPointers, block.numChannels, block.numSamples, previousLatency + writtenSince);
        for (int i = 0; i < block.numSamples; ++i)
        {
            const auto n = static_cast<std::size_t> (i);
            const float mix = dryTapFade.next();
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                const auto c = static_cast<std::size_t> (ch);
                dry[c][n] = crossfade (older[c][n], dry[c][n], mix);
            }
        }
    }

    if (block.controlTick) dryGain.tick (dryTarget);
    if (dryGain.isMoving() || dryGain.current() != 1.0f)
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float g = dryGain.next();
            for (int ch = 0; ch < block.numChannels; ++ch) dry[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)] *= g;
        }

    if (wetFade.isFullyOut())
    {
        for (int ch = 0; ch < block.numChannels; ++ch)
            std::copy_n (dry[static_cast<std::size_t> (ch)].data(), block.numSamples, block.channels[static_cast<std::size_t> (ch)]);
        return;
    }

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float mix = wetFade.next();
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            float& x = block.channels[c][i];
            x = crossfade (dry[c][static_cast<std::size_t> (i)], x, mix);
        }
    }
}

} // namespace bgvl
