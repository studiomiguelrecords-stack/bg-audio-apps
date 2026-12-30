#include "Cleanup.h"

namespace bgvl
{
namespace
{
    constexpr double kButterworthQ[2] = { 0.541196100146197, 1.306562964876377 };

    // A breath is unvoiced, broadband and well below the singing level.
    constexpr float kVoicedShare      = 0.20f; // Low band / total above this: voiced.
    constexpr float kUnvoicedShare    = 0.12f; // Below this: unvoiced.
    constexpr float kSibilantShare    = 0.60f; // High band / total above this: "s", leave it to the de-esser.
    constexpr float kBreathBelowVoice = 14.0f; // dB
    constexpr float kBreathConfirmMs  = 45.0f;

    std::vector<ParamSpec> makeSpecs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::number ("low_cut",   "Low Cut",   "Hz", 20.0f, 300.0f, 80.0f, 0, S::Scale::logarithmic, "Off"),
            S::number ("threshold", "Threshold", "dB", -80.0f, -20.0f, -50.0f),
            S::number ("range",     "Range",     "dB", 0.0f, 24.0f, 8.0f, 1, S::Scale::linear, "Off"),
            S::number ("hold",      "Hold",      "ms", 20.0f, 500.0f, 150.0f, 0, S::Scale::logarithmic),
            S::number ("release",   "Release",   "ms", 50.0f, 1000.0f, 250.0f, 0, S::Scale::logarithmic),
            S::number ("breath",    "Breaths",   "dB", 0.0f, 18.0f, 0.0f, 1, S::Scale::linear, "Off"),
        };
    }
} // namespace

Cleanup::Cleanup() : Module (makeSpecs()) {}

void Cleanup::prepare (double sampleRate)
{
    rate = sampleRate;
    const double toRadians = 2.0 * std::numbers::pi / rate;

    powerAttack  = onePoleCoeff (0.0015, rate);
    powerRelease = onePoleCoeff (0.040, rate);
    openCoeff    = onePoleCoeff (0.0012, rate);

    lowBand   = SvfCoeffs::from (design::lowPass (500.0 * toRadians, 0.707));
    highBand  = SvfCoeffs::from (design::highPass (5500.0 * toRadians, 0.707));
    bandCoeff = onePoleCoeff (0.008, rate);
    breathOnCoeff  = onePoleCoeff (0.040, rate);
    breathOffCoeff = onePoleCoeff (0.0015, rate);

    lowCutFade.prepare (rate, 0.010);
    reset();
}

void Cleanup::reset() noexcept
{
    for (auto& stage : lowCutStages) stage.reset();
    lowCutHz = 0.0f; // Forces the first tick to snap instead of glide.
    lowCutFade.snapTo (get (lowCut) > specs()[lowCut].min);

    power = 0.0f;
    open = true;
    holdLeft = 0;
    expanderDb = expanderGoal = 0.0f;

    lowState.reset();
    highState.reset();
    lowPower = highPower = totalPower = 0.0f;
    voiceLevelDb = -30.0f;
    breathRun = 0;
    breathDb = breathGoal = 0.0f;
}

void Cleanup::updateTargets() noexcept
{
    // Low cut. At its minimum the filter is taken out of the path entirely.
    const float cutTarget = get (lowCut);
    const bool cutWanted = cutTarget > specs()[lowCut].min;
    lowCutFade.setTarget (cutWanted);

    if (cutWanted)
    {
        const bool snap = lowCutHz <= 0.0f;
        const float previous = lowCutHz;
        lowCutHz = snap ? cutTarget : lowCutHz + 0.12f * (cutTarget - lowCutHz);
        if (std::abs (cutTarget - lowCutHz) < 0.01f) lowCutHz = cutTarget;

        for (std::size_t i = 0; i < lowCutStages.size(); ++i)
        {
            if (! snap && previous == lowCutHz) { lowCutStages[i].hold(); continue; }
            const auto c = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * lowCutHz / rate, kButterworthQ[i]));
            if (snap) lowCutStages[i].snapTo (c); else lowCutStages[i].glideTo (c);
        }
    }
    else
    {
        for (auto& stage : lowCutStages) stage.hold();
    }

    thresholdDb   = get (threshold);
    rangeDb       = get (range);
    breathRangeDb = get (breath);
    holdSamples   = static_cast<int> (0.001 * get (hold) * rate);
    closeCoeff    = onePoleCoeff (0.001 * get (release), rate);

    detector.raise (std::sqrt (power));
    expanderGoal = expanderTarget (powerToDb (power));
    breathGoal   = breathTarget();
}

float Cleanup::expanderTarget (float levelDb) noexcept
{
    if (levelDb >= thresholdDb)
    {
        open = true;
        holdLeft = holdSamples;
        return 0.0f;
    }

    if (open)
    {
        if (levelDb >= thresholdDb - kHysteresisDb)
        {
            holdLeft = holdSamples;
            return 0.0f;
        }

        holdLeft -= kControlInterval;
        if (holdLeft > 0) return 0.0f;
        open = false;
    }

    return std::min (rangeDb, thresholdDb - levelDb); // 2:1 downward expansion.
}

float Cleanup::breathTarget() noexcept
{
    const float totalDb = powerToDb (totalPower);
    const float lowShare  = lowPower / (totalPower + 1.0e-12f);
    const float highShare = highPower / (totalPower + 1.0e-12f);
    const double tickRate = rate / kControlInterval;

    if (lowShare > kVoicedShare && totalDb > thresholdDb)
        voiceLevelDb += onePoleCoeff (totalDb > voiceLevelDb ? 0.05 : 3.0, tickRate) * (totalDb - voiceLevelDb);

    const bool breathLike = lowShare < kUnvoicedShare && highShare < kSibilantShare
                         && totalDb < voiceLevelDb - kBreathBelowVoice;
    const bool wordStarts = powerToDb (power) > voiceLevelDb - 0.4f * kBreathBelowVoice;

    // Confirm slowly so consonants pass, tolerate brief doubt once confirmed,
    // and let go at once when a word starts.
    const int confirmTicks = static_cast<int> (0.001 * kBreathConfirmMs * tickRate);
    if (wordStarts)      breathRun = 0;
    else if (breathLike) breathRun = std::min (breathRun + 1, confirmTicks + 6);
    else                 breathRun = std::max (breathRun - 2, 0);

    return breathRun >= confirmTicks ? breathRangeDb : 0.0f;
}

void Cleanup::process (AudioBlock& block) noexcept
{
    if (block.controlTick) updateTargets();

    if (! lowCutFade.isFullyOut())
    {
        std::array<std::array<float, kControlInterval>, kMaxChannels> wet;
        const std::array<float*, kMaxChannels> wetPointers { wet[0].data(), wet[1].data() };

        lowCutStages[0].process (block, wetPointers);
        AudioBlock wetBlock { wetPointers, block.numChannels, block.numSamples, block.controlTick };
        lowCutStages[1].process (wetBlock, wetPointers);

        for (int i = 0; i < block.numSamples; ++i)
        {
            const float mix = lowCutFade.next();
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                const auto c = static_cast<std::size_t> (ch);
                float& x = block.channels[c][i];
                x = crossfade (x, wet[c][static_cast<std::size_t> (i)], mix);
            }
        }
    }

    const float* const left  = block.channels[0];
    const float* const right = block.numChannels > 1 ? block.channels[1] : left;
    float peakReduction = 0.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float l = left[i], r = right[i];

        const float instant = std::max (l * l, r * r);
        power += (instant > power ? powerAttack : powerRelease) * (instant - power);

        const float mono = 0.5f * (l + r);
        const auto low  = static_cast<float> (lowState.process (mono, lowBand));
        const auto high = static_cast<float> (highState.process (mono, highBand));
        totalPower += bandCoeff * (mono * mono - totalPower);
        lowPower   += bandCoeff * (low * low - lowPower);
        highPower  += bandCoeff * (high * high - highPower);

        expanderDb += (expanderGoal > expanderDb ? closeCoeff : openCoeff) * (expanderGoal - expanderDb);
        breathDb   += (breathGoal > breathDb ? breathOnCoeff : breathOffCoeff) * (breathGoal - breathDb);

        const float reduction = std::max (expanderDb, breathDb);
        if (reduction > 1.0e-4f)
        {
            const float gain = dbToGain (-reduction);
            for (int ch = 0; ch < block.numChannels; ++ch)
                block.channels[static_cast<std::size_t> (ch)][i] *= gain;
            peakReduction = std::max (peakReduction, reduction);
        }
    }

    reductionDb.raise (peakReduction);
}

} // namespace bgvl
