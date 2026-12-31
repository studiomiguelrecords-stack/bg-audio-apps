#pragma once

#include "Recording.h"

#include <atomic>

namespace bgvl::sync
{

/// For every moment of the song, how much later in the recording the sound for it is.
struct Timing
{
    static constexpr double kStep = 0.005;     ///< Seconds between two values.
    static constexpr double kMostShift = 0.35; ///< Seconds. Further away it is another word.

    std::vector<float> offsets; ///< Seconds.
    int phrases = 0, moved = 0; ///< How many were sung, and how many of them follow the lead.

    double at (double seconds) const noexcept;
};

/// Where a voice has to be read so that it is in time with the lead. Phrases
/// that do not match what the lead sings keep their place. Not for the audio thread.
Timing findTiming (const Recording& lead, const Recording& voice, const std::atomic<bool>& stop);

/// The voice in its new timing. `tightness` 1: all the way, 0: as it was sung.
/// Splices whole periods, so the pitch stays, and copies what needs no change.
Recording render (const Recording& voice, const Timing&, double tightness);

/// The same sound at another sample rate.
Recording resample (const Recording&, double rate);

} // namespace bgvl::sync
