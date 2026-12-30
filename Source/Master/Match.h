#pragma once

#include "Mastering.h"

#include <optional>

namespace bgvl::master
{

/// How the energy of a song is spread from bass to treble: thirds of an octave
/// from 31.5 Hz to 16 kHz, in dB. Quiet parts do not count.
struct Balance
{
    static constexpr int kBands = 28;
    static double centre (int band) noexcept; ///< Hz
    std::array<float, kBands> dB {};
};

/// Empty when cancelled, or when there is nothing to hear.
std::optional<Balance> listenToBalance (const Song&, const std::atomic<bool>& cancel);

/// How far two songs are apart in tone alone, in dB. How loud they are does not matter.
double distanceBetween (const Balance&, const Balance&) noexcept;

/// Gains of the four tone controls (low, body, presence, air) that bring `from`
/// as close to `to` as broad strokes can. Never more than `most` dB each.
std::array<float, 4> toneToMatch (const Balance& from, const Balance& to, float most = 6.0f);

} // namespace bgvl::master
