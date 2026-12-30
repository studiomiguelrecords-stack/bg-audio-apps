#pragma once

#include "../DSP/Smoothing.h"

namespace bgvl
{

/// A processor that is not part of this plugin, such as a hosted VST3.
///
/// The engine knows nothing about plugin formats. It hands over longer runs of
/// audio than its own modules get, because other makers' plugins are built for
/// ordinary host buffers.
class ExternalProcessor
{
public:
    static constexpr int kMaxLatency = 65536; ///< Longer latencies are reported as this.

    virtual ~ExternalProcessor() = default;

    /// Any thread.
    virtual int latencySamples() const noexcept = 0;

    /// Audio thread. In place, one or two channels, at most kMaxSegment samples.
    virtual void process (float* const* channels, int numChannels, int numSamples) noexcept = 0;

    /// The unprocessed signal, kept in step for switching on and off.
    DelayLine dryLine;
};

/// Longest run handed to an external processor at once.
inline constexpr int kMaxSegment = 512;

} // namespace bgvl
