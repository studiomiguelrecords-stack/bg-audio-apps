#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Oversampler.h"
#include "../DSP/Smoothing.h"
#include "../Modules/Module.h"

namespace bgvl::master
{

/// Which part of the song a stage works on. Every stage that has this choice
/// ends its parameters with `route` and `mix`. The chain does the work, so the
/// stages themselves know nothing about it.
enum class Route { stereo, mid, side };

/// Five broad strokes for a whole song. Flat settings leave it untouched.
class ToneEq final : public Module
{
public:
    enum Param { on, lowCut, lowGain, lowFreq, bodyGain, bodyFreq, presenceGain, presenceFreq, airGain, airFreq, route, mix, numParams };
    static constexpr int kBands = 5;

    ToneEq();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

    /// Response in dB, from the same filters the audio runs through.
    double responseDb (double hz) const noexcept;

private:
    using Settings = std::array<float, numParams>;
    Settings current() const noexcept;
    static BiquadCoeffs design (const Settings&, int band, double sampleRate) noexcept;

    double rate = 48000.0;
    std::array<GlidingFilter, kBands> filters;
    std::array<bool, kBands> active {}; ///< Bands that have never been anything but flat are skipped.
    Settings used {};
};

/// Gentle stereo bus compressor. Both sides always move together, so the image
/// stays put. `amount` scales how far it goes, which is not a dry/wet blend.
class Glue final : public Module
{
public:
    enum Param { on, threshold, ratio, attack, release, lowCut, amount, route, mix, numParams };

    Glue();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

private:
    void updateTargets() noexcept;

    double rate = 48000.0;
    SvfCoeffs detectorCoeffs;
    std::array<SvfState, kMaxChannels> detectorState;
    ControlSmoother amountGlide;
    double energy = 0.0;
    float energyCoeff = 0.0f, attackCoeff = 0.0f, releaseCoeff = 0.0f, slowUp = 0.0f, slowDown = 0.0f;
    float envelope = 0.0f, slow = 0.0f, thresholdDb = 0.0f, slope = 0.0f;
    std::array<float, 3> designed { -1.0f, -1.0f, -1.0f };
};

/// Harmonics of tape (rounder peaks) or tube (fuller, with even harmonics).
/// Only what it adds is oversampled and mixed in, so zero is a plain delay.
class Warmth final : public Module
{
public:
    enum Param { on, amount, character, route, mix, numParams };

    Warmth();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    int  latencySamples (Quality) const noexcept override { return oversampler.latencySamples(); }
    void process (AudioBlock& block) noexcept override;

private:
    double rate = 48000.0;
    Oversampler oversampler;
    DelayLine delay;
    ControlSmoother amountGlide, tubeGlide;
    std::array<float, kMaxChannels> blockerIn {}, blockerOut {};
    float blockerCoeff = 0.0f;
    bool running = false;
};

/// Stereo width, with everything below `mono_below` brought to the middle.
class Width final : public Module
{
public:
    enum Param { on, width, monoBelow, numParams };

    Width();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

private:
    SvfCoeffs coeffs() const noexcept;
    double rate = 48000.0;
    ControlSmoother sideGlide;
    GlidingFilter filter;
    float usedHz = -1.0f;
};

} // namespace bgvl::master
