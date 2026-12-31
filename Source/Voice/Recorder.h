#pragma once

#include "../DSP/Common.h"

#include <thread>
#include <vector>

namespace bgvl
{

/// Keeps what is heard, in mono, for a look at it later. Leaves out long
/// silence, so a short memory lasts for a whole song.
class Recorder
{
public:
    // --- One thread besides the audio thread ---------------------------------

    /// Allocates before the audio thread is let in.
    void start (double sampleRate, double seconds)
    {
        stop();
        rate = sampleRate;
        audio.resize (static_cast<std::size_t> (seconds * sampleRate));
        count.store (0, std::memory_order_relaxed);
        loud.store (0, std::memory_order_relaxed);
        quietFor = 1 << 30;
        active.store (true, std::memory_order_release);
    }

    /// After this the audio thread is certainly out.
    void stop() noexcept
    {
        active.store (false);
        while (inside.load()) std::this_thread::yield();
    }

    bool isActive() const noexcept { return active.load (std::memory_order_relaxed); }
    double seconds() const noexcept { return rate > 0.0 ? static_cast<double> (loud.load (std::memory_order_relaxed)) / rate : 0.0; } ///< Of sound, without the pauses.
    double sampleRate() const noexcept { return rate; }

    /// Hands over the recording and gives the memory back.
    std::vector<float> take()
    {
        stop();
        audio.resize (count.exchange (0, std::memory_order_relaxed));
        loud.store (0, std::memory_order_relaxed);
        return std::move (audio);
    }

    // --- Audio thread --------------------------------------------------------

    void write (const float* left, const float* right, int length) noexcept
    {
        if (! active.load (std::memory_order_relaxed)) return;
        inside.store (true);
        if (active.load())
        {
            float peak = 0.0f;
            for (int i = 0; i < length; ++i) peak = std::max (peak, std::abs (left[i] + right[i]));
            const bool sounds = 0.5f * peak > 0.0018f; // -55 dBFS.
            quietFor = sounds ? 0 : std::min (1 << 30, quietFor + length);
            const auto at = count.load (std::memory_order_relaxed);
            if (static_cast<double> (quietFor) < 0.6 * rate && at + static_cast<std::size_t> (length) <= audio.size())
            {
                for (int i = 0; i < length; ++i) audio[at + static_cast<std::size_t> (i)] = 0.5f * (left[i] + right[i]);
                count.store (at + static_cast<std::size_t> (length), std::memory_order_release);
                if (sounds) loud.store (loud.load (std::memory_order_relaxed) + length, std::memory_order_relaxed);
            }
        }
        inside.store (false);
    }

private:
    std::vector<float> audio;
    double rate = 0.0;
    std::atomic<std::size_t> count { 0 };
    std::atomic<long long> loud { 0 };
    int quietFor = 0;
    std::atomic<bool> active { false }, inside { false };
};

} // namespace bgvl
