#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Oversampler.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Fast peak compressor inspired by the published behaviour of FET limiters.
///
/// - Attack from tens of microseconds, detected on the rectified waveform, so
///   very fast settings add the grit this kind of unit is known for.
/// - The knee tightens as the ratio rises.
/// - Release is programme dependent: isolated peaks recover at the set time,
///   while sustained compression leaves a slower tail that prevents pumping.
/// - Drive adds even and odd harmonics after the gain cell, more so while it is
///   compressing. At zero the path is strictly linear.
///
/// In Mix quality detection, gain and drive all run oversampled.
class FetCompressor final : public Module
{
public:
    enum Param { on, threshold, ratio, attack, release, drive, makeup, detectorLowCut, numParams };

    static constexpr std::array<float, 4> kRatios { 4.0f, 8.0f, 12.0f, 20.0f };

    FetCompressor();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void setQuality (Quality) noexcept override;
    int  latencySamples (Quality q) const noexcept override { return q == Quality::mix ? oversampler.latencySamples() : 0; }
    void process (AudioBlock& block) noexcept override;

    /// Static gain reduction in dB for a steady level, from the same code the audio uses.
    static float staticReductionDb (float levelDb, float thresholdDb, int ratioIndex) noexcept;

private:
    void updateRates() noexcept;
    void updateTargets() noexcept;
    float colour (float x, std::size_t channel) noexcept;

    double rate = 48000.0, innerRate = 48000.0;
    Quality quality = Quality::live;
    Oversampler oversampler;

    // Detector.
    SvfCoeffs detectorCoeffs;
    std::array<SvfState, kMaxChannels> detectorState;
    float detectorHz = -1.0f;
    bool  detectorFiltered = false;

    // Envelope, in dB of gain reduction.
    float fast = 0.0f, slow = 0.0f, demand = 0.0f;
    float attackCoeff = 1.0f, releaseCoeff = 0.0f, slowUpCoeff = 0.0f, slowDownCoeff = 0.0f, demandDecay = 0.0f;
    float attackMs = -1.0f, releaseMs = -1.0f;
    float thresholdDb = 0.0f;
    int   ratioIndex = 0;

    // Harmonic colour.
    ControlSmoother driveGlide, makeupGlide;
    float driveGain = 0.0f, bias = 0.0f, biasOffset = 0.0f, biasSlope = 1.0f, levelMatch = 1.0f;
    std::array<float, kMaxChannels> blockerIn {}, blockerOut {};
    float blockerCoeff = 0.0f;
};

} // namespace bgvl
