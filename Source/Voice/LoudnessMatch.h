#pragma once

#include "../DSP/Filters.h"

namespace bgvl
{

/// Learns, while both are running, how much louder the finished sound is than
/// the raw one, so that they can be compared fairly. Audio thread.
class LoudnessMatch
{
public:
    void prepare (double sampleRate) noexcept
    {
        rate = sampleRate;
        low  = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * 80.0 / rate, 0.707));
        high = SvfCoeffs::from (design::highShelf (2.0 * std::numbers::pi * 1700.0 / rate, 0.707, 4.0));
        reset();
    }

    void reset() noexcept
    {
        for (auto& s : sides) s = {};
        weight = 0.0f;
        highest = 0.0f;
    }

    /// The raw sound first, then the finished one of the same length.
    void hearRaw (const AudioBlock& b) noexcept
    {
        const float p = hear (sides[0], b);
        now += std::min (1.0f, static_cast<float> (b.numSamples / (0.05 * rate))) * (p - now);
        float peak = 0.0f;
        for (int ch = 0; ch < b.numChannels; ++ch)
            for (int i = 0; i < b.numSamples; ++i) peak = std::max (peak, std::abs (b.channels[static_cast<std::size_t> (ch)][i]));
        highest = std::max (peak, highest * (1.0f - static_cast<float> (b.numSamples / (20.0 * rate))));
        pending = p;
    }
    void hearFinished (const AudioBlock& b) noexcept
    {
        const float p = hear (sides[1], b);
        if (now < 1.0e-5f) return; // A pause says nothing.
        const float share = static_cast<float> (b.numSamples / (2.0 * rate));
        sides[0].average += share * (pending - sides[0].average);
        sides[1].average += share * (p - sides[1].average);
        weight = std::min (1.0f, weight + share);
    }

    /// For the raw sound. Stays where its peaks fit. 1 until something was heard.
    float gain() const noexcept
    {
        if (weight < 0.1f || sides[0].average <= 0.0f || sides[1].average <= 0.0f) return 1.0f;
        const float g = std::clamp (std::sqrt (sides[1].average / sides[0].average), 0.125f, 8.0f);
        return highest > 0.0f ? std::min (g, std::max (1.0f, 0.97f / highest)) : g;
    }

private:
    struct Side { std::array<SvfState, kMaxChannels> a, b; float average = 0.0f; };

    /// Mean power, weighted like the ear.
    float hear (Side& s, const AudioBlock& block) noexcept
    {
        double sum = 0.0;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            for (int i = 0; i < block.numSamples; ++i)
            {
                const double y = s.b[c].process (s.a[c].process (block.channels[c][i], low), high);
                sum += y * y;
            }
        }
        return static_cast<float> (sum / std::max (1, block.numSamples * block.numChannels));
    }

    double rate = 48000.0;
    SvfCoeffs low, high;
    std::array<Side, 2> sides;
    float now = 0.0f, pending = 0.0f, weight = 0.0f, highest = 0.0f;
};

} // namespace bgvl
