#include "Chain.h"

namespace bgvl::master
{

Chain::Chain() { wetFade.snapTo (true); pathFade.snapTo (true); }

const char* Chain::id (int stage) noexcept
{
    static constexpr const char* ids[] = { "input", "tone", "glue", "warmth", "width", "loudness" };
    return ids[stage];
}

const char* Chain::name (int stage) noexcept
{
    static constexpr const char* names[] = { "Input", "Tone", "Glue", "Warmth", "Width", "Loudness" };
    return names[stage];
}

std::vector<float> Chain::values() const
{
    std::vector<float> all;
    for (const auto* s : stages)
        for (int i = 0; i < static_cast<int> (s->specs().size()); ++i) all.push_back (s->get (i));
    all.push_back (static_cast<float> (wantedOrder.load (std::memory_order_relaxed)));
    return all;
}

void Chain::setValues (const std::vector<float>& all) noexcept
{
    std::size_t at = 0;
    for (auto* s : stages)
        for (int i = 0; i < static_cast<int> (s->specs().size()) && at < all.size(); ++i) s->set (i, all[at++]);
    if (at < all.size()) wantedOrder = std::clamp (static_cast<int> (all[at]), 0, 23);
}

// ----------------------------------------------------------------------- Path

/// The 24 possible orders are numbered, so one atomic number says it all. 0 is the usual one.
Order Chain::orderAt (int number) noexcept
{
    Order left = kUsualOrder, result {};
    for (int i = 0, ways = 6; i < kFreeStages; ++i)
    {
        const int pick = number / ways;
        number %= ways;
        ways /= std::max (1, kFreeStages - 1 - i);
        result[static_cast<std::size_t> (i)] = left[static_cast<std::size_t> (pick)];
        std::copy (left.begin() + pick + 1, left.end(), left.begin() + pick);
    }
    return result;
}

void Chain::setOrder (const Order& wanted) noexcept
{
    for (int n = 0; n < 24; ++n) if (orderAt (n) == wanted) wantedOrder = n;
}

Chain::Path Chain::wantedPath() const noexcept
{
    Path p;
    p.order = wantedOrder.load (std::memory_order_relaxed);
    for (const int s : { toneStage, glueStage, warmthStage })
        p.route[static_cast<std::size_t> (s)] = static_cast<int> ((*this)[s].get (routeIndex (s)));
    return p;
}

void Chain::meter (int stage, const AudioBlock& block) noexcept
{
    auto& module = *stages[static_cast<std::size_t> (stage)];
    if (auto& track = tracks[static_cast<std::size_t> (stage)]; block.controlTick && track.tick())
        track.write ({ module.detector.take(), module.reductionDb.take() });
}

/// Only the difference that a stage makes is scaled and brought back, so a
/// stage that does nothing leaves every sample as it was.
void Chain::processStage (int stage, AudioBlock& block) noexcept
{
    const auto s = static_cast<std::size_t> (stage);
    auto& module = *stages[s];
    auto& mix = mixes[s];
    if (! hasRoute (stage)) { module.process (block); return; }
    if (block.controlTick) mix.tick (0.01f * module.get (mixIndex (stage)));
    if (stage == warmthStage) besideWarmth.write (block);
    const auto route = block.numChannels == 2 ? static_cast<Route> (path.route[s]) : Route::stereo;
    if (route == Route::stereo && mix.current() == 1.0f && ! mix.isMoving()) { module.process (block); return; }

    using Lines = std::array<std::array<float, kControlInterval>, kMaxChannels>;
    Lines before, inside;
    const auto fill = [&]
    {
        for (int ch = 0; ch < block.numChannels; ++ch)
            std::copy_n (block.channels[static_cast<std::size_t> (ch)], block.numSamples, before[static_cast<std::size_t> (ch)].data());
    };
    const auto split = [&] (int i) { const auto n = static_cast<std::size_t> (i); return 0.5f * (route == Route::mid ? before[0][n] + before[1][n] : before[0][n] - before[1][n]); };

    fill();
    AudioBlock work = block;
    if (route != Route::stereo)
    {
        work.numChannels = 1;
        work.channels = { inside[0].data(), nullptr };
        for (int i = 0; i < block.numSamples; ++i) inside[0][static_cast<std::size_t> (i)] = split (i);
    }
    module.process (work);
    if (stage == warmthStage) besideWarmth.read ({ before[0].data(), before[1].data() }, block.numChannels, block.numSamples, module.latencySamples (Quality::mix));

    for (int i = 0; i < block.numSamples; ++i)
    {
        const auto n = static_cast<std::size_t> (i);
        const float share = mix.next();
        if (route == Route::stereo)
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                float& x = block.channels[static_cast<std::size_t> (ch)][i];
                x = crossfade (before[static_cast<std::size_t> (ch)][n], x, share);
            }
        else
        {
            const float change = share * (inside[0][n] - split (i));
            block.channels[0][i] = before[0][n] + change;
            block.channels[1][i] = before[1][n] + (route == Route::mid ? change : -change);
        }
    }
}

void Chain::processPath (AudioBlock& block, bool withMeters) noexcept
{
    besidePath.write (block);
    if (block.controlTick)
    {
        if (settling > 0) --settling;
        const auto wanted = wantedPath();
        if (wanted != path && pathFade.isFullyOut())
        {
            path = wanted;
            settling = 1 + static_cast<int> (0.030 * rate) / kControlInterval;
        }
        pathFade.setTarget (wanted == path && settling == 0);
    }
    for (const int s : orderAt (path.order))
    {
        processStage (s, block);
        if (withMeters) meter (s, block);
    }
    if (pathFade.isFullyIn()) return;
    std::array<std::array<float, kControlInterval>, kMaxChannels> beside;
    besidePath.read ({ beside[0].data(), beside[1].data() }, block.numChannels, block.numSamples, latencyBeforeLimiter());
    for (int i = 0; i < block.numSamples; ++i)
    {
        const float share = pathFade.next();
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            float& x = block.channels[static_cast<std::size_t> (ch)][i];
            x = crossfade (beside[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)], x, share);
        }
    }
}

// ---------------------------------------------------------------------- Audio

void Chain::prepare (double sampleRate)
{
    rate = sampleRate;
    latency = 0;
    for (auto* s : stages) { s->prepare (sampleRate); latency += s->latencySamples (Quality::mix); }
    for (auto& t : tracks) t.prepare (sampleRate);
    dryLine.prepare (latency + kControlInterval);
    besidePath.prepare (latencyBeforeLimiter() + kControlInterval);
    besideWarmth.prepare (latencyBeforeLimiter() + kControlInterval);
    for (auto& m : mixes) m.prepare (sampleRate, 0.020);
    pathFade.prepare (sampleRate, 0.020);
    wetFade.prepare (sampleRate, 0.012);
    dryGain.prepare (sampleRate, 0.020);
    inputLoudness.prepare (sampleRate, false);
    outputLoudness.prepare (sampleRate);
    restart();
}

void Chain::reset() noexcept
{
    for (auto* s : stages) s->reset();
    dryLine.reset();
    besidePath.reset();
    besideWarmth.reset();
    path = wantedPath();
    pathFade.snapTo (true);
    settling = 0;
    for (const int s : { toneStage, glueStage, warmthStage }) mixes[static_cast<std::size_t> (s)].snapTo (0.01f * (*this)[s].get (mixIndex (s)));
    const bool dry = bypass.load() >= 0.5f || hearOriginal.load();
    wetFade.snapTo (! dry);
    dryGain.snapTo (bypass.load() >= 0.5f ? 1.0f : originalGain.load());
    controlPhase = 0;
}

namespace
{
    /// NaN and infinity would stay in the filters for good.
    bool isAllFinite (const AudioBlock& block) noexcept
    {
        float probe = 0.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
            for (int i = 0; i < block.numSamples; ++i) probe += block.channels[static_cast<std::size_t> (ch)][i] * 0.0f;
        return probe == 0.0f;
    }
    void silence (AudioBlock& block, bool onlyBadOnes) noexcept
    {
        for (int ch = 0; ch < block.numChannels; ++ch)
            for (int i = 0; i < block.numSamples; ++i)
                if (float& x = block.channels[static_cast<std::size_t> (ch)][i]; ! onlyBadOnes || ! std::isfinite (x)) x = 0.0f;
    }

    template <typename Work>
    void inChunks (float* const* channels, int numChannels, int numSamples, int& phase, Work&& work) noexcept
    {
        for (int done = 0; done < numSamples;)
        {
            AudioBlock block;
            block.numChannels = numChannels;
            block.numSamples = std::min (numSamples - done, kControlInterval - phase);
            block.controlTick = phase == 0;
            for (int ch = 0; ch < numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)] = channels[ch] + done;
            work (block);
            done += block.numSamples;
            phase = (phase + block.numSamples) % kControlInterval;
        }
    }
}

void Chain::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    const ScopedFlushDenormals flushDenormals;
    numChannels = std::min (numChannels, kMaxChannels);
    if (numChannels <= 0 || numSamples <= 0) return;
    if (startFresh.load (std::memory_order_relaxed) && startFresh.exchange (false, std::memory_order_acquire)) reset();

    inChunks (channels, numChannels, numSamples, controlPhase, [this] (AudioBlock& block)
    {
        if (! isAllFinite (block)) silence (block, true);
        inputLoudness.process (block);
        dryLine.write (block);
        if (block.controlTick)
        {
            const bool bypassed = bypass.load (std::memory_order_relaxed) >= 0.5f;
            wetFade.setTarget (! bypassed && ! hearOriginal.load (std::memory_order_relaxed));
            dryGain.tick (bypassed ? 1.0f : originalGain.load (std::memory_order_relaxed));
        }

        input.process (block);
        meter (inputStage, block);
        processPath (block, true);
        limiter.process (block);
        meter (loudnessStage, block);
        if (! isAllFinite (block)) { silence (block, false); for (auto* s : stages) s->reset(); }
        outputLoudness.process (block);

        if (wetFade.isFullyIn()) for (int i = 0; i < block.numSamples; ++i) dryGain.next();
        else
        {
            std::array<std::array<float, kControlInterval>, kMaxChannels> dry;
            dryLine.read ({ dry[0].data(), dry[1].data() }, block.numChannels, block.numSamples, latency);
            for (int i = 0; i < block.numSamples; ++i)
            {
                const float mix = wetFade.next(), g = dryGain.next();
                for (int ch = 0; ch < block.numChannels; ++ch)
                {
                    const auto c = static_cast<std::size_t> (ch);
                    float& x = block.channels[c][i];
                    x = crossfade (dry[c][static_cast<std::size_t> (i)] * g, x, mix);
                }
            }
        }
    });
}

void Chain::processUpToLimiter (float* const* channels, int numChannels, int numSamples) noexcept
{
    const ScopedFlushDenormals flushDenormals;
    if (startFresh.exchange (false)) reset();
    inChunks (channels, numChannels, numSamples, controlPhase, [this] (AudioBlock& block)
    {
        if (! isAllFinite (block)) silence (block, true);
        input.process (block);
        processPath (block, false);
    });
}

} // namespace bgvl::master
