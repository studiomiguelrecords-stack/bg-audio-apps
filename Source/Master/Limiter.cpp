#include "Limiter.h"

namespace bgvl::master
{
namespace
{
    constexpr double kLookaheadSeconds = 0.004;
    constexpr double kLinger = 0.35;     ///< Part of a lasting reduction that lets go slowly, against pumping.
    constexpr double kSafetyDb = 0.05;   ///< For what a moving gain adds between the samples.
    constexpr double kGrid = 65536.0;

    std::vector<ParamSpec> makeSpecs()
    {
        using S = ParamSpec;
        return { S::number ("push", "Push", "dB", -24.0f, 24.0f, 0.0f),
                 S::number ("ceiling", "Ceiling", "dBTP", -6.0f, 0.0f, -1.0f),
                 S::number ("release", "Release", "ms", 20.0f, 1000.0f, 120.0f, 0, S::Scale::logarithmic),
                 S::number ("target", "Target", "LUFS", -36.0f, -5.0f, -14.0f) };
    }
}

void Limiter::SlidingMaximum::prepare (int windowLength)
{
    length = windowLength;
    items.assign (static_cast<std::size_t> (windowLength + 1), {});
    reset();
}

void Limiter::SlidingMaximum::reset() noexcept { first = count = 0; now = 0; }

double Limiter::SlidingMaximum::push (double v) noexcept
{
    const auto size = items.size();
    while (count > 0 && items[(first + count - 1) % size].value <= v) --count;
    items[(first + count++) % size] = { v, now };
    if (items[first].index <= now - length) { first = (first + 1) % size; --count; }
    ++now;
    return items[first].value;
}

void Limiter::Average::prepare (int windowLength) { values.assign (static_cast<std::size_t> (windowLength), 0.0); reset(); }
void Limiter::Average::reset() noexcept           { std::fill (values.begin(), values.end(), 0.0); at = 0; sum = 0.0; }

double Limiter::Average::push (double v) noexcept
{
    v = std::ceil (v * kGrid) / kGrid; // Upwards, so that the average never falls short.
    sum += v - values[at];
    values[at] = v;
    if (++at == values.size()) at = 0;
    return sum / static_cast<double> (values.size());
}

Limiter::Limiter() : Module (makeSpecs()) {}

void Limiter::prepare (double sampleRate)
{
    rate = sampleRate;
    pushGlide.prepare (rate, 0.020);
    ceilingGlide.prepare (rate, 0.020);
    for (auto& i : interpolators) i.prepare (rate);

    // Two averages in a row span `lookahead` + 1 samples. The maximum covers one
    // more, because a peak between two samples belongs to both of them.
    const int half = std::max (2, static_cast<int> (0.5 * kLookaheadSeconds * rate));
    lookahead = 2 * half;
    firstSmoothing.prepare (half + 1);
    secondSmoothing.prepare (half + 1);
    highest.prepare (lookahead + 2);
    delay.prepare (latencySamples (Quality::mix) + kControlInterval);

    slowAttack = onePoleCoeff (0.3, rate);
    demandDecay = 1.0 - onePoleCoeff (0.015, rate); // Bridges the gaps between the peaks of a low note.
    releaseMs = -1.0f;
    reset();
}

void Limiter::reset() noexcept
{
    pushGlide.snapTo (dbToGain (get (push)));
    ceilingGlide.snapTo (dbToGain (get (ceiling)));
    recentPush.fill (dbToGain (get (push)));
    for (auto& i : interpolators) i.reset();
    delay.reset();
    highest.reset();
    firstSmoothing.reset();
    secondSmoothing.reset();
    fast = slow = demand = 0.0;
}

void Limiter::process (AudioBlock& block) noexcept
{
    std::array<float, kControlInterval> peaks {};
    for (int ch = 0; ch < block.numChannels; ++ch)
        for (int i = 0; i < block.numSamples; ++i)
        {
            auto& p = peaks[static_cast<std::size_t> (i)];
            p = std::max (p, interpolators[static_cast<std::size_t> (ch)].push (block.channels[static_cast<std::size_t> (ch)][i]));
        }
    process (block, peaks.data());
}

void Limiter::process (AudioBlock& block, const float* peaks) noexcept
{
    if (block.controlTick)
    {
        pushGlide.tick (dbToGain (get (push)));
        ceilingGlide.tick (dbToGain (get (ceiling)));
        for (std::size_t i = recentPush.size(); --i > 0;) recentPush[i] = recentPush[i - 1];
        recentPush[0] = pushGlide.current();
        if (const float ms = get (release); ms != releaseMs)
        {
            releaseMs = ms;
            fastRelease = onePoleCoeff (0.001 * ms, rate);
            slowRelease = onePoleCoeff (0.006 * ms, rate);
        }
    }

    // Limits to full scale and turns the result down to the ceiling, so that
    // the ceiling holds even while it is being moved.
    std::array<float, kControlInterval> gain, ceilings;
    const float highestPush = *std::max_element (recentPush.begin(), recentPush.end());
    float loudest = 0.0f;
    double most = 0.0;
    for (int i = 0; i < block.numSamples; ++i)
    {
        const auto n = static_cast<std::size_t> (i);
        const float limit = ceilingGlide.next(), pushNow = pushGlide.next(), g = pushNow / limit;
        ceilings[n] = limit;
        for (int ch = 0; ch < block.numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)][i] *= g;
        const float peak = peaks[i] * std::max (pushNow, highestPush) / limit;
        loudest = std::max (loudest, peak * limit);

        const double needed = peak > 0.994f ? std::max (0.0, 20.0 * std::log10 (static_cast<double> (peak)) + kSafetyDb) : 0.0;
        const double rest = std::max (needed, kLinger * slow);
        fast = needed >= fast ? needed : rest < fast ? fast + fastRelease * (rest - fast) : fast;
        if (fast < 1.0e-3) fast = 0.0;
        demand = std::max (needed, demand * demandDecay);
        slow += (demand > slow ? slowAttack : slowRelease) * (demand - slow);

        const double reduction = secondSmoothing.push (firstSmoothing.push (highest.push (fast)));
        most = std::max (most, reduction);
        gain[n] = reduction > 0.0 ? static_cast<float> (dbToGain (-reduction)) : 1.0f;
    }

    delay.process (block, block.channels, latencySamples (Quality::mix));
    for (int ch = 0; ch < block.numChannels; ++ch)
        for (int i = 0; i < block.numSamples; ++i)
        {
            const auto n = static_cast<std::size_t> (i);
            block.channels[static_cast<std::size_t> (ch)][i] *= gain[n] * ceilings[n];
        }

    reductionDb.raise (static_cast<float> (most));
    detector.raise (loudest);
}

} // namespace bgvl::master
