#pragma once

#include "../Modules/Stages.h"
#include "Limiter.h"
#include "Tools.h"

namespace bgvl::master
{

enum StageId { inputStage, toneStage, glueStage, warmthStage, widthStage, loudnessStage, numStages };

/// The stages between input and loudness, in the order in which they are heard.
inline constexpr int kFreeStages = 4;
using Order = std::array<int, kFreeStages>;
inline constexpr Order kUsualOrder { toneStage, glueStage, warmthStage, widthStage };

/// Input first, loudness last, and the four stages between them in any order.
/// Tone, glue and warmth can work on the middle or the sides alone, and beside
/// the untouched sound. The latency is always the same. Used by the plugin and
/// by the measuring, so both give the same sound.
class Chain
{
public:
    Chain();

    static const char* id (int stage) noexcept;   ///< Permanent, used in saved projects.
    static const char* name (int stage) noexcept;

    Module& operator[] (int stage) noexcept             { return *stages[static_cast<std::size_t> (stage)]; }
    const Module& operator[] (int stage) const noexcept { return *stages[static_cast<std::size_t> (stage)]; }
    const ToneEq& tone() const noexcept                 { return toneEq; }

    std::vector<float> values() const;               ///< Every parameter of every stage, then the order as one number.
    void setValues (const std::vector<float>&) noexcept;

    Order order() const noexcept { return orderAt (wantedOrder.load (std::memory_order_relaxed)); }
    void  setOrder (const Order&) noexcept;          ///< Any thread. Heard without a click. Anything but a real order is ignored.
    static bool hasRoute (int stage) noexcept { return stage == toneStage || stage == glueStage || stage == warmthStage; }
    static int routeIndex (int stage) noexcept { return stage == toneStage ? static_cast<int> (ToneEq::route) : stage == glueStage ? static_cast<int> (Glue::route) : static_cast<int> (Warmth::route); }
    static int mixIndex (int stage) noexcept   { return routeIndex (stage) + 1; }

    void prepare (double sampleRate);                ///< Allocates.
    void restart() noexcept { startFresh.store (true, std::memory_order_release); } ///< Any thread.
    int  latencySamples() const noexcept { return latency; }
    int  latencyBeforeLimiter() const noexcept { return stages[warmthStage]->latencySamples (Quality::mix); }

    /// In place, any block size.
    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /// Without meters and bypass, for measuring a whole song at once.
    void processUpToLimiter (float* const* channels, int numChannels, int numSamples) noexcept;

    std::atomic<float> bypass { 0.0f };      ///< The untouched input, in time with the master.
    std::atomic<bool>  hearOriginal { false };
    std::atomic<float> originalGain { 1.0f }; ///< Brings the original to the loudness of the master.

    LoudnessMeter inputLoudness, outputLoudness; ///< The output is measured even while the original is heard.
    std::array<MeterTrack, numStages> tracks;

private:
    InputStage input;
    ToneEq toneEq;
    Glue glue;
    Warmth warmth;
    Width width;
    Limiter limiter;
    std::array<Module*, numStages> stages { &input, &toneEq, &glue, &warmth, &width, &limiter };

    /// The order and the routes, which can only change where nobody hears them.
    struct Path
    {
        int order = 0;
        std::array<int, numStages> route {};
        bool operator== (const Path&) const = default;
    };
    static Order orderAt (int number) noexcept;
    Path wantedPath() const noexcept;
    void reset() noexcept;
    void processPath (AudioBlock&, bool withMeters) noexcept; ///< The four stages.
    void processStage (int stage, AudioBlock&) noexcept;
    void meter (int stage, const AudioBlock&) noexcept;

    std::atomic<int> wantedOrder { 0 };
    Path path;                         ///< What is heard now.
    DelayLine besidePath, besideWarmth;
    SmoothFade pathFade;               ///< Around a change of path the trimmed input is heard for a moment.
    std::array<ControlSmoother, numStages> mixes;
    int settling = 0;                  ///< Control periods until a new path may be heard.
    DelayLine dryLine;
    SmoothFade wetFade;
    ControlSmoother dryGain;
    double rate = 48000.0;
    int latency = 0, controlPhase = 0;
    std::atomic<bool> startFresh { true };
};

} // namespace bgvl::master
