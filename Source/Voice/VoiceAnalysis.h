#pragma once

#include "../DSP/Common.h"

#include <optional>
#include <span>
#include <vector>

namespace bgvl::voice
{

/// What stands out in a voice, measured. Plain rules, no guessing: a value is
/// only there when it was heard clearly enough.
struct Report
{
    bool  heard = false;     ///< Enough voice to say anything.
    float seconds = 0.0f;    ///< Of singing or rapping.
    float peakDb = 0.0f;     ///< The loudest words, without a single pop deciding it.

    std::optional<float> noiseDb; ///< The room between the words, dBFS RMS.

    struct Bump { float freq = 0.0f, over = 0.0f, gain = 0.0f, q = 1.4f; }; ///< `over`: dB above what a balanced voice has there. `gain`: the cut proposed.
    bool  toneHeard = false;      ///< Enough of it, on enough different notes, to judge the tone.
    std::vector<Bump> bumps;      ///< 180 Hz to 1.8 kHz, the worst first, three at most.

    float harshFreq = 0.0f, harshOver = 0.0f; ///< The worst place above that. Zero: nothing.
    float smooth = 0.0f;                      ///< Amount of Smooth proposed for it, 0 to 100.

    std::optional<float> essFreq; ///< Where the "s" of this voice begins, Hz.
    float essLevelDb = 0.0f;      ///< How loud an "s" is against the loud vowels.
};

/// Takes a fraction of a second. Never on the audio thread.
Report analyse (std::span<const float> mono, double sampleRate);

} // namespace bgvl::voice
