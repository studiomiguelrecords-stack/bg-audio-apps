#include "Oversampler.h"

namespace bgvl
{
namespace
{
    constexpr double kRejectionDb = 90.0;

    double besselI0 (double x) noexcept
    {
        double sum = 1.0, term = 1.0;
        for (int n = 1; n < 60; ++n)
        {
            term *= (x * x) / (4.0 * n * n);
            sum += term;
            if (term < 1.0e-14 * sum) break;
        }
        return sum;
    }

    float dot (const float* a, const float* b, int n) noexcept
    {
#if BGVL_HAS_SSE
        __m128 sum = _mm_setzero_ps();
        int i = 0;
        for (; i + 4 <= n; i += 4)
            sum = _mm_add_ps (sum, _mm_mul_ps (_mm_loadu_ps (a + i), _mm_loadu_ps (b + i)));

        alignas (16) float lanes[4];
        _mm_store_ps (lanes, sum);
        float total = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);
        for (; i < n; ++i) total += a[i] * b[i];
        return total;
#else
        float total = 0.0f;
        for (int i = 0; i < n; ++i) total += a[i] * b[i];
        return total;
#endif
    }

    /// Newest sample first and always contiguous: history[pos + i] is i samples old.
    void push (std::vector<float>& history, int pos, int length, float x) noexcept
    {
        history[static_cast<std::size_t> (pos)] = x;
        history[static_cast<std::size_t> (pos + length)] = x;
    }
} // namespace

void HalfbandStage::prepare (double lowRate, double passbandHz)
{
    const double highRate = 2.0 * lowRate;
    const double transition = std::max (0.02, 0.5 - 2.0 * passbandHz / highRate);
    const double wantedLength = 1.0 + (kRejectionDb - 7.95) / (14.36 * transition);

    halfOrder = std::max (1, static_cast<int> (std::ceil ((wantedLength - 3.0) / 4.0)));
    numTaps = 2 * halfOrder + 2;

    const int length = 4 * halfOrder + 3;
    const double centre = 0.5 * (length - 1);
    const double beta = 0.1102 * (kRejectionDb - 8.7);

    std::vector<double> design (static_cast<std::size_t> (numTaps));
    double sum = 0.0;
    for (int i = 0; i < numTaps; ++i)
    {
        const double offset = 2.0 * i - centre; // Always odd.
        const double ratio = offset / (centre + 1.0);
        const double window = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) / besselI0 (beta);
        design[static_cast<std::size_t> (i)] = std::sin (0.5 * std::numbers::pi * offset) / (std::numbers::pi * offset) * window;
        sum += design[static_cast<std::size_t> (i)];
    }

    taps.resize (static_cast<std::size_t> (numTaps));
    for (int i = 0; i < numTaps; ++i)
        taps[static_cast<std::size_t> (i)] = static_cast<float> (design[static_cast<std::size_t> (i)] * 0.5 / sum);

    const auto historySize = static_cast<std::size_t> (2 * numTaps);
    upHistory.assign (historySize, 0.0f);
    downEven.assign (historySize, 0.0f);
    downOdd.assign (historySize, 0.0f);
    upPos = downPos = 0;
}

void HalfbandStage::reset() noexcept
{
    std::fill (upHistory.begin(), upHistory.end(), 0.0f);
    std::fill (downEven.begin(), downEven.end(), 0.0f);
    std::fill (downOdd.begin(), downOdd.end(), 0.0f);
    upPos = downPos = 0;
}

void HalfbandStage::upsample (const float* low, float* high, int numLow) noexcept
{
    for (int n = 0; n < numLow; ++n)
    {
        upPos = (upPos == 0 ? numTaps : upPos) - 1;
        push (upHistory, upPos, numTaps, low[n]);

        const float* const newest = upHistory.data() + upPos;
        high[2 * n]     = 2.0f * dot (taps.data(), newest, numTaps);
        high[2 * n + 1] = newest[halfOrder];
    }
}

void HalfbandStage::downsample (const float* high, float* low, int numLow) noexcept
{
    for (int n = 0; n < numLow; ++n)
    {
        downPos = (downPos == 0 ? numTaps : downPos) - 1;
        push (downEven, downPos, numTaps, high[2 * n]);
        push (downOdd,  downPos, numTaps, high[2 * n + 1]);

        low[n] = dot (taps.data(), downEven.data() + downPos, numTaps)
               + 0.5f * downOdd[static_cast<std::size_t> (downPos + halfOrder + 1)];
    }
}

void Oversampler::prepare (double baseRate)
{
    osFactor = baseRate < 50000.0 ? 4 : (baseRate < 100000.0 ? 2 : 1);
    latency = 0;

    for (std::size_t ch = 0; ch < channels.size(); ++ch)
    {
        auto& c = channels[ch];
        upsampled[ch] = c.high.data();

        if (osFactor >= 2)
        {
            c.first.prepare (baseRate, 20000.0);
            latency = c.first.roundTripDelay();
        }
        if (osFactor == 4)
        {
            c.second.prepare (2.0 * baseRate, 20000.0);
            latency = c.first.roundTripDelay() + (c.second.roundTripDelay() + 1) / 2;
        }
    }
    reset();
}

void Oversampler::reset() noexcept
{
    for (auto& c : channels)
    {
        c.first.reset();
        c.second.reset();
        c.alignment = 0.0f;
        c.mid.fill (0.0f);
        c.high.fill (0.0f);
    }
}

const std::array<float*, kMaxChannels>& Oversampler::upsample (const AudioBlock& block) noexcept
{
    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        auto& c = channels[static_cast<std::size_t> (ch)];
        const float* const in = block.channels[static_cast<std::size_t> (ch)];

        if (osFactor == 1)
            std::copy_n (in, block.numSamples, c.high.data());
        else if (osFactor == 2)
            c.first.upsample (in, c.high.data(), block.numSamples);
        else
        {
            c.first.upsample (in, c.mid.data(), block.numSamples);
            c.second.upsample (c.mid.data(), c.high.data(), 2 * block.numSamples);
        }
    }
    return upsampled;
}

void Oversampler::downsample (AudioBlock& block) noexcept
{
    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        auto& c = channels[static_cast<std::size_t> (ch)];
        float* const out = block.channels[static_cast<std::size_t> (ch)];

        if (osFactor == 1)
            std::copy_n (c.high.data(), block.numSamples, out);
        else if (osFactor == 2)
            c.first.downsample (c.high.data(), out, block.numSamples);
        else
        {
            const int numMid = 2 * block.numSamples;
            c.second.downsample (c.high.data(), c.mid.data(), numMid);

            float held = c.alignment;
            for (int i = 0; i < numMid; ++i)
                std::swap (held, c.mid[static_cast<std::size_t> (i)]);
            c.alignment = held;

            c.first.downsample (c.mid.data(), out, block.numSamples);
        }
    }
}

} // namespace bgvl
