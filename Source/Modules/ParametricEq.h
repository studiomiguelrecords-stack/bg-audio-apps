#pragma once

#include "../DSP/Filters.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Most recent mono samples, written by the audio thread and read by the
/// spectrum display. Relaxed atomics: a torn read only smudges one frame.
class ScopeBuffer
{
public:
    static constexpr int kSize = 8192;

    void push (float x) noexcept
    {
        const auto i = writePosition.load (std::memory_order_relaxed);
        samples[i & (kSize - 1)].store (x, std::memory_order_relaxed);
        writePosition.store (i + 1, std::memory_order_release);
    }

    /// Copies the newest `count` samples, oldest first.
    void copyLatest (float* destination, int count) const noexcept
    {
        const auto end = writePosition.load (std::memory_order_acquire);
        for (int i = 0; i < count; ++i)
            destination[i] = samples[(end - static_cast<std::uint32_t> (count - i)) & (kSize - 1)].load (std::memory_order_relaxed);
    }

    /// Changes whenever audio is running.
    std::uint32_t position() const noexcept { return writePosition.load (std::memory_order_relaxed); }

private:
    std::array<std::atomic<float>, kSize> samples {};
    std::atomic<std::uint32_t> writePosition { 0 };
};

/// Eight-band parametric EQ. Any bell or shelf can also react to level.
///
/// A dynamic band starts at its static gain and moves towards
/// `gain + dyn_range` as the level inside the band rises past the threshold.
/// A negative range tames a resonance only when it is loud; a positive range
/// brings it forward. A band that does nothing costs nothing and leaves the
/// signal bit-identical.
class ParametricEq final : public Module
{
public:
    static constexpr int kNumBands = 8;

    enum class BandType { lowCut12, lowCut24, lowShelf, bell, highShelf, highCut12, highCut24, notch };
    enum BandParam { bandOn, type, freq, gain, q, dynRange, dynThreshold, numBandParams };

    static constexpr int onParam = 0;
    static constexpr int bandParam (int band, BandParam p) noexcept { return 1 + band * numBandParams + p; }

    ParametricEq();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock& block) noexcept override;

    /// Settings of one band as the interface or a test sees them.
    struct BandSettings
    {
        BandType type = BandType::bell;
        float freq = 1000.0f, gainDb = 0.0f, q = 0.707f;
    };

    /// Response of a band in dB, from the same design code the audio uses.
    static void   bandResponseDb (const BandSettings& settings, double sampleRate,
                                  std::span<const float> frequenciesHz, std::span<float> responseDb) noexcept;
    static double bandResponseDb (const BandSettings& settings, double frequencyHz, double sampleRate) noexcept;
    static bool   isCut (BandType t) noexcept;
    static bool   usesGain (BandType t) noexcept;

    /// Current dynamic offset of a band, for the display.
    float dynamicOffsetDb (int band) const noexcept { return shownOffset[static_cast<std::size_t> (band)].load (std::memory_order_relaxed); }

    ScopeBuffer inputScope, outputScope;

private:
    struct Band
    {
        std::array<GlidingFilter, 2> stages;
        int   numStages = 1;
        BandSettings live;              // Smoothed settings behind the current coefficients.
        SmoothFade fade;                // Brings the band into and out of the path.
        bool  engaged = false;          // Filter is running, possibly fading.

        // Level detector for dynamic operation.
        SvfCoeffs detector;
        std::array<SvfState, kMaxChannels> detectorState;
        float detectorFreq = -1.0f, detectorQ = -1.0f;
        BandType detectorType = BandType::bell;
        float power = 0.0f, powerCoeff = 0.0f, offsetDb = 0.0f;
        bool  dynamic = false;
    };

    void updateBand (int index) noexcept;
    void redesign (Band& band, float totalGainDb, bool snap) noexcept;
    static int makeStages (const BandSettings&, double sampleRate, std::array<BiquadCoeffs, 2>& stages) noexcept;

    double rate = 48000.0;
    std::array<Band, kNumBands> bands;
    std::array<std::atomic<float>, kNumBands> shownOffset {};
};

} // namespace bgvl
