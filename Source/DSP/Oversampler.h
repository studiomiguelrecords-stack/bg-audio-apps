#pragma once

#include "Common.h"

#include <vector>

namespace bgvl
{

/// One channel of a 2x linear-phase halfband stage, upwards and downwards.
/// Half of a halfband filter's taps are zero and the centre tap is 0.5, so each
/// direction costs a single FIR of (length + 1) / 2 taps per low-rate sample.
class HalfbandStage
{
public:
    /// Designs the filter to be flat up to `passbandHz` with roughly 90 dB of
    /// rejection for everything that would alias back below it.
    void prepare (double lowRate, double passbandHz);
    void reset() noexcept;

    /// numLow samples in, 2 * numLow samples out.
    void upsample (const float* low, float* high, int numLow) noexcept;

    /// 2 * numLow samples in, numLow samples out.
    void downsample (const float* high, float* low, int numLow) noexcept;

    /// Round-trip delay in samples at the low rate. Always odd.
    int roundTripDelay() const noexcept { return 2 * halfOrder + 1; }

private:
    int halfOrder = 0;              // k in: length = 4k + 3
    int numTaps = 0;                // 2k + 2 non-zero outer taps
    std::vector<float> taps;        // Outer taps, sum = 0.5
    std::vector<float> upHistory, downEven, downOdd; // Mirrored rings, 2 * numTaps long
    int upPos = 0, downPos = 0;
};

/// 1x, 2x or 4x oversampling for up to two channels, linear phase, with a
/// round-trip latency that is a whole number of samples at the base rate.
class Oversampler
{
public:
    static constexpr int kMaxFactor = 4;
    static constexpr int kMaxUpsampled = kControlInterval * kMaxFactor;

    /// Picks the smallest factor that brings the internal rate to at least 176 kHz.
    void prepare (double baseRate);
    void reset() noexcept;

    int factor() const noexcept         { return osFactor; }
    int latencySamples() const noexcept { return latency; }

    /// Upsamples into the internal buffers and returns them.
    const std::array<float*, kMaxChannels>& upsample (const AudioBlock& block) noexcept;

    /// Downsamples the internal buffers back into `block`.
    void downsample (AudioBlock& block) noexcept;

private:
    struct Channel
    {
        HalfbandStage first, second;
        float alignment = 0.0f; // One sample at 2x, makes the 4x latency an integer.
        std::array<float, kControlInterval * 2> mid {};
        std::array<float, kMaxUpsampled> high {};
    };

    std::array<Channel, kMaxChannels> channels;
    std::array<float*, kMaxChannels> upsampled {};
    int osFactor = 1, latency = 0;
};

} // namespace bgvl
