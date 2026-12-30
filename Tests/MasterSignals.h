#pragma once

#include "Master/Mastering.h"
#include "Signals.h"

/// Signals and readings shared by the tests of the mastering plugin.
namespace bgvl::master
{

using sig::Buffer;

/// Reference reading of the peaks between samples: 32 points per sample from
/// a long sinc, written on its own and not shared with the plugin.
inline double referenceTruePeak (const Buffer& x)
{
    constexpr int half = 96, factor = 32;
    static const std::vector<double> table = []
    {
        std::vector<double> t;
        for (int p = 0; p < factor; ++p)
            for (int k = -half + 1; k <= half; ++k)
            {
                const double d = k - (double) p / factor;
                const double w = 0.5 + 0.5 * std::cos (sig::kPi * d / (half + 1));
                t.push_back (d == 0.0 ? 1.0 : w * std::sin (sig::kPi * d) / (sig::kPi * d));
            }
        return t;
    }();
    double sample = 0.0;
    for (const float v : x) sample = std::max (sample, (double) std::abs (v));
    double peak = sample;
    for (int n = half; n + half < (int) x.size(); ++n)
    {
        // Only next to loud samples can the wave go higher than the highest sample.
        if (std::max (std::abs (x[(std::size_t) n]), std::abs (x[(std::size_t) n + 1])) < 0.6 * sample) continue;
        for (int p = 1; p < factor; ++p)
        {
            double y = 0.0;
            const double* const row = table.data() + p * 2 * half;
            for (int k = 0; k < 2 * half; ++k) y += row[k] * x[(std::size_t) (n + k - half + 1)];
            peak = std::max (peak, std::abs (y));
        }
    }
    return 20.0 * std::log10 (peak);
}

/// Nothing above 20 kHz (40 kHz at the double rates), like any real recording. Made-up noise goes right
/// up to half the sample rate, where the height of a peak depends on whose filter looks at it.
inline Buffer bandLimited (const Buffer& b, double rate)
{
    constexpr int half = 150;
    std::vector<float> kernel;
    for (int k = -half; k <= half; ++k)
    {
        const double c = 2.0 * (rate < 50000.0 ? 20000.0 : 40000.0) / rate, x = k == 0 ? c : std::sin (sig::kPi * c * k) / (sig::kPi * k);
        kernel.push_back ((float) (x * (0.5 + 0.5 * std::cos (sig::kPi * k / (half + 1.0)))));
    }
    Buffer out (b.size(), 0.0f);
    for (std::size_t n = half; n + half < b.size(); ++n)
        for (int k = 0; k <= 2 * half; ++k) out[n] += kernel[(std::size_t) k] * b[n + half - (std::size_t) k];
    return out;
}

/// A made-up song: kick, bass, chords, hats and noise, quiet verse and loud chorus.
inline Song makeSong (double seconds, double rate, double peak, unsigned seed = 3)
{
    Song s;
    s.rate = rate;
    std::mt19937 rng (seed);
    std::uniform_real_distribution<double> u (-1.0, 1.0);
    const auto n = (std::size_t) (seconds * rate);
    for (auto& c : s.channels) c.resize (n);
    double low = 0.0, lastNoise = 0.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / rate, beat = std::fmod (t, 0.5), half = std::fmod (t + 0.25, 0.5);
        const bool chorus = std::fmod (t, 16.0) >= 8.0;
        const double level = chorus ? 1.0 : 0.4;
        const double kick = std::exp (-beat * 14.0) * std::sin (2.0 * sig::kPi * (50.0 * beat + 6.0 * (1.0 - std::exp (-beat * 40.0))));
        const double root = 55.0 * std::pow (2.0, std::floor (std::fmod (t, 8.0) / 2.0) * 3.0 / 12.0);
        const double bass = 0.45 * std::sin (2.0 * sig::kPi * root * t) + 0.15 * std::sin (2.0 * sig::kPi * 2.0 * root * t);
        double left = 0.0, right = 0.0;
        for (const double m : { 4.0, 5.04, 5.99, 8.0 })
        {
            left  += 0.09 * std::sin (2.0 * sig::kPi * root * m * t + m);
            right += 0.09 * std::sin (2.0 * sig::kPi * root * m * 1.003 * t);
        }
        const double white = u (rng), hiss = white - lastNoise;
        lastNoise = white;
        const double hat = 0.22 * std::exp (-half * 45.0) * hiss, snare = std::fmod (t + 0.5, 1.0) < 0.2 ? 0.35 * std::exp (-std::fmod (t + 0.5, 1.0) * 22.0) * white : 0.0;
        low += 0.02 * (white - low);
        const double middle = 0.9 * kick + bass + snare + 0.3 * low;
        s.channels[0][i] = (float) (level * (middle + left + 0.8 * hat));
        s.channels[1][i] = (float) (level * (middle + right + 1.1 * hat));
    }
    float highest = 0.0f;
    for (const auto& c : s.channels) for (const float x : c) highest = std::max (highest, std::abs (x));
    for (auto& c : s.channels) { for (auto& x : c) x *= (float) peak / highest; c = bandLimited (c, rate); }
    return s;
}

} // namespace bgvl::master
