#pragma once

#include "../DSP/Common.h"

#include <vector>

namespace bgvl::master
{

/// Finds the peaks between the samples by interpolating to at least 192 kHz,
/// as ITU-R BS.1770 asks (here finer: 352 kHz and up).
class PeakInterpolator
{
public:
    static constexpr int kTaps = 64, kDelay = kTaps / 2;

    void prepare (double sampleRate);
    void reset() noexcept;

    /// Highest absolute value from the sample that is kDelay old up to the one after it.
    float push (float x) noexcept;

private:
    int phases = 7, position = 0;
    std::vector<float> taps;                       // One row of kTaps for every point between two samples.
    std::array<float, 2 * kTaps> history {};       // Mirrored ring, newest first.
};

/// Loudness after EBU R 128: ITU-R BS.1770 with gating, EBU Tech 3341 for the
/// momentary (0.4 s) and short-term (3 s) windows, EBU Tech 3342 for the range.
///
/// process() neither allocates nor waits. Readings may be taken by any thread.
class LoudnessMeter
{
public:
    static constexpr float kNothing = -200.0f; ///< Shown until there is enough audio.

    /// Without true peak, which is most of the work, it reads the highest sample instead.
    void prepare (double sampleRate, bool withTruePeak = true);
    void reset() noexcept;
    void requestReset() noexcept { resetWanted.store (true, std::memory_order_relaxed); } ///< Any thread.
    void process (const AudioBlock& block) noexcept;

    std::atomic<float> momentary { kNothing }, shortTerm { kNothing }, integrated { kNothing };
    std::atomic<float> range { 0.0f }, highestMomentary { kNothing }, highestShortTerm { kNothing };
    std::atomic<float> truePeak { kSilenceDb }; ///< dBTP
    std::atomic<float> seconds { 0.0f };        ///< Measured so far.

private:
    struct Biquad { double b0, b1, b2, a1, a2; };
    struct State  { double x1 = 0, x2 = 0, y1 = 0, y2 = 0; };
    static double run (double x, const Biquad&, State&) noexcept;

    void finishSlice() noexcept;
    double meanOfLast (int numSlices) const noexcept;
    void updateIntegrated() noexcept;
    void updateRange() noexcept;

    static constexpr int kSlicesPerSecond = 100, kMomentary = 40, kShortTerm = 300;
    static constexpr float kLowest = -70.0f, kHighest = 10.0f;
    static constexpr int kBinsPerLu = 50, kBins = 80 * kBinsPerLu;
    static int binFor (double loudness) noexcept;

    double rate = 48000.0;
    Biquad shelf {}, highPass {};
    std::array<State, kMaxChannels> shelfState, highPassState;

    std::array<double, kShortTerm> slices {}; // Mean square of the last 3 s, in steps of 10 ms.
    std::int64_t numSlices = 0, samplesSeen = 0, sliceEnd = 0, sliceStart = 0;
    double sum = 0.0;

    // Every gating block since the start, sorted by loudness. The energies are
    // kept as well, so the bins cost no accuracy except at the edge of the gate.
    std::vector<std::uint32_t> blockCount, rangeCount;
    std::vector<double> blockEnergy, rangeEnergy;

    bool measurePeak = true;
    std::array<PeakInterpolator, kMaxChannels> interpolators;
    float highestPeak = 0.0f;
    std::atomic<bool> resetWanted { false };
};

} // namespace bgvl::master
