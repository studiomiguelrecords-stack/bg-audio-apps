#pragma once

#include "Filters.h"

#include <vector>

namespace bgvl
{

/// Ring buffer addressed by absolute sample position. Every sample is stored
/// twice, so any run of up to size() samples can be read as one plain array.
class HistoryRing
{
public:
    void prepare (int longestRun);
    void clear() noexcept { std::fill (data.begin(), data.end(), 0.0f); }

    void write (std::int64_t position, float x) noexcept
    {
        const auto i = static_cast<std::size_t> (position & mask);
        data[i] = data[i + static_cast<std::size_t> (mask) + 1] = x;
    }
    const float* from (std::int64_t position) const noexcept { return data.data() + (position & mask); }

private:
    std::vector<float> data;
    std::int64_t mask = 0;
};

float dotProduct (const float* a, const float* b, int n) noexcept;

/// Follows the pitch of one voice, 65 to 1100 Hz, using only past samples.
///
/// Finds the repeat length of the wave by comparing it with itself: coarsely at
/// about 12 kHz, then finely at the full rate. While the voice is pitched it
/// also marks the same point in every single wave, which is what allows the
/// wave to be cut and rejoined without a seam.
class PitchTracker
{
public:
    void prepare (double sampleRate);
    void reset() noexcept;

    /// Feeds one sample. True when a new estimate is ready.
    bool push (float x) noexcept;

    int    hop() const noexcept       { return hopSize; }
    bool   isVoiced() const noexcept  { return voiced; }
    double period() const noexcept    { return periodSamples; } ///< In samples. Valid while voiced.
    std::int64_t now() const noexcept { return count; }         ///< Number of samples pushed so far.

    /// The marked wave position closest below `limit`. Continues the pattern
    /// into the future and past where it has not been measured.
    double markBefore (double limit, double wavePeriod) const noexcept;

private:
    static constexpr int kWindow = 160, kMaxLag = 190, kMinLag = 10, kMarks = 32;

    void estimate() noexcept;
    void placeMarks() noexcept;
    double refine (double coarse, float& quality) const noexcept;

    HistoryRing slow, fast; ///< Low-passed voice at the reduced and the full rate.
    SvfCoeffs filterA, filterB;
    SvfState  stateA, stateB;
    double filterDelay = 0.0;

    int decimation = 4, hopSize = 64, phase = 0, untilHop = 64;
    std::int64_t count = 0, slowCount = 0;

    bool   voiced = false;
    double periodSamples = 200.0, candidate = 0.0;
    std::array<double, kMarks> marks {};
    int    markCount = 0; ///< Total placed since the voice began.
};

} // namespace bgvl
