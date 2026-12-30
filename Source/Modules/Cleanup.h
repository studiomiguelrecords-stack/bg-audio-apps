#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Low cut, a gentle downward expander and a separate breath control.
///
/// The expander has hysteresis and hold so that word endings decay naturally:
/// it opens at the threshold, but only starts to close once the level has sat
/// clearly below it for the hold time. Even then the reduction follows the
/// level gradually and stops at the chosen range.
class Cleanup final : public Module
{
public:
    enum Param { on, lowCut, threshold, range, hold, release, breath, numParams };

    static constexpr float kHysteresisDb = 5.0f;

    Cleanup();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

private:
    void updateTargets() noexcept;
    float expanderTarget (float levelDb) noexcept;
    float breathTarget() noexcept;

    double rate = 48000.0;

    // Low cut: two cascaded sections, 24 dB per octave.
    std::array<GlidingFilter, 2> lowCutStages;
    float  lowCutHz = 0.0f;
    SmoothFade lowCutFade;

    // Expander.
    float  power = 0.0f, powerAttack = 0.0f, powerRelease = 0.0f;
    bool   open = true;
    int    holdLeft = 0, holdSamples = 0;
    float  expanderDb = 0.0f, openCoeff = 0.0f, closeCoeff = 0.0f;

    // Breath detector: band powers of the mono sum.
    SvfCoeffs lowBand, highBand;
    SvfState  lowState, highState;
    float  lowPower = 0.0f, highPower = 0.0f, totalPower = 0.0f, bandCoeff = 0.0f;
    float  voiceLevelDb = -30.0f;
    int    breathRun = 0;
    float  breathDb = 0.0f, breathOnCoeff = 0.0f, breathOffCoeff = 0.0f;

    float thresholdDb = -50.0f, rangeDb = 8.0f, breathRangeDb = 0.0f;
    float expanderGoal = 0.0f, breathGoal = 0.0f;
};

} // namespace bgvl
