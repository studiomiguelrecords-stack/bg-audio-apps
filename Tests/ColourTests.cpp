#include "Modules/Air.h"
#include "Modules/Saturator.h"
#include "Modules/SmoothCompressor.h"
#include "Signals.h"
#include "TestFramework.h"

using namespace bgvl;
using namespace sig;
using test::check;
using test::info;

namespace
{
    double levelDb (const Buffer& x, std::size_t from, std::size_t count) { return rmsDb (x.data() + from, count); }
}

TEST_GROUP ("smooth")
{
    const double rate = 48000.0;
    for (const int mode : { SmoothCompressor::opto, SmoothCompressor::clean })
    {
        const char* const name = mode == SmoothCompressor::opto ? "Opto" : "Clean";
        double worst = 0.0;
        for (const double peakDb : { -40.0, -25.0, -20.0, -10.0, -3.0 })
        {
            SmoothCompressor c;
            c.set (SmoothCompressor::mode, (float) mode);
            c.set (SmoothCompressor::threshold, -24.0f);
            c.set (SmoothCompressor::ratio, 4.0f);
            c.prepare (rate);
            const Buffer in = sine (1000.0, std::pow (10.0, peakDb / 20.0), 3.0, rate), out = run (c, in);
            const double measured = levelDb (in, 120000, 24000) - levelDb (out, 120000, 24000);
            worst = std::max (worst, std::abs (measured - SmoothCompressor::staticReductionDb ((float) peakDb, -24.0f, 4.0f)));
        }
        check (worst < 0.35, "%s: a steady tone is turned down by what the curve says, within %.2f dB", name, worst);
    }
    {
        // How fast does it let go after a short word and after a long one?
        const auto recovery = [&] (double seconds)
        {
            SmoothCompressor c;
            c.set (SmoothCompressor::threshold, -30.0f);
            c.set (SmoothCompressor::ratio, 6.0f);
            c.prepare (rate);
            Buffer x = sine (1000.0, 0.5, seconds, rate);
            const std::size_t end = x.size();
            append (x, sine (1000.0, 0.005, 14.0, rate)); // Long enough to come all the way back.
            const Buffer y = run (c, x);
            const double rest = levelDb (y, y.size() - 9600, 9600);
            for (std::size_t i = end; i + 480 < y.size(); i += 480) if (levelDb (y, i, 480) > rest - 3.0) return (double) (i - end) / rate;
            return 9.0;
        };
        const double afterWord = recovery (0.15), afterLine = recovery (6.0);
        check (afterWord < 0.9 && afterLine > 1.5 * afterWord, "Opto lets go within %.2f s of a short word and %.2f s of a long line", afterWord, afterLine);
    }
    {
        SmoothCompressor c;
        c.set (SmoothCompressor::mix, 0.0f);
        c.set (SmoothCompressor::threshold, -50.0f);
        c.prepare (rate);
        const Buffer x = phrase (rate, 1.0);
        check (run (c, x) == x, "Mix at zero: bit-identical to the input");
    }
    {
        // What it is for: a performance with loud and quiet words.
        SmoothCompressor c;
        c.set (SmoothCompressor::threshold, -30.0f);
        c.set (SmoothCompressor::ratio, 4.0f);
        c.prepare (rate);
        Buffer x;
        for (int i = 0; i < 6; ++i) append (x, vowel (180.0, i % 2 ? 0.5 : 0.12, 0.8, rate));
        const Buffer y = run (c, x);
        const std::size_t word = (std::size_t) (0.8 * rate), tail = word / 2;
        const auto spread = [&] (const Buffer& b) { return levelDb (b, 5 * word + tail, tail) - levelDb (b, 4 * word + tail, tail); };
        check (spread (y) < spread (x) - 4.0, "loud and quiet words come closer: %.1f dB apart before, %.1f after", spread (x), spread (y));

        c.reset();
        const Buffer tone = run (c, sine (200.0, 0.5, 4.0, rate));
        const auto spectrum = amplitudeSpectrum (tone.data() + 100000, 65536);
        const auto at = [&] (double hz) { double best = 0.0; for (int k = -3; k <= 3; ++k) best = std::max (best, spectrum[(std::size_t) (hz * 65536.0 / rate + k)]); return best; };
        const double distortion = db (at (600.0) / at (200.0));
        check (distortion < -50.0, "10 dB of reduction on a 200 Hz tone leaves the third harmonic at %.1f dB", distortion);
    }
}

TEST_GROUP ("saturator")
{
    const double rate = 48000.0;
    const char* const names[] = { "Tape", "Tube", "Clip" };
    {
        Saturator s;
        s.set (Saturator::drive, 0.0f);
        s.prepare (rate);
        const Buffer x = phrase (rate, 1.0);
        check (run (s, x) == x, "Drive at zero: bit-identical to the input");
    }
    for (int type = 0; type < 3; ++type)
    {
        double lowest = 100.0, highest = -100.0;
        for (const float drive : { 10.0f, 30.0f, 60.0f, 100.0f })
        {
            Saturator s;
            s.set (Saturator::type, (float) type);
            s.set (Saturator::drive, drive);
            s.setQuality (Quality::mix);
            s.prepare (rate);
            Buffer x = phrase (rate, 3.0);
            scaleToPeak (x, 0.355);
            const Buffer y = run (s, x);
            const double change = rmsDb (y.data(), y.size()) - rmsDb (x.data(), x.size());
            lowest = std::min (lowest, change);
            highest = std::max (highest, change);
        }
        check (lowest > -2.0 && highest < 4.5, "%s from 10 to 100 %% drive on a voice: the level moves by %+.1f to %+.1f dB", names[type], lowest, highest);

        // 5 kHz: everything between the harmonics is aliasing.
        Saturator s;
        s.set (Saturator::type, (float) type);
        s.set (Saturator::drive, 40.0f);
        s.setQuality (Quality::mix);
        s.prepare (rate);
        const double hz = 5000.0 / rate * 32768.0;
        const double exact = std::round (hz) * rate / 32768.0;
        const Buffer y = run (s, sine (exact, 0.5, 1.5, rate));
        auto spectrum = amplitudeSpectrum (y.data() + 20000, 32768);
        const int bin = (int) std::round (hz);
        for (int h = 0; h * bin < 16384; ++h) for (int k = -2; k <= 2; ++k) if (h * bin + k >= 0 && h * bin + k < 16384) spectrum[(std::size_t) (h * bin + k)] = 0.0;
        // Up to 20 kHz. What folds back above that is out of hearing and part of the filter's slope.
        const double alias = db (*std::max_element (spectrum.begin(), spectrum.begin() + (int) (20000.0 / rate * 32768.0)));
        check (alias < -80.0, "%s at 40 %% on 5 kHz at -6 dBFS in Mix: loudest alias %.1f dBFS", names[type], alias);
    }
    {
        const auto harmonic = [&] (int type, int n)
        {
            Saturator s;
            s.set (Saturator::type, (float) type);
            s.set (Saturator::drive, 50.0f);
            s.prepare (rate);
            const Buffer y = run (s, sine (375.0, 0.3, 1.5, rate));
            const auto spectrum = amplitudeSpectrum (y.data() + 30000, 32768);
            return db (spectrum[(std::size_t) (256 * n)] / spectrum[256]);
        };
        check (harmonic (0, 2) < -90.0 && harmonic (1, 2) > -30.0, "Tube adds the second harmonic (%.1f dB), Tape does not (%.1f dB)", harmonic (1, 2), harmonic (0, 2));
        info ("third harmonic: Tape %.1f, Tube %.1f, Clip %.1f dB", harmonic (0, 3), harmonic (1, 3), harmonic (2, 3));
    }
    {
        // Half and half must not hollow out the top.
        Saturator s;
        s.set (Saturator::drive, 30.0f);
        s.set (Saturator::mix, 50.0f);
        s.setQuality (Quality::mix);
        s.prepare (rate);
        Buffer impulse = silence (0.2, rate);
        impulse[100] = 0.001f; // Far below where it bends.
        Buffer y = run (s, impulse);
        for (auto& v : y) v *= 1000.0f;
        double lowest = 100.0, highest = -100.0;
        for (double hz = 40.0; hz <= 19000.0; hz *= 1.1) { const double level = responseDb (y, hz, rate); lowest = std::min (lowest, level); highest = std::max (highest, level); }
        check (highest - lowest < 0.3, "Mix at 50 %%: flat within %.2f dB, no comb", highest - lowest);
    }
}

TEST_GROUP ("air")
{
    const double rate = 48000.0;
    const auto change = [&] (const Buffer& x, float amount, float guard)
    {
        Air a;
        a.set (Air::amount, amount);
        a.set (Air::guard, guard);
        a.prepare (rate);
        const Buffer y = run (a, x);
        std::array<SvfState, 6> s; // Steep, or the low end of a vowel leaks into the measurement.
        const auto hp = SvfCoeffs::from (design::highPass (2 * kPi * 9000.0 / rate, 0.707));
        double before = 0.0, after = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) { double u = x[i], v = y[i]; for (int k = 0; k < 3; ++k) { u = s[(std::size_t) k].process (u, hp); v = s[(std::size_t) k + 3].process (v, hp); } if (i > 4800) { before += u * u; after += v * v; } }
        return 10.0 * std::log10 (after / before);
    };
    const Buffer sung = vowel (196.0, 0.4, 1.0, rate), hiss = sibilant (0.3, 1.0, rate);
    const double onVowel = change (sung, 6.0f, 100.0f), onS = change (hiss, 6.0f, 100.0f), unguarded = change (hiss, 6.0f, 0.0f);
    check (onVowel > 2.5 && onS < 0.7 && unguarded > 2.5, "+6 dB of air above 9 kHz: %+.1f dB on a vowel, %+.1f dB on an S (%+.1f without the guard)", onVowel, onS, unguarded);

    Air a;
    a.set (Air::amount, 0.0f);
    a.prepare (rate);
    const Buffer x = phrase (rate, 1.0);
    check (run (a, x) == x, "Air at zero: bit-identical to the input");
}
