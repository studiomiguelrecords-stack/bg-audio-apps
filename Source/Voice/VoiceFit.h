#pragma once

#include "../Modules/ParametricEq.h"

namespace bgvl
{

/// What this voice and this microphone need, whatever the style: up to three
/// steady corrections, and Smooth, which turns harsh resonances down only while
/// they stick out. Sits before the chain and is never part of a preset.
///
/// Zero latency. With the default settings the audio passes bit for bit.
class VoiceFit final : public Module
{
public:
    static constexpr int kFixes = 3;
    enum Param { on, freq1, gain1, q1, freq2, gain2, q2, freq3, gain3, q3, smooth, numParams };
    static constexpr int freqParam (int fix) noexcept { return freq1 + 3 * fix; }

    VoiceFit();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

    /// How much Smooth takes away right now where it takes the most, in positive dB.
    float smoothingDb() const noexcept { return shownDb.load (std::memory_order_relaxed); }

private:
    static constexpr int kBands = 10;       ///< A quarter of an octave apart.
    static constexpr double kFirstHz = 1800.0;
    static constexpr float kMostDb = 9.0f;

    struct Band
    {
        SvfCoeffs listen;
        std::array<SvfState, 2> ear; ///< Twice, so that the strong low voice does not leak in.
        GlidingFilter filter;
        double w0 = 0.0;
        float power = 0.0f, reduction = 0.0f, applied = 0.0f;
    };

    void updateSmooth() noexcept;

    ParametricEq eq;
    std::array<Band, kBands> bands;
    double rate = 48000.0;
    int usable = kBands;                    ///< Bands well below Nyquist.
    float powerCoeff = 0.0f, attack = 0.0f, release = 0.0f;
    bool smoothing = false;
    std::atomic<float> shownDb { 0.0f };
};

} // namespace bgvl
