#pragma once

#include "DSP/Common.h"
#include "Modules/Module.h"

#include <complex>
#include <random>
#include <vector>

/// Test signals and measurements shared by all test files.
namespace sig
{

using Buffer = std::vector<float>;
constexpr double kPi = std::numbers::pi;

inline Buffer silence (double seconds, double rate) { return Buffer (static_cast<std::size_t> (seconds * rate), 0.0f); }

inline Buffer sine (double hz, double amplitude, double seconds, double rate)
{
    Buffer b (static_cast<std::size_t> (seconds * rate));
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = static_cast<float> (amplitude * std::sin (2.0 * kPi * hz * static_cast<double> (i) / rate));
    return b;
}

inline Buffer noise (double amplitude, double seconds, double rate, unsigned seed = 1)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    Buffer b (static_cast<std::size_t> (seconds * rate));
    for (auto& x : b) x = static_cast<float> (amplitude) * d (rng);
    return b;
}

/// Second-order resonator used to shape synthetic speech.
struct Resonator
{
    double b0 = 0, a1 = 0, a2 = 0, y1 = 0, y2 = 0;
    Resonator (double hz, double bandwidth, double rate)
    {
        const double r = std::exp (-kPi * bandwidth / rate);
        a1 = -2.0 * r * std::cos (2.0 * kPi * hz / rate);
        a2 = r * r;
        b0 = 1.0 + a1 + a2;
    }
    double operator() (double x)
    {
        const double y = b0 * x - a1 * y1 - a2 * y2;
        y2 = y1; y1 = y;
        return y;
    }
};

inline void scaleToPeak (Buffer& b, double peak)
{
    float highest = 1.0e-12f;
    for (const float x : b) highest = std::max (highest, std::abs (x));
    for (auto& x : b) x *= static_cast<float> (peak) / highest;
}

/// Sung vowel: glottal pulses with slight vibrato through three formants.
inline Buffer vowel (double hz, double peak, double seconds, double rate)
{
    Buffer b (static_cast<std::size_t> (seconds * rate));
    Resonator f1 (650, 90, rate), f2 (1150, 110, rate), f3 (2600, 160, rate);
    double phase = 0.0, tilt = 0.0;
    for (std::size_t i = 0; i < b.size(); ++i)
    {
        const double t = static_cast<double> (i) / rate;
        const double f = hz * (1.0 + 0.012 * std::sin (2.0 * kPi * 5.5 * t));
        phase += f / rate;
        double pulse = 0.0;
        if (phase >= 1.0) { phase -= 1.0; pulse = 1.0; }
        tilt += 0.12 * (pulse - tilt);
        b[i] = static_cast<float> (f1 (tilt) + 0.6 * f2 (tilt) + 0.35 * f3 (tilt));
    }
    scaleToPeak (b, peak);
    return b;
}

/// "s": noise concentrated between roughly 5 and 10 kHz.
inline Buffer sibilant (double peak, double seconds, double rate, unsigned seed = 3)
{
    Buffer b = noise (1.0, seconds, rate, seed);
    Resonator a (6500, 2500, rate), c (8500, 3000, rate);
    double last = 0.0, last2 = 0.0;
    for (auto& x : b)
    {
        const double y = a (x) + c (x);
        const double d = y - 2.0 * last + last2;
        last2 = last; last = y;
        x = static_cast<float> (d);
    }
    scaleToPeak (b, peak);
    return b;
}

/// Inhale: quiet broadband noise with a broad hump around 1 to 4 kHz.
inline Buffer breath (double peak, double seconds, double rate, unsigned seed = 5)
{
    Buffer b = noise (1.0, seconds, rate, seed);
    Resonator a (1500, 1500, rate), c (3600, 2500, rate);
    double last = 0.0;
    const double n = static_cast<double> (b.size());
    for (std::size_t i = 0; i < b.size(); ++i)
    {
        const double y = a (b[i]) + c (b[i]);
        const double window = std::pow (std::sin (kPi * (static_cast<double> (i) + 0.5) / n), 0.5);
        b[i] = static_cast<float> ((y - last) * window);
        last = y;
    }
    scaleToPeak (b, peak);
    return b;
}

inline void append (Buffer& to, const Buffer& what) { to.insert (to.end(), what.begin(), what.end()); }

/// A short synthetic phrase: vowels, sibilants, a breath and pauses.
inline Buffer phrase (double rate, double seconds)
{
    Buffer out;
    const double notes[] = { 196.0, 220.0, 246.9, 174.6 };
    int n = 0;
    while (static_cast<double> (out.size()) < seconds * rate)
    {
        append (out, vowel (notes[n % 4], 0.5, 0.35, rate));
        append (out, sibilant (0.22, 0.09, rate, 3u + static_cast<unsigned> (n)));
        append (out, vowel (notes[(n + 1) % 4], 0.35, 0.25, rate));
        append (out, silence (0.06, rate));
        append (out, breath (0.02, 0.20, rate, 5u + static_cast<unsigned> (n)));
        ++n;
    }
    out.resize (static_cast<std::size_t> (seconds * rate));
    return out;
}

/// In-place radix-2 FFT.
inline void fft (std::vector<std::complex<double>>& a)
{
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> step = std::polar (1.0, -2.0 * kPi / static_cast<double> (len));
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<double> w = 1.0;
            for (std::size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= step;
            }
        }
    }
}

/// Amplitude spectrum of `count` samples (a power of two). A sine that fits the
/// window a whole number of times reads as its amplitude in one bin.
inline std::vector<double> amplitudeSpectrum (const float* x, std::size_t count)
{
    std::vector<std::complex<double>> a (count);
    for (std::size_t i = 0; i < count; ++i) a[i] = x[i];
    fft (a);
    std::vector<double> m (count / 2);
    for (std::size_t i = 0; i < m.size(); ++i) m[i] = 2.0 * std::abs (a[i]) / static_cast<double> (count);
    m[0] *= 0.5;
    return m;
}

/// Magnitude in dB of an impulse response at one frequency.
inline double responseDb (const Buffer& impulseResponse, double hz, double rate)
{
    std::complex<double> sum = 0.0;
    const double w = 2.0 * kPi * hz / rate;
    for (std::size_t i = 0; i < impulseResponse.size(); ++i)
        sum += static_cast<double> (impulseResponse[i]) * std::polar (1.0, -w * static_cast<double> (i));
    return 20.0 * std::log10 (std::max (std::abs (sum), 1.0e-15));
}

inline double db (double amplitude) { return 20.0 * std::log10 (std::max (amplitude, 1.0e-15)); }

inline double rmsDb (const float* x, std::size_t n)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) sum += static_cast<double> (x[i]) * x[i];
    return 10.0 * std::log10 (std::max (sum / static_cast<double> (std::max<std::size_t> (n, 1)), 1.0e-20));
}

inline double peakOf (const float* x, std::size_t n)
{
    double p = 0.0;
    for (std::size_t i = 0; i < n; ++i) p = std::max (p, std::abs (static_cast<double> (x[i])));
    return p;
}

/// Largest absolute difference between y delayed-aligned to x: |y[i + delay] - x[i]|.
inline double maxDifference (const Buffer& x, const Buffer& y, int delay, std::size_t from = 0)
{
    double d = 0.0;
    for (std::size_t i = from; i + static_cast<std::size_t> (delay) < y.size() && i < x.size(); ++i)
        d = std::max (d, std::abs (static_cast<double> (y[i + static_cast<std::size_t> (delay)]) - x[i]));
    return d;
}

/// Runs a single module over a mono buffer in control-sized blocks.
inline Buffer run (bgvl::Module& module, Buffer x)
{
    for (std::size_t i = 0; i < x.size(); i += static_cast<std::size_t> (bgvl::kControlInterval))
    {
        bgvl::AudioBlock block;
        block.channels[0] = x.data() + i;
        block.numChannels = 1;
        block.numSamples  = static_cast<int> (std::min (x.size() - i, static_cast<std::size_t> (bgvl::kControlInterval)));
        block.controlTick = true;
        module.process (block);
    }
    return x;
}

} // namespace sig
