#pragma once

#include "../DSP/Common.h"

namespace bgvl
{

/// Highest value since it was last taken.
class PeakMeter
{
public:
    void raise (float v) noexcept
    {
        if (v > value.load (std::memory_order_relaxed))
            value.store (v, std::memory_order_relaxed);
    }
    float take() noexcept { return value.exchange (0.0f, std::memory_order_relaxed); }

private:
    std::atomic<float> value { 0.0f };
};

/// Peak and RMS of a signal, per channel, for the interface.
struct LevelMeter
{
    std::array<PeakMeter, kMaxChannels> peak;
    std::array<std::atomic<float>, kMaxChannels> meanSquare {};
    std::atomic<std::uint32_t> measurements { 0 }; ///< Moves on whenever audio has been measured.

    void prepare (double sampleRate) noexcept { coeff = onePoleCoeff (0.150, sampleRate / kControlInterval); }
    void measure (const AudioBlock& block) noexcept;

private:
    std::array<float, kMaxChannels> running {};
    float coeff = 0.0f;
};

/// What a module heard and took away, cut into equal steps of time.
///
/// The audio thread writes it in step with the audio, so the picture depends
/// neither on the host's buffer size nor on when the interface gets to draw.
class MeterTrack
{
public:
    struct Step
    {
        float detector    = 0.0f; ///< Linear value that the threshold is compared with.
        float reductionDb = 0.0f; ///< Positive dB.
    };

    static constexpr double kStepSeconds = 0.010; ///< Within 2 % at every sample rate.

    void prepare (double sampleRate) noexcept
    {
        ticksPerStep = std::max (1, static_cast<int> (std::lround (kStepSeconds * sampleRate / kControlInterval)));
        ticksLeft = ticksPerStep;
    }

    /// Audio thread, at every control tick. True when a step is complete.
    bool tick() noexcept
    {
        if (--ticksLeft > 0) return false;
        ticksLeft = ticksPerStep;
        return true;
    }

    /// Audio thread.
    void write (Step s) noexcept
    {
        const auto n = count.load (std::memory_order_relaxed);
        detector [n % kSize].store (s.detector,    std::memory_order_relaxed);
        reduction[n % kSize].store (s.reductionDb, std::memory_order_relaxed);
        count.store (n + 1, std::memory_order_release);
    }

    /// Any thread. Steps stay readable for about 2.5 seconds.
    std::uint32_t written() const noexcept { return count.load (std::memory_order_acquire); }
    Step operator[] (std::uint32_t n) const noexcept
    {
        return { detector[n % kSize].load (std::memory_order_relaxed), reduction[n % kSize].load (std::memory_order_relaxed) };
    }

private:
    static constexpr std::uint32_t kSize = 256;

    std::array<std::atomic<float>, kSize> detector {}, reduction {};
    std::atomic<std::uint32_t> count { 0 };
    int ticksPerStep = 1, ticksLeft = 1;
};

/// Plays a MeterTrack back at a steady pace, one frame at a time.
///
/// Hosts hand over audio in lumps, some of them 200 ms long. The reader falls
/// behind just far enough to hide that, and a frame without news is not silence.
class MeterReader
{
public:
    static constexpr double kPatienceSeconds = 0.3; ///< Without audio for longer, readings return to zero.

    /// Calls `show` with every step that is due in this frame, oldest first.
    template <typename Show>
    void advance (const MeterTrack& track, double frameSeconds, Show&& show)
    {
        const auto written = track.written();
        if (written - next > kMaxBacklog) next = written - kMaxBacklog;

        due += frameSeconds / MeterTrack::kStepSeconds;
        MeterTrack::Step highest;
        bool any = false;
        for (; due >= 1.0 && next != written; due -= 1.0, ++next)
        {
            const auto step = track[next];
            highest.detector    = std::max (highest.detector, step.detector);
            highest.reductionDb = std::max (highest.reductionDb, step.reductionDb);
            any = true;
            show (step);
        }
        due = std::min (due, 1.0); // Nothing left to show. The next step is due as soon as it exists.

        waited = any ? 0.0 : waited + frameSeconds;
        if (any)                             latest = highest;
        else if (waited > kPatienceSeconds) latest = {};
    }

    /// Highest values of the last frame that had any.
    const MeterTrack::Step& now() const noexcept { return latest; }

private:
    static constexpr std::uint32_t kMaxBacklog = 30;

    std::uint32_t next = 0;
    double due = 0.0, waited = 0.0;
    MeterTrack::Step latest;
};

} // namespace bgvl
