#include "Engine/ChainController.h"
#include "Voice/Recorder.h"
#include "Voice/VoiceAnalysis.h"
#include "Voice/VoiceFit.h"

#include "Signals.h"
#include "TestFramework.h"

#include <chrono>
#include <thread>

using namespace bgvl;
using sig::Buffer;
using test::check;
using test::info;

namespace
{
    /// Boosts a place, as a small room or a cheap microphone does.
    Buffer withBump (Buffer x, double hz, double q, double db, double rate)
    {
        const auto c = SvfCoeffs::from (design::bell (2.0 * sig::kPi * hz / rate, q, db));
        SvfState s;
        for (auto& v : x) v = static_cast<float> (s.process (v, c));
        return x;
    }

    /// A voice with the average spectrum of speech: pulses of changing pitch, shaped, with an "s" and pauses.
    Buffer speech (double rate, double seconds, double essHz = 6500.0, double room = 0.0002, double essPeak = 0.12, unsigned seed = 1)
    {
        std::mt19937 rng (seed);
        std::uniform_real_distribution<double> u (0.0, 1.0);
        Buffer out;
        const auto tilt1 = SvfCoeffs::from (design::lowPass (2.0 * sig::kPi * 600.0 / rate, 0.6));
        const auto cut = SvfCoeffs::from (design::highPass (2.0 * sig::kPi * 90.0 / rate, 0.7));
        while (static_cast<double> (out.size()) < seconds * rate)
        {
            Buffer word (static_cast<std::size_t> ((0.25 + 0.25 * u (rng)) * rate));
            SvfState a, b;
            double phase = 0.0, hz = 105.0 + 90.0 * u (rng);
            const double glide = (u (rng) - 0.5) * 60.0 / static_cast<double> (word.size());
            for (std::size_t i = 0; i < word.size(); ++i)
            {
                hz += glide;
                phase += hz / rate;
                double x = 0.0;
                if (phase >= 1.0) { phase -= 1.0; x = 1.0; }
                // Pulses fall by 12 dB per octave above 600 Hz, a part of them stays, as in the average voice.
                const double y = a.process (x, tilt1) + 0.020 * x;
                word[i] = static_cast<float> (b.process (y, cut) * std::pow (std::sin (sig::kPi * static_cast<double> (i) / static_cast<double> (word.size())), 0.3));
            }
            word = withBump (withBump (std::move (word), 1000.0, 0.9, -4.0, rate), 4000.0, 0.7, 7.0, rate); // What is left to the average voice.
            sig::scaleToPeak (word, 0.3 + 0.2 * u (rng));
            sig::append (out, word);
            Buffer s = sig::noise (1.0, 0.10, rate, static_cast<unsigned> (rng()));
            sig::Resonator r (essHz * 1.2, essHz * 0.35, rate);
            const auto hp = SvfCoeffs::from (design::highPass (2.0 * sig::kPi * essHz / rate, 1.0));
            SvfState h, h2;
            for (auto& v : s) v = static_cast<float> (h2.process (h.process (r (v), hp), hp));
            sig::scaleToPeak (s, essPeak);
            sig::append (out, s);
            if (u (rng) < 0.5) sig::append (out, sig::silence (0.25, rate));
        }
        out.resize (static_cast<std::size_t> (seconds * rate));
        const auto air = sig::noise (room * 1.732, seconds, rate, 99);
        for (std::size_t i = 0; i < out.size(); ++i) out[i] += air[i];
        return out;
    }
}

TEST_GROUP ("voice-fit")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        VoiceFit fit;
        fit.prepare (rate);
        const auto x = sig::phrase (rate, 1.0);
        check (sig::run (fit, x) == x, "%.0f Hz: the default settings pass the voice bit for bit", rate);
    }
    const double rate = 48000.0;
    VoiceFit fit;
    fit.set (VoiceFit::freq1, 400.0f);
    fit.set (VoiceFit::gain1, -4.0f);
    fit.prepare (rate);
    const auto y = sig::run (fit, sig::sine (400.0, 0.3, 1.0, rate));
    const double cut = sig::rmsDb (y.data() + 24000, 24000) - sig::db (0.3 / std::sqrt (2.0));
    check (std::abs (cut + 4.0) < 0.1, "a fix of -4 dB at 400 Hz takes %.2f dB there", cut);
    fit.set (VoiceFit::on, 0.0f);
    sig::run (fit, sig::silence (0.5, rate));
    const auto z = sig::run (fit, sig::sine (400.0, 0.3, 1.0, rate));
    check (std::abs (sig::rmsDb (z.data() + 24000, 24000) - sig::db (0.3 / std::sqrt (2.0))) < 0.01, "switched off it does nothing");
}

TEST_GROUP ("voice-smooth")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto clean = speech (rate, 6.0);
        const auto harsh = withBump (clean, 3000.0, 6.0, 14.0, rate);
        const auto through = [&] (const Buffer& x, float amount)
        {
            VoiceFit fit;
            fit.set (VoiceFit::smooth, amount);
            fit.prepare (rate);
            return sig::run (fit, x);
        };
        // What the resonance is still above the clean voice, at its centre.
        const auto at = [&] (const Buffer& x, double hz)
        {
            const auto c = SvfCoeffs::from (design::bandPass (2.0 * sig::kPi * hz / rate, 6.0));
            SvfState s;
            Buffer b (x.size());
            for (std::size_t i = 0; i < x.size(); ++i) b[i] = static_cast<float> (s.process (x[i], c));
            return sig::rmsDb (b.data(), b.size());
        };
        const double before = at (harsh, 3000.0) - at (clean, 3000.0), after = at (through (harsh, 100.0f), 3000.0) - at (clean, 3000.0);
        const double half = at (through (harsh, 50.0f), 3000.0) - at (clean, 3000.0);
        check (after < before - 3.5 && half < before - 0.4 && half > after, "%.0f Hz: a resonance %.1f dB too loud is %.1f dB at half and %.1f dB at full Smooth", rate, before, half, after);
        double most = 0.0;
        const auto kept = through (clean, 50.0f);
        for (const double hz : { 200.0, 500.0, 1000.0, 2000.0, 3000.0, 4500.0, 7000.0 }) most = std::max (most, std::abs (at (kept, hz) - at (clean, hz)));
        check (most < 1.0, "%.0f Hz: a voice without one keeps its sound within %.2f dB", rate, most);
    }
    // Turning it up and down while a steady tone plays.
    const double rate = 48000.0;
    VoiceFit fit;
    fit.prepare (rate);
    auto x = sig::sine (3027.0, 0.25, 3.0, rate);
    for (std::size_t i = 0; i < x.size(); i += 32)
    {
        if (i % 9600 == 0) fit.set (VoiceFit::smooth, (i / 9600) % 2 ? 100.0f : 0.0f);
        AudioBlock b;
        b.channels[0] = x.data() + i;
        b.numChannels = 1;
        b.numSamples = 32;
        b.controlTick = true;
        fit.process (b);
    }
    // A click is what is left far away from the tone.
    const auto hp = SvfCoeffs::from (design::highPass (2.0 * sig::kPi * 14000.0 / rate, 0.7));
    std::array<SvfState, 4> s;
    double click = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i) { double v = x[i]; for (auto& q : s) v = q.process (v, hp); if (i > 2000) click = std::max (click, std::abs (v)); }
    check (sig::db (click) < -70.0, "switching it during a tone leaves no click: %.1f dBFS", sig::db (click));
}

TEST_GROUP ("voice-analysis")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto plain = voice::analyse (speech (rate, 12.0), rate);
        check (plain.heard && plain.bumps.empty() && plain.smooth == 0.0f, "%.0f Hz: a balanced voice: nothing to fix (%d bumps, harsh %.1f dB at %.0f Hz)", rate, (int) plain.bumps.size(), plain.harshOver, plain.harshFreq);
        for (const auto& b : plain.bumps) info ("%.0f Hz %.1f dB", b.freq, b.over);
        for (const double hz : { 280.0, 450.0, 900.0 })
        {
            const auto r = voice::analyse (withBump (speech (rate, 12.0), hz, 2.0, 9.0, rate), rate);
            check (! r.bumps.empty() && std::abs (std::log2 (r.bumps[0].freq / hz)) < 0.25 && r.bumps[0].gain <= -1.5f && r.bumps[0].gain >= -5.0f && r.bumps.size() == 1, "a build-up at %.0f Hz is found at %.0f Hz, %.1f dB over: cut %.1f dB, Q %.1f", hz, r.bumps.empty() ? 0.0f : r.bumps[0].freq, r.bumps.empty() ? 0.0f : r.bumps[0].over, r.bumps.empty() ? 0.0f : r.bumps[0].gain, r.bumps.empty() ? 0.0f : r.bumps[0].q);
        }
        const auto harsh = voice::analyse (withBump (speech (rate, 12.0), 3200.0, 3.0, 11.0, rate), rate);
        check (harsh.smooth >= 30.0f && std::abs (std::log2 (harsh.harshFreq / 3200.0f)) < 0.25f, "harshness at 3200 Hz is found at %.0f Hz: Smooth %.0f %%", harsh.harshFreq, harsh.smooth);
        float last = 0.0f;
        bool rising = true;
        for (const double hz : { 4000.0, 5500.0, 7500.0 })
        {
            const auto r = voice::analyse (speech (rate, 12.0, hz), rate);
            info ("an \"s\" from %.0f Hz is found at %.0f Hz, %.1f dB against the vowels", hz, r.essFreq.value_or (0.0f), r.essLevelDb);
            rising = rising && r.essFreq.value_or (0.0f) > 1.15f * last && std::abs (std::log2 (r.essFreq.value_or (1.0f) / hz)) < 0.45;
            last = r.essFreq.value_or (0.0f);
        }
        check (rising, "the start of the \"s\" is found within half an octave");
        for (const double room : { 0.0002, 0.003 })
        {
            const auto r = voice::analyse (speech (rate, 12.0, 6500.0, room), rate);
            check (r.noiseDb && std::abs (*r.noiseDb - sig::db (room)) < 2.0, "a room at %.1f dBFS is measured at %.1f dBFS", sig::db (room), r.noiseDb.value_or (0.0f));
        }
    }
    const double rate = 48000.0;
    auto quiet = speech (rate, 12.0);
    const float full = voice::analyse (quiet, rate).peakDb;
    for (auto& x : quiet) x *= 0.1f;
    const float tenth = voice::analyse (quiet, rate).peakDb;
    check (std::abs (full - tenth - 20.0f) < 0.6f, "the same voice 20 dB quieter reads %.1f dB lower", full - tenth);
    check (! voice::analyse (sig::silence (10.0, rate), rate).heard && ! voice::analyse (sig::noise (0.0005, 10.0, rate), rate).heard && ! voice::analyse ({}, rate).heard, "silence, hiss and nothing at all: no voice");
}

TEST_GROUP ("voice-recorder")
{
    Recorder r;
    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        std::array<float, 64> x;
        x.fill (0.25f);
        while (! stop) r.write (x.data(), x.data(), 64);
    });
    int bad = 0, some = 0;
    for (int i = 0; i < 200; ++i)
    {
        r.start (48000.0, 0.2 + 0.01 * (i % 5));
        std::this_thread::sleep_for (std::chrono::microseconds (300));
        const auto got = r.take();
        some += ! got.empty();
        for (const float v : got) bad += v != 0.25f;
    }
    stop = true;
    audio.join();
    check (bad == 0 && some > 100, "started and stopped 200 times while audio runs: every sample is right (%d with sound)", some);
}

TEST_GROUP ("compare")
{
    for (const Quality quality : { Quality::live, Quality::mix })
    {
        const double rate = 48000.0;
        ModulePool pool;
        Engine engine (pool);
        ChainController chain (pool, engine);
        chain.setQuality (quality);
        pool[pool.find ("fet.1")].module().set (pool[pool.find ("fet.1")].module().indexOf ("threshold"), -30.0f);
        pool[pool.find ("fet.1")].module().set (pool[pool.find ("fet.1")].module().indexOf ("makeup"), 12.0f);
        pool[pool.outputIndex()].module().set (OutputStage::ceiling, 0.0f);
        engine.prepare (rate);
        const auto voice = [] { auto v = sig::phrase (48000.0, 10.0); sig::scaleToPeak (v, 0.12); return v; }();
        auto y = voice;
        const auto run = [&] (std::size_t from, std::size_t to) { for (std::size_t i = from; i < to; i += 480) { float* c[] { y.data() + i }; engine.process (c, 1, 480); } };
        run (0, 240000);
        engine.compare = true;
        run (240000, 480000);
        const auto weighted = [&] (const float* x, std::size_t n)
        {
            const auto lo = SvfCoeffs::from (design::highPass (2.0 * sig::kPi * 80.0 / rate, 0.707)), hi = SvfCoeffs::from (design::highShelf (2.0 * sig::kPi * 1700.0 / rate, 0.707, 4.0));
            SvfState a, b;
            double sum = 0.0;
            for (std::size_t i = 0; i < n; ++i) { const double v = b.process (a.process (x[i], lo), hi); sum += v * v; }
            return 10.0 * std::log10 (sum / static_cast<double> (n));
        };
        const double wet = weighted (y.data() + 120000, 115200), raw = weighted (y.data() + 264000, 211200), was = weighted (voice.data() + 264000, 211200);
        check (std::abs (wet - raw) < 1.0 && std::abs (raw - was) > 2.0, "%s: the raw voice is heard as loud as the finished one, within %.2f dB (raised by %.1f dB)", quality == Quality::live ? "Live" : "Mix", std::abs (wet - raw), raw - was);
        const int late = chain.latencySamples();
        double error = 0.0;
        const float g = y[300000] != 0.0f && voice[300000 - static_cast<std::size_t> (late)] != 0.0f ? y[300000] / voice[300000 - static_cast<std::size_t> (late)] : 0.0f;
        for (std::size_t i = 300000; i < 480000; ++i) error = std::max (error, static_cast<double> (std::abs (y[i] - g * voice[i - static_cast<std::size_t> (late)])));
        check (error < 1.0e-5, "it is only louder, nothing else (difference %.7f)", error);

        engine.compare = false;
        engine.bypass = 1.0f;
        y = voice;
        run (0, 480000);
        double d = 0.0;
        for (std::size_t i = 48000; i < 480000; ++i) d = std::max (d, static_cast<double> (std::abs (y[i] - voice[i - static_cast<std::size_t> (late)])));
        check (d == 0.0, "after it, the bypass is still exact");
    }
}

TEST_GROUP ("voice-cpu")
{
    const double rate = 48000.0;
    const auto x = speech (rate, 10.0);
    for (const float amount : { 0.0f, 100.0f })
    {
        VoiceFit fit;
        fit.set (VoiceFit::smooth, amount);
        if (amount > 0.0f) for (int i = 0; i < VoiceFit::kFixes; ++i) fit.set (VoiceFit::freqParam (i) + 1, -3.0f);
        fit.prepare (rate);
        auto l = x, r = x;
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i + 32 <= l.size(); i += 32) { AudioBlock b; b.channels = { l.data() + i, r.data() + i }; b.numChannels = 2; b.numSamples = 32; b.controlTick = true; fit.process (b); }
        const double load = 10.0 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
        check (load < 3.0, "%s: %.2f %% of one core", amount > 0.0f ? "everything on" : "at rest", load);
    }
    const auto start = std::chrono::steady_clock::now();
    voice::analyse (speech (rate, 40.0), rate);
    info ("forty seconds of voice looked at in %.2f s", std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
}

int main (int argc, char** argv) { return test::main (argc, argv); }
