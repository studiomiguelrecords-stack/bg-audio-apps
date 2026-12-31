#pragma once

#include <complex>
#include <numbers>
#include <vector>

namespace bgvl::master
{

/// Fourier transform of a power of two, in place. Not for the audio thread.
class Fourier
{
public:
    using Complex = std::complex<float>;

    explicit Fourier (int size) : turns (static_cast<std::size_t> (size) / 2)
    {
        for (std::size_t i = 0; i < turns.size(); ++i)
        {
            const double a = -2.0 * std::numbers::pi * static_cast<double> (i) / size;
            turns[i] = { static_cast<float> (std::cos (a)), static_cast<float> (std::sin (a)) };
        }
    }

    void transform (std::vector<Complex>& x) const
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

    /// Raised cosine of the same length.
    static std::vector<float> window (int size)
    {
        std::vector<float> w (static_cast<std::size_t> (size));
        for (int i = 0; i < size; ++i) w[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * i / size));
        return w;
    }

private:
    std::vector<Complex> turns;
};

} // namespace bgvl::master
