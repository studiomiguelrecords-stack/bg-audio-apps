#pragma once

#include "Chain.h"

namespace bgvl::master
{

/// A whole song in memory. Always stereo.
struct Song
{
    double rate = 48000.0;
    std::array<std::vector<float>, 2> channels;

    std::size_t length() const noexcept { return channels[0].size(); }
    double seconds() const noexcept     { return static_cast<double> (length()) / rate; }
};

/// What the finished master measures from its first sample to its last.
struct Report
{
    float inputLoudness = 0.0f;   ///< LUFS, before anything was done.
    float inputPeak = 0.0f;       ///< dBFS, before anything was done.
    float loudness = 0.0f;        ///< LUFS
    float truePeak = 0.0f;        ///< dBTP
    float range = 0.0f;           ///< LU
    float highestShortTerm = 0.0f;
    float highestReduction = 0.0f; ///< dB, at the loudest peak.
    float lost = 0.0f;             ///< LU that the limiter took. How hard the song is being pushed.
    bool  reached = false;         ///< Within 0.1 LU of the target.
};

/// Hears a whole song and finds the two levels that nobody should have to
/// guess: the trim that brings the mix to where the tools expect it, and the
/// push that lands the finished master on its target.
///
/// It runs the very code that plays the song, so the result is what will be
/// heard, limiting included. Blocks for a few seconds. Never on the audio thread.
class Mastering
{
public:
    static constexpr float kWorkingLoudness = -18.0f; ///< LUFS that the styles are made for.

    std::atomic<bool>  cancel { false };
    std::atomic<float> progress { 0.0f };

    /// Changes trim and push in `values` (as in Chain::values()). False when
    /// cancelled or when the song is too short or too quiet to have a loudness.
    /// `result` receives the finished master, if it is wanted.
    bool solve (const Song&, std::vector<float>& values, Report&, Song* result = nullptr);

    /// Runs the song through the chain. The result has the length and timing of the original.
    bool render (const Song&, const std::vector<float>& values, Song& result);

    static int indexOf (int stage, int parameter); ///< Position in Chain::values().

private:
    bool measure (const Song&, LoudnessMeter&) const;
    bool runUpToLimiter (const Song&, const std::vector<float>& values, Song& result, std::vector<float>& peaks);
};

} // namespace bgvl::master
