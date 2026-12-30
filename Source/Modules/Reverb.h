#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

#include <vector>

namespace bgvl
{

/// Plate, room and hall for vocals. Zero latency.
///
/// The voice itself passes through untouched; the reverb is added to it, so
/// "Mix" is the loudness of the space and never thins out the lead. The space
/// steps back while the voice is present ("Ducking") and blooms in the pauses.
///
/// Inside: pre-delay, tone filters, allpass diffusion, then eight modulated
/// delay lines that feed each other through an orthogonal matrix.
class Reverb final : public Module
{
public:
    enum Param { on, type, mix, preDelay, decay, size, damping, lowCut, highCut, width, duck, numParams };
    enum class Type { plate, room, hall };

    Reverb();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void setFeed (bool open) noexcept override { feedFade.setTarget (open); }
    void closeFeed() noexcept override         { feedFade.snapTo (false); }
    void setWetOnly (bool only) noexcept override { voice = only ? 0.0f : 1.0f; }
    bool addsToVoice() const noexcept override    { return true; }
    void process (AudioBlock& block) noexcept override;

private:
    static constexpr int kLines = 8, kDiffusers = 4, kTaps = 6;

    /// Power-of-two ring with fractional reads.
    struct Ring
    {
        std::vector<float> data;
        int mask = 0, position = 0;

        void  prepare (int longest);
        void  clear() noexcept                { std::fill (data.begin(), data.end(), 0.0f); position = 0; }
        void  push (float x) noexcept         { position = (position + 1) & mask; data[static_cast<std::size_t> (position)] = x; }
        float at (int delay) const noexcept   { return data[static_cast<std::size_t> ((position - delay) & mask)]; }
        float smooth (float delay) const noexcept; ///< Four-point interpolation, delay of 1 and above.
    };

    void clearTank() noexcept;
    void adoptType() noexcept;
    void updateTargets (bool snap) noexcept;

    double rate = 48000.0;
    Type   playing = Type::plate;

    std::array<Ring, kMaxChannels> input;
    std::array<std::array<Ring, kDiffusers>, kMaxChannels> diffusers;
    std::array<std::array<int, kDiffusers>, kMaxChannels> diffuserLengths {};
    std::array<Ring, kLines> lines;
    std::array<float, kLines> dampingState {}, lineGain {}, lineDelay {}, lineStep {};
    float diffusion = 0.6f, dampingCoeff = 0.5f, modulationDepth = 0.0f, earlyLevel = 0.0f, onsetLevel = 0.0f;
    double lfoPhase = 0.0;

    std::array<std::array<SvfState, 2>, kMaxChannels> toneState;
    SvfCoeffs lowCutFilter, highCutFilter;
    float shownLowCut = -1.0f, shownHighCut = -1.0f;

    ControlSmoother preDelayGlide, sizeGlide, wetGlide, widthGlide, tankLevel;
    SmoothFade typeFade, feedFade;
    float voice = 1.0f; ///< Level of the untouched voice: 0 in a parallel lane.
    float envelope = 0.0f, duckGain = 1.0f, attackCoeff = 0.0f, releaseCoeff = 0.0f, duckCoeff = 0.0f;
};

} // namespace bgvl
