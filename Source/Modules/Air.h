#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Opens up the top of a voice without making the S louder.
///
/// A broad high shelf that steps aside for as long as most of the sound is
/// already up there, which is what an S, a T or a breath looks like.
class Air final : public Module
{
public:
    enum Param { on, amount, freq, guard, numParams };

    Air();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

private:
    void updateFilter (bool snap) noexcept;

    double rate = 48000.0;
    GlidingFilter shelf;
    float shownAmount = -1.0f, shownFreq = -1.0f;
    SvfCoeffs hissFilter;
    std::array<SvfState, kMaxChannels> hissState;
    float hiss = 0.0f, whole = 0.0f, open = 1.0f;
    float levelCoeff = 0.0f, closeCoeff = 0.0f, openCoeff = 0.0f;
};

} // namespace bgvl
