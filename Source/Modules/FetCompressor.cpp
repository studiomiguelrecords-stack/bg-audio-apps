#include "FetCompressor.h"

namespace bgvl
{
namespace
{
    constexpr std::array<float, 4> kKneeDb { 8.0f, 5.0f, 3.0f, 1.5f };

    // Programme-dependent release: how much of the sustained reduction lingers,
    // how long it takes to build up, and how much slower it lets go.
    constexpr float  kLinger         = 0.4f;
    constexpr double kSlowBuildUp    = 0.25;
    constexpr double kSlowReleaseMul = 5.0;
    constexpr double kDemandHold     = 0.015; // Bridges the gaps between the peaks of a low voice.

    constexpr float kMaxDriveGain   = 4.0f;
    constexpr float kReferenceLevel = 0.3f; // Peak level at which drive is loudness-matched.

    /// Smooth saturation: slope 1 at the origin, reaches +-1 with zero slope at +-3.
    inline float saturate (float x) noexcept
    {
        x = std::clamp (x, -3.0f, 3.0f);
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }

    std::vector<ParamSpec> makeSpecs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::number ("threshold", "Threshold", "dB", -60.0f, 0.0f, -18.0f),
            S::choice ("ratio", "Ratio", { "4:1", "8:1", "12:1", "20:1" }, 0),
            S::number ("attack",  "Attack",  "ms", 0.02f, 10.0f, 0.4f, 2, S::Scale::logarithmic),
            S::number ("release", "Release", "ms", 50.0f, 1100.0f, 120.0f, 0, S::Scale::logarithmic),
            S::number ("drive",   "Drive",   "%", 0.0f, 100.0f, 20.0f, 0, S::Scale::linear, "Clean"),
            S::number ("makeup",  "Makeup",  "dB", -12.0f, 24.0f, 0.0f),
            S::number ("detector_low_cut", "Detector Low Cut", "Hz", 20.0f, 500.0f, 90.0f, 0, S::Scale::logarithmic, "Off"),
        };
    }
} // namespace

FetCompressor::FetCompressor() : Module (makeSpecs()) {}

float FetCompressor::staticReductionDb (float levelDb, float thresholdDb, int ratioIndex) noexcept
{
    const auto r = static_cast<std::size_t> (ratioIndex);
    return (1.0f - 1.0f / kRatios[r]) * softKnee (levelDb - thresholdDb, kKneeDb[r]);
}

void FetCompressor::prepare (double sampleRate)
{
    rate = sampleRate;
    oversampler.prepare (rate);
    driveGlide.prepare (rate);
    makeupGlide.prepare (rate);
    updateRates();
    reset();
}

void FetCompressor::updateRates() noexcept
{
    innerRate = rate * (quality == Quality::mix ? oversampler.factor() : 1);
    slowUpCoeff  = onePoleCoeff (kSlowBuildUp, innerRate);
    demandDecay  = 1.0f - onePoleCoeff (kDemandHold, innerRate);
    blockerCoeff = static_cast<float> (std::exp (-2.0 * std::numbers::pi * 12.0 / innerRate));
    attackMs = releaseMs = detectorHz = -1.0f; // Recompute at the next tick.
}

void FetCompressor::setQuality (Quality q) noexcept
{
    if (q == quality) return;
    quality = q;
    oversampler.reset();
    for (auto& s : detectorState) s.reset();
    updateRates();
}

void FetCompressor::reset() noexcept
{
    oversampler.reset();
    for (auto& s : detectorState) s.reset();
    fast = slow = demand = 0.0f;
    blockerIn.fill (0.0f);
    blockerOut.fill (0.0f);
    driveGlide.snapTo (get (drive) * 0.01f);
    makeupGlide.snapTo (dbToGain (get (makeup)));
}

void FetCompressor::updateTargets() noexcept
{
    thresholdDb = get (threshold);
    ratioIndex  = static_cast<int> (get (ratio));

    if (const float ms = get (attack); ms != attackMs)
    {
        attackMs = ms;
        attackCoeff = onePoleCoeff (0.001 * ms, innerRate);
    }
    if (const float ms = get (release); ms != releaseMs)
    {
        releaseMs = ms;
        releaseCoeff  = onePoleCoeff (0.001 * ms, innerRate);
        slowDownCoeff = onePoleCoeff (0.001 * ms * kSlowReleaseMul, innerRate);
    }
    if (const float hz = get (detectorLowCut); hz != detectorHz)
    {
        detectorHz = hz;
        detectorFiltered = hz > specs()[detectorLowCut].min;
        detectorCoeffs = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * hz / innerRate, 0.707));
    }

    driveGlide.tick (get (drive) * 0.01f);
    makeupGlide.tick (dbToGain (get (makeup)));

    // Even harmonics come from a bias that grows with the amount of reduction.
    const float amount = driveGlide.current();
    driveGain  = kMaxDriveGain * amount;
    bias       = 0.25f * amount * (0.5f + 0.5f * std::min (fast, 12.0f) / 12.0f);
    biasOffset = saturate (bias);
    constexpr float h = 1.0e-3f;
    biasSlope  = (saturate (bias + h) - saturate (bias - h)) / (2.0f * h);

    const float reference = driveGain * kReferenceLevel;
    levelMatch = reference > 1.0e-4f ? reference / saturate (reference) : 1.0f;
}

float FetCompressor::colour (float x, std::size_t channel) noexcept
{
    // Only the difference to the clean signal passes the DC blocker, so the
    // clean part keeps its phase and zero drive changes nothing at all.
    const float shaped = levelMatch * (saturate (x * driveGain + bias) - biasOffset) / (biasSlope * driveGain);
    const float difference = shaped - x;

    const float blocked = difference - blockerIn[channel] + blockerCoeff * blockerOut[channel];
    blockerIn[channel]  = difference;
    blockerOut[channel] = blocked;
    return x + blocked;
}

void FetCompressor::process (AudioBlock& block) noexcept
{
    if (block.controlTick) updateTargets();

    const bool oversampled = quality == Quality::mix && oversampler.factor() > 1;
    const auto& inner = oversampled ? oversampler.upsample (block) : block.channels;
    const int numInner = block.numSamples * (oversampled ? oversampler.factor() : 1);
    const bool coloured = driveGain > 1.0e-3f;
    float peakReduction = 0.0f, loudest = 0.0f;

    for (int i = 0; i < numInner; ++i)
    {
        float peak = 0.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            const float x = inner[c][i];
            const float heard = detectorFiltered ? static_cast<float> (detectorState[c].process (x, detectorCoeffs)) : x;
            peak = std::max (peak, std::abs (heard));
        }

        loudest = std::max (loudest, peak);
        const float target = staticReductionDb (gainToDb (peak), thresholdDb, ratioIndex);

        if (target > fast)
            fast += attackCoeff * (target - fast);
        else
        {
            const float rest = std::max (target, kLinger * slow);
            if (rest < fast) fast += releaseCoeff * (rest - fast);
        }
        // The slow stage charges while compression is being asked for, not while
        // the fast stage is merely recovering, so a single peak leaves no tail.
        demand = std::max (target, demand * demandDecay);
        slow += (demand > slow ? slowUpCoeff : slowDownCoeff) * (demand - slow);
        peakReduction = std::max (peakReduction, fast);

        const float gain = fast > 1.0e-5f ? dbToGain (-fast) : 1.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            const float y = inner[c][i] * gain;
            inner[c][i] = coloured ? colour (y, c) : y;
        }
    }

    if (oversampled) oversampler.downsample (block);

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float g = makeupGlide.next();
        driveGlide.next();
        for (int ch = 0; ch < block.numChannels; ++ch)
            block.channels[static_cast<std::size_t> (ch)][i] *= g;
    }

    reductionDb.raise (peakReduction);
    detector.raise (loudest);
}

} // namespace bgvl
