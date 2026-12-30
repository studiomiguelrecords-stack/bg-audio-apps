#include "Modules/Delay.h"
#include "Modules/Doubler.h"
#include "Signals.h"
#include "TestFramework.h"

using namespace bgvl;
using namespace sig;
using test::check;
using test::info;

namespace
{
    std::array<Buffer, 2> through (Module& m, const Buffer& left, const Buffer& right)
    {
        std::array<Buffer, 2> audio { left, right };
        for (std::size_t i = 0; i < left.size(); i += kControlInterval)
        {
            AudioBlock block;
            block.channels = { audio[0].data() + i, audio[1].data() + i };
            block.numChannels = 2;
            block.numSamples = (int) std::min<std::size_t> (left.size() - i, kControlInterval);
            block.controlTick = true;
            m.process (block);
        }
        return audio;
    }

    std::size_t loudestAt (const Buffer& x, std::size_t from, std::size_t to)
    {
        std::size_t best = from;
        for (std::size_t i = from; i < std::min (to, x.size()); ++i) if (std::abs (x[i]) > std::abs (x[best])) best = i;
        return best;
    }
}

TEST_GROUP ("delay")
{
    const double rate = 48000.0;
    const auto open = [] (Delay& d)
    {
        d.set (Delay::mix, 100.0f);
        d.set (Delay::lowCut, 20.0f);
        d.set (Delay::highCut, 20000.0f);
        d.set (Delay::duck, 0.0f);
    };
    {
        const double beats[] = { 0.25, 1.0 / 3.0, 0.5, 0.75, 2.0 / 3.0, 1.0, 1.5, 2.0 };
        double worst = 0.0;
        for (const double bpm : { 70.0, 120.0, 140.0 })
            for (int note = 0; note < 8; ++note)
            {
                Delay d;
                open (d);
                d.setTempo (bpm);
                d.set (Delay::note, (float) note);
                d.prepare (rate);
                Buffer x = silence (2.0, rate);
                x[0] = 0.5f;
                const auto y = through (d, x, x);
                worst = std::max (worst, std::abs ((double) loudestAt (y[0], 100, y[0].size()) - 60.0 / bpm * beats[note] * rate));
            }
        check (worst <= 3.0, "8 note values at 3 tempos: the echo lands within %.1f samples of the beat", worst);
    }
    {
        Delay d;
        open (d);
        d.set (Delay::sync, 0.0f);
        d.set (Delay::time, 100.0f);
        d.set (Delay::feedback, 50.0f);
        d.prepare (rate);
        Buffer x = silence (1.0, rate);
        x[0] = 0.5f;
        const auto y = through (d, x, x);
        const auto energy = [&] (int n) { return rmsDb (y[0].data() + n * 4800 - 200, 1000); };
        check (std::abs (energy (2) - energy (1) + 6.0) < 1.0 && std::abs (energy (3) - energy (2) + 6.0) < 1.0, "Repeats at 50 %%: each is %.1f and %.1f dB quieter than the one before", energy (1) - energy (2), energy (2) - energy (3));

        d.set (Delay::type, 1.0f);
        d.reset();
        const auto p = through (d, x, x);
        const auto side = [&] (int n) { return rmsDb (p[0].data() + n * 4800 - 200, 1000) - rmsDb (p[1].data() + n * 4800 - 200, 1000); };
        check (side (1) > 40.0 && side (2) < -40.0 && side (3) > 40.0, "Ping-Pong: left, right, left");
    }
    {
        Delay d;
        d.set (Delay::mix, 0.0f);
        d.prepare (rate);
        const Buffer x = phrase (rate, 1.0);
        const auto y = through (d, x, x);
        check (y[0] == x && y[1] == x, "Mix at zero: bit-identical to the input");
    }
    {
        // The highest feedback for a long time, on every setting: it may never grow.
        Delay d;
        d.set (Delay::mix, 100.0f);
        d.set (Delay::feedback, 90.0f);
        d.set (Delay::sync, 0.0f);
        d.set (Delay::time, 60.0f);
        d.set (Delay::duck, 0.0f);
        d.prepare (rate);
        Buffer x = phrase (rate, 3.0);
        append (x, silence (8.0, rate));
        const auto y = through (d, x, x);
        const double during = peakOf (y[0].data(), 144000), after = db (peakOf (y[0].data() + y[0].size() - 4800, 4800));
        check (during < 8.0 && after < -40.0, "Repeats at 90 %%: peaks at %.1f, and dies away to %.1f dBFS", during, after);
    }
    {
        // A new time while a tone plays. A jump would click.
        Delay d;
        open (d);
        d.setWetOnly (true);
        d.set (Delay::sync, 0.0f);
        d.set (Delay::feedback, 0.0f);
        d.prepare (rate);
        const Buffer x = sine (220.0, 0.3, 4.0, rate);
        std::array<Buffer, 2> y { x, x };
        for (std::size_t i = 0; i < x.size(); i += 32)
        {
            if (i % 9600 == 0) d.set (Delay::time, 60.0f + (float) ((i / 9600 * 137) % 400));
            AudioBlock b;
            b.channels = { y[0].data() + i, y[1].data() + i };
            b.numChannels = 2;
            b.numSamples = 32;
            b.controlTick = true;
            d.process (b);
        }
        SvfState s, t;
        const auto hp = SvfCoeffs::from (design::highPass (2 * kPi * 9000.0 / rate, 0.707));
        double click = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) { const double v = std::abs (t.process (s.process (y[0][i], hp), hp)); if (i > 48000) click = std::max (click, v); }
        check (db (click) < -70.0, "changing the time 15 times on a tone: loudest click %.1f dBFS", db (click));
    }
    {
        Delay d;
        d.set (Delay::mix, 100.0f);
        d.set (Delay::duck, 18.0f);
        d.set (Delay::sync, 0.0f);
        d.set (Delay::time, 400.0f);
        d.setWetOnly (true);
        d.prepare (rate);
        Buffer x = vowel (200.0, 0.4, 1.5, rate);
        append (x, silence (1.0, rate));
        const auto y = through (d, x, x);
        const double under = rmsDb (y[0].data() + 48000, 9600), between = rmsDb (y[0].data() + 72000 + 14400, 4000);
        info ("echo under the voice %.1f dB, right after it %.1f dB", under, between);
        check (between > under + 5.0, "Ducking: the echo comes up by %.1f dB as soon as the voice stops", between - under);
    }
}

TEST_GROUP ("doubler")
{
    const double rate = 48000.0;
    {
        Doubler d;
        d.set (Doubler::mix, 0.0f);
        d.prepare (rate);
        const Buffer x = phrase (rate, 1.0);
        const auto y = through (d, x, x);
        check (y[0] == x && y[1] == x, "Mix at zero: bit-identical to the input");
    }
    for (const float cents : { 5.0f, 12.0f, 30.0f })
    {
        Doubler d;
        d.setWetOnly (true);
        d.set (Doubler::mix, 100.0f);
        d.set (Doubler::detune, cents);
        d.prepare (rate);
        const Buffer x = sine (1000.0, 0.3, 6.0, rate);
        const auto y = through (d, x, x);
        const auto pitch = [&] (const Buffer& b)
        {
            const std::size_t n = 262144;
            const auto s = amplitudeSpectrum (b.data() + 20000, n);
            double sum = 0.0, weighted = 0.0;
            const int centre = (int) (1000.0 * n / rate);
            for (int k = centre - 160; k < centre + 160; ++k) { const double e = s[(std::size_t) k] * s[(std::size_t) k]; sum += e; weighted += e * k; }
            return 1200.0 * std::log2 (weighted / sum * rate / (double) n / 1000.0);
        };
        const double left = pitch (y[0]), right = pitch (y[1]);
        check (std::abs (left - cents) < 0.15 * cents + 0.5 && std::abs (right + 0.93 * cents) < 0.15 * cents + 0.5, "Detune %.0f ct: left %+.1f, right %+.1f", cents, left, right);
    }
    {
        Doubler d;
        d.set (Doubler::mix, 60.0f);
        d.prepare (rate);
        const Buffer x = phrase (rate, 4.0);
        const auto y = through (d, x, x);
        double lr = 0, ll = 0, rr = 0;
        Buffer mono (x.size());
        for (std::size_t i = 0; i < x.size(); ++i) { const double l = y[0][i] - x[i], r = y[1][i] - x[i]; lr += l * r; ll += l * l; rr += r * r; mono[i] = 0.5f * (y[0][i] + y[1][i]); }
        check (std::abs (lr / std::sqrt (ll * rr)) < 0.6 && std::abs (10.0 * std::log10 (ll / rr)) < 1.0, "the copies differ left to right (correlation %.2f) and are equally loud (%.1f dB)", lr / std::sqrt (ll * rr), 10.0 * std::log10 (ll / rr));
        check (rmsDb (mono.data(), mono.size()) > rmsDb (x.data(), x.size()) - 1.0, "folded to mono the voice does not get thinner than %.1f dB", rmsDb (mono.data(), mono.size()) - rmsDb (x.data(), x.size()));
    }
}
