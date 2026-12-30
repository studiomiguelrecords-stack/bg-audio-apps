#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

#include <vector>

namespace bgvl
{

/// Copies of the voice, slightly late and slightly out of tune, to its left and
/// right. The voice itself stays in the middle and untouched.
class Doubler final : public Module
{
public:
    enum Param { on, mix, voices, detune, delay, width, numParams };

    Doubler();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void setFeed (bool open) noexcept override { feedFade.setTarget (open); }
    void closeFeed() noexcept override         { feedFade.snapTo (false); }
    void setWetOnly (bool only) noexcept override { voice = only ? 0.0f : 1.0f; }
    bool addsToVoice() const noexcept override    { return true; }
    void process (AudioBlock& block) noexcept override;

private:
    static constexpr int kVoices = 4;

    float read (float samplesAgo) const noexcept;

    double rate = 48000.0;
    std::vector<float> line;
    int mask = 0, position = 0;
    std::array<double, kVoices> phase {};
    std::array<double, kVoices> step {};
    ControlSmoother wetGlide, moreGlide, delayGlide, widthGlide;
    SmoothFade feedFade;
    SvfCoeffs lowCutFilter;
    SvfState lowCutState;
    float window = 0.0f, voice = 1.0f;
};

} // namespace bgvl
