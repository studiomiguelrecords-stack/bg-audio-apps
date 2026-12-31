#include "Align.h"

#include "../Master/Fourier.h"

#include <array>
#include <cmath>

namespace bgvl::sync
{
namespace
{
    constexpr int kBands = 24;
    constexpr int kReach = static_cast<int> (Timing::kMostShift / Timing::kStep + 0.5), kStates = 2 * kReach + 1;
    constexpr float kRange = 38.0f; ///< dB below the loud words that still count as voice.

    /// What a voice does at one moment, without how loud or bright it is as a whole.
    struct Moment
    {
        std::array<float, kBands> shape {}, motion {};
        float level = 0.0f; ///< 0: silent. 1: as loud as the loud words.
        bool active = false;
    };

    std::vector<Moment> listen (const Recording& r, std::size_t count, const std::atomic<bool>& stop)
    {
        int size = 512;
        while (size < 0.021 * r.rate) size *= 2;
        const master::Fourier fourier (size);
        const auto window = master::Fourier::window (size);
        const auto half = static_cast<std::size_t> (size / 2);

        // Bands of equal width to the ear.
        std::array<std::size_t, kBands + 1> edge {};
        const auto mel = [] (double f) { return 2595.0 * std::log10 (1.0 + f / 700.0); };
        const double low = mel (120.0), high = mel (std::min (8500.0, 0.45 * r.rate));
        for (std::size_t b = 0; b < edge.size(); ++b)
        {
            const double f = 700.0 * (std::pow (10.0, (low + (high - low) * static_cast<double> (b) / kBands) / 2595.0) - 1.0);
            edge[b] = std::max (b == 0 ? std::size_t { 1 } : edge[b - 1] + 1, static_cast<std::size_t> (std::lround (f * size / r.rate)));
        }

        std::vector<Moment> all (count);
        std::vector<float> loud (count, -200.0f), left (static_cast<std::size_t> (size)), right (left);
        std::vector<master::Fourier::Complex> x (static_cast<std::size_t> (size));
        const double step = Timing::kStep * r.rate;
        for (std::size_t i = 0; i < count; i += 2) // Two real signals fit into one transform.
        {
            if (stop) return {};
            const auto place = [&] (std::size_t n) { return static_cast<std::int64_t> (std::llround (static_cast<double> (n) * step)) - size / 2; };
            const auto a = place (i), b = place (i + 1);
            const auto heard = [&] (std::int64_t p) { return r.has ((p + size - 1) / Recording::kChunk) || r.has (std::max<std::int64_t> (0, p) / Recording::kChunk); };
            if (! heard (a) && ! heard (b)) continue;
            const auto fetch = [&] (std::int64_t p, auto put)
            {
                r.read (0, p, left.data(), size);
                if (r.channels > 1) { r.read (1, p, right.data(), size); for (std::size_t n = 0; n < left.size(); ++n) left[n] = 0.5f * (left[n] + right[n]); }
                for (std::size_t n = 0; n < left.size(); ++n) put (x[n], left[n] * window[n]);
            };
            fetch (a, [] (auto& c, float v) { c.real (v); });
            fetch (b, [] (auto& c, float v) { c.imag (v); });
            fourier.transform (x);
            for (std::size_t which = 0; which < 2 && i + which < count; ++which)
            {
                auto& m = all[i + which];
                double sum = 0.0;
                for (std::size_t band = 0; band < kBands; ++band)
                {
                    double power = 0.0;
                    for (std::size_t k = edge[band]; k < std::min (edge[band + 1], half); ++k)
                    {
                        const auto p = x[k], q = std::conj (x[static_cast<std::size_t> (size) - k]);
                        power += std::norm (which == 0 ? p + q : p - q);
                    }
                    sum += power;
                    m.shape[band] = static_cast<float> (10.0 * std::log10 (power / size + 1.0e-9));
                }
                loud[i + which] = static_cast<float> (10.0 * std::log10 (sum / size + 1.0e-12));
            }
        }

        auto sorted = loud;
        std::erase_if (sorted, [] (float v) { return v < -75.0f; });
        if (sorted.size() < 20) return all;
        const auto at = sorted.begin() + static_cast<std::ptrdiff_t> (0.95 * static_cast<double> (sorted.size() - 1));
        std::nth_element (sorted.begin(), at, sorted.end());
        const float lowest = *at - kRange;

        std::array<double, kBands> usual {};
        double number = 0.0;
        for (std::size_t i = 0; i < count; ++i)
        {
            auto& m = all[i];
            m.active = loud[i] > lowest;
            m.level = std::clamp ((loud[i] - lowest) / kRange, 0.0f, 1.2f);
            for (auto& s : m.shape) s = std::max (s, *at - 60.0f);
        }
        for (std::size_t i = 2; i + 2 < count; ++i)
            for (std::size_t b = 0; b < kBands; ++b) all[i].motion[b] = std::clamp ((all[i + 2].shape[b] - all[i - 2].shape[b]) / 12.0f, -2.0f, 2.0f);
        for (auto& m : all)
        {
            float mean = 0.0f;
            for (const float s : m.shape) mean += s / kBands;
            for (auto& s : m.shape) s -= mean;
            if (! m.active) continue;
            ++number;
            for (std::size_t b = 0; b < kBands; ++b) usual[b] += m.shape[b];
        }
        for (auto& m : all) for (std::size_t b = 0; b < kBands; ++b) m.shape[b] = std::clamp ((m.shape[b] - static_cast<float> (usual[b] / std::max (1.0, number))) / 12.0f, -2.0f, 2.0f);
        return all;
    }

    float difference (const Moment& a, const Moment& b) noexcept
    {
        if (! a.active && ! b.active) return 0.0f;
        if (! a.active || ! b.active) return 0.35f + 0.6f * std::max (a.level, b.level);
        float shape = 0.0f, motion = 0.0f;
        for (std::size_t n = 0; n < kBands; ++n) { shape += std::abs (a.shape[n] - b.shape[n]); motion += std::abs (a.motion[n] - b.motion[n]); }
        return (0.8f * shape + 0.5f * motion) / kBands + 0.6f * std::abs (a.level - b.level);
    }

    struct Phrase { int from = 0, to = 0, outFrom = 0, outTo = 0; bool follows = false; }; ///< In the recording, and in the song. `to` is included.
}

double Timing::at (double seconds) const noexcept
{
    if (offsets.empty()) return 0.0;
    const double place = std::clamp (seconds / kStep, 0.0, static_cast<double> (offsets.size() - 1));
    const auto n = static_cast<std::size_t> (place);
    if (n + 1 >= offsets.size()) return offsets.back();
    const double a = offsets[n], b = offsets[n + 1], part = place - static_cast<double> (n);
    return std::abs (b - a) > 2.5 * kStep ? (part < 0.5 ? a : b) : a + part * (b - a); // A jump between two phrases is no slide.
}

Timing findTiming (const Recording& lead, const Recording& voice, const std::atomic<bool>& stop)
{
    Timing result;
    const auto count = static_cast<int> (std::max (static_cast<double> (lead.length()) / lead.rate, static_cast<double> (voice.length()) / voice.rate) / Timing::kStep) + 1;
    result.offsets.assign (static_cast<std::size_t> (count), 0.0f);
    if (lead.isEmpty() || voice.isEmpty()) return result;
    const auto target = listen (lead, static_cast<std::size_t> (count), stop), source = listen (voice, static_cast<std::size_t> (count), stop);
    if (stop) return result;

    static const Moment silence;
    const auto sung = [&] (int i) -> const Moment& { return i >= 0 && i < count ? source[static_cast<std::size_t> (i)] : silence; };
    const auto cost = [&] (int t, int shift) { return difference (target[static_cast<std::size_t> (t)], sung (t + shift)); };

    // The cheapest path through all shifts. From one moment to the next it moves one step at most.
    std::vector<std::int8_t> came (static_cast<std::size_t> (count) * kStates);
    std::vector<float> now (kStates), next (kStates);
    for (int s = 0; s < kStates; ++s) now[static_cast<std::size_t> (s)] = 0.02f * static_cast<float> (std::abs (s - kReach));
    for (int t = 0; t < count; ++t)
    {
        if (stop) return result;
        for (int s = 0; s < kStates; ++s)
        {
            const int shift = s - kReach;
            const float bend = sung (t + shift).active ? 0.45f : 0.12f; // Better in a pause than in a word.
            float best = now[static_cast<std::size_t> (s)];
            int from = 0;
            if (s > 0 && now[static_cast<std::size_t> (s - 1)] + bend < best) { best = now[static_cast<std::size_t> (s - 1)] + bend; from = -1; }
            if (s + 1 < kStates && now[static_cast<std::size_t> (s + 1)] + bend < best) { best = now[static_cast<std::size_t> (s + 1)] + bend; from = 1; }
            next[static_cast<std::size_t> (s)] = best + cost (t, shift) + 0.0006f * static_cast<float> (std::abs (shift));
            came[static_cast<std::size_t> (t) * kStates + static_cast<std::size_t> (s)] = static_cast<std::int8_t> (from);
        }
        const float least = *std::min_element (next.begin(), next.end());
        for (int s = 0; s < kStates; ++s) now[static_cast<std::size_t> (s)] = next[static_cast<std::size_t> (s)] - least;
    }
    std::vector<int> path (static_cast<std::size_t> (count));
    for (int t = count - 1, s = static_cast<int> (std::min_element (now.begin(), now.end()) - now.begin()); t >= 0; --t)
    {
        path[static_cast<std::size_t> (t)] = s - kReach;
        s += came[static_cast<std::size_t> (t) * kStates + static_cast<std::size_t> (s)];
    }

    // What was sung in one go moves together or not at all.
    constexpr int kPause = 24, kShortest = 12; // Steps: 0.12 s and 0.06 s.
    std::vector<Phrase> phrases;
    for (int i = 0; i < count; ++i)
    {
        if (! source[static_cast<std::size_t> (i)].active) continue;
        if (phrases.empty() || i - phrases.back().to > kPause) phrases.push_back ({ i, i });
        phrases.back().to = i;
    }
    std::erase_if (phrases, [] (const Phrase& p) { return p.to - p.from < kShortest; });
    int t = 0;
    for (auto& p : phrases)
    {
        while (t + 1 < count && t + path[static_cast<std::size_t> (t)] < p.from) ++t;
        p.outFrom = p.outTo = t;
        for (int u = t; u < count && u + path[static_cast<std::size_t> (u)] <= p.to; ++u) p.outTo = u;

        // It follows if both sing the same sounds, without bending the time much to get there.
        // Measured on real takes: 0.6 in the middle for the same words, -0.2 for other songs.
        const auto length = static_cast<float> (p.outTo - p.outFrom + 1);
        float together = 0.0f, alike = 0.0f, bent = 0.0f;
        for (int u = p.outFrom; u <= p.outTo; ++u)
        {
            const auto& a = target[static_cast<std::size_t> (u)];
            const auto& b = sung (u + path[static_cast<std::size_t> (u)]);
            if (u > p.outFrom) bent += static_cast<float> (std::abs (path[static_cast<std::size_t> (u)] - path[static_cast<std::size_t> (u - 1)]));
            if (! a.active || ! b.active) continue;
            float both = 0.0f, one = 1.0e-6f, two = 1.0e-6f;
            for (std::size_t n = 0; n < kBands; ++n) { both += a.shape[n] * b.shape[n]; one += a.shape[n] * a.shape[n]; two += b.shape[n] * b.shape[n]; }
            alike += both / std::sqrt (one * two);
            ++together;
        }
        p.follows = together > 0.6f * length && alike / together - bent / length > 0.35f;
    }

    const auto stay = [] (Phrase& p) { p.follows = false; p.outFrom = p.from; p.outTo = p.to; };
    for (auto& p : phrases) if (! p.follows) stay (p);
    for (bool again = true; again;) // Nothing may be moved over a neighbour that stays.
    {
        again = false;
        for (std::size_t i = 1; i < phrases.size(); ++i)
        {
            auto &a = phrases[i - 1], &b = phrases[i];
            if (a.outTo < b.outFrom || a.follows == b.follows) continue;
            stay (a.follows ? a : b);
            again = true;
        }
    }

    const auto shiftOf = [&] (const Phrase& p, int u)
    {
        if (! p.follows) return 0.0f;
        float sum = 0.0f;
        for (int n = -6; n <= 6; ++n) sum += static_cast<float> (path[static_cast<std::size_t> (std::clamp (u + n, p.outFrom, p.outTo))]);
        return sum / 13.0f * static_cast<float> (Timing::kStep);
    };
    int done = 0;
    for (std::size_t i = 0; i < phrases.size(); ++i)
    {
        const auto& p = phrases[i];
        ++result.phrases;
        result.moved += p.follows ? 1 : 0;
        const float first = shiftOf (p, p.outFrom);
        // In the pause before it, the change comes at the quietest moment.
        int change = done;
        if (i > 0)
        {
            const float before = shiftOf (phrases[i - 1], phrases[i - 1].outTo);
            float quietest = 1.0e9f;
            for (int u = done; u <= p.outFrom; ++u)
            {
                const float level = sung (u + static_cast<int> (before / Timing::kStep)).level + sung (u + static_cast<int> (first / Timing::kStep)).level + 0.0001f * static_cast<float> (std::abs (2 * u - done - p.outFrom));
                if (level < quietest) { quietest = level; change = u; }
            }
            for (int u = done; u < change; ++u) result.offsets[static_cast<std::size_t> (u)] = before;
        }
        for (int u = change; u < p.outFrom; ++u) result.offsets[static_cast<std::size_t> (u)] = first;
        for (int u = std::max (done, p.outFrom); u <= p.outTo; ++u) result.offsets[static_cast<std::size_t> (u)] = shiftOf (p, u);
        done = std::max (done, p.outTo + 1);
    }
    if (! phrases.empty()) for (int u = done; u < count; ++u) result.offsets[static_cast<std::size_t> (u)] = shiftOf (phrases.back(), phrases.back().outTo);
    return result;
}

Recording render (const Recording& voice, const Timing& timing, double tightness)
{
    Recording out;
    out.rate = voice.rate;
    out.channels = voice.channels;
    const auto samples = [&] (double seconds) { return static_cast<int> (std::lround (seconds * voice.rate)); };
    const int block = samples (0.002), fade = samples (0.008), search = samples (0.0085), compare = samples (0.012), margin = samples (Timing::kMostShift + 0.05) + compare + search;

    const auto last = static_cast<std::int64_t> (voice.chunks.size());
    for (std::int64_t first = 0; first < last; ++first)
    {
        if (! voice.has (first)) continue;
        std::int64_t end = first;
        while (voice.has (end)) ++end;

        // One stretch of sound, with room for what moves out of it at both ends.
        const std::int64_t start = std::max<std::int64_t> (0, first * Recording::kChunk - margin), stop = end * Recording::kChunk + margin;
        const std::int64_t from = start - margin;
        const auto length = static_cast<std::size_t> (stop + margin - from);
        std::array<std::vector<float>, 2> source, made;
        for (int c = 0; c < voice.channels; ++c)
        {
            source[static_cast<std::size_t> (c)].resize (length);
            voice.read (c, from, source[static_cast<std::size_t> (c)].data(), static_cast<int> (length));
            made[static_cast<std::size_t> (c)].resize (static_cast<std::size_t> (stop - start));
        }
        std::vector<float> mid = source[0];
        if (voice.channels > 1) for (std::size_t n = 0; n < length; ++n) mid[n] = 0.5f * (mid[n] + source[1][n]);
        const auto idx = [&] (std::int64_t t, int shift) { return static_cast<std::size_t> (std::clamp<std::int64_t> (t + shift - from, 0, static_cast<std::int64_t> (length) - 1)); };

        const auto wanted = [&] (std::int64_t t) { return samples (tightness * timing.at (static_cast<double> (t) / voice.rate)); };
        int shift = wanted (start), old = shift, fading = 0;
        bool alike = true;
        for (std::int64_t t = start; t < stop; t += block)
        {
            const int ideal = wanted (t);
            if (fading <= 0 && ideal != shift)
            {
                // How alike the sound is here and there, and how loud.
                const auto energy = [&] (int s) { double e = 0.0; for (int n = 0; n < compare; ++n) { const double v = mid[idx (t + n, s)]; e += v * v; } return e; };
                const double here = energy (shift), there = energy (ideal);
                const double quiet = compare * 1.0e-7; // -70 dB
                int best = ideal;
                bool change = false;
                if (std::max (here, there) < quiet || std::abs (ideal - shift) > samples (0.04)) { change = true; alike = false; }
                else if (std::abs (ideal - shift) > samples (0.006))
                {
                    double most = -2.0;
                    for (int s = ideal - search; s <= ideal + search; ++s)
                    {
                        double both = 0.0, one = 1.0e-12, two = 1.0e-12;
                        for (int n = 0; n < compare; n += 3) { const double a = mid[idx (t + n, shift)], b = mid[idx (t + n, s)]; both += a * b; one += a * a; two += b * b; }
                        const double like = both / std::sqrt (one * two) - 0.08 * std::abs (s - ideal) / search;
                        if (like > most) { most = like; best = s; }
                    }
                    // Not here? Then a little later, but not much.
                    change = best != shift && (most > 0.8 || std::abs (ideal - shift) > samples (0.014));
                    alike = most > 0.5;
                }
                if (change) { old = shift; shift = best; fading = fade; }
            }
            const int count = static_cast<int> (std::min<std::int64_t> (block, stop - t));
            for (int n = 0; n < count; ++n)
            {
                const double x = fading > 0 ? 1.0 - static_cast<double> (fading) / fade : 1.0;
                const double in = alike ? 0.5 - 0.5 * std::cos (std::numbers::pi * x) : std::sin (0.5 * std::numbers::pi * x);
                const double away = fading > 0 ? (alike ? 1.0 - in : std::cos (0.5 * std::numbers::pi * x)) : 0.0;
                for (int c = 0; c < voice.channels; ++c)
                {
                    const auto& s = source[static_cast<std::size_t> (c)];
                    const float v = s[idx (t + n, shift)];
                    made[static_cast<std::size_t> (c)][static_cast<std::size_t> (t - start + n)] = fading > 0 ? static_cast<float> (in * v + away * s[idx (t + n, old)]) : v;
                }
                if (fading > 0) --fading;
            }
        }
        // Two stretches may reach into each other. The sound of both counts.
        std::vector<float> there (static_cast<std::size_t> (Recording::kChunk));
        for (int c = 0; c < voice.channels; ++c)
        {
            auto& m = made[static_cast<std::size_t> (c)];
            for (std::size_t at = 0; at < m.size();)
            {
                const std::int64_t place = start + static_cast<std::int64_t> (at);
                const auto n = std::min (m.size() - at, static_cast<std::size_t> (Recording::kChunk - place % Recording::kChunk));
                if (std::any_of (m.begin() + static_cast<std::ptrdiff_t> (at), m.begin() + static_cast<std::ptrdiff_t> (at + n), [] (float v) { return v != 0.0f; }))
                {
                    out.read (c, place, there.data(), static_cast<int> (n));
                    for (std::size_t k = 0; k < n; ++k) if (m[at + k] == 0.0f) m[at + k] = there[k];
                    out.write (c, place, m.data() + at, static_cast<std::int64_t> (n));
                }
                at += n;
            }
        }
        first = end;
    }
    return out;
}

Recording resample (const Recording& r, double rate)
{
    if (r.rate == rate) return r;
    Recording out;
    out.rate = rate;
    out.channels = r.channels;
    const double ratio = r.rate / rate, cut = std::min (1.0, 1.0 / ratio) * 0.98;
    const int reach = static_cast<int> (std::ceil (24.0 / cut));

    // The windowed sinc, in fine steps, read in between.
    constexpr int kFine = 512;
    std::vector<float> kernel (static_cast<std::size_t> (reach * kFine + 2));
    for (std::size_t i = 0; i < kernel.size(); ++i)
    {
        const double x = static_cast<double> (i) / kFine, w = std::min (1.0, x / reach), a = std::numbers::pi * x * cut;
        kernel[i] = static_cast<float> ((x == 0.0 ? cut : cut * std::sin (a) / a) * (0.42 + 0.5 * std::cos (std::numbers::pi * w) + 0.08 * std::cos (2.0 * std::numbers::pi * w)));
    }

    const auto last = static_cast<std::int64_t> (r.chunks.size());
    for (std::int64_t first = 0; first < last; ++first)
    {
        if (! r.has (first)) continue;
        std::int64_t end = first;
        while (r.has (end)) ++end;
        const auto from = static_cast<std::int64_t> (std::ceil (static_cast<double> (first * Recording::kChunk) / ratio)), to = static_cast<std::int64_t> (std::ceil (static_cast<double> (end * Recording::kChunk) / ratio));
        const std::int64_t begin = first * Recording::kChunk - reach - 2;
        std::vector<float> x (static_cast<std::size_t> ((end - first) * Recording::kChunk + 2 * reach + 6)), y (static_cast<std::size_t> (to - from));
        for (int c = 0; c < r.channels; ++c)
        {
            r.read (c, begin, x.data(), static_cast<int> (x.size()));
            for (std::size_t n = 0; n < y.size(); ++n)
            {
                const double place = static_cast<double> (from + static_cast<std::int64_t> (n)) * ratio;
                const auto whole = static_cast<std::int64_t> (std::floor (place));
                double sum = 0.0;
                for (std::int64_t k = whole - reach + 1; k <= whole + reach; ++k)
                {
                    const double fine = std::abs (place - static_cast<double> (k)) * kFine;
                    const auto i = static_cast<std::size_t> (fine);
                    if (i + 1 >= kernel.size()) continue;
                    const double part = fine - static_cast<double> (i);
                    sum += x[static_cast<std::size_t> (k - begin)] * ((1.0 - part) * kernel[i] + part * kernel[i + 1]);
                }
                y[n] = static_cast<float> (sum);
            }
            out.write (c, from, y.data(), static_cast<std::int64_t> (y.size()));
        }
        first = end;
    }
    return out;
}

} // namespace bgvl::sync
