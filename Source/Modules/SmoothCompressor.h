#pragma once

#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// The calm partner of the FET compressor: evens out a performance without
/// being heard. Zero latency, no added harmonics.
///
/// Opto: lets half of the reduction go quickly and holds on to the rest, the
/// longer it has been working. Attack and release follow the voice.
/// Clean: averages the level and does exactly what attack and release say.
class SmoothCompressor final : public Module
{
public:
    enum Param { on, mode, threshold, ratio, attack, release, mix, makeup, numParams };
    enum Mode { opto, clean };

    SmoothCompressor();
    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

    static float staticReductionDb (float levelDb, float thresholdDb, float ratio) noexcept;

private:
    double rate = 48000.0;
    ControlSmoother mixGlide, makeupGlide;
    float power = 0.0f, quick = 0.0f, lasting = 0.0f, memory = 0.0f;
    float powerCoeff = 0.0f, attackCoeff = 0.0f, releaseCoeff = 0.0f, optoAttack = 0.0f, optoQuick = 0.0f, optoLasting = 0.0f, memoryUp = 0.0f, memoryDown = 0.0f;
};

} // namespace bgvl
