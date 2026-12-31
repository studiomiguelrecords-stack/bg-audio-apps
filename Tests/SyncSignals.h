#pragma once

#include "Sync/Align.h"

#include <array>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

/// Words with known places, sung by a simple voice: a consonant of noise, then a vowel.
struct Word { double start = 0.0, length = 0.0; int vowel = 0, consonant = 0; double note = 160.0; };

inline std::vector<Word> words (int count, unsigned seed)
{
    std::mt19937 random (seed);
    std::uniform_real_distribution<double> any (0.0, 1.0);
    std::vector<Word> all;
    double t = 1.0;
    for (int i = 0; i < count; ++i)
    {
        const double length = 0.16 + 0.25 * any (random);
        all.push_back ({ t, length, static_cast<int> (5.0 * any (random)), static_cast<int> (4.0 * any (random)), 130.0 * std::pow (2.0, std::floor (8.0 * any (random)) / 12.0) });
        t += length + (i % 6 == 5 ? 0.7 : 0.03 + 0.08 * any (random)); // Six words to a phrase.
    }
    return all;
}

/// The same words by somebody else: each begins and ends a little early or late.
inline std::vector<Word> performed (std::vector<Word> w, double reach, unsigned seed)
{
    std::mt19937 random (seed);
    std::uniform_real_distribution<double> any (-1.0, 1.0);
    double drift = 0.0, end = 0.0;
    for (auto& x : w)
    {
        drift = std::clamp (0.6 * drift + 0.8 * reach * any (random), -reach, reach);
        const double start = std::max (end + 0.015, x.start + drift);
        x.length = std::max (0.12, x.length * (1.0 + 0.12 * any (random)));
        x.start = start;
        end = start + x.length;
    }
    return w;
}

inline bgvl::sync::Recording sing (const std::vector<Word>& all, double rate, double pitch, unsigned seed, double gain = 1.0)
{
    static constexpr double formants[5][3] { { 730, 1090, 2440 }, { 270, 2290, 3010 }, { 300, 870, 2240 }, { 530, 1840, 2480 }, { 570, 840, 2410 } };
    static constexpr double noises[4] { 1200, 2500, 4500, 7000 };
    std::mt19937 random (seed);
    std::uniform_real_distribution<float> any (-1.0f, 1.0f);
    std::vector<float> x (static_cast<std::size_t> ((all.back().start + all.back().length + 1.0) * rate));
    for (const auto& w : all)
    {
        const auto from = static_cast<std::size_t> (w.start * rate), count = static_cast<std::size_t> (w.length * rate);
        const double hiss = std::min (0.06, 0.3 * w.length), f0 = w.note * pitch;
        std::array<double, 26> size {};
        for (std::size_t h = 1; h < size.size(); ++h)
            for (const double f : formants[w.vowel]) size[h] += 0.25 / (1.0 + std::pow ((static_cast<double> (h) * f0 - f) / 110.0, 2.0));
        double low = 0.0, band = 0.0;
        const double k = 2.0 * std::sin (std::numbers::pi * noises[w.consonant] / rate);
        for (std::size_t n = 0; n < count && from + n < x.size(); ++n)
        {
            const double t = static_cast<double> (n) / rate, left = w.length - t;
            low += k * band;
            band += k * (any (random) - low - 0.7 * band);
            double v = 0.15 * band * std::clamp ((hiss - t) / 0.01, 0.0, 1.0);
            const double open = std::clamp ((t - 0.6 * hiss) / 0.02, 0.0, 1.0) * std::clamp (left / 0.03, 0.0, 1.0);
            if (open > 0.0) for (std::size_t h = 1; h < size.size() && static_cast<double> (h) * f0 < 0.45 * rate; ++h) v += open * size[h] * std::sin (2.0 * std::numbers::pi * f0 * static_cast<double> (h) * t);
            x[from + n] += static_cast<float> (gain * 0.5 * v);
        }
    }
    bgvl::sync::Recording r;
    r.rate = rate;
    r.write (0, 0, x.data(), static_cast<std::int64_t> (x.size()));
    return r;
}
