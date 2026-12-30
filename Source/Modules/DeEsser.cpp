#include "DeEsser.h"

namespace bgvl
{
namespace
{
    constexpr float kKneeDb = 4.0f;
    constexpr float kFloorDb = -70.0f; // Below this there is only noise to compare.

    std::vector<ParamSpec> makeSpecs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::number ("freq",      "Frequency", "Hz", 2500.0f, 12000.0f, 6000.0f, 0, S::Scale::logarithmic),
            S::number ("threshold", "Threshold", "dB", -30.0f, 0.0f, -12.0f),
            S::number ("range",     "Range",     "dB", 0.0f, 18.0f, 7.0f, 1, S::Scale::linear, "Off"),
            S::choice ("mode",      "Mode", { "Split", "Wide" }, 0),
        };
    }
} // namespace

DeEsser::DeEsser() : Module (makeSpecs()) {}

void DeEsser::prepare (double sampleRate)
{
    rate = sampleRate;
    powerCoeff   = onePoleCoeff (0.0025, rate);
    attackCoeff  = onePoleCoeff (0.0007, rate);
    releaseCoeff = onePoleCoeff (0.045, rate);
    // Rumble must not make the voice look louder than it is.
    voiceCoeffs = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * 100.0 / rate, 0.707));
    splitFade.prepare (rate, 0.010);
    listenFade.prepare (rate, 0.010);
    reset();
}

void DeEsser::reset() noexcept
{
    for (auto& s : bandState) s.reset();
    for (auto& s : voiceState) s.reset();
    bandPower = voicePower = 0.0f;
    reduction = goal = 0.0f;
    bandHz = -1.0f;
    shelfDb = 0.0f;
    shelfHz = 0.0f;
    shelf.reset();
    shelf.snapTo ({});
    splitFade.snapTo (static_cast<Mode> (static_cast<int> (get (mode))) == Mode::split);
    listenFade.snapTo (listen.load (std::memory_order_relaxed));
}

void DeEsser::updateTargets() noexcept
{
    if (const float hz = get (freq); hz != bandHz)
    {
        bandHz = hz;
        bandCoeffs = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * hz / rate, 0.707));
    }

    const float voiceDb = powerToDb (voicePower);
    const float shareDb = powerToDb (bandPower) - voiceDb;
    const float over = voiceDb > kFloorDb ? softKnee (shareDb - get (threshold), kKneeDb) : 0.0f;
    goal = std::min (over, get (range));
    if (voiceDb > kFloorDb) detector.raise (std::sqrt (bandPower / voicePower));

    splitFade.setTarget (static_cast<Mode> (static_cast<int> (get (mode))) == Mode::split);
    listenFade.setTarget (listen.load (std::memory_order_relaxed));

    // The shelf sits a little below the detector so that the whole hiss moves.
    const float wantedShelfHz = 0.8f * bandHz;
    const float wantedShelfDb = reduction > 1.0e-3f ? -reduction : 0.0f;
    if (wantedShelfHz != shelfHz || wantedShelfDb != shelfDb)
    {
        shelfHz = wantedShelfHz;
        shelfDb = wantedShelfDb;
        shelf.glideTo (SvfCoeffs::from (design::highShelf (2.0 * std::numbers::pi * shelfHz / rate, 0.707, shelfDb)));
    }
    else
        shelf.hold();
}

void DeEsser::process (AudioBlock& block) noexcept
{
    if (block.controlTick) updateTargets();

    std::array<std::array<float, kControlInterval>, kMaxChannels> split, band;
    const std::array<float*, kMaxChannels> splitPointers { split[0].data(), split[1].data() };
    shelf.process (block, splitPointers);

    const bool listening = ! listenFade.isFullyOut();
    float peakReduction = 0.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        const auto n = static_cast<std::size_t> (i);
        float bandInstant = 0.0f, voiceInstant = 0.0f;

        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            const float x = block.channels[c][i];
            band[c][n] = static_cast<float> (bandState[c].process (x, bandCoeffs));
            const auto voice = static_cast<float> (voiceState[c].process (x, voiceCoeffs));
            bandInstant  += band[c][n] * band[c][n];
            voiceInstant += voice * voice;
        }

        bandPower  += powerCoeff * (bandInstant - bandPower);
        voicePower += powerCoeff * (voiceInstant - voicePower);
        reduction  += (goal > reduction ? attackCoeff : releaseCoeff) * (goal - reduction);
        peakReduction = std::max (peakReduction, reduction);

        const float wideGain  = reduction > 1.0e-3f ? dbToGain (-reduction) : 1.0f;
        const float splitMix  = splitFade.next();
        const float listenMix = listenFade.next();

        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            float& x = block.channels[c][i];
            const float wide = x * wideGain;
            float y = crossfade (wide, split[c][n], splitMix);
            if (listening) y = crossfade (y, band[c][n], listenMix);
            x = y;
        }
    }

    if (peakReduction > 1.0e-2f) reductionDb.raise (peakReduction);
}

} // namespace bgvl
