#include "PitchTracker.h"

#include <bit>

namespace bgvl
{

void HistoryRing::prepare (int longestRun)
{
    const auto size = std::bit_ceil (static_cast<std::size_t> (longestRun));
    mask = static_cast<std::int64_t> (size) - 1;
    data.assign (2 * size, 0.0f);
}

float dotProduct (const float* a, const float* b, int n) noexcept
{
    int i = 0;
    float sum = 0.0f;
#if BGVL_HAS_SSE
    __m128 s0 = _mm_setzero_ps(), s1 = _mm_setzero_ps();
    for (; i + 8 <= n; i += 8)
    {
        s0 = _mm_add_ps (s0, _mm_mul_ps (_mm_loadu_ps (a + i), _mm_loadu_ps (b + i)));
        s1 = _mm_add_ps (s1, _mm_mul_ps (_mm_loadu_ps (a + i + 4), _mm_loadu_ps (b + i + 4)));
    }
    alignas (16) float parts[4];
    _mm_store_ps (parts, _mm_add_ps (s0, s1));
    sum = parts[0] + parts[1] + parts[2] + parts[3];
#endif
    for (; i < n; ++i) sum += a[i] * b[i];
    return sum;
}

namespace
{
    /// Likeness of two runs: 1 when equal, 0 when unrelated.
    float likeness (const float* a, const float* b, int n, float energyA) noexcept
    {
        const float energy = energyA + dotProduct (b, b, n);
        return energy > 1.0e-12f ? 2.0f * dotProduct (a, b, n) / energy : 0.0f;
    }

    /// Where between its neighbours a peak really is, -0.5 to 0.5.
    double peakOffset (double before, double at, double after) noexcept
    {
        const double curve = before - 2.0 * at + after;
        return curve < -1.0e-12 ? std::clamp (0.5 * (before - after) / curve, -0.5, 0.5) : 0.0;
    }

    constexpr double kSlowRate = 12000.0;
}

void PitchTracker::prepare (double sampleRate)
{
    decimation = std::max (1, static_cast<int> (std::lround (sampleRate / kSlowRate)));
    hopSize = 16 * decimation; // About every 1.3 ms.
    slow.prepare (2 * (kWindow + kMaxLag));
    fast.prepare (2 * (kWindow + kMaxLag) * decimation);

    constexpr double cutoff = 2400.0, qA = 0.541, qB = 1.307;
    const double w = 2.0 * std::numbers::pi * cutoff / sampleRate;
    filterA = SvfCoeffs::from (design::lowPass (w, qA));
    filterB = SvfCoeffs::from (design::lowPass (w, qB));
    filterDelay = (1.0 / qA + 1.0 / qB) / w;
    reset();
}

void PitchTracker::reset() noexcept
{
    slow.clear();
    fast.clear();
    stateA = {};
    stateB = {};
    phase = 0;
    untilHop = hopSize;
    count = slowCount = 0;
    voiced = false;
    candidate = 0.0;
    markCount = 0;
}

bool PitchTracker::push (float x) noexcept
{
    const auto y = static_cast<float> (stateB.process (stateA.process (x, filterA), filterB));
    fast.write (count++, y);
    if (++phase == decimation)
    {
        phase = 0;
        slow.write (slowCount++, y);
    }
    if (--untilHop > 0) return false;
    untilHop = hopSize;
    estimate();
    if (voiced) placeMarks();
    return true;
}

void PitchTracker::estimate() noexcept
{
    const float* const newest = slow.from (slowCount - kWindow);
    const float energy = dotProduct (newest, newest, kWindow);
    if (energy < 2.0e-6f * kWindow) // About -57 dBFS.
    {
        voiced = false;
        candidate = 0.0;
        return;
    }

    std::array<float, kMaxLag + 1> match {};
    const float* const oldest = slow.from (slowCount - kWindow - kMaxLag);
    float shifted = dotProduct (oldest + kMaxLag - kMinLag + 1, oldest + kMaxLag - kMinLag + 1, kWindow);
    for (int lag = kMinLag; lag <= kMaxLag; ++lag)
    {
        const float* const past = oldest + kMaxLag - lag;
        shifted = std::max (0.0f, shifted + past[0] * past[0] - past[kWindow] * past[kWindow]);
        match[static_cast<std::size_t> (lag)] = 2.0f * dotProduct (newest, past, kWindow) / (energy + shifted + 1.0e-12f);
    }

    // Skip the slope that starts at lag 0, then collect the peaks.
    int lag = kMinLag;
    while (lag < kMaxLag && match[static_cast<std::size_t> (lag)] > 0.3f && match[static_cast<std::size_t> (lag)] >= match[static_cast<std::size_t> (lag + 1)]) ++lag;
    float best = 0.0f;
    std::array<int, 32> peaks {};
    std::size_t found = 0;
    for (lag = std::max (lag, kMinLag + 1); lag < kMaxLag; ++lag)
    {
        const auto i = static_cast<std::size_t> (lag);
        if (match[i] < 0.3f || match[i] < match[i - 1] || match[i] <= match[i + 1]) continue;
        best = std::max (best, match[i]);
        if (found < peaks.size()) peaks[found++] = lag;
    }

    // Two or three waves match as well as one. The shortest good match is the
    // pitch; where it was a moment ago gets the benefit of the doubt.
    const double before = voiced ? periodSamples / decimation : 0.0;
    int chosen = 0;
    for (std::size_t p = 0; p < found && chosen == 0; ++p)
    {
        const bool familiar = before > 0.0 && std::abs (peaks[p] / before - 1.0) < 0.15;
        if (match[static_cast<std::size_t> (peaks[p])] >= best * (familiar ? 0.85f : 0.93f)) chosen = peaks[p];
    }

    float quality = 0.0f;
    const double refined = chosen > 0 && best > 0.55f ? refine (chosen, quality) : 0.0;
    const bool good = refined > 0.0 && quality > (voiced ? 0.60f : 0.82f);
    if (! good)
    {
        voiced = false;
        candidate = 0.0;
        return;
    }
    if (! voiced)
    {
        // Believe a new pitch once it has been seen twice.
        const bool confirmed = candidate > 0.0 && std::abs (refined / candidate - 1.0) < 0.08;
        candidate = refined;
        if (! confirmed) return;
        voiced = true;
        markCount = 0;
    }
    periodSamples = refined;
}

double PitchTracker::refine (double coarse, float& quality) const noexcept
{
    const int step = std::max (1, decimation / 4), length = kWindow * decimation;
    const int centre = static_cast<int> (std::lround (coarse * decimation));
    constexpr int kReach = 5;
    std::array<float, 2 * kReach + 1> match {};
    const float* const newest = fast.from (count - length);
    const float energy = dotProduct (newest, newest, length);
    int top = 0;
    for (int i = 0; i <= 2 * kReach; ++i)
    {
        match[static_cast<std::size_t> (i)] = likeness (newest, fast.from (count - length - centre - (i - kReach) * step), length, energy);
        if (match[static_cast<std::size_t> (i)] > match[static_cast<std::size_t> (top)]) top = i;
    }
    quality = match[static_cast<std::size_t> (top)];
    double offset = top - kReach;
    if (top > 0 && top < 2 * kReach)
        offset += peakOffset (match[static_cast<std::size_t> (top - 1)], quality, match[static_cast<std::size_t> (top + 1)]);
    return centre + offset * step;
}

void PitchTracker::placeMarks() noexcept
{
    const auto store = [this] (double position) { marks[static_cast<std::size_t> (markCount++ % kMarks)] = position; };
    if (markCount == 0)
    {
        // Start on the strongest peak of the newest wave: the moment the vocal
        // cords close. Cutting halfway between two of them is the least audible.
        const int length = static_cast<int> (periodSamples) + 1;
        const float* const wave = fast.from (count - length);
        int top = 0;
        for (int i = 1; i < length; ++i) if (std::abs (wave[i]) > std::abs (wave[top])) top = i;
        store (static_cast<double> (count - length + top) - filterDelay);
    }

    const int half = std::max (4, static_cast<int> (0.25 * periodSamples));
    const int step = std::max (1, half / 40), reach = std::max (2, static_cast<int> (0.08 * periodSamples) / step);
    for (;;)
    {
        const double last = marks[static_cast<std::size_t> ((markCount - 1) % kMarks)] + filterDelay;
        const auto here = static_cast<std::int64_t> (std::floor (last)), next = static_cast<std::int64_t> (std::lround (last + periodSamples));
        if (next + reach * step + half >= count) return;
        if (count - here > static_cast<std::int64_t> (kWindow + kMaxLag) * decimation) { markCount = 0; store (last + periodSamples - filterDelay); continue; }

        // Shift the next mark until the wave around it looks like the last one.
        const float* const known = fast.from (here - half);
        const float energy = dotProduct (known, known, 2 * half);
        const auto at = [&] (int i) { return static_cast<double> (likeness (known, fast.from (next + i * step - half), 2 * half, energy)); };
        int top = 0;
        double best = at (0);
        for (int i = 1; i <= reach; ++i)
            for (const int side : { i, -i })
                if (const double m = at (side); m > best) { best = m; top = side; }
        const double offset = std::abs (top) < reach ? top + peakOffset (at (top - 1), best, at (top + 1)) : 0.0;
        store (static_cast<double> (next) + offset * step + (last - static_cast<double> (here)) - filterDelay);
    }
}

double PitchTracker::markBefore (double limit, double wavePeriod) const noexcept
{
    if (markCount == 0) return limit;
    const int available = std::min (markCount, kMarks);
    double mark = 0.0;
    for (int i = 1; i <= available; ++i)
    {
        mark = marks[static_cast<std::size_t> ((markCount - i) % kMarks)];
        if (mark <= limit) break;
    }
    return mark + std::floor ((limit - mark) / wavePeriod) * wavePeriod;
}

} // namespace bgvl
