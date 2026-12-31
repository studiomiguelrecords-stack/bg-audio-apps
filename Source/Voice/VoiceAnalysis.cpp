#include "VoiceAnalysis.h"

#include "../Master/Fourier.h"

namespace bgvl::voice
{
namespace
{
    /// Average spectrum of speech in thirds of an octave from 100 Hz, dB. After
    /// Byrne et al., "An international comparison of long-term average speech
    /// spectra" (1994). Only its shape is used: level and tilt are taken out.
    constexpr float kSpeech[] { 54.4f, 57.7f, 56.8f, 60.2f, 60.3f, 59.0f, 62.1f, 62.1f, 60.5f, 56.8f, 53.7f, 53.0f, 52.0f, 48.7f, 48.1f, 46.8f, 45.6f, 44.5f, 44.3f, 43.7f, 43.4f };

    constexpr int kPerOctave = 6;
    constexpr double kFirst = 100.0;
    constexpr int kPoints = 40; ///< Up to about 9 kHz.
    using Curve = std::array<float, kPoints>;

    double hzOf (double point) { return kFirst * std::exp2 (point / kPerOctave); }

    float speechAt (int point)
    {
        const float at = 0.5f * static_cast<float> (point);
        const auto i = static_cast<std::size_t> (at);
        return i + 1 < std::size (kSpeech) ? kSpeech[i] + (at - static_cast<float> (i)) * (kSpeech[i + 1] - kSpeech[i]) : kSpeech[std::size (kSpeech) - 1];
    }

    float percentile (std::vector<float> v, double share)
    {
        const auto at = v.begin() + static_cast<std::ptrdiff_t> (share * static_cast<double> (v.size() - 1));
        std::nth_element (v.begin(), at, v.end());
        return *at;
    }

    constexpr float kUnknown = -1.0f; ///< No note was sung there.

    /// How far a spectrum rises above ordinary speech, once level and brightness
    /// are taken out. What sticks out is left out of the line, or it would hide itself.
    Curve standOut (const Curve& power)
    {
        Curve d {};
        std::array<bool, kPoints> known, use;
        for (int i = 0; i < kPoints; ++i)
        {
            const auto at = static_cast<std::size_t> (i);
            use[at] = known[at] = power[at] > 0.0f;
            d[at] = known[at] ? powerToDb (power[at]) - speechAt (i) : 0.0f;
        }
        for (int i = 0; i < 4; ++i) use[static_cast<std::size_t> (i)] = false; // Depends on how high somebody sings.
        float slope = 0.0f, base = 0.0f;
        for (int round = 0; round < 4; ++round)
        {
            float n = 0.0f, x = 0.0f, y = 0.0f, xx = 0.0f, xy = 0.0f;
            for (int i = 0; i < kPoints; ++i)
            {
                if (! use[static_cast<std::size_t> (i)]) continue;
                const auto at = static_cast<float> (i);
                const float v = d[static_cast<std::size_t> (i)];
                n += 1.0f; x += at; y += v; xx += at * at; xy += at * v;
            }
            if (n < 12.0f) break;
            slope = (n * xy - x * y) / (n * xx - x * x);
            base = (y - slope * x) / n;
            for (int i = 4; i < kPoints; ++i) use[static_cast<std::size_t> (i)] = known[static_cast<std::size_t> (i)] && std::abs (d[static_cast<std::size_t> (i)] - base - slope * static_cast<float> (i)) < 5.0f;
        }
        for (int i = 0; i < kPoints; ++i) if (known[static_cast<std::size_t> (i)]) d[static_cast<std::size_t> (i)] -= base + slope * static_cast<float> (i);
        return d;
    }
}

namespace
{
    /// The note, from the autocorrelation. 0 when there is none. Takes the spectrum apart.
    float pitchOf (std::vector<master::Fourier::Complex>& spectrum, double rate, const master::Fourier& fourier)
    {
        const std::size_t size = spectrum.size();
        for (std::size_t k = 0; k < size; ++k)
        {
            const double hz = static_cast<double> (std::min (k, size - k)) * rate / static_cast<double> (size);
            spectrum[k] = hz > 60.0 && hz < 1500.0 ? master::Fourier::Complex (std::norm (spectrum[k])) : master::Fourier::Complex (0);
        }
        fourier.transform (spectrum); // The same forwards and backwards: a power spectrum is even.
        const double whole = spectrum[0].real();
        const auto first = static_cast<std::size_t> (rate / 700.0), last = std::min (size / 3, static_cast<std::size_t> (rate / 70.0));
        // The window fades the longer distances. That is undone, near enough.
        const auto at = [&] (std::size_t lag) { const double f = 1.0 - static_cast<double> (lag) / static_cast<double> (size); return spectrum[lag].real() / (f * f * whole); };
        if (whole <= 0.0) return 0.0f;
        double best = 0.0;
        for (std::size_t lag = first; lag <= last; ++lag) if (at (lag) > at (lag - 1) && at (lag) >= at (lag + 1)) best = std::max (best, at (lag));
        if (best < 0.5) return 0.0f;
        for (std::size_t lag = first; lag <= last; ++lag) // The first one nearly as good, or it is an octave too low.
            if (at (lag) > 0.87 * best && at (lag) > at (lag - 1) && at (lag) >= at (lag + 1)) return static_cast<float> (rate / static_cast<double> (lag));
        return 0.0f;
    }
}

Report analyse (std::span<const float> mono, double rate)
{
    Report r;
    if (rate <= 0.0 || mono.size() < static_cast<std::size_t> (rate)) return r;

    // --- The loudest words.
    std::vector<float> peaks;
    const auto step = static_cast<std::size_t> (0.010 * rate);
    for (std::size_t at = 0; at + step <= mono.size(); at += step)
    {
        float p = 0.0f;
        for (std::size_t i = 0; i < step; ++i) p = std::max (p, std::abs (mono[at + i]));
        if (const float db = gainToDb (p); db > -55.0f) peaks.push_back (db);
    }
    if (peaks.size() < 100) return r;
    r.peakDb = percentile (peaks, 0.98);

    // --- One spectrum for every short moment.
    int size = 1024;
    while (size < 0.07 * rate) size *= 2;
    const master::Fourier fourier (size);
    const auto window = master::Fourier::window (size);
    const double width = rate / size;
    struct Look { float level = kSilenceDb, high = 0.0f, low = 0.0f, pitch = 0.0f; Curve bands {}; };
    std::vector<Look> looks;
    std::vector<std::vector<float>> tops; ///< 2.5 to 14 kHz, in the same steps.
    constexpr double kTopFirst = 2500.0;
    constexpr int kTopPoints = 15;
    std::vector<master::Fourier::Complex> x (static_cast<std::size_t> (size));
    std::vector<double> upTo (static_cast<std::size_t> (size / 2) + 1);
    const auto between = [&] (double from, double to)
    {
        // Power between two frequencies, also when they are closer than the lines of the spectrum.
        const auto at = [&] (double hz)
        {
            const double p = std::clamp (hz / width, 0.0, static_cast<double> (upTo.size() - 1));
            const auto i = std::min (static_cast<std::size_t> (p), upTo.size() - 2);
            return upTo[i] + (p - static_cast<double> (i)) * (upTo[i + 1] - upTo[i]);
        };
        return static_cast<float> (at (to) - at (from));
    };
    const double third = std::exp2 (1.0 / 6.0);
    for (std::size_t at = 0; at + static_cast<std::size_t> (size) <= mono.size(); at += static_cast<std::size_t> (size / 2))
    {
        double sum = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i)
        {
            sum += static_cast<double> (mono[at + i]) * mono[at + i];
            x[i] = mono[at + i] * window[i];
        }
        Look look;
        look.level = powerToDb (static_cast<float> (sum / size));
        std::vector<float> top;
        if (look.level > -90.0f)
        {
            fourier.transform (x);
            upTo[0] = 0.0;
            for (std::size_t k = 0; k + 1 < upTo.size(); ++k) upTo[k + 1] = upTo[k] + (k == 0 ? 0.0 : static_cast<double> (std::norm (x[k])) / size / size);
            for (int i = 0; i < kPoints; ++i) look.bands[static_cast<std::size_t> (i)] = between (hzOf (i) / third, hzOf (i) * third);
            look.pitch = pitchOf (x, rate, fourier);
            look.low = between (100.0, 2500.0);
            look.high = between (3500.0, std::min (14000.0, 0.45 * rate));
            for (int i = 0; i < kTopPoints; ++i)
            {
                const double hz = kTopFirst * std::exp2 (static_cast<double> (i) / kPerOctave);
                top.push_back (hz * third < 0.45 * rate ? between (hz / third, hz * third) : 0.0f);
            }
        }
        looks.push_back (look);
        tops.push_back (std::move (top));
    }
    std::vector<float> levels;
    for (const auto& l : looks) if (l.level > -90.0f) levels.push_back (l.level);
    if (levels.size() < 8) return r;
    const float loud = percentile (levels, 0.9);

    // --- The room. Pauses are far below the voice, or at least always equally loud.
    const float quiet = percentile (levels, 0.04);
    const bool steady = percentile (levels, 0.08) - percentile (levels, 0.02) < 2.0f;
    if (quiet < loud - (steady ? 14.0f : 24.0f)) r.noiseDb = quiet;

    // --- Vowels, in two halves. A bump has to be there in both, or it was a single note.
    std::vector<std::size_t> sung;
    for (std::size_t i = 0; i < looks.size(); ++i) if (looks[i].level > loud - 18.0f && looks[i].low > 2.0f * looks[i].high) sung.push_back (i);
    r.seconds = static_cast<float> (static_cast<double> (sung.size()) * 0.5 * size / rate);
    r.heard = r.seconds >= 1.0f;
    if (! r.heard) return r;

    // The strength of single overtones, as if every frequency was sung equally often.
    // Otherwise a favourite note looks like a room that booms. The fundamental says
    // how somebody sings, not what the microphone does, and does not count.
    std::vector<std::size_t> notes;
    for (const auto i : sung) if (looks[i].pitch > 0.0f) notes.push_back (i);
    const double perSecond = rate / (0.5 * size);
    r.toneHeard = static_cast<double> (notes.size()) >= 4.0 * perSecond;
    if (r.toneHeard)
    {
    std::array<Curve, 3> power {}, weight {};
    std::array<int, kPoints> times {};
    for (std::size_t n = 0; n < notes.size(); ++n)
    {
        const auto& look = looks[notes[n]];
        for (std::size_t i = 0; i < static_cast<std::size_t> (kPoints); ++i)
        {
            const double from = hzOf (static_cast<double> (i)) / third, to = hzOf (static_cast<double> (i)) * third;
            const int first = std::max (2, static_cast<int> (std::ceil (from / look.pitch))), last = static_cast<int> (std::floor (to / look.pitch));
            if (last < first || from < look.pitch * 1.15) continue;
            const auto p = static_cast<float> (look.bands[i] / (last - first + 1) * (to - from) / look.pitch);
            ++times[i];
            for (const std::size_t part : { std::size_t (0), std::size_t (n < notes.size() / 2 ? 1 : 2) }) { power[part][i] += p; weight[part][i] += look.low; }
        }
    }
    for (std::size_t part = 0; part < 3; ++part)
        for (std::size_t i = 0; i < static_cast<std::size_t> (kPoints); ++i)
            power[part][i] = times[i] > 1.2 * perSecond && weight[part][i] > 0.0f ? power[part][i] / weight[part][i] : kUnknown;
    const auto all = standOut (power[0]), first = standOut (power[1]), second = standOut (power[2]);
    // It also has to stand above its surroundings, from two thirds of an octave to
    // one and a half away. Voices differ a lot over wider stretches, and that is no fault.
    const auto locally = [&power] (const Curve& c, std::size_t at)
    {
        if (power[0][at] <= 0.0f) return -99.0f;
        const int i = static_cast<int> (at);
        const auto side = [&] (int from, int to)
        {
            float sum = 0.0f;
            int n = 0;
            for (int k = std::max (3, from); k <= std::min (kPoints - 1, to); ++k) if (power[0][static_cast<std::size_t> (k)] > 0.0f) { sum += c[static_cast<std::size_t> (k)]; ++n; }
            return n >= 2 ? std::optional (sum / static_cast<float> (n)) : std::nullopt;
        };
        const auto below = side (i - 9, i - 4), above = side (i + 4, i + 9);
        if (! below && ! above) return -99.0f;
        const float around = below && above ? 0.5f * (*below + *above) : below ? *below : above.value_or (0.0f);
        return std::min (c[at] - around, c[at] + 3.0f);
    };
    const auto both = [&] (std::size_t i) { return std::min ({ locally (all, i), locally (first, i) + 1.5f, locally (second, i) + 1.5f }); };

    std::vector<Report::Bump> found;
    for (std::size_t i = 5; i + 1 < static_cast<std::size_t> (kPoints); ++i)
    {
        const float over = both (i);
        if (over < both (i - 1) || over < both (i + 1)) continue;
        const auto hz = static_cast<float> (hzOf (static_cast<double> (i)));
        if (hz >= 1800.0f)
        {
            if (hz < 7000.0f && over >= 4.5f && over > r.harshOver) { r.harshOver = over; r.harshFreq = hz; }
            continue;
        }
        if (over < 4.5f) continue;
        std::size_t from = i, to = i;
        while (from > 0 && both (from - 1) > 0.5f * over) --from;
        while (to + 1 < static_cast<std::size_t> (kPoints) && both (to + 1) > 0.5f * over) ++to;
        const float octaves = static_cast<float> (to - from + 1) / kPerOctave;
        found.push_back ({ hz, over, -std::clamp (0.6f * (over - 1.0f), 1.5f, 5.0f), std::clamp (1.4f / octaves, 0.8f, 3.5f) });
    }
    if (r.harshOver > 0.0f) r.smooth = std::clamp (20.0f + 6.0f * (r.harshOver - 3.0f), 30.0f, 70.0f);
    std::sort (found.begin(), found.end(), [] (const auto& a, const auto& b) { return a.over > b.over; });
    for (const auto& b : found)
        if (r.bumps.size() < 3 && std::none_of (r.bumps.begin(), r.bumps.end(), [&] (const auto& o) { return std::abs (std::log2 (o.freq / b.freq)) < 0.6f; })) r.bumps.push_back (b);
    }

    // --- Every "s".
    std::vector<double> hiss (static_cast<std::size_t> (kTopPoints)), room (hiss.size());
    if (r.noiseDb)
    {
        int n = 0;
        for (std::size_t i = 0; i < looks.size(); ++i)
            if (looks[i].level > -90.0f && looks[i].level < quiet + 1.5f) { ++n; for (std::size_t k = 0; k < room.size(); ++k) room[k] += tops[i][k]; }
        for (auto& x : room) x /= std::max (1, n);
    }
    std::vector<float> loudness;
    for (std::size_t i = 0; i < looks.size(); ++i)
    {
        if (looks[i].level < loud - 32.0f || looks[i].high < 2.0f * looks[i].low) continue;
        for (std::size_t k = 0; k < hiss.size(); ++k) hiss[k] += std::max (0.0, tops[i][k] - 1.5 * room[k]) / std::max (1.0e-12f, looks[i].high);
        loudness.push_back (looks[i].level);
    }
    if (loudness.size() >= 4)
    {
        double all = 0.0, sum = 0.0;
        for (const double h : hiss) all += h;
        std::size_t edge = 0;
        while (edge + 1 < hiss.size() && sum + hiss[edge] < 0.12 * all) sum += hiss[edge++];
        r.essFreq = static_cast<float> (kTopFirst * std::exp2 ((static_cast<double> (edge) - 0.5) / kPerOctave));
        r.essLevelDb = percentile (loudness, 0.8) - loud;
    }
    return r;
}

} // namespace bgvl::voice
