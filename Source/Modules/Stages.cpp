#include "Stages.h"

namespace bgvl
{
namespace
{
    using S = ParamSpec;

    std::vector<S> inputSpecs()
    {
        return { S::number ("trim", "Trim", "dB", -24.0f, 24.0f, 0.0f) };
    }

    std::vector<S> laneSpecs()
    {
        return { S::number ("send",  "Send",  "dB", -60.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::number ("level", "Level", "dB", -60.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::number ("pan",   "Pan",   "%", -100.0f, 100.0f, 0.0f, 0),
                 S::toggle ("mute",   "Mute", false),
                 S::toggle ("solo",   "Solo", false),
                 S::toggle ("invert", "Invert", false) };
    }

    /// The lowest setting is silence, not a very quiet lane.
    float laneGain (float db) noexcept { return db <= -60.0f ? 0.0f : dbToGain (db); }

    std::vector<S> outputSpecs()
    {
        return { S::number ("gain", "Gain", "dB", -24.0f, 24.0f, 0.0f),
                 S::number ("ceiling", "Ceiling", "dB", -12.0f, 0.0f, -1.0f) };
    }
} // namespace

InputStage::InputStage() : Module (inputSpecs()) {}

void InputStage::prepare (double sampleRate)
{
    gain.prepare (sampleRate);
    meter.prepare (sampleRate);
    reset();
}

void InputStage::reset() noexcept { gain.snapTo (dbToGain (get (trim))); }

void InputStage::process (AudioBlock& block) noexcept
{
    if (block.controlTick) gain.tick (dbToGain (get (trim)));

    if (gain.isMoving() || gain.current() != 1.0f)
    {
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float g = gain.next();
            for (int ch = 0; ch < block.numChannels; ++ch)
                block.channels[static_cast<std::size_t> (ch)][i] *= g;
        }
    }
    meter.measure (block);

    float peak = 0.0f; // For setting the level automatically.
    for (int ch = 0; ch < block.numChannels; ++ch)
        for (int i = 0; i < block.numSamples; ++i)
            peak = std::max (peak, std::abs (block.channels[static_cast<std::size_t> (ch)][i]));
    detector.raise (peak);
}

OutputStage::OutputStage() : Module (outputSpecs()) {}

void OutputStage::prepare (double sampleRate)
{
    gainGlide.prepare (sampleRate);
    ceilingGlide.prepare (sampleRate);
    releaseCoeff = onePoleCoeff (0.080, sampleRate);
    reset();
}

void OutputStage::reset() noexcept
{
    gainGlide.snapTo (dbToGain (get (gain)));
    ceilingGlide.snapTo (dbToGain (get (ceiling)));
    limiterGain = 1.0f;
}

void OutputStage::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        gainGlide.tick (dbToGain (get (gain)));
        ceilingGlide.tick (dbToGain (get (ceiling)));
    }

    float lowestGain = 1.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float g = gainGlide.next();
        const float limit = ceilingGlide.next();

        float peak = 0.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            float& x = block.channels[static_cast<std::size_t> (ch)][i];
            x *= g;
            peak = std::max (peak, std::abs (x));
        }

        const float needed = peak > limit ? limit / peak : 1.0f;
        limiterGain += releaseCoeff * (1.0f - limiterGain);
        if (limiterGain > 0.99999f) limiterGain = 1.0f;
        limiterGain = std::min (limiterGain, needed);

        if (limiterGain < 1.0f)
        {
            lowestGain = std::min (lowestGain, limiterGain);
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                float& x = block.channels[static_cast<std::size_t> (ch)][i];
                x = std::clamp (x * limiterGain, -limit, limit);
            }
        }
    }

    if (lowestGain < 1.0f) reductionDb.raise (-gainToDb (lowestGain));
}

LaneStrip::LaneStrip() : Module (laneSpecs()) {}

void LaneStrip::prepare (double sampleRate)
{
    sendGlide.prepare (sampleRate);
    for (auto& g : glides) g.prepare (sampleRate);
    meter.prepare (sampleRate);
    reset();
}

/// A balance control: the middle changes nothing, the sides only turn the other one down.
std::array<float, kMaxChannels> LaneStrip::targets() const noexcept
{
    if (silenced || get (mute) >= 0.5f) return {};
    const float g = laneGain (get (level)) * (get (invert) >= 0.5f ? -1.0f : 1.0f), side = 0.01f * get (pan);
    return { g * std::min (1.0f, 1.0f - side), g * std::min (1.0f, 1.0f + side) };
}

void LaneStrip::reset() noexcept
{
    sendGlide.snapTo (laneGain (get (send)));
    const auto t = targets();
    for (std::size_t ch = 0; ch < t.size(); ++ch) glides[ch].snapTo (t[ch]);
}

void LaneStrip::feed (AudioBlock& block) noexcept
{
    if (block.controlTick) sendGlide.tick (laneGain (get (send)));
    if (! sendGlide.isMoving() && sendGlide.current() == 1.0f) return;
    for (int i = 0; i < block.numSamples; ++i)
    {
        const float g = sendGlide.next();
        for (int ch = 0; ch < block.numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)][i] *= g;
    }
}

void LaneStrip::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        auto t = targets();
        if (block.numChannels == 1 && ! silenced && get (mute) < 0.5f) // Nowhere to pan to.
            t[0] = laneGain (get (level)) * (get (invert) >= 0.5f ? -1.0f : 1.0f);
        for (std::size_t ch = 0; ch < t.size(); ++ch) glides[ch].tick (t[ch]);
    }
    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        auto& g = glides[static_cast<std::size_t> (ch)];
        if (! g.isMoving() && g.current() == 1.0f) continue;
        for (int i = 0; i < block.numSamples; ++i) block.channels[static_cast<std::size_t> (ch)][i] *= g.next();
    }
    meter.measure (block);
}

} // namespace bgvl
