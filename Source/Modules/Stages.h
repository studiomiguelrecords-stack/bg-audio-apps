#pragma once

#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Always first. Sets the level that every threshold after it relies on.
class InputStage final : public Module
{
public:
    enum Param { trim, numParams };

    InputStage();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

    LevelMeter meter; ///< After the trim.

private:
    ControlSmoother gain;
};

/// Always last. Output gain and a safety ceiling with zero latency.
///
/// The ceiling catches the exact sample that would exceed it and recovers
/// smoothly. Below the ceiling the signal is untouched. It is a safety net, not
/// a loudness maximiser.
class OutputStage final : public Module
{
public:
    enum Param { gain, ceiling, numParams };

    OutputStage();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

private:
    ControlSmoother gainGlide, ceilingGlide;
    float limiterGain = 1.0f, releaseCoeff = 0.0f;
};

/// Both ends of a parallel lane: what goes in, and how it comes back.
class LaneStrip final : public Module
{
public:
    enum Param { send, level, pan, mute, solo, invert, numParams };

    LaneStrip();
    void prepare (double sampleRate) override;
    void reset() noexcept override;

    void feed (AudioBlock& block) noexcept;             ///< Send level, right after the tap.
    void process (AudioBlock& block) noexcept override; ///< Everything else, right before the mix.

    bool isSoloed() const noexcept { return get (solo) >= 0.5f; }
    void setSilenced (bool byAnotherSolo) noexcept { silenced = byAnotherSolo; } ///< Audio thread.

    LevelMeter meter; ///< What comes back.

private:
    std::array<float, kMaxChannels> targets() const noexcept;

    ControlSmoother sendGlide;
    std::array<ControlSmoother, kMaxChannels> glides;
    bool silenced = false;
};

} // namespace bgvl
