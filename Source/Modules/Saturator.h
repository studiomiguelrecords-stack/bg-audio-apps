#pragma once

#include "../DSP/Oversampler.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Harmonics on purpose, at an unchanged loudness.
///
/// Tape rounds everything off, Tube adds even harmonics, Clip keeps the body
/// clean and bites on the peaks. Oversampled in Mix quality. Blending happens
/// inside, so the dry part never combs against the coloured one.
class Saturator final : public Module
{
public:
    enum Param { on, type, drive, tone, mix, output, numParams };
    enum class Type { tape, tube, clip };

    Saturator();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void setQuality (Quality) noexcept override;
    int  latencySamples (Quality q) const noexcept override { return q == Quality::mix ? oversampler.latencySamples() : 0; }
    void process (AudioBlock& block) noexcept override;

private:
    void updateRates() noexcept;
    void updateTargets() noexcept;
    float shape (float x) const noexcept;

    double rate = 48000.0, innerRate = 48000.0;
    Quality quality = Quality::live;
    Type playing = Type::tape;
    Oversampler oversampler;
    ControlSmoother driveGlide, mixGlide, lowGlide, highGlide, outputGlide;
    SmoothFade typeFade;
    float push = 1.0f, bias = 0.0f, offset = 0.0f, match = 1.0f;
    float blockerCoeff = 0.0f, tiltCoeff = 0.0f;
    std::array<float, kMaxChannels> blockerIn {}, blockerOut {}, tilt {};
};

} // namespace bgvl
