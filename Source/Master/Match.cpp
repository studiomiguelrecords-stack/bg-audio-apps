#include "Match.h"

#include <complex>

namespace bgvl::master
{
namespace
{
    constexpr int kFirst = 1, kLast = 26; ///< Bands that count for the match: 40 Hz to 12.5 kHz. Codecs cut off what lies above.
    using Complex = std::complex<float>;

    /// In place, radix 2.
    void transform (std::vector<Complex>& x, const std::vector<Complex>& turns)
    {
        const auto n = x.size();
        for (std::size_t i = 1, j = 0; i < n; ++i)
        {
            auto bit = n >> 1;
            for (; (j & bit) != 0; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap (x[i], x[j]);
        }
        for (std::size_t length = 2; length <= n; length <<= 1)
            for (std::size_t start = 0; start < n; start += length)
                for (std::size_t k = 0; k < length / 2; ++k)
                {
                    const auto a = x[start + k], b = x[start + k + length / 2] * turns[k * (n / length)];
                    x[start + k] = a + b;
                    x[start + k + length / 2] = a - b;
                }
    }

    double meanGap (const Balance& a, const Balance& b) noexcept
    {
        double sum = 0.0;
        for (int i = kFirst; i <= kLast; ++i) sum += b.dB[static_cast<std::size_t> (i)] - a.dB[static_cast<std::size_t> (i)];
        return sum / (kLast - kFirst + 1);
    }
}

double Balance::centre (int band) noexcept { return 1000.0 * std::pow (2.0, (band - 15) / 3.0); }

std::optional<Balance> listenToBalance (const Song& song, const std::atomic<bool>& cancel)
{
    // About a sixth of a second at any rate, so the bass is always read as finely.
    int size = 8192;
    while (size < 0.16 * song.rate) size *= 2;
    std::vector<Complex> turns (static_cast<std::size_t> (size) / 2), x (static_cast<std::size_t> (size));
    std::vector<float> window (static_cast<std::size_t> (size));
    for (int i = 0; i < size / 2; ++i) { const double a = -2.0 * std::numbers::pi * i / size; turns[static_cast<std::size_t> (i)] = { static_cast<float> (std::cos (a)), static_cast<float> (std::sin (a)) }; }
    for (int i = 0; i < size; ++i) window[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * i / size));

    // Enough moments, spread over the whole song, for a long one to take no longer.
    const std::size_t moments = std::clamp<std::size_t> (song.length() / x.size(), 1, 1500);
    std::vector<std::array<double, Balance::kBands>> heard;
    std::vector<double> powers;
    for (std::size_t m = 0; m < moments; ++m)
    {
        if (cancel.load (std::memory_order_relaxed)) return std::nullopt;
        const std::size_t at = m * song.length() / moments;
        // Left as the real and right as the imaginary part: one transform for both.
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = at + i < song.length() ? Complex { song.channels[0][at + i] * window[i], song.channels[1][at + i] * window[i] } : Complex {};
        transform (x, turns);
        std::array<double, Balance::kBands> bands {};
        double power = 0.0;
        const double width = song.rate / size;
        for (int b = 0; b < Balance::kBands; ++b)
        {
            const double low = Balance::centre (b) * std::pow (2.0, -1.0 / 6.0) / width, high = Balance::centre (b) * std::pow (2.0, 1.0 / 6.0) / width;
            // Bins at the edges count in part, or the narrow bass bands would be uneven.
            for (int k = static_cast<int> (low + 0.5); k <= static_cast<int> (high + 0.5) && k < size / 2; ++k)
            {
                const double share = std::min (high, k + 0.5) - std::max (low, k - 0.5);
                if (share > 0.0) bands[static_cast<std::size_t> (b)] += share * (std::norm (x[static_cast<std::size_t> (k)]) + std::norm (x[static_cast<std::size_t> ((size - k) % size)]));
            }
            power += bands[static_cast<std::size_t> (b)];
        }
        heard.push_back (bands);
        powers.push_back (power);
    }

    double mean = 0.0;
    for (const double p : powers) mean += p / static_cast<double> (powers.size());
    if (mean < 1.0e-6) return std::nullopt;
    std::array<double, Balance::kBands> sum {};
    for (std::size_t m = 0; m < heard.size(); ++m)
        if (powers[m] > 0.1 * mean) for (std::size_t b = 0; b < sum.size(); ++b) sum[b] += heard[m][b] / powers[m]; // A loud chorus counts no more than a verse.
    Balance result;
    for (std::size_t b = 0; b < sum.size(); ++b) result.dB[b] = static_cast<float> (10.0 * std::log10 (std::max (1.0e-9, sum[b])));
    return result;
}

double distanceBetween (const Balance& a, const Balance& b) noexcept
{
    const double mean = meanGap (a, b);
    double sum = 0.0;
    for (int i = kFirst; i <= kLast; ++i) { const double d = b.dB[static_cast<std::size_t> (i)] - a.dB[static_cast<std::size_t> (i)] - mean; sum += d * d; }
    return std::sqrt (sum / (kLast - kFirst + 1));
}

std::array<float, 4> toneToMatch (const Balance& from, const Balance& to, float most)
{
    constexpr int gains[] = { ToneEq::lowGain, ToneEq::bodyGain, ToneEq::presenceGain, ToneEq::airGain };
    constexpr int kUnknowns = 5; // Four gains and the level.
    std::array<std::array<double, Balance::kBands>, kUnknowns> shapes {};
    for (std::size_t g = 0; g < 4; ++g)
    {
        ToneEq eq; // Its own filters say what one decibel on a control does everywhere.
        eq.set (gains[g], 3.0f);
        for (int b = 0; b < Balance::kBands; ++b) shapes[g][static_cast<std::size_t> (b)] = eq.responseDb (Balance::centre (b)) / 3.0;
    }
    shapes[4].fill (1.0);

    // Least squares. The small extra weight on the diagonal keeps two
    // neighbours from working against each other for next to nothing.
    std::array<std::array<double, kUnknowns + 1>, kUnknowns> m {};
    for (std::size_t r = 0; r < kUnknowns; ++r)
    {
        for (int b = kFirst; b <= kLast; ++b)
        {
            const auto n = static_cast<std::size_t> (b);
            for (std::size_t c = 0; c < kUnknowns; ++c) m[r][c] += shapes[r][n] * shapes[c][n];
            m[r][kUnknowns] += shapes[r][n] * (to.dB[n] - from.dB[n]);
        }
        if (r < 4) m[r][r] += 0.4;
    }
    for (std::size_t p = 0; p < kUnknowns; ++p) // Symmetric and positive, so no pivoting.
        for (std::size_t r = 0; r < kUnknowns; ++r)
        {
            if (r == p) continue;
            const double f = m[r][p] / m[p][p];
            for (std::size_t c = p; c <= kUnknowns; ++c) m[r][c] -= f * m[p][c];
        }
    std::array<float, 4> result {};
    for (std::size_t g = 0; g < 4; ++g) result[g] = std::clamp (0.1f * std::round (10.0f * static_cast<float> (m[g][kUnknowns] / m[g][g])), -most, most) + 0.0f; // No "-0.0".
    return result;
}

} // namespace bgvl::master
