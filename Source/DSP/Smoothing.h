#pragma once

#include "Common.h"

#include <memory>

namespace bgvl
{

/// Smooths a parameter at control rate and interpolates linearly per sample.
/// Call tick() at every control boundary, then next() once per sample.
class ControlSmoother
{
public:
    void prepare (double sampleRate, double timeConstantSeconds = 0.008) noexcept
    {
        coeff = onePoleCoeff (timeConstantSeconds, sampleRate / kControlInterval);
    }

    void snapTo (float newValue) noexcept
    {
        value = end = newValue;
        step = 0.0f;
    }

    void tick (float target) noexcept
    {
        value = end;
        const float distance = target - end;
        end = std::abs (distance) <= 1.0e-6f * std::max (1.0f, std::abs (target)) ? target
                                                                                  : end + coeff * distance;
        step = (end - value) / static_cast<float> (kControlInterval);
    }

    float next() noexcept
    {
        const float current = value;
        value += step;
        return current;
    }

    bool  isMoving() const noexcept { return step != 0.0f; }
    float current() const noexcept  { return value; }

private:
    float coeff = 1.0f, value = 0.0f, end = 0.0f, step = 0.0f;
};

/// Moves between 0 and 1 along an S-curve and lands exactly on the end points,
/// so a finished fade can be skipped without leaving a trace.
///
/// A fade that has started always runs to its end before it turns around.
/// Reversing half-way would put a kink in the gain curve, and a kink is a tick.
class SmoothFade
{
public:
    void prepare (double sampleRate, double seconds) noexcept
    {
        increment = static_cast<float> (1.0 / std::max (1.0, seconds * sampleRate));
    }

    void snapTo (bool in) noexcept    { goal = heading = position = in ? 1.0f : 0.0f; }
    void setTarget (bool in) noexcept { goal = in ? 1.0f : 0.0f; }

    float next() noexcept
    {
        if (position == heading) heading = goal;
        if (position < heading)      position = std::min (heading, position + increment);
        else if (position > heading) position = std::max (heading, position - increment);
        return position * position * (3.0f - 2.0f * position);
    }

    bool isFullyIn() const noexcept  { return position >= 1.0f && goal >= 1.0f; }
    bool isFullyOut() const noexcept { return position <= 0.0f && goal <= 0.0f; }

private:
    float position = 0.0f, heading = 0.0f, goal = 0.0f, increment = 1.0f;
};

/// Blends from `a` to `b`. Exact at both ends, whatever the rounding.
inline float crossfade (float a, float b, float mix) noexcept
{
    return mix >= 1.0f ? b : a + mix * (b - a);
}

/// Integer delay for up to two channels. Storage is allocated in prepare().
class DelayLine
{
public:
    void prepare (int maxDelaySamples);
    void reset() noexcept;

    /// Writes `input` and reads it back `delay` samples later. In-place safe.
    /// A delay of zero copies the samples bit for bit.
    void process (const AudioBlock& input, const std::array<float*, kMaxChannels>& output, int delay) noexcept;

    /// Writes a block without reading, so that history stays current.
    void write (const AudioBlock& input) noexcept;

    /// Reads the most recently written block as it was `delay` samples ago.
    void read (const std::array<float*, kMaxChannels>& output, int numChannels, int numSamples, int delay) const noexcept;

    int capacity() const noexcept { return maxDelay; }

private:
    std::array<std::unique_ptr<float[]>, kMaxChannels> data;
    int size = 0, mask = 0, maxDelay = 0, writeIndex = 0;
};

} // namespace bgvl
