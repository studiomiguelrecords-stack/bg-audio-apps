#include "KeyFinder.h"

#include "Fourier.h"

namespace bgvl::master
{
namespace
{
    constexpr double kLowest = 50.0, kHighest = 1800.0, kBassEnd = 200.0; ///< Hz. Above, overtones say more than notes.
    constexpr int kSize = 8192;
    constexpr double kFaint = 0.2; ///< Of the bass. Chosen on 33 real beats and masters: most stable between the halves of a song.
    using Notes = std::array<double, 12>;

    /// How often each step of the scale is heard, the key note first. After
    /// Temperley, with the plain seventh in minor as pop, trap and folk use it.
    constexpr Notes kMajor { 0.748, 0.060, 0.488, 0.082, 0.670, 0.460, 0.096, 0.715, 0.104, 0.366, 0.057, 0.400 };
    constexpr Notes kMinor { 0.712, 0.084, 0.474, 0.618, 0.049, 0.460, 0.105, 0.747, 0.404, 0.067, 0.360, 0.133 };

    /// The song at about 8 kHz, so that long looks at low notes cost little.
    struct Slow { double rate = 0.0; std::array<std::vector<float>, 2> channels; };

    Slow slowDown (const Song& song, const std::atomic<bool>& cancel)
    {
        const int step = std::max (1, static_cast<int> (song.rate / 8000.0)), half = 6 * step;
        std::vector<float> kernel;
        for (int k = -half; k <= half; ++k)
        {
            const double x = std::numbers::pi * k * 0.7 / step;
            kernel.push_back (static_cast<float> ((k == 0 ? 1.0 : std::sin (x) / x) * 0.7 / step * (0.5 + 0.5 * std::cos (std::numbers::pi * k / (half + 1.0)))));
        }
        Slow slow;
        slow.rate = song.rate / step;
        for (std::size_t ch = 0; ch < 2; ++ch)
        {
            const auto& from = song.channels[ch];
            for (std::size_t at = static_cast<std::size_t> (half); at + static_cast<std::size_t> (half) < from.size() && ! cancel.load (std::memory_order_relaxed); at += static_cast<std::size_t> (step))
            {
                float sum = 0.0f;
                const float* const start = from.data() + at - half;
                for (std::size_t k = 0; k < kernel.size(); ++k) sum += kernel[k] * start[k];
                slow.channels[ch].push_back (sum);
            }
        }
        return slow;
    }

    double likeness (const Notes& heard, const Notes& wanted, int key) noexcept
    {
        double meanA = 0.0, meanB = 0.0, ab = 0.0, aa = 0.0, bb = 0.0;
        for (std::size_t i = 0; i < 12; ++i) { meanA += heard[i] / 12.0; meanB += wanted[i] / 12.0; }
        for (int i = 0; i < 12; ++i)
        {
            const double a = heard[static_cast<std::size_t> ((key + i) % 12)] - meanA, b = wanted[static_cast<std::size_t> (i)] - meanB;
            ab += a * b;
            aa += a * a;
            bb += b * b;
        }
        return aa > 0.0 ? ab / std::sqrt (aa * bb) : 0.0;
    }
}

std::optional<SongKey> findKey (const Song& song, const std::atomic<bool>& cancel)
{
    const auto slow = slowDown (song, cancel);
    const Fourier fourier (kSize);
    const auto window = Fourier::window (kSize);
    std::vector<Fourier::Complex> x (static_cast<std::size_t> (kSize));
    const double width = slow.rate / kSize;
    const int first = static_cast<int> (kLowest / width), last = static_cast<int> (kHighest / width);
    constexpr int kAround = 12;
    std::vector<double> size (static_cast<std::size_t> (last + kAround + 2)), upTo (size.size() + 1);

    // Top of a peak, between the lines of the spectrum.
    const auto peakAt = [&size] (std::size_t n)
    {
        const double a = size[n - 1], c = size[n + 1], bend = a - 2.0 * size[n] + c;
        return static_cast<double> (n) + (bend < 0.0 ? std::clamp (0.5 * (a - c) / bend, -0.5, 0.5) : 0.0);
    };

    // Every steady tone: where it lies in semitones, and how much of its moment it is.
    // The root keeps one loud bass note from drowning the chords.
    struct Tone { double place, share; bool bass, early; };
    std::vector<Tone> tones;
    double moments = 0.0;
    const auto& left = slow.channels[0];
    const auto& right = slow.channels[1];
    for (std::size_t at = 0; at + static_cast<std::size_t> (kSize) <= left.size(); at += static_cast<std::size_t> (kSize) / 2)
    {
        if (cancel.load (std::memory_order_relaxed)) return std::nullopt;
        double power = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i)
        {
            x[i] = { left[at + i] * window[i], right[at + i] * window[i] };
            power += std::norm (x[i]);
        }
        if (power / kSize < 1.0e-7) continue; // A break.
        fourier.transform (x);
        double all = 0.0;
        for (std::size_t k = 0; k < size.size(); ++k)
        {
            size[k] = k == 0 ? 0.0 : std::sqrt (std::norm (x[k]) + std::norm (x[x.size() - k]));
            upTo[k + 1] = upTo[k] + size[k];
            if (static_cast<int> (k) >= first && static_cast<int> (k) <= last) all += size[k];
        }
        if (all <= 0.0) continue;
        moments += 1.0;
        for (int k = std::max (first, kAround); k <= last; ++k)
        {
            const auto n = static_cast<std::size_t> (k);
            if (size[n] <= size[n - 1] || size[n] < size[n + 1]) continue;
            const double around = (upTo[n + kAround + 1] - upTo[n - kAround]) / (2 * kAround + 1), over = size[n] - 2.5 * around;
            if (over <= 0.0) continue; // Drums and noise rise little above what lies around them.
            const double exact = peakAt (n), frequency = width * exact;

            // The overtones of an 808 sound like a fifth and a major third, and would turn every minor
            // beat into major. They lie at the exact multiple, where a third that is played is 14 cents
            // higher. Limiting and gliding smear that, but then they are still far below the bass.
            bool overtone = false;
            for (const int h : { 3, 5, 7 })
            {
                auto low = static_cast<std::size_t> ((k + h / 2) / h);
                if (low < 4) continue;
                if (size[low - 1] > size[low]) --low; else if (size[low + 1] > size[low]) ++low;
                const double cents = std::abs (1200.0 * std::log2 (exact / (h * peakAt (low))));
                overtone = overtone || (h > 3 && cents < 7.0 && size[low] > size[n]) || (cents < 40.0 && size[n] < kFaint * size[low]);
            }
            if (overtone) continue;
            tones.push_back ({ 69.0 + 12.0 * std::log2 (frequency / 440.0), std::sqrt (over / all), frequency < kBassEnd, at < left.size() / 2 });
        }
    }
    if (moments < 3.0) return std::nullopt;

    // Songs are not always tuned to 440 Hz. The tones themselves say how far off they are.
    double real = 0.0, imaginary = 0.0, total = 0.0;
    for (const auto& t : tones)
    {
        const double turn = 2.0 * std::numbers::pi * t.place;
        real += t.share * std::cos (turn);
        imaginary += t.share * std::sin (turn);
        total += t.share;
    }
    const double off = std::atan2 (imaginary, real) / (2.0 * std::numbers::pi);

    struct Answer { SongKey key; double likeness; int notes; };
    const auto listen = [&] (auto&& counts)
    {
        Notes heard {}, bass {};
        double inBass = 0.0;
        for (const auto& t : tones)
        {
            if (! counts (t)) continue;
            const double place = t.place - off, nearest = std::round (place), miss = std::abs (place - nearest);
            const auto note = static_cast<std::size_t> ((static_cast<int> (nearest) % 12 + 12) % 12);
            const double share = t.share * std::max (0.0, 1.0 - 2.0 * miss);
            heard[note] += share;
            if (t.bass) { bass[note] += share; inBass += share; }
        }
        const double most = *std::max_element (heard.begin(), heard.end());
        const auto notes = static_cast<int> (std::count_if (heard.begin(), heard.end(), [most] (double h) { return h > 0.08 * most; }));
        Answer best { {}, 0.0, notes };
        double highest = -1.0;
        for (int i = 0; i < 24; ++i)
        {
            const auto key = *SongKey::fromIndex (i);
            const double like = likeness (heard, key.minor ? kMinor : kMajor, key.note);
            // The bass comes home to the key note. That tells a key from its relative.
            const double home = inBass > 0.0 ? bass[static_cast<std::size_t> (key.note)] / inBass : 0.0;
            if (const double score = like + 0.3 * home; score > highest) { highest = score; best = { key, like, notes }; }
        }
        return best;
    };

    // Clear is what fits well, or what both halves of the song agree on. A kick with a pitch is no song.
    const auto whole = listen ([] (const Tone&) { return true; });
    const auto early = listen ([] (const Tone& t) { return t.early; }), late = listen ([] (const Tone& t) { return ! t.early; });
    const bool agreed = whole.key == early.key && whole.key == late.key;
    if (total / moments < 0.01 || whole.notes < 4 || whole.likeness < (agreed ? 0.4 : 0.55)) return std::nullopt;
    return whole.key;
}
} // namespace bgvl::master
