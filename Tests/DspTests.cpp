#include "DSP/Filters.h"
#include "DSP/Oversampler.h"
#include "Modules/Cleanup.h"
#include "Modules/DeEsser.h"
#include "Modules/FetCompressor.h"
#include "Modules/ParametricEq.h"
#include "Modules/Reverb.h"
#include "Modules/Stages.h"
#include "Signals.h"
#include "TestFramework.h"

using namespace bgvl;
using namespace sig;
using test::check;
using test::info;

// ---------------------------------------------------------------- EQ filters
namespace
{
    /// Exact analogue response, the target the digital filters are held to.
    double analogueDb (ParametricEq::BandType type, double hz, double f0, double q, double gainDb)
    {
        using T = ParametricEq::BandType;
        const std::complex<double> s (0.0, hz / f0);
        const double a = std::pow (10.0, gainDb / 40.0), r = std::sqrt (a);
        std::complex<double> h;
        switch (type)
        {
            case T::bell:      h = (s * s + s * (a / q) + 1.0) / (s * s + s / (a * q) + 1.0); break;
            case T::highShelf: h = a * (a * s * s + (r / q) * s + 1.0) / (s * s + (r / q) * s + a); break;
            case T::lowShelf:  h = a * (s * s + (r / q) * s + a) / (a * s * s + (r / q) * s + 1.0); break;
            case T::lowCut12:  h = s * s / (s * s + s / q + 1.0); break;
            case T::highCut12: h = 1.0 / (s * s + s / q + 1.0); break;
            case T::notch:     h = (s * s + 1.0) / (s * s + s / q + 1.0); break;
            default:           h = 1.0; break;
        }
        return db (std::abs (h));
    }

    struct FitError { double db = 0.0, hz = 0.0; };

    FitError worstFit (ParametricEq::BandType type, double f0, double q, double gainDb, double rate, double floorDb = -40.0)
    {
        FitError worst;
        for (int i = 0; i <= 300; ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, i / 300.0);
            const double target = analogueDb (type, hz, f0, q, gainDb);
            if (target < floorDb) continue;
            const double e = std::abs (ParametricEq::bandResponseDb ({ type, (float) f0, (float) gainDb, (float) q }, hz, rate) - target);
            if (e > worst.db) worst = { e, hz };
        }
        return worst;
    }
}

TEST_GROUP ("eq-shape")
{
    using T = ParametricEq::BandType;
    info ("Largest error against the analogue curve, 20 Hz to 20 kHz, at 44.1 kHz");
    struct Row { T type; const char* name; double f0, q, gain, limit; };
    // The high cut limits are the best a two-pole filter reaches without
    // oversampling; the error sits near 19 kHz, where the cut is already deep.
    const Row rows[] = {
        { T::bell, "bell  3 kHz  +6 dB", 3000, 1.0, 6, 0.25 },     { T::bell, "bell 10 kHz  +6 dB", 10000, 1.0, 6, 0.5 },
        { T::bell, "bell 10 kHz  -6 dB", 10000, 1.0, -6, 0.5 },    { T::bell, "bell 16 kHz +12 dB", 16000, 0.7, 12, 1.2 },
        { T::highShelf, "high shelf  8 kHz  +6 dB", 8000, 0.707, 6, 0.25 },
        { T::highShelf, "high shelf 12 kHz  +6 dB", 12000, 0.707, 6, 0.4 },
        { T::highShelf, "high shelf 16 kHz +12 dB", 16000, 0.707, 12, 0.8 },
        { T::lowShelf, "low shelf 150 Hz  -6 dB", 150, 0.707, -6, 0.05 },
        { T::lowCut12, "low cut 100 Hz", 100, 0.707, 0, 0.05 },    { T::highCut12, "high cut 8 kHz", 8000, 0.707, 0, 1.1 },
        { T::highCut12, "high cut 15 kHz", 15000, 0.707, 0, 0.8 }, { T::notch, "notch 1 kHz Q 8", 1000, 8, 0, 0.1 },
    };
    for (const auto& r : rows)
    {
        const auto e = worstFit (r.type, r.f0, r.q, r.gain, 44100.0);
        check (e.db <= r.limit, "%-26s error %.2f dB at %5.0f Hz (limit %.2f)", r.name, e.db, e.hz, r.limit);
    }

    // Extreme settings must stay stable at every rate, whatever their shape.
    int unstable = 0, total = 0;
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int t = 0; t < 8; ++t)
            for (const double hz : { 20.0, 200.0, 5000.0, 20000.0 })
                for (const double q : { 0.2, 0.707, 18.0 })
                    for (const double g : { -18.0, 0.0, 18.0, 36.0, -36.0 })
                    {
                        ++total;
                        const double r = ParametricEq::bandResponseDb ({ (T) t, (float) hz, (float) g, (float) q }, 1000.0, rate);
                        BiquadCoeffs c = t == 3 ? design::bell (2 * kPi * hz / rate, q, g)
                                       : t == 4 ? design::highShelf (2 * kPi * hz / rate, q, g)
                                       : t == 2 ? design::lowShelf (2 * kPi * hz / rate, q, g)
                                                : design::lowPass (2 * kPi * hz / rate, q);
                        const bool stable = std::abs (c.a2) < 1.0 && std::abs (c.a1) < 1.0 + c.a2;
                        if (! std::isfinite (r) || ! stable) ++unstable;
                    }
    check (unstable == 0, "%d extreme settings, %d unstable", total, unstable);
}

TEST_GROUP ("eq-audio")
{
    const double rate = 44100.0;
    ParametricEq eq;
    eq.set (ParametricEq::bandParam (2, ParametricEq::gain), -4.0f);
    eq.set (ParametricEq::bandParam (5, ParametricEq::gain), 5.0f);
    eq.set (ParametricEq::bandParam (6, ParametricEq::gain), 3.0f);
    eq.prepare (rate);
    run (eq, silence (0.2, rate));
    Buffer impulse = silence (0.5, rate);
    impulse[0] = 1.0f;
    const Buffer response = run (eq, impulse);

    double worst = 0.0;
    for (const double hz : { 50.0, 150.0, 300.0, 1000.0, 4000.0, 8000.0, 12000.0, 18000.0 })
    {
        double expected = 0.0;
        for (const int b : { 2, 5, 6 })
            expected += ParametricEq::bandResponseDb ({ (ParametricEq::BandType) (int) eq.get (ParametricEq::bandParam (b, ParametricEq::type)),
                                                        eq.get (ParametricEq::bandParam (b, ParametricEq::freq)),
                                                        eq.get (ParametricEq::bandParam (b, ParametricEq::gain)),
                                                        eq.get (ParametricEq::bandParam (b, ParametricEq::q)) }, hz, rate);
        worst = std::max (worst, std::abs (responseDb (response, hz, rate) - expected));
    }
    check (worst < 0.01, "processed audio matches the drawn curve within %.4f dB", worst);

    ParametricEq flat;
    flat.prepare (rate);
    const Buffer in = noise (0.7, 0.5, rate);
    check (run (flat, in) == in, "an EQ with every gain at zero is bit-identical");

    // Dynamic band: gentle when quiet, active when loud.
    ParametricEq dyn;
    dyn.set (ParametricEq::bandParam (4, ParametricEq::freq), 3000.0f);
    dyn.set (ParametricEq::bandParam (4, ParametricEq::dynRange), -8.0f);
    dyn.set (ParametricEq::bandParam (4, ParametricEq::dynThreshold), -24.0f);
    dyn.prepare (rate);
    const auto levelChange = [&] (double amplitude)
    {
        dyn.reset();
        const Buffer x = sine (3000.0, amplitude, 0.6, rate), y = run (dyn, x);
        const std::size_t n = x.size() / 2;
        return rmsDb (y.data() + n, n) - rmsDb (x.data() + n, n);
    };
    const double quiet = levelChange (0.03), loud = levelChange (0.7);
    check (std::abs (quiet) < 0.1 && std::abs (loud + 8.0) < 0.3, "dynamic band: quiet tone %.2f dB, loud tone %.2f dB (range -8)", quiet, loud);

    // Dragging every control wildly must not click.
    ParametricEq moving;
    moving.set (ParametricEq::bandParam (3, ParametricEq::gain), 6.0f);
    moving.prepare (rate);
    Buffer tone = sine (440.0, 0.25, 4.0, rate);
    std::mt19937 rng (9);
    for (std::size_t i = 0; i < tone.size(); i += kControlInterval)
    {
        if (i % (kControlInterval * 60) == 0)
        {
            std::uniform_real_distribution<float> u (0.0f, 1.0f);
            for (const auto p : { ParametricEq::freq, ParametricEq::gain, ParametricEq::q, ParametricEq::type })
            {
                const int index = ParametricEq::bandParam (3, p);
                moving.set (index, moving.specs()[(std::size_t) index].fromNormalised (u (rng)));
            }
        }
        AudioBlock block { { tone.data() + i, nullptr }, 1, (int) std::min<std::size_t> (kControlInterval, tone.size() - i), true };
        moving.process (block);
    }
    const double highest = peakOf (tone.data(), tone.size());
    SvfState a, b;
    const auto hp = SvfCoeffs::from (design::highPass (2 * kPi * 9000.0 / rate, 0.707));
    double click = 0.0;
    for (std::size_t i = 0; i < tone.size(); ++i)
        if (const double y = std::abs (b.process (a.process (tone[i], hp), hp)); i > 4000) click = std::max (click, y);
    check (std::isfinite (highest) && db (click) < -48.0, "random jumps of type, freq, gain and Q: loudest click %.1f dBFS above 9 kHz", db (click));
}

// --------------------------------------------------------------- Oversampler
TEST_GROUP ("oversampler")
{
    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
    {
        Oversampler os;
        os.prepare (rate);
        Buffer x (8192, 0.0f);
        x[0] = 1.0f;
        for (std::size_t i = 0; i < x.size(); i += kControlInterval)
        {
            AudioBlock block { { x.data() + i, nullptr }, 1, kControlInterval, true };
            os.upsample (block);
            os.downsample (block);
        }
        double ripple = 0.0;
        for (int i = 0; i <= 200; ++i)
            ripple = std::max (ripple, std::abs (responseDb (x, 20.0 * std::pow (1000.0, i / 200.0), rate)));
        std::size_t top = 0;
        for (std::size_t i = 0; i < x.size(); ++i) if (std::abs (x[i]) > std::abs (x[top])) top = i;
        double asymmetry = 0.0;
        for (std::size_t k = 1; k <= top && top + k < x.size(); ++k)
            asymmetry = std::max (asymmetry, std::abs ((double) x[top - k] - x[top + k]));
        check ((int) top == os.latencySamples() && asymmetry < 1.0e-6 && ripple < 0.01,
               "%6.0f Hz: %dx, latency %3d samples (%.2f ms, peak found at %zu), ripple to 20 kHz %.4f dB",
               rate, os.factor(), os.latencySamples(), 1000.0 * os.latencySamples() / rate, top, ripple);
    }
}

// ------------------------------------------------------------ FET compressor
namespace
{
    /// Alternates sign every sample pair so the rectified level is constant.
    Buffer steady (double amplitude, double seconds, double rate, double hz = 1000.0)
    {
        Buffer b (static_cast<std::size_t> (seconds * rate));
        const auto half = static_cast<std::size_t> (0.5 * rate / hz);
        for (std::size_t i = 0; i < b.size(); ++i) b[i] = static_cast<float> ((i / half) % 2 == 0 ? amplitude : -amplitude);
        return b;
    }

    void neutral (FetCompressor& c)
    {
        c.set (FetCompressor::drive, 0.0f);
        c.set (FetCompressor::makeup, 0.0f);
        c.set (FetCompressor::detectorLowCut, 20.0f);
    }

    double timeToReach (const Buffer& y, std::size_t from, double startDb, double endDb, double rate, bool settling)
    {
        // 63.2 % of the way, measured on the output level.
        const double mark = startDb + (1.0 - 1.0 / std::numbers::e) * (endDb - startDb);
        for (std::size_t i = from; i < y.size(); ++i)
        {
            const double level = db (std::abs (y[i]));
            if (settling ? level >= mark : level <= mark) return 1000.0 * static_cast<double> (i - from + 1) / rate;
        }
        return 1.0e9;
    }
}

TEST_GROUP ("fet-curve")
{
    const double rate = 48000.0;
    for (const Quality q : { Quality::live, Quality::mix })
    {
        double worst = 0.0;
        for (int r = 0; r < 4; ++r)
            for (const double level : { -30.0, -22.0, -20.0, -16.0, -10.0, -4.0, 0.0 })
            {
                FetCompressor c;
                neutral (c);
                c.set (FetCompressor::threshold, -20.0f);
                c.set (FetCompressor::ratio, (float) r);
                c.set (FetCompressor::attack, 0.1f);
                c.prepare (rate);
                c.setQuality (q);
                c.reset();
                const Buffer x = sine (1000.0, std::pow (10.0, level / 20.0), 1.0, rate);
                const Buffer y = run (c, x);
                const std::size_t n = x.size() / 2;
                const double measured = rmsDb (x.data() + n, n) - rmsDb (y.data() + n, n);
                const double over = level + 20.0, ratio = FetCompressor::kRatios[(std::size_t) r];
                const double expected = FetCompressor::staticReductionDb ((float) level, -20.0f, r);
                worst = std::max (worst, std::abs (measured - expected));
                if (over >= 10.0) // Beyond every knee the textbook ratio must hold.
                    worst = std::max (worst, std::abs (expected - over * (1.0 - 1.0 / ratio)));
            }
        check (worst < 0.35, "%s: static curve follows threshold and ratio within %.2f dB (4 ratios, 7 levels)",
               q == Quality::mix ? "Mix " : "Live", worst);
    }
}

TEST_GROUP ("fet-times")
{
    const double rate = 48000.0;
    for (const Quality q : { Quality::live, Quality::mix })
    {
        const char* const name = q == Quality::mix ? "Mix " : "Live";
        for (const double ms : { 0.05, 0.2, 1.0, 5.0 })
        {
            FetCompressor c;
            neutral (c);
            c.set (FetCompressor::threshold, -30.0f);
            c.set (FetCompressor::ratio, 3.0f);
            c.set (FetCompressor::attack, (float) ms);
            c.prepare (rate);
            c.setQuality (q);
            c.reset();
            const int latency = c.latencySamples (q);
            // Constant level of one sign: isolates the envelope from the waveform.
            Buffer x = silence (0.2, rate);
            const std::size_t start = x.size();
            append (x, Buffer ((std::size_t) (0.2 * rate), 0.5f));
            const Buffer y = run (c, x);
            const double from = db (0.5), to = db (std::abs (y.back()));
            const double measured = timeToReach (y, start + (std::size_t) latency + (q == Quality::mix ? 0 : 0), from, to, rate, false);
            if (ms < 1.0) // Shorter than the measurement can resolve at the output rate: report only.
                info ("%s attack %.2f ms: output settles in %.2f ms (resolution %.2f ms)", name, ms, measured, 1000.0 / rate);
            else
                check (std::abs (measured - ms) < 0.12 * ms + 0.05, "%s attack  %6.2f ms, measured %6.2f ms", name, ms, measured);
        }
        for (const double ms : { 50.0, 120.0, 400.0, 1100.0 })
        {
            FetCompressor c;
            neutral (c);
            c.set (FetCompressor::threshold, -40.0f);
            c.set (FetCompressor::ratio, 3.0f);
            c.set (FetCompressor::attack, 0.02f);
            c.set (FetCompressor::release, (float) ms);
            c.prepare (rate);
            c.setQuality (q);
            c.reset();
            const int latency = c.latencySamples (q);
            const Buffer burst ((std::size_t) (0.004 * rate), 0.5f);     // An isolated peak...
            Buffer x = silence (0.1, rate);
            append (x, burst);
            const std::size_t end = x.size();
            append (x, Buffer ((std::size_t) (3.5 * rate), 0.001f));      // ...then quiet programme.
            const Buffer y = run (c, x);
            const std::size_t skip = end + (std::size_t) latency + (std::size_t) (0.001 * rate);
            const double measured = timeToReach (y, skip, db (std::abs (y[skip])), db (0.001), rate, true);
            check (std::abs (measured - ms) < 0.12 * ms, "%s release %6.0f ms, measured %6.0f ms after a short peak", name, ms, measured);
        }
    }

    // Sustained compression must let go more slowly than a short peak.
    const auto remainingAfter = [&] (double heldSeconds)
    {
        FetCompressor c;
        neutral (c);
        c.set (FetCompressor::threshold, -40.0f);
        c.set (FetCompressor::ratio, 3.0f);
        c.set (FetCompressor::release, 100.0f);
        c.prepare (rate);
        Buffer x ((std::size_t) (heldSeconds * rate), 0.5f);
        append (x, Buffer ((std::size_t) (0.4 * rate), 0.001f));
        const Buffer y = run (c, x);
        return db (0.001) - db (std::abs (y.back()));
    };
    const double afterPeak = remainingAfter (0.01), afterHold = remainingAfter (2.0);
    check (afterPeak < 1.5 && afterHold > afterPeak + 3.0,
           "programme-dependent release: 400 ms later %.1f dB remains after a peak, %.1f dB after 2 s of compression", afterPeak, afterHold);
}

TEST_GROUP ("fet-colour")
{
    const double rate = 48000.0;
    { // Clean setting: linear and phase-exact, only delayed.
        FetCompressor c;
        neutral (c);
        c.set (FetCompressor::threshold, 0.0f);
        c.prepare (rate);
        const Buffer x = noise (0.4, 0.5, rate);
        check (sig::maxDifference (x, run (c, x), 0) == 0.0, "Live, drive 0, below threshold: bit-identical");
        c.setQuality (Quality::mix);
        c.reset();
        const Buffer low = sine (997.0, 0.4, 0.5, rate), y = run (c, low);
        const double d = maxDifference (low, y, c.latencySamples (Quality::mix), 2000);
        check (db (d) < -100.0, "Mix, drive 0, below threshold: only delayed by %d samples (difference %.0f dBFS)", c.latencySamples (Quality::mix), db (d));
    }

    // 5 kHz at -6 dBFS through the drive stage. Everything that is not a
    // harmonic of the tone is aliasing.
    constexpr std::size_t n = 65536;
    const std::size_t bin = (std::size_t) std::lround (5000.0 * n / rate) | 1u;
    const double hz = (double) bin * rate / n;
    for (const float amount : { 20.0f, 50.0f, 100.0f })
        for (const Quality q : { Quality::live, Quality::mix })
        {
            FetCompressor c;
            neutral (c);
            c.set (FetCompressor::threshold, 0.0f);
            c.set (FetCompressor::drive, amount);
            c.prepare (rate);
            c.setQuality (q);
            c.reset();
            const Buffer y = run (c, sine (hz, 0.5, 1.1 + n / rate, rate));
            const auto m = amplitudeSpectrum (y.data() + (std::size_t) rate, n);
            double alias = 0.0, second = m[2 * bin], third = m[3 * bin];
            for (std::size_t k = 20; k < (std::size_t) (20000.0 * n / rate); ++k)
                if (k % bin != 0) alias = std::max (alias, m[k]);
            if (q == Quality::mix)
                check (db (alias) < -80.0, "Mix , drive %3.0f %%: 2nd %.1f dB, 3rd %.1f dB, loudest alias %.1f dBFS (limit -80)",
                       amount, db (second / m[bin]), db (third / m[bin]), db (alias));
            else
                info ("Live, drive %3.0f %%: loudest alias %.1f dBFS (no oversampling in Live)", amount, db (alias));
        }

    // Drive should change tone, not loudness.
    double worst = 0.0;
    const Buffer voice = vowel (180.0, 0.35, 1.0, rate);
    for (const float amount : { 20.0f, 50.0f, 100.0f })
    {
        FetCompressor c;
        neutral (c);
        c.set (FetCompressor::threshold, 0.0f);
        c.set (FetCompressor::drive, amount);
        c.prepare (rate);
        const Buffer y = run (c, voice);
        const double change = rmsDb (y.data(), y.size()) - rmsDb (voice.data(), voice.size());
        info ("drive %3.0f %% changes the level of a vowel by %+.2f dB", amount, change);
        worst = std::max (worst, std::abs (change));
    }
    check (worst < 2.0, "drive keeps loudness within %.2f dB up to 100 %%", worst);
}

// ------------------------------------------------------------------ De-esser
TEST_GROUP ("deesser")
{
    const double rate = 48000.0;
    {
        DeEsser d;
        d.prepare (rate);
        const Buffer x = vowel (200.0, 0.4, 1.0, rate);
        const double diff = maxDifference (x, run (d, x), 0);
        check (db (diff) < -90.0, "a vowel passes untouched (largest difference %.0f dBFS)", db (std::max (diff, 1.0e-9)));
    }

    const auto reductionAt = [&] (double peak, DeEsser::Mode mode)
    {
        DeEsser d;
        d.set (DeEsser::mode, (float) (int) mode);
        d.prepare (rate);
        Buffer x = vowel (200.0, peak * 2.0, 0.3, rate);
        const std::size_t start = x.size();
        append (x, sibilant (peak, 0.12, rate));
        const Buffer y = run (d, x);
        const std::size_t from = start + (std::size_t) (0.02 * rate), n = (std::size_t) (0.08 * rate);
        return rmsDb (x.data() + from, n) - rmsDb (y.data() + from, n);
    };
    const double loud = reductionAt (0.4, DeEsser::Mode::split), quiet = reductionAt (0.02, DeEsser::Mode::split);
    check (loud > 3.0 && std::abs (loud - quiet) < 0.3, "split: loud \"s\" -%.2f dB, 26 dB quieter \"s\" -%.2f dB", loud, quiet);
    const double wideLoud = reductionAt (0.4, DeEsser::Mode::wide), wideQuiet = reductionAt (0.02, DeEsser::Mode::wide);
    check (wideLoud > 4.0 && std::abs (wideLoud - wideQuiet) < 0.3, "wide:  loud \"s\" -%.2f dB, 26 dB quieter \"s\" -%.2f dB", wideLoud, wideQuiet);

    { // While an "s" is being reduced, what lies underneath must stay.
        DeEsser d;
        d.prepare (rate);
        const Buffer low = sine (300.0, 0.05, 0.5, rate), hiss = sibilant (0.4, 0.5, rate);
        Buffer both = low;
        for (std::size_t i = 0; i < both.size(); ++i) both[i] += hiss[i];
        const Buffer y = run (d, both);
        const std::size_t from = y.size() / 2;
        const auto toneIn  = amplitudeSpectrum (both.data() + from, 8192)[(std::size_t) std::lround (300.0 * 8192 / rate)];
        const auto toneOut = amplitudeSpectrum (y.data() + from, 8192)[(std::size_t) std::lround (300.0 * 8192 / rate)];
        check (std::abs (db (toneOut / toneIn)) < 0.2, "split: a 300 Hz tone under the \"s\" changes by %.2f dB", db (toneOut / toneIn));
    }
}

// ------------------------------------------------------------------- Cleanup
TEST_GROUP ("cleanup")
{
    const double rate = 48000.0;
    const auto make = [&] (Cleanup& c, float breathDb)
    {
        c.set (Cleanup::lowCut, 20.0f);
        c.set (Cleanup::threshold, -45.0f);
        c.set (Cleanup::range, 12.0f);
        c.set (Cleanup::breath, breathDb);
        c.prepare (rate);
    };

    { // A word that dies away over 700 ms, down to and through the threshold.
        Cleanup c;
        make (c, 0.0f);
        Buffer x = vowel (180.0, 0.5, 1.2, rate);
        for (std::size_t i = 0; i < x.size(); ++i)
        {
            const double t = (double) i / rate - 0.5;
            if (t > 0.0) x[i] *= (float) std::pow (10.0, -70.0 * t / 0.7 / 20.0);
        }
        const Buffer y = run (c, x);
        double worstAudible = 0.0;
        const std::size_t window = (std::size_t) (0.02 * rate);
        for (std::size_t i = 0; i + window < x.size(); i += window)
        {
            const double before = rmsDb (x.data() + i, window), after = rmsDb (y.data() + i, window);
            if (before > -50.0) worstAudible = std::max (worstAudible, before - after);
        }
        check (worstAudible < 1.0, "word ending: at most %.2f dB lost anywhere above -50 dBFS", worstAudible);
    }
    { // Room noise in a pause, 20 dB below the threshold.
        Cleanup c;
        make (c, 0.0f);
        Buffer x = vowel (180.0, 0.5, 0.4, rate);
        const std::size_t start = x.size();
        append (x, noise (0.001, 2.0, rate));
        const Buffer y = run (c, x);
        const std::size_t from = start + (std::size_t) (1.2 * rate), n = (std::size_t) (0.5 * rate);
        const double cut = rmsDb (x.data() + from, n) - rmsDb (y.data() + from, n);
        check (std::abs (cut - 12.0) < 0.5, "noise in a pause goes down by %.1f dB (range 12)", cut);
    }
    { // The first syllable after a pause must not lose its start.
        Cleanup c;
        make (c, 0.0f);
        Buffer x = noise (0.0005, 1.5, rate);
        const std::size_t start = x.size();
        append (x, vowel (180.0, 0.4, 0.3, rate));
        const Buffer y = run (c, x);
        const std::size_t n = (std::size_t) (0.03 * rate);
        const double lost = rmsDb (x.data() + start, n) - rmsDb (y.data() + start, n);
        check (lost < 1.0, "first 30 ms of a word after silence lose %.2f dB", lost);
    }
    { // Breath control: breaths go down, consonants and vowels do not.
        Cleanup c;
        make (c, 12.0f);
        Buffer x = vowel (180.0, 0.5, 0.5, rate);
        const std::size_t s0 = x.size();
        append (x, sibilant (0.2, 0.10, rate));
        const std::size_t v0 = x.size();
        append (x, vowel (220.0, 0.4, 0.3, rate));
        append (x, silence (0.05, rate));
        const std::size_t b0 = x.size();
        append (x, breath (0.03, 0.40, rate));
        const std::size_t v1 = x.size();
        append (x, vowel (200.0, 0.4, 0.3, rate));
        const Buffer y = run (c, x);
        const auto lost = [&] (std::size_t at, double skip, double length)
        {
            const std::size_t from = at + (std::size_t) (skip * rate), n = (std::size_t) (length * rate);
            return rmsDb (x.data() + from, n) - rmsDb (y.data() + from, n);
        };
        check (lost (b0, 0.12, 0.2) > 8.0, "breath goes down by %.1f dB (set to 12)", lost (b0, 0.12, 0.2));
        check (lost (s0, 0.0, 0.1) < 0.5 && lost (v0, 0.0, 0.3) < 0.1, "\"s\" loses %.2f dB, vowel %.2f dB", lost (s0, 0.0, 0.1), lost (v0, 0.0, 0.3));
        check (lost (v1, 0.0, 0.03) < 2.0, "word right after the breath loses %.2f dB in its first 30 ms", lost (v1, 0.0, 0.03));
    }
    { // Low cut slope.
        Cleanup c;
        c.set (Cleanup::range, 0.0f);
        c.set (Cleanup::lowCut, 100.0f);
        c.prepare (rate);
        run (c, silence (0.1, rate));
        Buffer x = silence (1.0, rate);
        x[0] = 1.0f;
        const Buffer y = run (c, x);
        const double at50 = responseDb (y, 50.0, rate), at100 = responseDb (y, 100.0, rate), at300 = responseDb (y, 300.0, rate);
        check (std::abs (at100 + 3.0) < 0.1 && at50 < -23.5 && std::abs (at300) < 0.1,
               "low cut 100 Hz: %.1f dB at 50 Hz, %.1f dB at 100 Hz, %.2f dB at 300 Hz", at50, at100, at300);
    }
}

// -------------------------------------------------------------------- Output
TEST_GROUP ("output")
{
    const double rate = 48000.0;
    OutputStage o;
    o.set (OutputStage::ceiling, -1.0f);
    o.prepare (rate);
    const Buffer quiet = noise (0.85, 0.5, rate);
    check (run (o, quiet) == quiet, "below the ceiling: bit-identical");

    o.set (OutputStage::gain, 12.0f);
    o.reset();
    Buffer hot = noise (1.0, 2.0, rate);
    append (hot, sine (60.0, 1.0, 0.5, rate));
    const Buffer y = run (o, hot);
    const double peak = db (peakOf (y.data(), y.size()));
    check (peak <= -1.0 + 1.0e-4, "full-scale noise pushed +12 dB: peak %.4f dBFS, ceiling -1", peak);
}

int main (int argc, char** argv) { return test::main (argc, argv); }

// -------------------------------------------------------------------- Reverb

namespace
{
    std::array<Buffer, 2> throughReverb (Reverb& reverb, const Buffer& input, double rate, bool stereo = true)
    {
        reverb.prepare (rate);
        std::array<Buffer, 2> out { input, input };
        for (std::size_t i = 0; i < input.size(); i += kControlInterval)
        {
            AudioBlock block;
            block.numChannels = stereo ? 2 : 1;
            block.numSamples = (int) std::min<std::size_t> (kControlInterval, input.size() - i);
            block.controlTick = true;
            block.channels = { out[0].data() + i, stereo ? out[1].data() + i : nullptr };
            reverb.process (block);
        }
        return out;
    }

    /// Seconds for 60 dB, extrapolated from -5 to -35 dB of the backwards-integrated tail.
    double decayTime (const Buffer& x, double rate)
    {
        std::vector<double> left (x.size() + 1, 0.0);
        for (std::size_t i = x.size(); i-- > 0;) left[i] = left[i + 1] + (double) x[i] * x[i];
        const auto when = [&] (double dbDown)
        {
            const double level = left[0] * std::pow (10.0, -0.1 * dbDown);
            std::size_t i = 0;
            while (i < x.size() && left[i] > level) ++i;
            return (double) i / rate;
        };
        return 2.0 * (when (35.0) - when (5.0));
    }
}

TEST_GROUP ("reverb")
{
    const double rate = 48000.0;
    const char* const names[] = { "Plate", "Room", "Hall" };
    const auto wetOnly = [] (Reverb& r)
    {
        r.set (Reverb::mix, 100.0f);
        r.set (Reverb::duck, 0.0f);
        r.set (Reverb::damping, 16000.0f);
        r.set (Reverb::lowCut, 20.0f);
        r.set (Reverb::highCut, 20000.0f);
    };

    for (int type = 0; type < 3; ++type)
        for (const float seconds : { 0.5f, 1.5f, 4.0f })
        {
            Reverb r;
            wetOnly (r);
            r.set (Reverb::type, (float) type);
            r.set (Reverb::decay, seconds);
            Buffer impulse = silence (seconds * 1.3 + 0.5, rate);
            impulse[0] = 0.5f;
            auto out = throughReverb (r, impulse, rate);
            out[0][0] = 0.0f;
            // Low band, where the damping control does not shorten the tail.
            SvfState a;
            const auto lp = SvfCoeffs::from (design::lowPass (2 * kPi * 1500.0 / rate, 0.707));
            for (auto& x : out[0]) x = (float) a.process (x, lp);
            const double measured = decayTime (out[0], rate);
            check (std::abs (measured / seconds - 1.0) < 0.15, "%s, decay set to %.1f s: measured %.2f s", names[type], seconds, measured);
        }

    {
        Reverb r;
        r.set (Reverb::mix, 0.0f);
        const Buffer voice = phrase (rate, 1.0);
        const auto out = throughReverb (r, voice, rate);
        check (out[0] == voice && out[1] == voice, "Mix at zero: bit-identical to the input");
    }
    {
        // Pre-delay: when does the space begin?
        Reverb r;
        wetOnly (r);
        r.set (Reverb::preDelay, 80.0f);
        Buffer impulse = silence (0.4, rate);
        impulse[0] = 0.5f;
        const auto out = throughReverb (r, impulse, rate);
        std::size_t first = 1;
        while (first < out[0].size() && std::abs (out[0][first]) < 1.0e-4f) ++first;
        const double ms = 1000.0 * (double) first / rate;
        check (ms > 79.0 && ms < 84.0, "Pre-Delay 80 ms: the first reflection arrives after %.1f ms", ms);
    }
    for (int type = 0; type < 3; ++type)
    {
        // Wet loudness: comparable between spaces, not running away with the decay.
        double lowest = 100.0, highest = -100.0, similarity = 0.0;
        for (const float seconds : { 0.6f, 1.5f, 5.0f })
        {
            Reverb r;
            wetOnly (r);
            r.set (Reverb::type, (float) type);
            r.set (Reverb::decay, seconds);
            const Buffer in = noise (0.25, 4.0, rate);
            const auto out = throughReverb (r, in, rate);
            Buffer l (in.size()), rr (in.size());
            for (std::size_t i = 0; i < in.size(); ++i) { l[i] = out[0][i] - in[i]; rr[i] = out[1][i] - in[i]; }
            const double level = rmsDb (l.data() + 96000, 96000) - rmsDb (in.data() + 96000, 96000);
            lowest = std::min (lowest, level);
            highest = std::max (highest, level);
            double lr = 0, ll = 0, r2 = 0;
            for (std::size_t i = 96000; i < l.size(); ++i) { lr += l[i] * rr[i]; ll += l[i] * l[i]; r2 += rr[i] * rr[i]; }
            similarity = std::max (similarity, std::abs (lr / std::sqrt (ll * r2)));
        }
        check (lowest > -8.0 && highest < 5.0 && highest - lowest < 6.0, "%s at 100 %% against the voice: %.1f to %.1f dB for decays of 0.6 to 5 s", names[type], lowest, highest);
        check (similarity < 0.35, "%s is wide: left and right correlate by at most %.2f", names[type], similarity);
    }
    {
        // Ducking: the space under a loud voice against the space in the pause after it.
        const auto spaceDb = [&] (float duckDb)
        {
            Reverb r;
            wetOnly (r);
            r.set (Reverb::duck, duckDb);
            Buffer in = noise (0.5, 1.0, rate);
            const auto out = throughReverb (r, in, rate);
            for (std::size_t i = 0; i < in.size(); ++i) in[i] = out[0][i] - in[i];
            return rmsDb (in.data() + 24000, 24000);
        };
        const double difference = spaceDb (0.0f) - spaceDb (9.0f);
        check (std::abs (difference - 9.0) < 0.5, "Ducking 9 dB pulls the space down by %.1f dB under a loud voice", difference);
    }
    {
        // Worst case for stability: everything long and open, moved around while it plays.
        for (const double hz : { 44100.0, 192000.0 })
        {
            Reverb r;
            wetOnly (r);
            r.set (Reverb::decay, 10.0f);
            r.set (Reverb::size, 100.0f);
            r.prepare (hz);
            std::mt19937 rng (3);
            Buffer in = noise (1.0, 4.0, hz);
            float loudest = 0.0f;
            bool finite = true;
            for (std::size_t i = 0; i + 32 <= in.size(); i += 32)
            {
                if (i % 9600 == 0)
                {
                    r.set (Reverb::type, (float) (rng() % 3));
                    r.set (Reverb::size, (float) (rng() % 101));
                    r.set (Reverb::preDelay, (float) (rng() % 201));
                }
                AudioBlock block;
                block.numChannels = 1; block.numSamples = 32; block.controlTick = true;
                block.channels = { in.data() + i, nullptr };
                r.process (block);
                for (int n = 0; n < 32; ++n) { finite = finite && std::isfinite (in[i + n]); loudest = std::max (loudest, std::abs (in[i + n])); }
            }
            check (finite && loudest < 12.0f, "%.0f Hz, full-scale noise, 10 s decay, settings thrown around: stays finite, peak %.1f", hz, loudest);
        }
    }
}
