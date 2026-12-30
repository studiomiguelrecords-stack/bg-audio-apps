#include "SmoothCompressor.h"

namespace bgvl
{
namespace
{
    constexpr float kKneeDb = 9.0f;

    std::vector<ParamSpec> specs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::choice ("mode", "Mode", { "Opto", "Clean" }, 0),
            S::number ("threshold", "Threshold", "dB", -60.0f, 0.0f, -22.0f),
            S::number ("ratio",   "Ratio",   ":1", 1.5f, 10.0f, 3.0f, 1, S::Scale::logarithmic),
            S::number ("attack",  "Attack",  "ms", 0.5f, 100.0f, 10.0f, 1, S::Scale::logarithmic),
            S::number ("release", "Release", "ms", 30.0f, 1500.0f, 180.0f, 0, S::Scale::logarithmic),
            S::number ("mix",     "Mix",     "%", 0.0f, 100.0f, 100.0f, 0),
            S::number ("makeup",  "Makeup",  "dB", -12.0f, 24.0f, 0.0f),
        };
    }
} // namespace

SmoothCompressor::SmoothCompressor() : Module (bgvl::specs()) {}

float SmoothCompressor::staticReductionDb (float levelDb, float thresholdDb, float r) noexcept
{
    return (1.0f - 1.0f / r) * softKnee (levelDb - thresholdDb, kKneeDb);
}

void SmoothCompressor::prepare (double sampleRate)
{
    rate = sampleRate;
    mixGlide.prepare (rate);
    makeupGlide.prepare (rate);
    powerCoeff = onePoleCoeff (0.008, rate);
    optoAttack = onePoleCoeff (0.010, rate);
    optoQuick  = onePoleCoeff (0.060, rate);
    memoryUp   = onePoleCoeff (1.4, rate / kControlInterval);
    memoryDown = onePoleCoeff (3.0, rate / kControlInterval);
    reset();
}

void SmoothCompressor::reset() noexcept
{
    power = quick = lasting = memory = 0.0f;
    mixGlide.snapTo (0.01f * get (mix));
    makeupGlide.snapTo (dbToGain (get (makeup)));
}

void SmoothCompressor::process (AudioBlock& block) noexcept
{
    const bool isOpto = get (mode) < 0.5f;
    if (block.controlTick)
    {
        attackCoeff  = onePoleCoeff (0.001 * get (attack), rate);
        releaseCoeff = onePoleCoeff (0.001 * get (release), rate);
        const float busy = std::min (1.0f, quick / 6.0f); // Falls at once when the voice stops, so only real work is remembered.
        memory += (busy > memory ? memoryUp : memoryDown) * (busy - memory);
        optoLasting = onePoleCoeff (0.25 + 2.3 * memory, rate);
        mixGlide.tick (0.01f * get (mix));
        makeupGlide.tick (dbToGain (get (makeup)));
    }

    const float limit = get (threshold), r = get (ratio);
    float deepest = 0.0f, loudest = 0.0f;
    for (int i = 0; i < block.numSamples; ++i)
    {
        float square = 0.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const float x = block.channels[static_cast<std::size_t> (ch)][i];
            square = std::max (square, x * x);
        }
        // Twice the mean square of a tone is its peak squared, so that the
        // threshold means the same as in the other compressors.
        power += powerCoeff * (2.0f * square - power);
        loudest = std::max (loudest, power);
        const float target = staticReductionDb (powerToDb (power), limit, r);

        quick += (target > quick ? (isOpto ? optoAttack : attackCoeff) : isOpto ? optoQuick : releaseCoeff) * (target - quick);
        lasting += (target > lasting ? (isOpto ? optoAttack : attackCoeff) : isOpto ? optoLasting : releaseCoeff) * (target - lasting);
        const float reduction = isOpto ? 0.5f * (quick + lasting) : quick;
        deepest = std::max (deepest, reduction);

        const float wet = mixGlide.next(), g = (1.0f + wet * ((reduction > 1.0e-5f ? dbToGain (-reduction) : 1.0f) - 1.0f)) * makeupGlide.next();
        for (int ch = 0; ch < block.numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)][i] *= g;
    }
    reductionDb.raise (deepest);
    detector.raise (std::sqrt (loudest));
}

} // namespace bgvl
