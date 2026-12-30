#include "Loudness.h"

#include "../DSP/PitchTracker.h"

namespace bgvl::master
{
namespace
{
    double toLoudness (double energy) noexcept { return energy > 1.0e-20 ? -0.691 + 10.0 * std::log10 (energy) : -200.0; }

    double besselI0 (double x) noexcept
    {
        double sum = 1.0, term = 1.0;
        for (int n = 1; n < 60; ++n) { term *= x * x / (4.0 * n * n); sum += term; }
        return sum;
    }
}

// ---------------------------------------------------------- PeakInterpolator

void PeakInterpolator::prepare (double sampleRate)
{
    const int factor = sampleRate < 100000.0 ? 8 : 4;
    phases = factor - 1;
    taps.assign (static_cast<std::size_t> (phases * kTaps), 0.0f);
    for (int p = 0; p < phases; ++p)
    {
        const double shift = static_cast<double> (p + 1) / factor; // How far past the older sample.
        std::array<double, kTaps> row {};
        double total = 0.0;
        for (int i = 0; i < kTaps; ++i)
        {
            const double t = kDelay - i - shift; // Distance from tap i, newest first.
            const double ratio = t / (kDelay + 0.5);
            const double window = besselI0 (5.0 * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) / besselI0 (5.0);
            row[static_cast<std::size_t> (i)] = std::sin (std::numbers::pi * t) / (std::numbers::pi * t) * window;
            total += row[static_cast<std::size_t> (i)];
        }
        for (int i = 0; i < kTaps; ++i)
            taps[static_cast<std::size_t> (p * kTaps + i)] = static_cast<float> (row[static_cast<std::size_t> (i)] / total);
    }
    reset();
}

void PeakInterpolator::reset() noexcept { history.fill (0.0f); position = 0; }

float PeakInterpolator::push (float x) noexcept
{
    position = (position == 0 ? kTaps : position) - 1;
    history[static_cast<std::size_t> (position)] = history[static_cast<std::size_t> (position + kTaps)] = x;
    const float* const newest = history.data() + position;
    float peak = std::max (std::abs (newest[kDelay]), std::abs (newest[kDelay - 1]));
    for (int p = 0; p < phases; ++p)
        peak = std::max (peak, std::abs (dotProduct (taps.data() + p * kTaps, newest, kTaps)));
    return peak;
}

// ------------------------------------------------------------- LoudnessMeter

void LoudnessMeter::prepare (double sampleRate, bool withTruePeak)
{
    rate = sampleRate;
    measurePeak = withTruePeak;

    // The two filters of BS.1770, from their analogue description, so that
    // they are the same at every sample rate and not only at 48 kHz.
    {
        const double k = std::tan (std::numbers::pi * 1681.974450955533 / rate), q = 0.7071752369554196;
        const double high = std::pow (10.0, 3.999843853973347 / 20.0), band = std::pow (high, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        shelf = { (high + band * k / q + k * k) / a0, 2.0 * (k * k - high) / a0, (high - band * k / q + k * k) / a0,
                  2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
    }
    {
        const double k = std::tan (std::numbers::pi * 38.13547087602444 / rate), q = 0.5003270373238773;
        const double a0 = 1.0 + k / q + k * k;
        highPass = { 1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
    }

    blockCount.assign (kBins, 0);
    rangeCount.assign (kBins, 0);
    blockEnergy.assign (kBins, 0.0);
    rangeEnergy.assign (kBins, 0.0);
    for (auto& i : interpolators) i.prepare (rate);
    reset();
}

void LoudnessMeter::reset() noexcept
{
    shelfState = {};
    highPassState = {};
    slices.fill (0.0);
    numSlices = samplesSeen = sliceStart = 0;
    sliceEnd = std::llround (rate / kSlicesPerSecond);
    sum = 0.0;
    std::fill (blockCount.begin(), blockCount.end(), 0u);
    std::fill (rangeCount.begin(), rangeCount.end(), 0u);
    std::fill (blockEnergy.begin(), blockEnergy.end(), 0.0);
    std::fill (rangeEnergy.begin(), rangeEnergy.end(), 0.0);
    for (auto& i : interpolators) i.reset();
    highestPeak = 0.0f;
    for (auto* v : { &momentary, &shortTerm, &integrated, &highestMomentary, &highestShortTerm }) v->store (kNothing);
    range.store (0.0f);
    truePeak.store (kSilenceDb);
    seconds.store (0.0f);
}

double LoudnessMeter::run (double x, const Biquad& c, State& s) noexcept
{
    const double y = c.b0 * x + c.b1 * s.x1 + c.b2 * s.x2 - c.a1 * s.y1 - c.a2 * s.y2;
    s.x2 = s.x1; s.x1 = x;
    s.y2 = s.y1; s.y1 = y;
    return y;
}

void LoudnessMeter::process (const AudioBlock& block) noexcept
{
    if (resetWanted.load (std::memory_order_relaxed) && resetWanted.exchange (false)) reset();

    for (int i = 0; i < block.numSamples; ++i)
    {
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            const double heard = run (run (block.channels[c][i], shelf, shelfState[c]), highPass, highPassState[c]);
            sum += heard * heard;
        }
        if (++samplesSeen == sliceEnd) finishSlice();
    }

    const float before = highestPeak;
    for (int ch = 0; ch < block.numChannels; ++ch)
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float x = block.channels[static_cast<std::size_t> (ch)][i];
            highestPeak = std::max (highestPeak, measurePeak ? interpolators[static_cast<std::size_t> (ch)].push (x) : std::abs (x));
        }
    if (highestPeak != before) truePeak.store (gainToDb (highestPeak), std::memory_order_relaxed);
}

double LoudnessMeter::meanOfLast (int count) const noexcept
{
    double total = 0.0;
    for (int i = 0; i < count; ++i) total += slices[static_cast<std::size_t> ((numSlices - 1 - i) % kShortTerm)];
    return total / count;
}

int LoudnessMeter::binFor (double loudness) noexcept
{
    return std::clamp (static_cast<int> ((loudness - kLowest) * kBinsPerLu), 0, kBins - 1);
}

void LoudnessMeter::finishSlice() noexcept
{
    slices[static_cast<std::size_t> (numSlices % kShortTerm)] = sum / static_cast<double> (sliceEnd - sliceStart);
    sum = 0.0;
    ++numSlices;
    sliceStart = sliceEnd;
    sliceEnd = std::llround (static_cast<double> (numSlices + 1) * rate / kSlicesPerSecond);

    const auto relaxed = std::memory_order_relaxed;
    if (numSlices < kMomentary) return;
    const double m = meanOfLast (kMomentary), loudness = toLoudness (m);
    momentary.store (static_cast<float> (loudness), relaxed);
    highestMomentary.store (std::max (highestMomentary.load (relaxed), static_cast<float> (loudness)), relaxed);

    double s = 0.0, shortLoudness = -200.0;
    if (numSlices >= kShortTerm)
    {
        s = meanOfLast (kShortTerm);
        shortLoudness = toLoudness (s);
        shortTerm.store (static_cast<float> (shortLoudness), relaxed);
        highestShortTerm.store (std::max (highestShortTerm.load (relaxed), static_cast<float> (shortLoudness)), relaxed);
    }

    if (numSlices % 10 != 0) return; // Gating blocks start every 100 ms.
    seconds.store (static_cast<float> (numSlices) / kSlicesPerSecond, relaxed);
    if (loudness > kLowest)
    {
        const auto bin = static_cast<std::size_t> (binFor (loudness));
        ++blockCount[bin];
        blockEnergy[bin] += m;
        updateIntegrated();
    }
    if (shortLoudness > kLowest)
    {
        const auto bin = static_cast<std::size_t> (binFor (shortLoudness));
        ++rangeCount[bin];
        rangeEnergy[bin] += s;
        updateRange();
    }
}

void LoudnessMeter::updateIntegrated() noexcept
{
    const auto meanFrom = [this] (int first)
    {
        double energy = 0.0;
        std::uint64_t count = 0;
        for (auto i = static_cast<std::size_t> (first); i < blockCount.size(); ++i) { energy += blockEnergy[i]; count += blockCount[i]; }
        return count > 0 ? energy / static_cast<double> (count) : 0.0;
    };
    const double gate = toLoudness (meanFrom (0)) - 10.0;
    integrated.store (static_cast<float> (toLoudness (meanFrom (binFor (gate)))), std::memory_order_relaxed);
}

void LoudnessMeter::updateRange() noexcept
{
    double energy = 0.0;
    std::uint64_t count = 0;
    for (std::size_t i = 0; i < rangeCount.size(); ++i) { energy += rangeEnergy[i]; count += rangeCount[i]; }
    const auto first = static_cast<std::size_t> (binFor (toLoudness (energy / static_cast<double> (count)) - 20.0));

    count = 0;
    for (auto i = first; i < rangeCount.size(); ++i) count += rangeCount[i];
    if (count == 0) return;
    const auto percentile = [&] (double part)
    {
        const auto wanted = static_cast<std::uint64_t> (std::llround (static_cast<double> (count - 1) * part));
        std::uint64_t passed = 0;
        for (auto i = first; i < rangeCount.size(); ++i)
            if ((passed += rangeCount[i]) > wanted) return static_cast<double> (i) / kBinsPerLu;
        return 0.0;
    };
    range.store (static_cast<float> (percentile (0.95) - percentile (0.10)), std::memory_order_relaxed);
}

} // namespace bgvl::master
