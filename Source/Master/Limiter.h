#pragma once

#include "../DSP/Smoothing.h"
#include "../Modules/Module.h"
#include "Loudness.h"

namespace bgvl::master
{

/// Brings the master up to its loudness and keeps every true peak under the
/// ceiling.
///
/// It sees each peak a few milliseconds ahead and turns the level down along a
/// smooth curve that is all the way down when the peak arrives, so nothing is
/// ever clipped. Peaks between the samples count like any other. Where no peak
/// asks for it, the gain is exactly one.
class Limiter final : public Module
{
public:
    /// `target` is the loudness that the measuring aims for. It does not touch the sound.
    enum Param { push, ceiling, release, target, numParams };

    Limiter();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    int  latencySamples (Quality) const noexcept override { return lookahead + PeakInterpolator::kDelay; }
    void process (AudioBlock& block) noexcept override;

    /// The same with the peaks between the samples already known, one for each
    /// sample of the block, as PeakInterpolator gives them before the push.
    void process (AudioBlock& block, const float* peaks) noexcept;

private:
    /// Highest value of the last `length` ones.
    class SlidingMaximum
    {
    public:
        void prepare (int windowLength);
        void reset() noexcept;
        double push (double v) noexcept;
    private:
        struct Item { double value; std::int64_t index; };
        std::vector<Item> items;
        std::int64_t now = 0;
        std::size_t first = 0, count = 0;
        int length = 1;
    };

    /// Moving average. Its inputs are multiples of 1/65536, so the running sum never drifts.
    class Average
    {
    public:
        void prepare (int windowLength);
        void reset() noexcept;
        double push (double v) noexcept;
    private:
        std::vector<double> values;
        std::size_t at = 0;
        double sum = 0.0;
    };

    ControlSmoother pushGlide, ceilingGlide;
    std::array<float, 4> recentPush {}; ///< The interpolated peak lies up to two control periods back.
    std::array<PeakInterpolator, kMaxChannels> interpolators;
    DelayLine delay;
    SlidingMaximum highest;
    Average firstSmoothing, secondSmoothing;
    double rate = 48000.0, fast = 0.0, slow = 0.0, demand = 0.0;
    float  releaseMs = -1.0f;
    double fastRelease = 0.0, slowRelease = 0.0, slowAttack = 0.0, demandDecay = 0.0;
    int lookahead = 0;
};

} // namespace bgvl::master
