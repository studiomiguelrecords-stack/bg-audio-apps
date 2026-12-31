#include "Master/Mastering.h"

#include "MasterSignals.h"
#include "Master/KeyFinder.h"
#include "Master/Match.h"
#include "TestFramework.h"

#include <chrono>

using namespace bgvl;
using namespace bgvl::master;
using sig::Buffer;
using test::check;
using test::info;

namespace
{
    using Stereo = std::array<Buffer, 2>;

    /// Hands audio over in uneven blocks, as control periods.
    template <typename Work>
    void feed (Stereo& audio, Work&& work)
    {
        for (std::size_t at = 0; at < audio[0].size(); at += kControlInterval)
        {
            AudioBlock b;
            b.numChannels = 2;
            b.numSamples = (int) std::min<std::size_t> (kControlInterval, audio[0].size() - at);
            b.controlTick = true;
            b.channels = { audio[0].data() + at, audio[1].data() + at };
            work (b);
        }
    }

    double db (double v) { return std::pow (10.0, v / 20.0); }

    struct Part { double seconds, level; };

    /// The tone of EBU Tech 3341: 1 kHz, the same on both sides, peak level in dBFS.
    Stereo tones (const std::vector<Part>& parts, double rate)
    {
        Buffer b;
        double phase = 0.0;
        for (const auto& p : parts)
            for (int i = 0, n = (int) std::llround (p.seconds * rate); i < n; ++i, phase += 2.0 * sig::kPi * 1000.0 / rate)
                b.push_back (p.level <= -200.0 ? 0.0f : (float) (db (p.level) * std::sin (phase)));
        return { b, b };
    }

    void measure (LoudnessMeter& m, Stereo audio, double rate, bool peaks = false)
    {
        m.prepare (rate, peaks);
        feed (audio, [&] (AudioBlock& b) { m.process (b); });
    }

    void runChain (Chain& c, Stereo& audio, const std::vector<int>& blocks)
    {
        std::size_t at = 0, n = 0;
        while (at < audio[0].size())
        {
            const int count = (int) std::min<std::size_t> ((std::size_t) blocks[n++ % blocks.size()], audio[0].size() - at);
            float* const channels[] = { audio[0].data() + at, audio[1].data() + at };
            c.process (channels, 2, count);
            at += (std::size_t) count;
        }
    }

    double amplitudeAt (const Buffer& b, double hz, double rate, std::size_t from)
    {
        std::complex<double> sum;
        double weight = 0.0;
        const std::size_t n = b.size() - from;
        for (std::size_t i = 0; i < n; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * sig::kPi * (double) i / (double) n);
            sum += w * b[from + i] * std::polar (1.0, -2.0 * sig::kPi * hz * (double) i / rate);
            weight += w;
        }
        return 2.0 * std::abs (sum) / weight;
    }
}

TEST_GROUP ("loudness")
{
    // EBU Tech 3341 (2023), table 1. The numbers are the EBU's own.
    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        LoudnessMeter m;
        for (const double level : { -23.0, -33.0 })
        {
            measure (m, tones ({ { 20.0, level } }, rate), rate);
            check (std::abs (m.integrated - level) <= 0.1 && std::abs (m.momentary - level) <= 0.1 && std::abs (m.shortTerm - level) <= 0.1,
                   "%.1f kHz, tone at %.0f: M %.2f, S %.2f, I %.2f LUFS (case %d, tolerance 0.1)", rate / 1000, level, m.momentary.load(), m.shortTerm.load(), m.integrated.load(), level > -30 ? 1 : 2);
        }
        measure (m, tones ({ { 10, -36 }, { 60, -23 }, { 10, -36 } }, rate), rate);
        check (std::abs (m.integrated + 23.0) <= 0.1, "%.1f kHz, relative gate: %.2f LUFS (case 3)", rate / 1000, m.integrated.load());
        measure (m, tones ({ { 10, -72 }, { 10, -36 }, { 60, -23 }, { 10, -36 }, { 10, -72 } }, rate), rate);
        check (std::abs (m.integrated + 23.0) <= 0.1, "%.1f kHz, absolute gate: %.2f LUFS (case 4)", rate / 1000, m.integrated.load());
        measure (m, tones ({ { 20, -26 }, { 20.1, -20 }, { 20, -26 } }, rate), rate);
        check (std::abs (m.integrated + 23.0) <= 0.1, "%.1f kHz, average: %.2f LUFS (case 5)", rate / 1000, m.integrated.load());
    }

    // EBU Tech 3342, table 1.
    const struct { std::vector<Part> parts; double wanted; } ranges[] = {
        { { { 20, -20 }, { 20, -30 } }, 10.0 }, { { { 20, -20 }, { 20, -15 } }, 5.0 }, { { { 20, -40 }, { 20, -20 } }, 20.0 },
        { { { 20, -50 }, { 20, -35 }, { 20, -20 }, { 20, -35 }, { 20, -50 } }, 15.0 } };
    for (const auto& r : ranges)
    {
        LoudnessMeter m;
        measure (m, tones (r.parts, 48000.0), 48000.0);
        check (std::abs (m.range - r.wanted) <= 1.0, "loudness range %.2f LU, wanted %.0f +-1", m.range.load(), r.wanted);
    }

    LoudnessMeter m;
    measure (m, tones ({ { 5.0, -300 } }, 48000.0), 48000.0);
    check (m.integrated == LoudnessMeter::kNothing, "silence has no loudness");
}

TEST_GROUP ("loudness-windows")
{
    const double rate = 48000.0;
    {
        LoudnessMeter m;
        std::vector<Part> parts;
        for (int i = 0; i < 5; ++i) { parts.push_back ({ 1.34, -20 }); parts.push_back ({ 1.66, -30 }); }
        auto audio = tones (parts, rate);
        m.prepare (rate, false);
        double low = 0.0, high = -100.0, t = 0.0;
        feed (audio, [&] (AudioBlock& b) { m.process (b); t += b.numSamples / rate; if (t > 3.02) { low = std::min (low, (double) m.shortTerm); high = std::max (high, (double) m.shortTerm); } });
        check (low >= -23.1 && high <= -22.9, "short-term stays between %.2f and %.2f LUFS (case 9)", low, high);
    }
    {
        LoudnessMeter m;
        std::vector<Part> parts;
        for (int i = 0; i < 25; ++i) { parts.push_back ({ 0.18, -20 }); parts.push_back ({ 0.22, -30 }); }
        auto audio = tones (parts, rate);
        m.prepare (rate, false);
        double low = 0.0, high = -100.0, t = 0.0;
        feed (audio, [&] (AudioBlock& b) { m.process (b); t += b.numSamples / rate; if (t > 1.0) { low = std::min (low, (double) m.momentary); high = std::max (high, (double) m.momentary); } });
        check (low >= -23.1 && high <= -22.9, "momentary stays between %.2f and %.2f LUFS (case 12)", low, high);
    }
    double worstS = 0.0, worstM = 0.0;
    for (int i = 0; i < 20; ++i)
    {
        LoudnessMeter m;
        measure (m, tones ({ { i * 0.15, -300 }, { 3.0, -23 }, { 1.0, -300 } }, rate), rate);
        worstS = std::max (worstS, std::abs (m.highestShortTerm + 23.0));
        measure (m, tones ({ { i * 0.02, -300 }, { 0.4, -23 }, { 1.0, -300 } }, rate), rate);
        worstM = std::max (worstM, std::abs (m.highestMomentary + 23.0));
    }
    check (worstS <= 0.1, "highest short-term is at most %.3f LU off over 20 segments (case 10)", worstS);
    check (worstM <= 0.1, "highest momentary is at most %.3f LU off over 20 segments (case 13)", worstM);
}

TEST_GROUP ("true-peak")
{
    // EBU Tech 3341, cases 15 to 23. Tolerance +0.2 / -0.4 dB.
    const auto tapered = [] (double part, double amplitude, double degrees, double rate)
    {
        Buffer b ((std::size_t) (0.5 * rate));
        const double fade = 0.010 * rate;
        for (std::size_t i = 0; i < b.size(); ++i)
        {
            const double edge = std::min ({ 1.0, (double) i / fade, (double) (b.size() - 1 - i) / fade });
            b[i] = (float) (amplitude * edge * std::sin (2.0 * sig::kPi * part * (double) i + degrees * sig::kPi / 180.0));
        }
        return b;
    };
    const auto ok = [] (double measured, double wanted) { return measured <= wanted + 0.2 && measured >= wanted - 0.4; };

    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const struct { int number; double part, amplitude, degrees, wanted; } cases[] = {
            { 15, 0.25, 0.5, 0.0, -6.0 }, { 16, 0.25, 0.5, 45.0, -6.0 }, { 17, 1.0 / 6.0, 0.5, 60.0, -6.0 }, { 18, 0.125, 0.5, 67.5, -6.0 }, { 19, 0.25, 1.41, 45.0, 3.0 } };
        for (const auto& c : cases)
        {
            const auto b = tapered (c.part, c.amplitude, c.degrees, rate);
            LoudnessMeter m;
            measure (m, { b, b }, rate, true);
            check (ok (m.truePeak, c.wanted), "%.1f kHz: %.2f dBTP, wanted %.1f (case %d)", rate / 1000, m.truePeak.load(), c.wanted, c.number);
        }
    }

    // Cases 20 to 23: one loud period inside a quieter tone, made at 4 fs.
    {
        const double rate = 48000.0;
        const int n = (int) (4 * rate * 0.2), period = 16, start = n / 2 / 24 * 24; // fs/6 at 4 fs: 24 samples per wave.
        std::vector<double> high ((std::size_t) n);
        for (int i = 0; i < n; ++i)
        {
            const double edge = std::min ({ 1.0, i / 1000.0, (n - 1 - i) / 1000.0 });
            const int after = i - start - period;
            high[(std::size_t) i] = edge * (i >= start && after < 0 ? std::sin (2.0 * sig::kPi * (i - start) / 16.0) : 0.5 * std::sin (2.0 * sig::kPi * (i < start ? i - start : after) / 24.0));
        }
        std::vector<double> kernel;
        for (int k = -256; k <= 256; ++k) // Low-pass just under fs/2.
        {
            const double c = 0.235, x = k == 0 ? c : std::sin (sig::kPi * c * k) / (sig::kPi * k);
            kernel.push_back (x * (0.5 + 0.5 * std::cos (sig::kPi * k / 257.0)));
        }
        for (int offset = 0; offset < 4; ++offset)
        {
            Buffer b;
            for (int i = 256 + offset; i + 256 < n; i += 4)
            {
                double y = 0.0;
                for (int k = 0; k < 513; ++k) y += kernel[(std::size_t) k] * high[(std::size_t) (i - 256 + k)];
                b.push_back ((float) y);
            }
            LoudnessMeter m;
            measure (m, { b, b }, rate, true);
            check (ok (m.truePeak, 0.0), "offset %d: %.2f dBTP, wanted 0.0, independent reading %.2f (case %d)", offset, m.truePeak.load(), referenceTruePeak (b), 20 + offset);
        }
    }
}

TEST_GROUP ("limiter")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto song = makeSong (4.0, rate, 0.9);
        const auto noise = bandLimited (sig::noise (0.9, 1.5, rate), rate);
        Buffer bursts = sig::silence (3.0, rate);
        for (std::size_t i = 0; i < bursts.size(); ++i)
            if ((i / 3000) % 3 == 0) bursts[i] = (float) (0.9 * std::sin (2.0 * sig::kPi * 0.25 * (double) i + 0.8)); // Hard starts at fs/4.
        const struct { const char* name; Stereo audio; } signals[] = { { "song", { song.channels[0], song.channels[1] } }, { "noise", { noise, noise } }, { "bursts", { bursts, bursts } } };
        for (const auto& s : signals)
            for (const float ceiling : { -1.0f, -0.3f })
            {
                Limiter l;
                l.set (Limiter::push, 10.0f);
                l.set (Limiter::ceiling, ceiling);
                l.set (Limiter::release, 40.0f);
                l.prepare (rate);
                auto audio = s.audio;
                feed (audio, [&] (AudioBlock& b) { l.process (b); });
                const double peak = std::max (referenceTruePeak (audio[0]), referenceTruePeak (audio[1]));
                check (peak <= ceiling + 0.1, "%.1f kHz, %s pushed by 10 dB: true peak %.3f dBTP, ceiling %.1f", rate / 1000, s.name, peak, ceiling);
            }
    }

    const double rate = 48000.0;
    {
        Limiter l;
        l.set (Limiter::ceiling, 0.0f);
        l.prepare (rate);
        const auto x = sig::noise (0.4, 1.0, rate);
        Stereo audio { x, x };
        feed (audio, [&] (AudioBlock& b) { l.process (b); });
        const auto late = (std::size_t) l.latencySamples (Quality::mix);
        check (std::equal (x.begin(), x.end() - (std::ptrdiff_t) late, audio[0].begin() + (std::ptrdiff_t) late), "below the ceiling every sample is untouched, %zu samples late (%.1f ms)", late, 1000.0 * (double) late / rate);
    }
    {
        // One click in a quiet tone: how far around it is the tone turned down?
        Limiter l;
        l.set (Limiter::release, 100.0f);
        l.prepare (rate);
        Buffer x (96000, 0.1f);
        for (std::size_t i = 48000; i < 48010; ++i) x[i] = 1.8f;
        Stereo audio { x, x };
        feed (audio, [&] (AudioBlock& b) { l.process (b); });
        const auto at = 48000 + (std::size_t) l.latencySamples (Quality::mix);
        double biggestStep = 0.0;
        for (std::size_t i = 40000; i < 90000; ++i) if (i < at - 1 || i > at + 11) biggestStep = std::max (biggestStep, (double) std::abs (audio[0][i] - audio[0][i - 1]));
        check (audio[0][at - 300] == 0.1f, "nothing moves earlier than the look-ahead");
        check (biggestStep < 0.0015, "the gain moves without steps (largest %.5f of 0.1)", biggestStep);
        check (std::abs (audio[0][at + 28800] - 0.1f) < 0.002f, "0.6 s after a single peak the level is back (%.4f of 0.1)", audio[0][at + 28800]);
    }
    {
        Limiter l;
        l.set (Limiter::push, 6.0f);
        l.prepare (rate);
        const auto x = sig::sine (60.0, 0.9, 3.0, rate);
        Stereo audio { x, x };
        feed (audio, [&] (AudioBlock& b) { l.process (b); });
        const double base = amplitudeAt (audio[0], 60.0, rate, 48000);
        double harmonics = 0.0;
        for (int h = 2; h < 20; ++h) harmonics += std::pow (amplitudeAt (audio[0], 60.0 * h, rate, 48000), 2.0);
        const double percent = 100.0 * std::sqrt (harmonics) / base;
        check (percent < 1.0, "a 60 Hz bass 6 dB over the ceiling: %.3f %% distortion", percent);
    }
}

TEST_GROUP ("tools")
{
    const double rate = 48000.0;
    {
        ToneEq eq;
        const std::vector<std::pair<int, float>> settings { { ToneEq::lowCut, 25.0f }, { ToneEq::lowGain, 2.0f }, { ToneEq::bodyGain, -3.0f }, { ToneEq::presenceGain, 1.5f }, { ToneEq::airGain, 4.0f } };
        for (const auto& [p, v] : settings) eq.set (p, v);
        eq.prepare (rate);
        double worst = 0.0;
        for (const double hz : { 30.0, 60.0, 120.0, 300.0, 1000.0, 3000.0, 8000.0, 14000.0, 19000.0 })
        {
            const auto x = sig::sine (hz, 0.2, 2.0, rate);
            Stereo audio { x, x };
            eq.reset();
            feed (audio, [&] (AudioBlock& b) { eq.process (b); });
            worst = std::max (worst, std::abs (20.0 * std::log10 (amplitudeAt (audio[0], hz, rate, 48000) / 0.2) - eq.responseDb (hz)));
        }
        check (worst < 0.05, "the tone curve on screen is the one in the audio (at most %.4f dB apart)", worst);
        info ("30 Hz %.2f, 60 Hz %.2f, 300 Hz %.2f, 3 kHz %.2f, 14 kHz %.2f dB", eq.responseDb (30), eq.responseDb (60), eq.responseDb (300), eq.responseDb (3000), eq.responseDb (14000));
    }
    {
        double last = 0.0;
        for (const float ratio : { 1.5f, 2.0f, 4.0f })
        {
            Glue g;
            g.set (Glue::threshold, -20.0f);
            g.set (Glue::ratio, ratio);
            g.set (Glue::lowCut, 20.0f);
            g.prepare (rate);
            const auto x = sig::sine (1000.0, db (-8.0), 4.0, rate);
            Stereo audio { x, x };
            feed (audio, [&] (AudioBlock& b) { g.process (b); });
            const double reduction = -8.0 - 20.0 * std::log10 (amplitudeAt (audio[0], 1000.0, rate, 96000)), wanted = 12.0 * (1.0 - 1.0 / ratio);
            check (std::abs (reduction - wanted) < 0.15, "glue %.1f:1, 12 dB over: takes %.2f dB, wanted %.2f", ratio, reduction, wanted);
            last = reduction;
        }
        Glue g;
        g.set (Glue::threshold, -20.0f);
        g.set (Glue::ratio, 4.0f);
        g.set (Glue::lowCut, 20.0f);
        g.set (Glue::amount, 50.0f);
        g.prepare (rate);
        const auto x = sig::sine (1000.0, db (-8.0), 4.0, rate);
        Stereo audio { x, x };
        feed (audio, [&] (AudioBlock& b) { g.process (b); });
        const double half = -8.0 - 20.0 * std::log10 (amplitudeAt (audio[0], 1000.0, rate, 96000));
        check (std::abs (half - 0.5 * last) < 0.1, "amount 50 %% takes half as much: %.2f of %.2f dB", half, last);
    }
    for (const int character : { 0, 1 })
    {
        const auto run = [&] (float amount, double hz, double level)
        {
            Warmth w;
            w.set (Warmth::amount, amount);
            w.set (Warmth::character, (float) character);
            w.prepare (rate);
            const auto x = sig::sine (hz, level, 2.0, rate);
            Stereo audio { x, x };
            feed (audio, [&] (AudioBlock& b) { w.process (b); });
            return std::pair { audio[0], w.latencySamples (Quality::mix) };
        };
        const auto [clean, late] = run (0.0f, 1000.0, 0.3);
        const auto x = sig::sine (1000.0, 0.3, 2.0, rate);
        check (std::equal (x.begin(), x.end() - late, clean.begin() + late), "%s at 0 %%: bit for bit the input, %d samples late", character ? "tube" : "tape", late);

        double before = 0.0;
        for (const float amount : { 25.0f, 50.0f, 100.0f })
        {
            const auto [y, unused] = run (amount, 1000.0, 0.25);
            const double base = amplitudeAt (y, 1000, rate, 48000), second = 100 * amplitudeAt (y, 2000, rate, 48000) / base, third = 100 * amplitudeAt (y, 3000, rate, 48000) / base;
            const double total = std::hypot (second, third);
            check (total > before && (character == 0 ? second < 0.01 : second > third) && std::abs (20 * std::log10 (base / 0.25)) < 1.0,
                   "%s at %.0f %%: 2nd harmonic %.2f %%, 3rd %.2f %%, level %+.2f dB", character ? "tube" : "tape", amount, second, third, 20 * std::log10 (base / 0.25));
            before = total;
        }
        const auto [y, unused] = run (100.0f, 15000.0, 0.5);
        double worst = 0.0;
        for (double hz = 500.0; hz < 14000.0; hz += 500.0) worst = std::max (worst, amplitudeAt (y, hz, rate, 48000));
        check (20 * std::log10 (worst / 0.5) < -70.0, "%s: false tones of a loud 15 kHz sine stay under %.0f dB", character ? "tube" : "tape", 20 * std::log10 (worst / 0.5));
    }
    {
        Width w;
        w.set (Width::monoBelow, 150.0f);
        w.set (Width::width, 150.0f);
        w.prepare (rate);
        const auto side = [&] (double hz)
        {
            const auto x = sig::sine (hz, 0.2, 2.0, rate);
            Buffer inverted (x);
            for (auto& v : inverted) v = -v;
            Stereo audio { x, inverted };
            w.reset();
            feed (audio, [&] (AudioBlock& b) { w.process (b); });
            return 20 * std::log10 (amplitudeAt (audio[0], hz, rate, 48000) / 0.2);
        };
        check (side (30.0) < -20.0, "sides at 30 Hz: %.1f dB, the bass is in the middle", side (30.0));
        check (std::abs (side (2000.0) - 3.52) < 0.1, "sides at 2 kHz: %+.2f dB for 150 %%, wanted +3.52", side (2000.0));
        const auto x = sig::noise (0.3, 1.0, rate);
        Stereo audio { x, x };
        w.reset();
        feed (audio, [&] (AudioBlock& b) { w.process (b); });
        check (audio[0] == x && audio[1] == x, "what is in the middle stays bit for bit the same");
    }
}

TEST_GROUP ("chain")
{
    const auto song = makeSong (6.0, 48000.0, 0.7);
    const auto colour = [] (Chain& c)
    {
        c[toneStage].set (ToneEq::lowGain, 2.0f);
        c[toneStage].set (ToneEq::airGain, 2.0f);
        c[glueStage].set (Glue::threshold, -24.0f);
        c[warmthStage].set (Warmth::amount, 40.0f);
        c[widthStage].set (Width::width, 120.0f);
        c[widthStage].set (Width::monoBelow, 120.0f);
        c[loudnessStage].set (Limiter::push, 6.0f);
    };
    {
        Stereo first, other;
        for (const auto& blocks : { std::vector<int> { 512 }, std::vector<int> { 1, 7, 64, 333, 1024, 31 } })
        {
            Chain c;
            colour (c);
            c.prepare (48000.0);
            Stereo audio { song.channels[0], song.channels[1] };
            runChain (c, audio, blocks);
            (first[0].empty() ? first : other) = audio;
        }
        check (first == other, "the host's block size changes nothing, bit for bit");
    }
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        Chain c;
        c[glueStage].set (Glue::on, 0.0f);
        c[loudnessStage].set (Limiter::ceiling, 0.0f);
        c.prepare (rate);
        Buffer x (30000, 0.0f);
        x[1000] = 0.5f;
        Stereo audio { x, x };
        runChain (c, audio, { 256 });
        const auto at = std::max_element (audio[0].begin(), audio[0].end()) - audio[0].begin();
        check (at - 1000 == c.latencySamples(), "%.1f kHz: a click comes out %d samples late, as reported (%.1f ms)", rate / 1000, (int) (at - 1000), 1000.0 * c.latencySamples() / rate);
        const bool same = std::equal (x.begin(), x.end() - c.latencySamples(), audio[0].begin() + c.latencySamples());
        check (same, "%.1f kHz: with neutral settings nothing else changes, bit for bit", rate / 1000);
    }
    {
        Chain c;
        colour (c);
        c.bypass = 1.0f;
        c.prepare (48000.0);
        Stereo audio { song.channels[0], song.channels[1] };
        runChain (c, audio, { 480 });
        const auto late = c.latencySamples();
        check (std::equal (song.channels[0].begin(), song.channels[0].end() - late, audio[0].begin() + late), "bypass is bit for bit the input");
        c.bypass = 0.0f;
        c.hearOriginal = true;
        c.originalGain = 0.5f;
        audio = { song.channels[0], song.channels[1] };
        runChain (c, audio, { 480 });
        double worst = 0.0;
        for (std::size_t i = 96000; i + (std::size_t) late < audio[0].size(); ++i) worst = std::max (worst, (double) std::abs (audio[0][i + (std::size_t) late] - 0.5f * song.channels[0][i]));
        check (worst < 1.0e-6, "the original can be heard at the loudness of the master");
    }
    {
        // Everything moves at once while a steady tone plays: listen for steps.
        Chain c;
        c.prepare (48000.0);
        auto x = sig::sine (200.0, 0.2, 8.0, 48000.0);
        Stereo audio { x, x };
        std::mt19937 rng (5);
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        double worst = 0.0, last = 0.0, previous = 0.0;
        for (std::size_t at = 0; at + 480 <= x.size(); at += 480)
        {
            if (at % 4800 == 0)
                for (int s = 1; s < numStages; ++s)
                    for (int p = 0; p < (int) c[s].specs().size(); ++p)
                        if (c[s].specs()[(std::size_t) p].id != "push") c[s].set (p, c[s].specs()[(std::size_t) p].fromNormalised (u (rng)));
            float* const channels[] = { audio[0].data() + at, audio[1].data() + at };
            c.process (channels, 2, 480);
            for (std::size_t i = at; i < at + 480; ++i) { const double v = audio[0][i], bend = v - 2.0 * last + previous; worst = std::max (worst, std::abs (bend)); previous = last; last = v; }
        }
        check (worst < 0.02, "random changes ten times a second: largest kink %.4f (the tone itself has %.4f)", worst, 0.2 * std::pow (2 * sig::kPi * 200 / 48000, 2));
    }
    {
        Chain c;
        colour (c);
        c.prepare (48000.0);
        Stereo audio { Buffer (48000, 0.1f), Buffer (48000, 0.1f) };
        audio[0][100] = std::numeric_limits<float>::quiet_NaN();
        audio[1][5000] = std::numeric_limits<float>::infinity();
        audio[0][9000] = 1.0e20f;
        runChain (c, audio, { 128 });
        bool finite = true;
        for (const auto& ch : audio) for (const float v : ch) finite = finite && std::isfinite (v) && std::abs (v) <= 1.0f;
        check (finite, "broken input never reaches the output");
        audio = { sig::sine (1000, 0.1, 2.0, 48000), sig::sine (1000, 0.1, 2.0, 48000) };
        runChain (c, audio, { 128 });
        check (amplitudeAt (audio[0], 1000, 48000, 48000) > 0.05, "and the sound is back afterwards");
    }
}

TEST_GROUP ("path")
{
    constexpr double rate = 48000.0;
    const auto song = makeSong (6.0, rate, 0.4);
    const Stereo dry { song.channels[0], song.channels[1] };
    const auto through = [&] (const std::function<void (Chain&)>& set, Stereo audio, std::vector<int> blocks = { 480 })
    {
        Chain c;
        c[glueStage].set (Glue::on, 0.0f);
        c[loudnessStage].set (Limiter::ceiling, 0.0f);
        set (c);
        c.prepare (rate);
        const auto late = (std::size_t) c.latencySamples();
        for (auto& ch : audio) ch.resize (ch.size() + late, 0.0f);
        runChain (c, audio, blocks);
        for (auto& ch : audio) ch.erase (ch.begin(), ch.begin() + (std::ptrdiff_t) late);
        return audio;
    };
    const auto difference = [] (const Stereo& a, const Stereo& b, auto&& part)
    {
        double worst = 0.0;
        for (std::size_t i = 0; i < a[0].size(); ++i) worst = std::max (worst, std::abs ((double) part (a[0][i], a[1][i]) - (double) part (b[0][i], b[1][i])));
        return worst;
    };
    const auto mid = [] (float l, float r) { return 0.5f * (l + r); };
    const auto side = [] (float l, float r) { return 0.5f * (l - r); };

    std::vector<Order> orders;
    Order o = kUsualOrder;
    std::sort (o.begin(), o.end());
    do orders.push_back (o); while (std::next_permutation (o.begin(), o.end()));
    int kept = 0, inTime = 0;
    for (const auto& order : orders)
    {
        Chain c;
        c.setOrder (order);
        Chain copy;
        copy.setValues (c.values());
        kept += c.order() == order && copy.order() == order;
        // Every order, every route and any mix leaves a neutral chain untouched.
        const auto n = (float) (&order - orders.data());
        const auto out = through ([&] (Chain& x)
        {
            x.setOrder (order);
            for (const int s : { toneStage, glueStage, warmthStage }) { x[s].set (Chain::routeIndex (s), (float) (((int) n + s) % 3)); x[s].set (Chain::mixIndex (s), 4.0f * n); }
        }, dry);
        inTime += out == dry;
    }
    Chain usual;
    usual.setOrder ({ toneStage, toneStage, glueStage, widthStage });
    check (orders.size() == 24 && kept == 24 && usual.order() == kUsualOrder, "all 24 orders are kept, and one that is none is ignored");
    check (inTime == 24, "neutral stages in %d of 24 orders, with any route and mix: bit for bit the input", inTime);

    for (const int s : { toneStage, glueStage, warmthStage })
    {
        const auto work = [s] (Chain& c, Route route, float mix)
        {
            c[toneStage].set (ToneEq::presenceGain, s == toneStage ? 6.0f : 0.0f);
            c[glueStage].set (Glue::on, s == glueStage ? 1.0f : 0.0f);
            c[glueStage].set (Glue::threshold, -34.0f);
            c[glueStage].set (Glue::ratio, 4.0f);
            c[warmthStage].set (Warmth::amount, s == warmthStage ? 80.0f : 0.0f);
            c[s].set (Chain::routeIndex (s), (float) route);
            c[s].set (Chain::mixIndex (s), mix);
        };
        const auto onMid = through ([&] (Chain& c) { work (c, Route::mid, 100.0f); }, dry), onSide = through ([&] (Chain& c) { work (c, Route::side, 100.0f); }, dry);
        check (difference (onMid, dry, side) < 1.0e-6 && difference (onMid, dry, mid) > 0.003, "%s on the middle: the sides stay (%.1e), the middle changes (%.3f)", Chain::name (s), difference (onMid, dry, side), difference (onMid, dry, mid));
        check (difference (onSide, dry, mid) < 1.0e-6 && difference (onSide, dry, side) > 0.0005, "%s on the sides: the middle stays (%.1e), the sides change (%.3f)", Chain::name (s), difference (onSide, dry, mid), difference (onSide, dry, side));
        const auto all = through ([&] (Chain& c) { work (c, Route::stereo, 100.0f); }, dry), half = through ([&] (Chain& c) { work (c, Route::stereo, 50.0f); }, dry), none = through ([&] (Chain& c) { work (c, Route::stereo, 0.0f); }, dry);
        double worst = 0.0;
        for (std::size_t i = 0; i < half[0].size(); ++i) worst = std::max (worst, (double) std::abs (half[0][i] - 0.5f * (all[0][i] + dry[0][i])));
        check (worst < 1.0e-6 && none == dry, "%s at 50 %% mix is exactly halfway (%.1e off), at 0 %% it is the input", Chain::name (s), worst);
    }
    {
        const auto play = [&] (const Order& order) { return through ([&] (Chain& c) { c.setOrder (order); c[toneStage].set (ToneEq::lowGain, 6.0f); c[warmthStage].set (Warmth::amount, 80.0f); }, dry); };
        const double apart = difference (play (kUsualOrder), play ({ warmthStage, glueStage, toneStage, widthStage }), [] (float l, float) { return l; });
        check (apart > 0.003, "warmth before tone sounds different from warmth after it (%.3f)", apart);
    }
    {
        Stereo first, other;
        for (const auto& blocks : { std::vector<int> { 512 }, std::vector<int> { 1, 7, 64, 333, 1024, 31 } })
        {
            const auto out = through ([&] (Chain& c)
            {
                c.setOrder ({ widthStage, warmthStage, toneStage, glueStage });
                c[glueStage].set (Glue::on, 1.0f);
                c[glueStage].set (Glue::threshold, -30.0f);
                c[glueStage].set (Glue::mix, 60.0f);
                c[warmthStage].set (Warmth::amount, 50.0f);
                c[warmthStage].set (Warmth::route, 1.0f);
                c[toneStage].set (ToneEq::airGain, 3.0f);
                c[toneStage].set (ToneEq::route, 2.0f);
            }, dry, blocks);
            (first[0].empty() ? first : other) = out;
        }
        check (first == other, "with a path of its own the block size changes nothing either");
    }
    {
        // The path changes three times a second under a steady tone. A click is a bend that the tone does not have.
        Chain c;
        c[toneStage].set (ToneEq::lowGain, 5.0f);
        c[glueStage].set (Glue::threshold, -30.0f);
        c[glueStage].set (Glue::attack, 3.0f);
        c[warmthStage].set (Warmth::amount, 60.0f);
        c[widthStage].set (Width::width, 150.0f);
        c.prepare (rate);
        const auto left = sig::sine (200.0, 0.2, 20.0, rate), right = sig::sine (200.0, 0.1, 20.0, rate);
        Stereo audio { left, right };
        std::mt19937 rng (9);
        double worst = 0.0, last = 0.0, previous = 0.0;
        int changes = 0;
        for (std::size_t at = 0; at + 480 <= left.size(); at += 480)
        {
            if (at % 16320 == 0)
            {
                c.setOrder (orders[rng() % 24]);
                const int s = 1 + (int) (rng() % 3);
                c[s].set (Chain::routeIndex (s), (float) (rng() % 3));
                c[s].set (Chain::mixIndex (s), (float) (rng() % 101));
                ++changes;
            }
            float* const channels[] = { audio[0].data() + at, audio[1].data() + at };
            c.process (channels, 2, 480);
            for (std::size_t i = at; i < at + 480; ++i) { const double v = audio[0][i], bend = v - 2.0 * last + previous; if (i > 4800) worst = std::max (worst, std::abs (bend)); previous = last; last = v; }
        }
        const double own = 0.35 * std::pow (2 * sig::kPi * 200 / rate, 2);
        check (worst < 2.5 * own, "%d changes of path while it plays: largest kink %.5f, a clean tone of that level has %.5f", changes, worst, own);
    }
}

namespace
{
    /// Drums, a bass and chords with overtones. The chords are given in semitones above the key note.
    struct Chord { int root; bool minor; };
    Song songInKey (int note, const std::vector<Chord>& chords, double rate, double cents = 0.0, bool music = true, double seconds = 16.0, double grit = 0.0)
    {
        Song s;
        s.rate = rate;
        for (auto& c : s.channels) c.resize ((std::size_t) (seconds * rate));
        std::mt19937 rng (5);
        std::uniform_real_distribution<double> u (-1.0, 1.0);
        const double tune = std::pow (2.0, cents / 1200.0);
        for (std::size_t i = 0; i < s.length(); ++i)
        {
            const double t = (double) i / rate, beat = std::fmod (t, 0.5), hat = std::fmod (t, 0.25);
            const auto& chord = chords[(std::size_t) (t / 2.0) % chords.size()];
            const double fade = std::min (1.0, 20.0 * std::fmod (t, 2.0));
            const auto tone = [&] (int semitone, double level, int overtones)
            {
                const double f = 440.0 * tune * std::pow (2.0, (note + chord.root + semitone - 9) / 12.0);
                double sum = 0.0;
                for (int h = 1; h <= overtones; ++h) if (h * f < 0.4 * rate) sum += std::sin (2.0 * sig::kPi * h * f * t + h) / h;
                return level * sum;
            };
            double x = 0.35 * std::exp (-beat * 14.0) * std::sin (2.0 * sig::kPi * 55.0 * beat) + 0.08 * std::exp (-hat * 60.0) * u (rng) + (std::fmod (t + 0.5, 1.0) < 0.15 ? 0.15 * u (rng) : 0.0);
            double side = 0.0;
            if (music)
            {
                x += grit * fade * std::tanh (3.0 * tone (-36, 1.0, 1)); // An 808 driven hard, with strong odd overtones.
                x += fade * (tone (-36, 0.2, 4) + tone (-12, 0.07, 6) + tone (-5, 0.06, 6));
                side = fade * tone (chord.minor ? -9 : -8, 0.05, 6);
            }
            s.channels[0][i] = (float) (x + 1.2 * side);
            s.channels[1][i] = (float) (x + 0.8 * side);
        }
        return s;
    }
    const std::vector<Chord> kInMajor { { 0, false }, { 5, false }, { 7, false }, { 0, false } }, kInMinor { { 0, true }, { 5, true }, { 7, true }, { 0, true } };
}

TEST_GROUP ("key")
{
    const std::atomic<bool> never { false };
    const auto nameOf = [] (const std::optional<SongKey>& k) { return k ? k->text() : std::string ("no clear key"); };
    int right = 0;
    for (int i = 0; i < 24; ++i)
    {
        const auto wanted = *SongKey::fromIndex (i);
        const auto found = findKey (songInKey (wanted.note, wanted.minor ? kInMinor : kInMajor, 48000.0), never);
        if (found == wanted) ++right; else info ("%s was heard as %s", wanted.text().c_str(), nameOf (found).c_str());
    }
    check (right == 24, "%d of 24 keys are found below drums and bass", right);
    right = 0;
    for (int i = 0; i < 24; ++i)
    {
        const auto wanted = *SongKey::fromIndex (i);
        const auto found = findKey (songInKey (wanted.note, wanted.minor ? kInMinor : kInMajor, 48000.0, 0.0, true, 16.0, 0.4), never);
        if (found == wanted) ++right; else info ("%s was heard as %s", wanted.text().c_str(), nameOf (found).c_str());
    }
    check (right == 24, "%d of 24 with a loud, driven 808", right);

    const SongKey a { 9, true };
    for (const double rate : { 44100.0, 88200.0, 96000.0, 192000.0 })
        check (findKey (songInKey (9, kInMinor, rate, 0.0, true, 8.0), never) == a, "A minor at %.1f kHz", rate / 1000.0);
    for (const double cents : { -40.0, -31.8, 20.0, 40.0 }) // 432 Hz is 31.8 cents below.
        check (findKey (songInKey (9, kInMinor, 48000.0, cents), never) == a, "A minor, tuned %+.0f cents", cents);

    // These four chords belong to a key and its relative alike. Both have the same notes.
    const auto either = findKey (songInKey (9, { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, 48000.0), never);
    check (either == a || either == SongKey { 0, false }, "Am F C G is heard as %s", nameOf (either).c_str());

    check (! findKey (songInKey (0, kInMajor, 48000.0, 0.0, false), never), "drums alone have no key");
    Song quiet;
    for (auto& c : quiet.channels) c.assign (480000, 0.0f);
    check (! findKey (quiet, never), "silence has no key");
    for (auto& c : quiet.channels) c.resize (100);
    check (! findKey (quiet, never), "nor has a hundredth of a second");
    std::mt19937 rng (8);
    std::normal_distribution<float> n (0.0f, 0.1f);
    Song noise;
    for (auto& c : noise.channels) { c.resize (480000); for (auto& v : c) v = n (rng); }
    check (! findKey (noise, never), "nor has noise");
    const std::atomic<bool> stopped { true };
    check (! findKey (songInKey (9, kInMinor, 48000.0, 0.0, true, 4.0), stopped), "stops when asked to");
}
TEST_GROUP ("match")
{
    const std::atomic<bool> never { false };
    const auto song = makeSong (20.0, 48000.0, 0.4);
    const auto plain = listenToBalance (song, never);
    // The same song through a tone that is known has to give that tone back.
    const struct { float low, body, presence, air; } tones[] = { { 3, -2, 2, 4 }, { -4, 1, -2, -3 }, { 0, 0, 0, 0 }, { 5, -3, 0, 2 } };
    for (const auto& t : tones)
    {
        Chain c;
        c[glueStage].set (Glue::on, 0.0f);
        c[toneStage].set (ToneEq::lowGain, t.low);
        c[toneStage].set (ToneEq::bodyGain, t.body);
        c[toneStage].set (ToneEq::presenceGain, t.presence);
        c[toneStage].set (ToneEq::airGain, t.air);
        Mastering m;
        Song reference;
        m.render (song, c.values(), reference);
        for (auto& ch : reference.channels) for (auto& x : ch) x *= 0.5f; // Another loudness must not matter.
        const auto wanted = listenToBalance (reference, never);
        const auto found = toneToMatch (*plain, *wanted);
        info ("made with %+.0f %+.0f %+.0f %+.0f dB, found %+.1f %+.1f %+.1f %+.1f (all four together are only loudness)", t.low, t.body, t.presence, t.air, found[0], found[1], found[2], found[3]);
        for (std::size_t g = 0; g < 4; ++g) c[toneStage].set (std::array { ToneEq::lowGain, ToneEq::bodyGain, ToneEq::presenceGain, ToneEq::airGain }[g], found[g]);
        Song matched;
        m.render (song, c.values(), matched);
        const double before = distanceBetween (*plain, *wanted), after = distanceBetween (*listenToBalance (matched, never), *wanted);
        check (after < 0.5 && after <= 0.35 * before + 0.01, "the songs were %.2f dB apart, now %.2f", before, after);
    }
    {
        // At another sample rate the bands lie in the same places. The straight lines between samples cost a little treble.
        Song high;
        high.rate = 96000.0;
        for (std::size_t ch = 0; ch < 2; ++ch)
            for (std::size_t i = 0; i + 1 < song.length(); ++i) { high.channels[ch].push_back (song.channels[ch][i]); high.channels[ch].push_back (0.5f * (song.channels[ch][i] + song.channels[ch][i + 1])); }
        const auto read = listenToBalance (high, never);
        check (read && distanceBetween (*plain, *read) < 0.5, "the same song at 96 kHz reads the same within %.2f dB", distanceBetween (*plain, *read));
    }
    Song quiet;
    for (auto& c : quiet.channels) c.assign (96000, 0.0f);
    check (! listenToBalance (quiet, never), "silence has no tone to match");
    const std::atomic<bool> stopped { true };
    check (! listenToBalance (song, stopped), "it can be stopped");
}

TEST_GROUP ("mastering")
{
    const auto song = makeSong (24.0, 48000.0, 0.6);
    const struct { float target, ceiling; } goals[] = { { -14.0f, -1.0f }, { -23.0f, -1.0f }, { -24.0f, -2.0f }, { -16.0f, -1.0f }, { -9.0f, -1.0f }, { -8.0f, -0.5f } };
    for (const auto& g : goals)
    {
        Chain c;
        c[loudnessStage].set (Limiter::target, g.target);
        c[loudnessStage].set (Limiter::ceiling, g.ceiling);
        c[warmthStage].set (Warmth::amount, 20.0f);
        if (g.target == -9.0f) // One of them takes a path of its own.
        {
            c.setOrder ({ warmthStage, widthStage, glueStage, toneStage });
            c[glueStage].set (Glue::mix, 50.0f);
            c[toneStage].set (ToneEq::airGain, 3.0f);
            c[toneStage].set (ToneEq::route, 2.0f);
        }
        auto values = c.values();
        Mastering m;
        Report r;
        const auto t = std::chrono::steady_clock::now();
        const bool solved = m.solve (song, values, r);
        const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - t).count();
        Song result;
        m.render (song, values, result);
        LoudnessMeter meter;
        measure (meter, { result.channels[0], result.channels[1] }, 48000.0, true);
        const double peak = std::max (referenceTruePeak (result.channels[0]), referenceTruePeak (result.channels[1]));
        check (solved && r.reached && std::abs (meter.integrated - g.target) <= 0.1 && peak <= g.ceiling + 0.1,
               "to %.0f LUFS: the rendered master has %.2f LUFS and %.2f dBTP (ceiling %.1f)", g.target, meter.integrated.load(), peak, g.ceiling);
        check (std::abs (r.loudness - meter.integrated) < 0.02 && std::abs (r.truePeak - meter.truePeak) < 0.05, "the report agrees with the rendered file (%.2f LUFS, %.2f dBTP)", r.loudness, r.truePeak);
        info ("reported %.2f LUFS, %.2f dBTP, range %.1f LU; limiter took %.1f LU, %.1f dB at most; %.2f s for %.0f s of music", r.loudness, r.truePeak, r.range, r.lost, r.highestReduction, took, song.seconds());
    }

}

TEST_GROUP ("mastering-input")
{
    const auto song = makeSong (12.0, 48000.0, 0.6);

    // The same song, delivered quieter or louder, must give the same master.
    Song results[2];
    for (int i = 0; i < 2; ++i)
    {
        auto input = song;
        for (auto& ch : input.channels) for (auto& v : ch) v *= i == 0 ? 1.0f : 0.1f;
        Chain c;
        auto values = c.values();
        Mastering m;
        Report r;
        m.solve (input, values, r);
        m.render (input, values, results[i]);
    }
    double apart = 0.0;
    for (std::size_t i = 0; i < results[0].length(); ++i) apart = std::max (apart, (double) std::abs (results[0].channels[0][i] - results[1].channels[0][i]));
    check (apart < 0.01, "a mix that arrives 20 dB quieter gives the same master (largest difference %.5f)", apart);

    Song quiet = song;
    for (auto& ch : quiet.channels) std::fill (ch.begin(), ch.end(), 0.0f);
    Chain c;
    auto values = c.values();
    Mastering m;
    Report r;
    check (! m.solve (quiet, values, r), "silence is refused instead of being turned up");
    m.cancel = true;
    check (! m.solve (song, values, r), "it can be stopped");
}

TEST_GROUP ("master-cpu")
{
    const auto song = makeSong (30.0, 48000.0, 0.7);
    Chain c;
    c[toneStage].set (ToneEq::lowGain, 2.0f);
    c[toneStage].set (ToneEq::bodyGain, -1.0f);
    c[toneStage].set (ToneEq::presenceGain, 1.0f);
    c[toneStage].set (ToneEq::airGain, 2.0f);
    c[warmthStage].set (Warmth::amount, 40.0f);
    c[widthStage].set (Width::monoBelow, 120.0f);
    c[loudnessStage].set (Limiter::push, 8.0f);
    c.prepare (48000.0);
    Stereo audio { song.channels[0], song.channels[1] };
    const auto t = std::chrono::steady_clock::now();
    runChain (c, audio, { 256 });
    const double percent = 100.0 * std::chrono::duration<double> (std::chrono::steady_clock::now() - t).count() / 30.0;
    {
        const auto whole = makeSong (120.0, 48000.0, 0.6);
        auto values = c.values();
        Mastering m;
        Report r;
        const auto begin = std::chrono::steady_clock::now();
        m.solve (whole, values, r);
        const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - begin).count();
        check (took < 12.0, "measuring two minutes of music takes %.1f s", took);
    }
    check (percent < 5.0, "the whole chain with both meters takes %.2f %% of one core at 48 kHz", percent);
}

int main (int argc, char** argv) { return test::main (argc, argv); }
