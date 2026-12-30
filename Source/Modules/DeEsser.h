#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// De-esser that compares the sibilant band with the whole voice instead of
/// with a fixed level, so a whispered "s" is treated like a shouted one.
///
/// Split mode turns down a high shelf. At rest the shelf is exactly flat, with
/// no crossover in the path and therefore no phase shift. Wide mode turns down
/// the whole signal.
class DeEsser final : public Module
{
public:
    enum Param { on, freq, threshold, range, mode, numParams };
    enum class Mode { split, wide };

    DeEsser();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

    /// Auditions what the detector hears. Deliberately not a parameter: it must
    /// never be automated, saved, or left on in a render.
    std::atomic<bool> listen { false };

private:
    void updateTargets() noexcept;

    double rate = 48000.0;
    SvfCoeffs bandCoeffs, voiceCoeffs;
    std::array<SvfState, kMaxChannels> bandState, voiceState;
    float bandHz = -1.0f;

    float bandPower = 0.0f, voicePower = 0.0f, powerCoeff = 0.0f;
    float reduction = 0.0f, goal = 0.0f, attackCoeff = 0.0f, releaseCoeff = 0.0f;

    GlidingFilter shelf;
    float shelfHz = 0.0f, shelfDb = 0.0f;
    SmoothFade splitFade, listenFade; // splitFade: 1 = split, 0 = wide.
};

} // namespace bgvl
