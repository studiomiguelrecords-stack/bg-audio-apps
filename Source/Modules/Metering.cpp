#include "Metering.h"

namespace bgvl
{

void LevelMeter::measure (const AudioBlock& block) noexcept
{
    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        const auto c = static_cast<std::size_t> (ch);
        float highest = 0.0f, sum = 0.0f;
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float x = block.channels[c][i];
            highest = std::max (highest, std::abs (x));
            sum += x * x;
        }
        peak[c].raise (highest);
        const float share = static_cast<float> (block.numSamples) / static_cast<float> (kControlInterval);
        running[c] += share * coeff * (sum / static_cast<float> (block.numSamples) - running[c]);
        meanSquare[c].store (running[c], std::memory_order_relaxed);
    }
    measurements.store (measurements.load (std::memory_order_relaxed) + 1, std::memory_order_release);
}

} // namespace bgvl
