#include "Smoothing.h"

#include <bit>

namespace bgvl
{

void DelayLine::prepare (int maxDelaySamples)
{
    maxDelay = std::max (0, maxDelaySamples);
    size = static_cast<int> (std::bit_ceil (static_cast<unsigned> (maxDelay + kControlInterval + 1)));
    mask = size - 1;

    for (auto& channel : data)
        channel = std::make_unique<float[]> (static_cast<std::size_t> (size));

    writeIndex = 0;
}

void DelayLine::reset() noexcept
{
    for (auto& channel : data)
        if (channel != nullptr)
            std::fill_n (channel.get(), size, 0.0f);

    writeIndex = 0;
}

void DelayLine::write (const AudioBlock& input) noexcept
{
    for (int ch = 0; ch < input.numChannels; ++ch)
    {
        float* const ring = data[static_cast<std::size_t> (ch)].get();
        const float* const in = input.channels[static_cast<std::size_t> (ch)];

        for (int i = 0; i < input.numSamples; ++i)
            ring[(writeIndex + i) & mask] = in[i];
    }

    writeIndex = (writeIndex + input.numSamples) & mask;
}

void DelayLine::read (const std::array<float*, kMaxChannels>& output, int numChannels, int numSamples, int delay) const noexcept
{
    const int start = writeIndex - numSamples - std::clamp (delay, 0, maxDelay);

    for (int ch = 0; ch < numChannels; ++ch)
    {
        const float* const ring = data[static_cast<std::size_t> (ch)].get();
        float* const out = output[static_cast<std::size_t> (ch)];

        for (int i = 0; i < numSamples; ++i)
            out[i] = ring[(start + i) & mask];
    }
}

void DelayLine::process (const AudioBlock& input, const std::array<float*, kMaxChannels>& output, int delay) noexcept
{
    write (input);
    read (output, input.numChannels, input.numSamples, delay);
}

} // namespace bgvl
