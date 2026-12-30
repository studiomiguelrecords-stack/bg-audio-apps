#include "Modules/Tune.h"
#include "Signals.h"
#include "TestFramework.h"

using namespace bgvl;
using namespace sig;
using test::check;
using test::info;

namespace
{
    double noteToHz (double note) { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }

    /// A sung vowel whose pitch follows `noteAt` (seconds to MIDI note), with
    /// band-limited vocal cord pulses, so that everything measured is the module.
    template <typename NoteAt>
    Buffer sing (NoteAt&& noteAt, double seconds, double rate, double peak = 0.4, double formants = 1.0)
    {
        Buffer b (static_cast<std::size_t> (seconds * rate));
        Resonator f1 (600 * formants, 90, rate), f2 (1150 * formants, 110, rate), f3 (2600 * formants, 160, rate);
        double phase = 0.0;
        for (std::size_t i = 0; i < b.size(); ++i)
        {
            const double hz = noteToHz (noteAt (static_cast<double> (i) / rate));
            phase += hz / rate;
            phase -= std::floor (phase);
            const int harmonics = std::min (60, static_cast<int> (0.42 * rate / hz));
            double pulse = 0.0;
            for (int h = 1; h <= harmonics; ++h) pulse += std::cos (2.0 * kPi * h * phase) / (1.0 + 0.03 * h * h * hz * hz / 1.0e5);
            b[i] = static_cast<float> (f1 (pulse) + 0.6 * f2 (pulse) + 0.35 * f3 (pulse));
        }
        scaleToPeak (b, peak);
        return b;
    }

    Buffer throughTune (Tune& tune, const Buffer& input, double rate, Quality quality = Quality::live)
    {
        tune.setQuality (quality);
        tune.prepare (rate);
        Buffer out = input;
        out.resize (input.size() + static_cast<std::size_t> (tune.latencySamples (quality)), 0.0f);
        for (std::size_t i = 0; i < out.size(); i += kControlInterval)
        {
            AudioBlock block { { out.data() + i, nullptr }, 1, static_cast<int> (std::min<std::size_t> (kControlInterval, out.size() - i)), true };
            tune.process (block);
        }
        out.erase (out.begin(), out.begin() + tune.latencySamples (quality));
        return out;
    }

    /// Pitch around one moment as a MIDI note, measured over `span` seconds
    /// near the expected note, independently of the module.
    double measureNote (const Buffer& x, double at, double expected, double rate, double span = 0.06)
    {
        // One wave first, then as many as fit: longer lags measure more exactly.
        const int length = static_cast<int> (0.5 * span * rate), start = static_cast<int> (at * rate) - length;
        const auto match = [&] (int lag)
        {
            double xy = 0.0, xx = 0.0, yy = 0.0;
            for (int i = start; i < start + length; ++i)
            {
                const double a = x[static_cast<std::size_t> (i)], b = x[static_cast<std::size_t> (i + lag)];
                xy += a * b; xx += a * a; yy += b * b;
            }
            return 2.0 * xy / (xx + yy + 1.0e-20);
        };
        double period = rate / noteToHz (expected), tolerance = 0.06;
        for (int waves = 1; waves == 1 || waves * period <= length; waves *= 2)
        {
            const int low = static_cast<int> (waves * period * (1.0 - tolerance)) - 1, high = static_cast<int> (waves * period * (1.0 + tolerance)) + 2;
            int best = low;
            double top = -1.0;
            for (int lag = low; lag <= high; ++lag) if (const double m = match (lag); m > top) { top = m; best = lag; }
            const double before = match (best - 1), after = match (best + 1), curve = before - 2.0 * top + after;
            period = (best + (curve < 0.0 ? 0.5 * (before - after) / curve : 0.0)) / waves;
            tolerance = 0.1 / waves;
        }
        return 69.0 + 12.0 * std::log2 (rate / period / 440.0);
    }

    /// Level of everything that is not a multiple of `hz`, relative to the whole.
    double roughnessDb (const Buffer& x, double hz, double rate, double from, double seconds)
    {
        const std::size_t n = 32768;
        std::vector<std::complex<double>> a (n);
        const auto length = std::min (n, static_cast<std::size_t> (seconds * rate));
        for (std::size_t i = 0; i < length; ++i)
        {
            const double p = 2.0 * kPi * static_cast<double> (i) / static_cast<double> (length);
            const double window = 0.35875 - 0.48829 * std::cos (p) + 0.14128 * std::cos (2 * p) - 0.01168 * std::cos (3 * p);
            a[i] = window * x[static_cast<std::size_t> (from * rate) + i];
        }
        fft (a);
        double all = 0.0, rest = 0.0;
        for (std::size_t k = 4; k < n / 2; ++k)
        {
            const double f = static_cast<double> (k) * rate / static_cast<double> (n), power = std::norm (a[k]);
            all += power;
            if (std::abs (f - hz * std::round (f / hz)) > 6.0 / seconds + 0.003 * f) rest += power;
        }
        return 10.0 * std::log10 (rest / all + 1.0e-20);
    }
}

TEST_GROUP ("tune-pitch")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
        for (const auto quality : { Quality::live, Quality::mix })
        {
            double worst = 0.0, where = 0.0, roughest = -200.0, roughNote = 0.0, input = -200.0;
            for (double note = 41.0; note <= 81.0; note += rate == 48000.0 ? 2.0 : 5.0)
                for (const double off : { -0.4, 0.3 })
                {
                    Tune tune;
                    tune.set (Tune::speed, 0.0f);
                    tune.set (Tune::humanize, 0.0f);
                    const auto in = sing ([&] (double) { return note + off; }, 0.9, rate);
                    const auto out = throughTune (tune, in, rate, quality);
                    const double error = 100.0 * std::abs (measureNote (out, 0.6, note, rate, 0.2) - note);
                    if (error > worst) { worst = error; where = note + off; }
                    const double rough = roughnessDb (out, noteToHz (note), rate, 0.25, 0.5);
                    if (rough > roughest) { roughest = rough; roughNote = note + off; }
                    input = std::max (input, roughnessDb (in, noteToHz (note + off), rate, 0.25, 0.5));
                }
            check (worst < 2.0, "%5.0f Hz, %s: 87 to 880 Hz sung up to 40 cents off lands within %.2f cents of the note (worst at %.1f)", rate, quality == Quality::live ? "Live" : "Mix ", worst, where);
            check (roughest < -30.0, "    what does not belong to the note: %.1f dB (at %.1f; the voice itself %.1f dB)", roughest, roughNote, input);
        }
}

TEST_GROUP ("tune-voice")
{
    const double rate = 48000.0;
    for (const auto quality : { Quality::live, Quality::mix })
    {
        const char* const name = quality == Quality::live ? "Live" : "Mix";
        {
            Tune tune;
            Buffer in = sibilant (0.3, 0.4, rate);
            append (in, silence (0.1, rate));
            append (in, breath (0.05, 0.4, rate));
            append (in, noise (0.2, 0.4, rate));
            const auto out = throughTune (tune, in, rate, quality);
            check (out == in, "%s: consonants, breath, noise and silence pass bit for bit", name);
        }
        {
            Tune tune;
            tune.set (Tune::mix, 0.0f);
            const auto in = phrase (rate, 2.0);
            check (throughTune (tune, in, rate, quality) == in, "%s: Mix at zero is bit-identical to the input, %d samples later", name, tune.latencySamples (quality));
        }
        {
            // Tone: the formants stay where they are when the note moves.
            const auto in = sing ([] (double) { return 50.4; }, 1.0, rate);
            const auto shape = [&] (const Buffer& x)
            {
                std::vector<std::complex<double>> a (32768);
                for (std::size_t i = 0; i < 24000; ++i) a[i] = x[12000 + i] * (0.5 - 0.5 * std::cos (2.0 * kPi * static_cast<double> (i) / 24000.0));
                fft (a);
                std::array<double, 5> bands {};
                const double edges[] = { 300, 850, 1700, 3400, 6000, 12000 };
                for (std::size_t b = 0; b < 5; ++b)
                {
                    for (std::size_t k = static_cast<std::size_t> (edges[b] / rate * 32768); k < static_cast<std::size_t> (edges[b + 1] / rate * 32768); ++k) bands[b] += std::norm (a[k]);
                    bands[b] = 10.0 * std::log10 (bands[b]);
                }
                return bands;
            };
            const auto before = shape (in);
            for (const float semitones : { 0.0f, 3.0f, -3.0f, 7.0f, 12.0f, -12.0f })
            {
                Tune tune;
                tune.set (Tune::speed, 0.0f);
                tune.set (Tune::transpose, semitones);
                const auto after = shape (throughTune (tune, in, rate, quality));
                double largest = 0.0;
                for (std::size_t b = 0; b < 5; ++b) largest = std::max (largest, std::abs (after[b] - before[b]));
                check (largest < (std::abs (semitones) < 1.0f ? 1.5 : std::abs (semitones) < 8.0f ? 4.0 : 7.0), "%s, %+3.0f semitones: tone bands move by %.1f dB at most (%.1f %.1f %.1f %.1f %.1f)", name, semitones, largest,
                       after[0] - before[0], after[1] - before[1], after[2] - before[2], after[3] - before[3], after[4] - before[4]);
            }
        }
        {
            // A melody with gaps, consonants and slides: how much lands on a note?
            Buffer in;
            const double melody[] = { 57.3, 59.8, 52.7, 64.25, 62.35, 48.3, 69.3, 60.7 };
            for (int i = 0; i < 8; ++i)
            {
                append (in, sing ([&] (double t) { return melody[i] - 1.5 * std::exp (-t / 0.03) + 0.25 * std::sin (2 * kPi * 5.5 * t); }, 0.5, rate));
                append (in, i % 2 ? sibilant (0.15, 0.1, rate) : silence (0.1, rate));
            }
            Tune tune;
            tune.set (Tune::speed, 0.0f);
            tune.set (Tune::humanize, 0.0f);
            const auto out = throughTune (tune, in, rate, quality);
            double worst = 0.0;
            for (int i = 0; i < 8; ++i)
                for (double t = 0.15; t < 0.45; t += 0.03)
                    worst = std::max (worst, std::abs (measureNote (out, 0.6 * i + t, std::round (melody[i]), rate) - std::round (melody[i])));
            float largest = 0.0f, step = 0.0f, stepIn = 0.0f;
            for (std::size_t i = 1; i < out.size(); ++i)
            {
                largest = std::max (largest, std::abs (out[i]));
                step = std::max (step, std::abs (out[i] - out[i - 1]));
                stepIn = std::max (stepIn, std::abs (in[i] - in[i - 1]));
            }
            check (worst < 0.12, "%s: a melody with vibrato and slides at Instant: within %.0f cents of the notes", name, 100.0 * worst);
            check (largest < 0.62f && step < 1.6f * stepIn, "%s: no clicks: peak %.2f (voice 0.40), steepest step %.3f (voice %.3f)", name, largest, step, stepIn);
        }
    }
}

TEST_GROUP ("tune-control")
{
    const double rate = 48000.0;
    check (Tune::isAllowed (1, 1, 1) && ! Tune::isAllowed (2, 1, 1) && Tune::isAllowed (60, 9, 2) && ! Tune::isAllowed (61, 9, 2) && Tune::isAllowed (61, 9, 3) == false
               && Tune::isAllowed (68, 9, 3) && Tune::isAllowed (64, 0, 4) && Tune::isAllowed (61, 0, 4),
           "scales hold the right notes, also counted from another key");

    const auto settled = [&] (double sung, const auto& setUp)
    {
        Tune tune;
        tune.set (Tune::speed, 0.0f);
        tune.set (Tune::humanize, 0.0f);
        setUp (tune);
        const auto out = throughTune (tune, sing ([&] (double) { return sung; }, 1.0, rate), rate);
        const double expected = tune.sungNote.load() > 0.0f ? tune.sungNote.load() : sung;
        return measureNote (out, 0.7, expected, rate, 0.2);
    };
    const double chromatic = settled (61.2, [] (Tune&) {});
    const double major = settled (61.2, [] (Tune& t) { t.set (Tune::scale, 1.0f); });
    const double dMajor = settled (61.2, [] (Tune& t) { t.set (Tune::scale, 1.0f); t.set (Tune::key, 2.0f); });
    check (std::abs (chromatic - 61.0) < 0.03 && std::abs (major - 62.0) < 0.03 && std::abs (dMajor - 61.0) < 0.03,
           "61.2 goes to %.2f (Chromatic), %.2f (C Major), %.2f (D Major)", chromatic, major, dMajor);

    const double flexible = settled (61.42, [] (Tune& t) { t.set (Tune::flex, 100.0f); }), caught = settled (61.1, [] (Tune& t) { t.set (Tune::flex, 100.0f); });
    check (std::abs (flexible - 61.42) < 0.05 && std::abs (caught - 61.0) < 0.03, "Flex: far from the note stays (%.2f), near it is caught (%.2f)", flexible, caught);

    // How deep does a 60 cent vibrato remain?
    const auto vibrato = [&] (float speed, float humanize)
    {
        Tune tune;
        tune.set (Tune::speed, speed);
        tune.set (Tune::humanize, humanize);
        const auto out = throughTune (tune, sing ([] (double t) { return 60.0 + 0.3 * std::sin (2 * kPi * 5.5 * t); }, 2.0, rate), rate);
        double low = 200.0, high = 0.0;
        for (double t = 1.0; t < 1.8; t += 0.01) { const double n = measureNote (out, t, 60.0, rate, 0.03); low = std::min (low, n); high = std::max (high, n); }
        return 100.0 * (high - low);
    };
    const double hard = vibrato (0, 0), medium = vibrato (30, 0), human = vibrato (0, 100), slow = vibrato (200, 0);
    check (hard < 12.0 && medium > hard + 8.0 && slow > medium && human > 35.0, "a 60 cent vibrato keeps %.0f cents at Instant, %.0f at 30 ms, %.0f at 200 ms; Instant with Humanize %.0f", hard, medium, slow, human);

    // Speed: time to cover most of a 40 cent error.
    for (const float speed : { 0.0f, 25.0f, 100.0f })
    {
        Tune tune;
        tune.set (Tune::speed, speed);
        tune.set (Tune::humanize, 0.0f);
        const auto out = throughTune (tune, sing ([] (double) { return 60.4; }, 1.5, rate), rate, Quality::mix);
        double reached = 0.02;
        while (reached < 1.2 && std::abs (measureNote (out, reached, 60.0, rate, 0.03) - 60.0) > 0.148) reached += 0.002;
        check (reached < 0.035 + 0.0012 * speed && reached > 0.0006 * speed, "Retune Speed %3.0f ms: two thirds of the way after %.0f ms", speed, 1000.0 * reached);
    }

    std::mt19937 rng (9);
    float largest = 0.0f;
    bool finite = true;
    for (const double fs : { 44100.0, 192000.0 })
        for (const auto quality : { Quality::live, Quality::mix })
        {
            Tune tune;
            tune.setQuality (quality);
            tune.prepare (fs);
            Buffer in = phrase (fs, 2.0);
            append (in, sine (70.0, 0.5, 0.3, fs));
            append (in, sine (1500.0, 0.5, 0.3, fs));
            append (in, noise (0.5, 0.3, fs));
            for (std::size_t i = 0; i + 32 <= in.size(); i += 32)
            {
                if (rng() % 40 == 0)
                    for (int p = 1; p < Tune::numParams; ++p)
                        tune.set (p, tune.specs()[static_cast<std::size_t> (p)].fromNormalised (static_cast<float> (rng() % 1001) * 0.001f));
                Buffer right (in.begin() + static_cast<std::ptrdiff_t> (i), in.begin() + static_cast<std::ptrdiff_t> (i) + 32);
                AudioBlock block { { in.data() + i, right.data() }, 2, 32, true };
                tune.process (block);
                for (std::size_t n = 0; n < 32; ++n) { finite = finite && std::isfinite (in[i + n]); largest = std::max (largest, std::abs (in[i + n])); }
            }
        }
    check (finite && largest < 1.1f, "wild settings while singing, 44.1 and 192 kHz: always finite, highest peak %.2f", largest);
}
