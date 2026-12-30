#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

#include <vector>

namespace bgvl
{

/// Echoes in time with the song that step back while the voice is singing.
///
/// The voice passes through untouched. Every repeat goes through the filters
/// once more, so the tail moves away from the lead.
class Delay final : public Module
{
public:
    enum Param { on, mix, type, sync, note, time, feedback, lowCut, highCut, duck, numParams };
    enum class Type { stereo, pingPong };

    static constexpr double kMaxSeconds = 4.0;

    Delay();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void setFeed (bool open) noexcept override { feedFade.setTarget (open); }
    void closeFeed() noexcept override         { feedFade.snapTo (false); }
    void setWetOnly (bool only) noexcept override { voice = only ? 0.0f : 1.0f; }
    bool addsToVoice() const noexcept override    { return true; }
    void process (AudioBlock& block) noexcept override;

    /// Any thread. Beats per minute of the song.
    void setTempo (double bpm) noexcept { if (bpm >= 20.0 && bpm <= 999.0) tempo.store (static_cast<float> (bpm), std::memory_order_relaxed); }
    double seconds() const noexcept; ///< Between two repeats, at the current settings and tempo.

private:
    int wantedLength() const noexcept { return std::clamp (static_cast<int> (std::lround (seconds() * rate)), 1, mask - kControlInterval); }
    void updateFilters() noexcept;

    double rate = 48000.0;
    std::atomic<float> tempo { 120.0f };
    std::array<std::vector<float>, kMaxChannels> lines;
    int mask = 0, position = 0;
    int length = 1, previousLength = 1; ///< A new time fades in. Nothing changes pitch.
    SmoothFade lengthFade, feedFade;
    ControlSmoother wetGlide, feedbackGlide, crossGlide;
    std::array<std::array<SvfState, 2>, kMaxChannels> toneState;
    SvfCoeffs lowCutFilter, highCutFilter;
    float shownLowCut = -1.0f, shownHighCut = -1.0f;
    float voice = 1.0f, envelope = 0.0f, duckGain = 1.0f, attackCoeff = 0.0f, releaseCoeff = 0.0f, duckCoeff = 0.0f;
};

} // namespace bgvl
