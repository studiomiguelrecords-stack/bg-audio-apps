#include "Engine/Engine.h"
#include "Tracks/ChainReader.h"
#include "TestFramework.h"
#include "TrackSignals.h"

#include <chrono>

using namespace bgvl;
using namespace sig;
using test::check;
using test::info;

namespace
{
    constexpr double kRate = 48000.0;
    using Stereo = std::array<Buffer, 2>;
    using T = TrackStrip;
    using G = GlobalFx;

    struct Output { Stereo chain, beside, dry; Stereo all() const { auto a = chain; for (std::size_t c = 0; c < 2; ++c) for (std::size_t i = 0; i < a[c].size(); ++i) a[c][i] += beside[c][i]; return a; } };

    /// A mixer with mono sources on the first inputs.
    struct Desk
    {
        TrackMixer mixer;
        std::vector<Buffer> sources;
        std::function<int()> blockSize = [] { return 512; };
        std::function<void (std::size_t)> before = [] (std::size_t) {};
        bool rolling = true;
        int channels = 2;

        explicit Desk (std::vector<Buffer> s) : sources (std::move (s)) { mixer.prepare (kRate); }
        void set (int track, T::Param p, float v) { mixer.strip (track).set (p, v); }
        void set (G::Param p, float v) { mixer.global().set (p, v); }

        Output play()
        {
            Output out;
            const std::size_t length = sources.front().size();
            for (auto* const s : { &out.chain, &out.beside, &out.dry }) for (auto& c : *s) c.assign (length, 0.0f);
            for (std::size_t at = 0; at < length;)
            {
                before (at);
                const int n = static_cast<int> (std::min<std::size_t> (length - at, static_cast<std::size_t> (std::clamp (blockSize(), 1, kMaxSegment))));
                TrackMixer::Inputs in {};
                for (std::size_t t = 0; t < sources.size(); ++t) if (! sources[t].empty()) in[t] = { sources[t].data() + at, sources[t].data() + at };
                mixer.process (in, channels, n, rolling);
                for (std::size_t c = 0; c < static_cast<std::size_t> (channels); ++c)
                {
                    std::copy_n (mixer.chain()[c], n, out.chain[c].begin() + static_cast<std::ptrdiff_t> (at));
                    std::copy_n (mixer.beside()[c], n, out.beside[c].begin() + static_cast<std::ptrdiff_t> (at));
                    std::copy_n (mixer.dry()[c], n, out.dry[c].begin() + static_cast<std::ptrdiff_t> (at));
                }
                at += static_cast<std::size_t> (n);
            }
            return out;
        }
    };

    double level (const Buffer& x, std::size_t from = 24000) { return rmsDb (x.data() + from, x.size() - from); }
    double tone (const Buffer& x, double hz) // Amplitude of one sine after half a second.
    {
        std::complex<double> sum = 0.0;
        const std::size_t from = 24000;
        const auto cycles = std::floor (static_cast<double> (x.size() - from) * hz / kRate);
        const auto n = static_cast<std::size_t> (std::lround (cycles * kRate / hz));
        for (std::size_t i = 0; i < n; ++i) sum += static_cast<double> (x[from + i]) * std::polar (1.0, -2.0 * kPi * hz * static_cast<double> (i) / kRate);
        return db (2.0 * std::abs (sum) / static_cast<double> (n));
    }

    /// Loudest thing above 9 kHz: clicks, when low tones are playing.
    double click (const Buffer& x, std::size_t from = 4800)
    {
        SvfState a, b;
        const auto hp = SvfCoeffs::from (design::highPass (2.0 * kPi * 9000.0 / kRate, 0.707));
        double most = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) { const double v = std::abs (b.process (a.process (x[i], hp), hp)); if (i > from) most = std::max (most, v); }
        return db (most);
    }

    std::vector<Moments> listenTo (Desk& desk)
    {
        desk.mixer.startListening();
        desk.play();
        desk.mixer.stopListening();
        return desk.mixer.heard();
    }

    void apply (TrackMixer& m, const easymix::Result& r)
    {
        for (int t = 0; t < kTracks; ++t)
        {
            const auto& w = r.tracks[static_cast<std::size_t> (t)];
            if (! w) continue;
            auto& s = m.strip (t);
            if (w->input) s.set (T::input, *w->input);
            s.set (T::pan, w->pan); s.set (T::lowCut, w->lowCut); s.set (T::body, w->body); s.set (T::presence, w->presence); s.set (T::air, w->air);
            s.set (T::comp, w->comp); s.set (T::deEss, w->deEss); s.set (T::drive, w->drive);
            s.set (T::reverb, w->reverb); s.set (T::delay, w->delay); s.set (T::width, w->width); s.set (T::level, w->level); s.set (T::style, w->style ? 1.0f : 0.0f);
        }
    }

    easymix::Situation situation (const std::vector<Moments>& heard, int tracks)
    {
        easymix::Situation s;
        s.readings = easymix::analyse (heard);
        s.roles = easymix::guessRoles (heard, s.readings);
        for (int t = 0; t < tracks; ++t) s.inUse[static_cast<std::size_t> (t)] = true;
        return s;
    }
}

TEST_GROUP ("track-neutral")
{
    const Buffer a = phrase (kRate, 2.0), b = noise (0.2, 2.0, kRate, 9);
    {
        Desk d ({ a });
        const auto out = d.play();
        check (out.chain[0] == a && out.chain[1] == a && out.dry[0] == a, "one track with the default settings: bit-identical into the chain");
        check (peakOf (out.beside[0].data(), a.size()) == 0.0, "and nothing goes around the chain");
    }
    {
        Desk d ({ a, b });
        const auto out = d.play();
        Buffer sum = a;
        for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += b[i];
        check (out.chain[0] == a && out.beside[0] == b, "a second track goes around the chain, bit-identical");
        check (out.dry[0] == sum, "the bypass hears the plain sum of both");
        d.set (1, T::style, 1.0f);
        const auto through = d.play();
        check (maxDifference (sum, through.chain[0], 0, 9600) == 0.0, "with Style Chain on, the chain gets the sum of both");
    }
    {
        // Used and switched off again: the way back has to lead to exactly nothing.
        Desk d ({ a, b });
        const auto wild = [&] (float share)
        {
            for (int t = 0; t < 2; ++t)
            {
                d.set (t, T::lowCut, share > 0 ? 200.0f : 20.0f);
                for (const auto p : { T::body, T::presence, T::air }) d.set (t, p, 6.0f * share);
                for (const auto p : { T::comp, T::deEss, T::drive }) d.set (t, p, 70.0f * share);
                d.set (t, T::input, 6.0f * share);
            }
        };
        d.before = [&] (std::size_t at) { wild (at < 36000 ? 1.0f : 0.0f); };
        const auto out = d.play();
        check (maxDifference (a, out.chain[0], 0, 2400) > 0.01, "effects on: the sound changes");
        check (maxDifference (a, out.chain[0], 0, 72000) == 0.0 && maxDifference (b, out.beside[0], 0, 72000) == 0.0, "all switched back: bit-identical again half a second later");
    }
    {
        // Beside the chain of the engine: in time with it.
        ModulePool pool;
        Engine engine (pool);
        std::vector<int> slots { pool.find ("tune.1"), pool.find ("fet.1") };
        Routing routing;
        routing.main = slots;
        engine.submit (Plan::compile (pool, routing, Quality::mix));
        engine.prepare (kRate);
        const int latency = Plan::compile (pool, routing, Quality::mix)->timing (pool).total;
        pool[pool.find ("tune.1")].module().set (0, 0.0f);
        Buffer impulse = silence (1.0, kRate), quiet (kMaxSegment, 0.0f);
        impulse[10000] = 0.5f;
        Stereo out { silence (1.0, kRate), silence (1.0, kRate) };
        for (std::size_t at = 0; at + 480 <= impulse.size(); at += 480)
        {
            Engine::Side side;
            side.dry = side.beside = { impulse.data() + at, impulse.data() + at };
            float* io[] { out[0].data() + at, out[1].data() + at };
            engine.process (io, 2, 480, &side);
        }
        const auto peak = std::max_element (out[0].begin(), out[0].end(), [] (float x, float y) { return std::abs (x) < std::abs (y); }) - out[0].begin();
        check (latency > 0 && peak == 10000 + latency, "a track around the chain waits for it: %d samples of latency, arrives %d late", latency, static_cast<int> (peak) - 10000);
    }
}

TEST_GROUP ("track-controls")
{
    const Buffer low = sine (300.0, 0.25, 2.0, kRate);
    const auto one = [&] (T::Param p, float v, const Buffer& x, int track = 1)
    {
        std::vector<Buffer> in (static_cast<std::size_t> (track + 1), silence (static_cast<double> (x.size()) / kRate, kRate));
        in.back() = x;
        Desk d (in);
        d.set (track, p, v);
        return d.play().all();
    };
    {
        double worst = 0.0;
        for (int t = 0; t < kTracks; ++t)
            for (const float gain : { -20.0f, -6.0f, 3.0f, 12.0f }) worst = std::max (worst, std::abs (level (one (T::input, gain, low, t)[0]) - level (low) - gain));
        check (worst < 0.01, "Input: right on all 8 tracks, within %.4f dB", worst);
        check (level (one (T::input, -60.0f, low)[0]) <= -200.0, "Input all the way down: silence");
        const Buffer hot = sine (300.0, 0.4, 2.0, kRate);
        Desk d ({ hot });
        d.set (0, T::input, 24.0f);
        const auto y = d.play();
        check (std::abs (level (y.chain[0]) - level (hot) - 24.0) < 0.01, "Input +24 dB does not clip inside");
    }
    {
        // Only the track that was turned changes.
        Desk d ({ sine (300, 0.1, 2, kRate), sine (500, 0.1, 2, kRate), sine (700, 0.1, 2, kRate) });
        const auto before = d.play().all();
        d.set (1, T::input, -12.0f);
        const auto after = d.play().all();
        const double changes[] { tone (after[0], 300) - tone (before[0], 300), tone (after[0], 500) - tone (before[0], 500), tone (after[0], 700) - tone (before[0], 700) };
        check (std::abs (changes[0]) < 0.01 && std::abs (changes[1] + 12.0) < 0.01 && std::abs (changes[2]) < 0.01, "turning down track 2 of 3: %+.2f, %+.2f, %+.2f dB", changes[0], changes[1], changes[2]);
        d.set (1, T::input, 0.0f);
        d.set (2, T::solo, 1.0f);
        const auto solo = d.play().all();
        check (tone (solo[0], 300) < -90.0 && tone (solo[0], 500) < -90.0 && std::abs (tone (solo[0], 700) - tone (before[0], 700)) < 0.01, "Solo: only that track is left");
        d.set (2, T::mute, 1.0f);
        check (level (d.play().all()[0]) < -100.0, "Mute wins over Solo");
    }
    {
        const auto left = one (T::pan, -100.0f, low), half = one (T::pan, 50.0f, low);
        check (level (left[1]) <= -200.0 && std::abs (level (left[0]) - level (low)) < 0.01, "Pan full left: right side silent, left side unchanged");
        check (std::abs (level (half[0]) - level (low) + 6.02) < 0.05 && std::abs (level (half[1]) - level (low)) < 0.01, "Pan half right: left side %.1f dB", level (half[0]) - level (low));
    }
    {
        const auto change = [&] (T::Param p, float v, double hz) { const auto x = sine (hz, 0.1, 2.0, kRate); return tone (one (p, v, x)[0], hz) - tone (x, hz); };
        const double cut = change (T::lowCut, 200.0f, 60.0), kept = change (T::lowCut, 200.0f, 1000.0);
        check (cut < -15.0 && std::abs (kept) < 0.3, "Low Cut at 200 Hz: 60 Hz %.1f dB, 1 kHz %+.2f dB", cut, kept);
        const double body = change (T::body, 6.0f, 280.0), presence = change (T::presence, 6.0f, 3500.0), air = change (T::air, 6.0f, 16000.0);
        check (std::abs (body - 6.0) < 0.3 && std::abs (presence - 6.0) < 0.3 && air > 4.0 && air < 6.5, "Body, Presence, Air at +6: %+.1f, %+.1f, %+.1f dB", body, presence, air);
    }
    {
        // Loud and quiet words come closer, and the loudness stays about the same.
        Buffer x;
        for (int i = 0; i < 6; ++i) append (x, vowel (200.0, i % 2 ? 0.08 : 0.4, 0.5, kRate));
        for (const float amount : { 30.0f, 60.0f, 100.0f })
        {
            const auto y = one (T::comp, amount, x)[0];
            const auto range = [] (const Buffer& b) { return rmsDb (b.data() + 48000 + 6000, 17000) - rmsDb (b.data() + 72000 + 12000, 11000); };
            check (range (y) < range (x) - 0.02 * amount, "Comp %.0f %%: loud and quiet words %.1f dB apart instead of %.1f, whole level %+.1f dB", amount, range (y), range (x), level (y) - level (x));
        }
        const auto s = sibilant (0.3, 2.0, kRate);
        const double less = level (one (T::deEss, 100.0f, s)[0]) - level (s), voice = level (one (T::deEss, 100.0f, x)[0]) - level (x);
        check (less < -3.0 && voice > -0.5, "De-Ess 100 %%: an s %.1f dB, a vowel %.1f dB", less, voice);
        const auto dirty = one (T::drive, 80.0f, low)[0];
        check (tone (dirty, 900.0) > tone (low, 900.0) + 20.0 && std::abs (level (dirty) - level (low)) < 3.0, "Drive 80 %%: 3rd harmonic at %.1f dB, whole level %+.1f dB", tone (dirty, 900.0) - tone (dirty, 300.0), level (dirty) - level (low));
    }
    {
        Buffer x = phrase (kRate, 1.0);
        append (x, silence (2.0, kRate));
        for (const auto [p, name] : { std::pair { T::reverb, "Reverb" }, std::pair { T::delay, "Delay" } })
        {
            const auto y = one (p, 0.0f, x)[0];
            const double after = rmsDb (y.data() + 52000, 20000);
            check (after > -60.0, "%s: rings on after the voice at %.1f dB", name, after);
        }
        const auto w = one (T::width, 0.0f, x);
        Buffer side (x.size());
        for (std::size_t i = 0; i < x.size(); ++i) side[i] = w[0][i] - w[1][i];
        check (rmsDb (side.data(), 48000) > -40.0, "Width: a mono voice gets a side signal of %.1f dB", rmsDb (side.data(), 48000));
    }
    {
        // Every switch and fader pulled around while low tones play.
        Desk d ({ sine (110, 0.2, 6, kRate), sine (160, 0.2, 6, kRate) });
        std::mt19937 rng (4);
        d.before = [&] (std::size_t at)
        {
            if (at % 4096 != 0) return;
            const int t = static_cast<int> (rng() % 2);
            const T::Param which[] { T::input, T::pan, T::mute, T::solo, T::level, T::style, T::body };
            const auto p = which[rng() % 7];
            const auto& s = d.mixer.strip (t).specs()[p];
            d.set (t, p, s.kind == ParamSpec::Kind::toggle ? static_cast<float> (rng() % 2) : p == T::input || p == T::level ? -static_cast<float> (rng() % 61) : s.min + (s.max - s.min) * static_cast<float> (rng() % 11) / 10.0f);
        };
        const auto y = d.play().all();
        check (click (y[0]) < -50.0 && click (y[1]) < -50.0, "70 sudden changes while tones play: loudest click %.1f dBFS", std::max (click (y[0]), click (y[1])));
    }
    {
        // Mono output.
        Desk d ({ low });
        d.channels = 1;
        d.set (0, T::pan, 100.0f);
        check (d.play().chain[0] == low, "in mono the pan does nothing");
    }
}

TEST_GROUP ("track-global")
{
    const Buffer voice = phrase (kRate, 2.0);
    const auto rig = [&]
    {
        auto d = std::make_unique<Desk> (std::vector<Buffer> { voice, voice });
        for (int t = 0; t < 2; ++t)
        {
            d->set (t, T::lowCut, 150.0f); d->set (t, T::body, -6.0f); d->set (t, T::comp, 60.0f); d->set (t, T::deEss, 60.0f); d->set (t, T::drive, 40.0f);
            d->set (t, T::reverb, -6.0f); d->set (t, T::delay, -6.0f); d->set (t, T::width, -6.0f);
        }
        return d;
    };
    {
        auto d = rig();
        d->set (G::on, 0.0f);
        const auto y = d->play();
        check (y.chain[0] == voice && y.beside[0] == voice, "FX off for all tracks: both pass bit-identical, whatever they are set to");
    }
    {
        auto d = rig();
        for (const auto p : { G::eq, G::comp, G::deEss, G::drive }) d->set (p, 0.0f);
        for (const auto p : { G::reverb, G::delay, G::width }) d->set (p, -60.0f);
        const auto y = d->play();
        // Low Cut is a frequency, not an amount: it stays.
        for (int t = 0; t < 2; ++t) d->set (t, T::lowCut, 20.0f);
        const auto z = d->play();
        check (maxDifference (voice, z.chain[0], 0, 24000) == 0.0 && maxDifference (voice, z.beside[0], 0, 24000) == 0.0, "every amount at zero: bit-identical, but for the low cut (%.3f)", maxDifference (voice, y.chain[0], 0, 24000));
    }
    {
        const Buffer x = sine (280.0, 0.1, 2.0, kRate);
        Desk d ({ x, x });
        d.set (0, T::body, -6.0f);
        d.set (1, T::body, 4.0f);
        d.set (G::eq, 50.0f);
        const auto half = d.play();
        d.set (G::eq, 150.0f);
        const auto more = d.play();
        const double is[] { tone (half.chain[0], 280) - tone (x, 280), tone (half.beside[0], 280) - tone (x, 280), tone (more.chain[0], 280) - tone (x, 280), tone (more.beside[0], 280) - tone (x, 280) };
        check (std::abs (is[0] + 3) < 0.2 && std::abs (is[1] - 2) < 0.2 && std::abs (is[2] + 9) < 0.3 && std::abs (is[3] - 6) < 0.3, "EQ amount 50 %% and 150 %% with -6 and +4 dB: %+.1f %+.1f, then %+.1f %+.1f dB", is[0], is[1], is[2], is[3]);
    }
    for (const auto [p, send, name] : { std::tuple { G::reverb, T::reverb, "Reverb" }, std::tuple { G::delay, T::delay, "Delay" }, std::tuple { G::width, T::width, "Width" } })
    {
        // Track 1 goes through the chain, so everything beside it is effect.
        Desk d ({ voice });
        d.set (0, send, 0.0f);
        const double normal = level (d.play().beside[0]);
        d.set (p, -10.0f);
        d.mixer.restart();
        const double less = level (d.play().beside[0]);
        check (std::abs (less - normal + 10.0) < 0.3, "%s Gain -10: the effect of all tracks %+.1f dB", name, less - normal);
    }
    {
        Buffer x = phrase (kRate, 0.5);
        append (x, silence (3.0, kRate));
        const auto ring = [&] (float decay) { Desk d ({ x }); d.set (0, T::reverb, 0.0f); d.set (G::reverbDecay, decay); const auto y = d.play(); return rmsDb (y.beside[0].data() + 72000, 24000); };
        check (ring (4.0f) > ring (0.8f) + 15.0, "Reverb Decay 0.8 s and 4 s: a second later %.1f and %.1f dB", ring (0.8f), ring (4.0f));
        Desk d ({ x });
        d.set (0, T::delay, 0.0f);
        d.set (G::delayNote, 5.0f);
        d.set (G::delayRepeats, 0.0f);
        d.mixer.setTempo (120.0);
        Buffer tick = silence (2.0, kRate);
        tick[1000] = 0.5f;
        d.sources = { tick };
        const auto y = d.play();
        std::size_t best = 0;
        for (std::size_t i = 0; i < tick.size(); ++i) if (std::abs (y.beside[0][i]) + std::abs (y.beside[1][i]) > std::abs (y.beside[0][best]) + std::abs (y.beside[1][best])) best = i;
        check (std::abs (static_cast<double> (best) - 25000.0) < 5.0, "a delay of 1/4 at 120 BPM lands after %.1f ms", 1000.0 * (static_cast<double> (best) - 1000.0) / kRate);
        info ("tail reported for that delay %.2f s", d.mixer.tailSeconds());
    }
}

TEST_GROUP ("track-blocks")
{
    const auto tracks = song (3.0);
    const auto make = [&] (std::function<int()> sizes)
    {
        Desk d (tracks);
        d.blockSize = std::move (sizes);
        for (int t = 0; t < 6; ++t)
        {
            d.set (t, T::input, 2.0f * static_cast<float> (t) - 6.0f); d.set (t, T::pan, 30.0f * static_cast<float> (t) - 80.0f); d.set (t, T::lowCut, 90.0f);
            d.set (t, T::body, 3.0f); d.set (t, T::comp, 60.0f); d.set (t, T::deEss, 50.0f); d.set (t, T::drive, 30.0f);
            d.set (t, T::reverb, -10.0f); d.set (t, T::delay, -10.0f); d.set (t, T::width, -10.0f);
        }
        return d.play().all();
    };
    const auto reference = make ([] { return 512; });
    std::mt19937 rng (7);
    for (const int size : { 1, 7, 32, 64, 441 }) check (make ([size] { return size; }) == reference, "blocks of %d: the same samples as with 512", size);
    check (make ([&] { return 1 + static_cast<int> (rng() % 512); }) == reference, "blocks of random size: the same samples");
    {
        auto broken = tracks;
        broken[2][20000] = std::numeric_limits<float>::quiet_NaN();
        broken[2][20001] = std::numeric_limits<float>::infinity();
        Desk d (broken);
        d.set (2, T::comp, 50.0f); d.set (2, T::reverb, 0.0f);
        const auto y = d.play().all();
        check (std::all_of (y[0].begin(), y[0].end(), [] (float x) { return std::isfinite (x); }), "a broken sample from one track stays harmless");
    }
    for (const double rate : { 44100.0, 88200.0, 96000.0, 192000.0 })
    {
        TrackMixer m;
        m.prepare (rate);
        const auto x = sine (280.0, 0.1, 1.0, rate);
        m.strip (0).set (T::body, 6.0f);
        Buffer y;
        for (std::size_t at = 0; at + 256 <= x.size(); at += 256)
        {
            TrackMixer::Inputs in {};
            in[0] = { x.data() + at, x.data() + at };
            m.process (in, 2, 256, true);
            y.insert (y.end(), m.chain()[0], m.chain()[0] + 256);
        }
        const auto half = y.size() / 2;
        const double change = rmsDb (y.data() + half, half) - rmsDb (x.data() + half, half);
        check (std::abs (change - 6.0) < 0.3, "at %.1f kHz Body +6 gives %+.2f dB", rate / 1000.0, change);
    }
}

TEST_GROUP ("easy-roles")
{
    const char* const names[] { "Lead", "Double", "Harmony", "Ad-lib", "Choir" };
    const Role expected[] { Role::lead, Role::dub, Role::dub, Role::harmony, Role::harmony, Role::adlib };
    Desk d (song (20.0));
    const auto heard = listenTo (d);
    const auto readings = easymix::analyse (heard);
    const auto roles = easymix::guessRoles (heard, readings);
    for (std::size_t t = 0; t < 6; ++t)
    {
        const auto& r = readings[t];
        check (r.heard && roles[t] == expected[t], "track %d: %-7s (%.1f s, loud words %.1f dBFS, swing %.1f dB, mud %.1f, presence %.1f, hiss %.1f)", static_cast<int> (t) + 1, names[static_cast<int> (roles[t])], r.seconds, r.peak, r.swing, r.mud, r.presence, r.hiss);
    }
    {
        const auto told = easymix::guessRoles (heard, readings, { false, false, true });
        check (told[2] == Role::lead && std::count (told.begin(), told.end(), Role::lead) == 1 && told[0] == Role::dub && told[3] == Role::harmony && told[5] == Role::adlib, "told that track 3 is the main voice: it is the only lead, and track 1 becomes its double");
        const auto two = easymix::guessRoles (heard, readings, { true, false, false, false, false, true });
        check (two[0] == Role::lead && two[5] == Role::lead && std::count (two.begin(), two.end(), Role::lead) == 2, "two main voices both stay leads");
        const auto silent = easymix::guessRoles (heard, readings, { false, false, false, false, false, false, true });
        check (silent[6] == Role::lead && std::count (silent.begin(), silent.end(), Role::lead) == 1, "a main voice that did not sing yet stays the lead");
    }
    check (! readings[6].heard && ! readings[7].heard, "empty inputs count as not heard");
    {
        // The lead does not have to be first.
        auto tracks = song (20.0);
        std::swap (tracks[0], tracks[4]);
        Desk other (tracks);
        const auto h = listenTo (other);
        const auto r = easymix::guessRoles (h, easymix::analyse (h));
        // The double on input 3 sings the same words, so it is as good an answer.
        check (r[0] != Role::lead && (r[4] == Role::lead || r[2] == Role::lead) && std::count (r.begin(), r.begin() + 6, Role::lead) == 1, "with a harmony on input 1: one lead, and it is a track with the lead's words");
    }
    {
        Desk still (song (6.0));
        still.rolling = false;
        check (listenTo (still).empty(), "nothing is heard while the song stands still");
        Desk quiet ({ noise (0.0005, 6.0, kRate) });
        check (! easymix::analyse (listenTo (quiet))[0].heard, "the hiss of an empty microphone at -66 dB is not a voice");
    }
}

TEST_GROUP ("easy-staging")
{
    const auto tracks = song (12.0);
    Desk d (tracks);
    const auto heard = listenTo (d);
    auto now = situation (heard, 6);
    now.roles = { Role::lead, Role::dub, Role::dub, Role::harmony, Role::harmony, Role::adlib };

    auto inputs = easymix::defaults();
    for (const int i : { easymix::thin, easymix::match, easymix::comp, easymix::deEss, easymix::drive, easymix::air, easymix::spread }) inputs[static_cast<std::size_t> (i)] = 0.0f;
    inputs[easymix::lowCut] = 20.0f;
    easymix::applyLevel (inputs, 0); // Dry: only the gains are tested here.
    apply (d.mixer, easymix::solve (inputs, now));

    // Input volumes.
    float lowest = 1000.0f, highest = -1000.0f, before[2] { 1000.0f, -1000.0f };
    for (std::size_t t = 0; t < 6; ++t)
    {
        const float arrives = now.readings[t].peak + d.mixer.strip (static_cast<int> (t)).get (T::input);
        before[0] = std::min (before[0], now.readings[t].peak); before[1] = std::max (before[1], now.readings[t].peak);
        check (std::abs (arrives - std::min (-9.0f, now.readings[t].peak + 24.0f)) < 0.1f, "track %d: loud words at %.1f dBFS arrive at %.1f", static_cast<int> (t) + 1, now.readings[t].peak, arrives);
        if (now.readings[t].peak + 24.0f < -9.0f) continue; // As far as the control goes. The balance below makes up for the rest.
        lowest = std::min (lowest, arrives); highest = std::max (highest, arrives);
    }
    check (before[1] - before[0] > 25.0f && highest - lowest < 0.1f, "gain staging: tracks %.0f dB apart arrive between %.1f and %.1f dBFS", before[1] - before[0], lowest, highest);

    // The balance that comes out, measured on the audio of each track alone.
    const auto alone = [&] (int t)
    {
        for (int k = 0; k < 6; ++k) d.set (k, T::solo, k == t ? 1.0f : 0.0f);
        d.mixer.restart();
        return loudness (d.play().all()[0]);
    };
    const float lead = alone (0);
    const float share2 = 8.0f * std::log10 (2.0f);
    const float wanted[] { 0.0f, -8.0f - share2, -8.0f - share2, -9.0f - share2, -9.0f - share2, -7.0f };
    for (int t = 1; t < 6; ++t)
    {
        const float is = alone (t) - lead;
        check (std::abs (is - wanted[t]) < 0.6f, "track %d is %.1f dB below the lead, wanted %.1f", t + 1, -is, -wanted[t]);
    }
    {
        auto n = now;
        n.styleGainDb = 5.0f;
        const auto a = easymix::solve (inputs, now), b = easymix::solve (inputs, n);
        check (std::abs (b.tracks[1]->level - a.tracks[1]->level - 5.0f) < 0.01f && b.tracks[0]->level == a.tracks[0]->level, "a style that makes the lead 5 dB louder takes the others along");
    }
    {
        easymix::Situation nothing;
        nothing.inUse[0] = nothing.inUse[1] = true;
        nothing.roles = { Role::lead, Role::dub };
        const auto r = easymix::solve (easymix::defaults(), nothing);
        check (r.tracks[0] && ! r.tracks[0]->input && r.tracks[1]->level == -8.0f && ! r.tracks[2], "without listening the input volumes stay, and unused tracks are left alone");
    }
}

TEST_GROUP ("easy-presets")
{
    using namespace easymix;
    const auto& specs = inputSpecs();
    bool fits = true, ranged = true;
    const auto see = [&] (const std::vector<Group>& groups, int first, int last)
    {
        for (const auto& g : groups)
        {
            fits = fits && static_cast<int> (g.values.size()) == last - first + 1;
            for (std::size_t i = 0; i < g.values.size(); ++i) { const auto& s = specs[static_cast<std::size_t> (first) + i]; ranged = ranged && s.clamp (g.values[i]) == g.values[i]; }
        }
    };
    see (gainPresets(), workingLevel, spread);
    see (fxPresets(), lowCut, drive);
    see (levelPresets(), reverb, width);
    check (specs.size() == numInputs && fits && ranged, "%d inputs; every preset sets its whole group, within range", static_cast<int> (specs.size()));
    {
        auto start = defaults();
        start[doubles] = 1.0f; start[comp] = 91.0f; start[reverb] = -3.0f;
        auto a = start, b = start, c = start;
        applyGain (a, 2); applyFx (b, 2); applyLevel (c, 2);
        check (a[comp] == 91.0f && a[reverb] == -3.0f && b[doubles] == 1.0f && b[reverb] == -3.0f && c[doubles] == 1.0f && c[comp] == 91.0f, "gain staging, FX and FX gain are independent of each other");
    }

    const auto tracks = song (8.0);
    Desk listening (tracks);
    auto now = situation (listenTo (listening), 6);
    now.roles = { Role::lead, Role::dub, Role::dub, Role::harmony, Role::harmony, Role::adlib };
    std::vector<Stereo> results;
    for (const auto& mix : mixes())
    {
        auto v = defaults();
        applyGain (v, mix.gain); applyFx (v, mix.fx); applyLevel (v, mix.level);
        Desk d (tracks);
        const auto r = solve (v, now);
        apply (d.mixer, r);
        const auto y = d.play();
        const auto all = y.all();
        bool valid = true;
        for (int t = 0; t < 6; ++t) for (std::size_t p = 0; p < T::numParams; ++p) { const auto& s = d.mixer.strip (t).specs()[p]; const float x = d.mixer.strip (t).get (static_cast<int> (p)); valid = valid && std::isfinite (x) && x >= s.min && x <= s.max; }
        const double balance = level (all[0]) - level (all[1]);
        check (valid && std::abs (balance) < 2.5 && db (std::max (peakOf (all[0].data(), all[0].size()), peakOf (all[1].data(), all[1].size()))) < 6.0,
               "%-11s backs %.1f dB against the lead, left/right %+.1f dB, peak %.1f dBFS", mix.name, level (y.beside[0]) - level (y.chain[0]), balance, db (peakOf (all[0].data(), all[0].size())));
        results.push_back (all);
    }
    double closest = 1000.0;
    for (std::size_t a = 0; a < results.size(); ++a)
        for (std::size_t b = a + 1; b < results.size(); ++b)
        {
            Buffer difference = results[a][0];
            for (std::size_t i = 0; i < difference.size(); ++i) difference[i] -= results[b][0][i];
            closest = std::min (closest, level (difference) - level (results[a][0]));
        }
    check (closest > -20.0, "all mixes sound different: the two most alike differ by %.1f dB", closest);
}

// ------------------------------------------------------ Plugins before the inputs

namespace
{
    using chainreader::Kind;
    using Settings = std::vector<std::pair<std::string, std::string>>;

    chainreader::Plugin plugin (const char* name, Settings settings, bool on = true)
    {
        chainreader::Plugin p;
        p.name = name;
        p.on = on;
        for (const auto& s : settings) p.controls.push_back (s.first);
        p.text = [settings] (int i) { return settings[static_cast<std::size_t> (i)].second; };
        return p;
    }

    /// One Pro-Q band, with the names and the texts that the plugin really shows.
    Settings band (int n, bool used, const char* freq, const char* gain, const char* shape, const char* range = "0.00 dB")
    {
        const auto b = "Band " + std::to_string (n) + " ";
        return { { b + "Used", used ? "Used" : "Unused" }, { b + "Enabled", "Enabled" }, { b + "Frequency", freq }, { b + "Gain", gain }, { b + "Dynamic Range", range },
                 { b + "Dynamics Enabled", "Dynamics Enabled" }, { b + "Threshold", "Auto" }, { b + "Q", "1.000" }, { b + "Shape", shape }, { b + "Slope", "12 dB/oct" } };
    }
    Settings operator+ (Settings a, const Settings& b) { a.insert (a.end(), b.begin(), b.end()); return a; }
}

TEST_GROUP ("chain-names")
{
    const std::pair<const char*, Kind> names[] {
        { "VST3: Pro-Q 3 (FabFilter)", Kind::eq }, { "VST: FabFilter Pro-Q 2 (Mono) (FabFilter)", Kind::eq }, { "VST: ReaEQ (Cockos)", Kind::eq }, { "VST3: Auto-Tune Vocal EQ (Antares)", Kind::eq },
        { "VST3: Pro-C 2 (FabFilter)", Kind::compressor }, { "VST: ReaComp (Cockos)", Kind::compressor }, { "VST3: The Glue (Cytomic)", Kind::compressor }, { "VST3: Tube-Tech CL 1B (Softube)", Kind::compressor },
        { "VST3: Auto-Tune Vocal Compressor (Antares)", Kind::compressor }, { "VST3: CLA-76 (s) (Waves)", Kind::compressor }, { "VST3: RVox (m) (Waves)", Kind::compressor }, { "VST3: Teletronix LA-2A (UADx)", Kind::compressor },
        { "VST3: Pro-MB (FabFilter)", Kind::multiband }, { "VST: ReaXcomp (Cockos)", Kind::multiband }, { "VST3: OTT (Xfer Records)", Kind::multiband },
        { "VST3: Pro-DS (FabFilter)", Kind::deEsser }, { "VST3: RX 11 De-ess (iZotope)", Kind::deEsser }, { "VST3: Vocal De-Esser (Antares)", Kind::deEsser }, { "VST3: RDeEsser (m) (Waves)", Kind::deEsser },
        { "VST3: Pro-G (FabFilter)", Kind::gate }, { "VST3: Pro-L 2 (FabFilter)", Kind::limiter }, { "VST: ReaLimit (Cockos)", Kind::limiter },
        { "VST3: Pro-R 2 (FabFilter)", Kind::reverb }, { "VST3: Vocal Reverb (Antares)", Kind::reverb }, { "VST3: ValhallaVintageVerb (Valhalla DSP)", Kind::reverb }, { "VST: ReaVerbate (Cockos)", Kind::reverb },
        { "VST3: Timeless 3 (FabFilter)", Kind::delay }, { "VST3: EchoBoy (Soundtoys)", Kind::delay }, { "VST: ReaDelay (Cockos)", Kind::delay },
        { "VST3: Saturn 2 (FabFilter)", Kind::saturation }, { "VST3: Decapitator (Soundtoys)", Kind::saturation }, { "VST: AVOX WARM (Antares)", Kind::saturation },
        { "VST3: Auto-Tune Pro (Antares)", Kind::tune }, { "VST: Auto-Tune 8.1 (Antares Audio Technologies)", Kind::tune }, { "VST: ReaTune (Cockos)", Kind::tune }, { "VST3: Melodyne (Celemony)", Kind::tune },
        { "VST3: MicroShift (Soundtoys)", Kind::doubler }, { "VST: AVOX DUO (Antares)", Kind::doubler }, { "VST3: RX 11 De-reverb (iZotope)", Kind::repair }, { "VST3: Clear (Supertone)", Kind::other }, { "VST3: VocAlign 6 Pro (Synchro Arts)", Kind::repair },
        { "VST3: Nectar 4 (iZotope)", Kind::strip }, { "VST3: Auto-Key (Antares)", Kind::other }, { "VST: Youlean Loudness Meter 2 (Youlean)", Kind::other }, { "VST3: BG Vocal Lab (BG Vocal Lab)", Kind::other } };
    int wrong = 0;
    for (const auto& [name, kind] : names)
        if (const auto got = chainreader::kindOf (name); got != kind) { ++wrong; info ("%s is taken for %s", name, chainreader::nameOf (got)); }
    check (wrong == 0, "%d plugins are recognised by name", (int) std::size (names));
    check (chainreader::read (plugin ("VST3: Mystery (Nobody)", { { "Threshold", "-20 dB" }, { "Ratio", "3.0" } })).kind == Kind::compressor
        && chainreader::read (plugin ("VST3: Mystery (Nobody)", { { "Delay Time", "300 ms" }, { "Feedback", "20 %" }, { "Mix", "10 %" } })).kind == Kind::delay
        && chainreader::read (plugin ("VST3: Mystery (Nobody)", { { "Macro 1", "0.5" } })).kind == Kind::other, "an unknown name is judged by its controls, or left out");
}

TEST_GROUP ("chain-settings")
{
    using chainreader::read;
    {
        const auto f = read (plugin ("VST3: Pro-Q 3 (FabFilter)", band (1, true, "110.00 Hz", "0.00 dB", "Low Cut") + band (2, true, "280.00 Hz", "-4.00 dB", "Bell") + band (3, true, "10.000 kHz", "+3.00 dB", "High Shelf") + band (4, false, "3500.0 Hz", "-12.00 dB", "Bell")));
        check (f.read && std::abs (f.work.lowCut - 110.0f) < 0.1f && f.work.body < -3.5f && f.work.body > -4.5f && f.work.air > 1.4f && std::abs (f.work.presence) < 1.0f, "Pro-Q 3: %s. The unused band does not count", f.summary.c_str());
        const auto d = read (plugin ("VST3: Pro-Q 4 (FabFilter)", band (1, true, "7000.0 Hz", "0.00 dB", "Bell", "-6.00 dB")));
        check (d.work.deEss > 0.9f, "a dynamic band at 7 kHz counts as a de-esser");
    }
    {
        auto eq = plugin ("VST: ReaEQ (Cockos)", { { "Freq-High Pass 5", "95.0" }, { "Gain-High Pass 5", "0.0" }, { "BW-High Pass 5", "2.00" }, { "Freq-Band 2", "300.0" }, { "Gain-Band 2", "-3.0" }, { "BW-Band 2", "2.00" }, { "Freq-High Shelf 4", "9000" }, { "Gain-High Shelf 4", "6.0" }, { "BW-High Shelf 4", "1.0" } });
        eq.config = [] (const char* key) { return std::string (key) == "BANDENABLED2" ? "0" : "1"; };
        const auto f = read (eq);
        check (f.work.lowCut == 95.0f && f.work.body < -2.5f && f.work.air < 0.5f, "ReaEQ: %s. The band that is off does not count", f.summary.c_str());
    }
    const auto proC = [] (const char* threshold, const char* mix) { return plugin ("VST3: Pro-C 2 (FabFilter)", { { "Threshold", threshold }, { "Ratio", "4.00:1" }, { "Range", "+60.00 dB" }, { "Side Chain Low Frequency", "100.00 Hz" }, { "Wet Gain", "0.00 dB" }, { "Dry Gain", "-INF dB" }, { "Mix", mix }, { "Bypass", "Not Bypassed" } }); };
    {
        const auto f = read (proC ("-18.00 dB", "100.0%")), half = read (proC ("-18.00 dB", "50.0%")), none = read (proC ("0.00 dB", "100.0%"));
        check (std::abs (f.compression - 4.5f) < 0.1f && std::abs (half.compression - 2.25f) < 0.1f && none.compression == 0.0f && f.work.lowCut == 0.0f, "Pro-C 2: %s. Half the mix is half of it, and its detector is no low cut", f.summary.c_str());
        auto seen = proC ("-18.00 dB", "100.0%");
        seen.reduction = 7.5f;
        check (read (seen).compression == 7.5f && read (seen).measured, "what was measured wins over what the controls suggest");
    }
    {
        auto off = proC ("-30.00 dB", "100.0%");
        off.on = false;
        const auto inside = plugin ("VST3: Pro-DS (FabFilter)", { { "Range", "6.00 dB" }, { "Bypass", "Bypassed" } });
        check (! read (off).on && read (off).work.comp == 0.0f && ! read (inside).on && read (inside).work.deEss == 0.0f, "a plugin that is switched off, in the host or by its own bypass, counts for nothing");
    }
    {
        const auto ds = read (plugin ("VST3: Pro-DS (FabFilter)", { { "Threshold", "-36.00 dB" }, { "Range", "3.00 dB" } }));
        const auto verb = read (plugin ("VST3: Pro-R 2 (FabFilter)", { { "Space", "2.500 sec" }, { "Mix", "10.0%" }, { "Lock Mix", "Unlocked" } }));
        const auto drive = read (plugin ("VST3: Saturn 2 (FabFilter)", { { "Mix", "100%" }, { "Num Active Bands", "1" }, { "Band 1 Drive", "20.0%" }, { "Band 2 Drive", "90.0%" } }));
        const auto tune = read (plugin ("VST3: Auto-Tune Pro (Antares)", { { "Key", "A" }, { "Scale", "Minor" }, { "Retune Speed", "20" } }));
        const auto cockos = read (plugin ("VST: ReaVerbate (Cockos)", { { "Wet", "-inf" }, { "Dry", "0.0" } }));
        check (std::abs (ds.work.deEss - 0.5f) < 0.01f && std::abs (verb.work.reverb - 0.5f) < 0.01f && std::abs (drive.work.drive - 0.5f) < 0.01f && tune.work.tune && cockos.work.reverb < 0.001f,
               "de-esser (%s), reverb (%s), drive (%s), tuning (%s) and a reverb without any wet", ds.summary.c_str(), verb.summary.c_str(), drive.summary.c_str(), tune.summary.c_str());
        const auto host = [] (const char* name, Settings s, const char* wet) { return read (plugin (name, s + Settings { { "Bypass", "normal" }, { "Wet", wet }, { "Delta", "normal" } })); };
        check (! host ("VST3: Vocal Reverb (Antares)", {}, "100").read && std::abs (host ("VST3: Pro-DS (FabFilter)", { { "Range", "6.00 dB" } }, "50").work.deEss - 0.5f) < 0.01f, "REAPER's own wet knob is not the plugin's mix, and scales what the plugin does");
        const auto x = [&] (const char* threshold) { return host ("VST: ReaXcomp (Cockos)", { { "1-Band top frequency", "200.0" }, { "1-Threshold", threshold }, { "1-Ratio", "2.00" }, { "1-Active", "ON" } }, "100"); };
        check (x ("0.0").compression == 0.0f && std::abs (x ("-22.0").compression - 5.0f) < 0.1f, "ReaXcomp: %s, or %s", x ("0.0").summary.c_str(), x ("-22.0").summary.c_str());
        const auto blind = read (plugin ("VST3: CLA-76 (m) (Waves)", { { "Input", "-20" } }));
        check (! blind.read && blind.compression == 4.0f, "no readable settings: an ordinary amount, and it says so (%s)", blind.summary.c_str());
    }
    {
        const auto r = read (std::vector<chainreader::Plugin> { proC ("-30.00 dB", "100.0%"), plugin ("VST3: Pro-R (FabFilter)", { { "Mix", "30%" } }), plugin ("VST3: Auto-Tune Pro (Antares)", {}), plugin ("VST: ReaTune (Cockos)", {}), proC ("-18.00 dB", "100.0%") });
        check (r.advice.size() == 4 && r.compression > 17.0f, "advice for a chain in trouble: two tuners, tuning too late, too much compression, squeezed reverb");
        for (const auto& a : r.advice) info ("%s", a.c_str());
        check (read (std::vector<chainreader::Plugin> { plugin ("VST3: Auto-Tune Pro (Antares)", {}), proC ("-18.00 dB", "100.0%"), plugin ("VST3: Pro-R (FabFilter)", { { "Mix", "12%" } }) }).advice.empty(), "no advice for an ordinary one");
    }
}

TEST_GROUP ("chain-mix")
{
    using namespace easymix;
    auto in = defaults();
    applyFx (in, 1);
    Situation s;
    s.roles = { Role::lead, Role::dub, Role::dub, Role::harmony };
    for (std::size_t t = 0; t < 4; ++t) { s.inUse[t] = true; s.readings[t] = { true, -20, -9, 5, -4, -16, -20, 9 }; }
    s.styleHasSpace = true;
    const auto plain = solve (in, s);
    s.before[1] = { 150, -3, 4, 0, 1, 1, 1, 1, 0.5f, 0, false };
    const auto around = solve (in, s);
    const auto &a = *plain.tracks[1], &b = *around.tracks[1], &c = *plain.tracks[2], &d = *around.tracks[2];
    check (b.lowCut == 20.0f && b.comp < 0.2f * a.comp && b.comp > 0.0f && b.deEss == 0.0f && b.drive == 0.0f && b.reverb == -60.0f && std::abs (a.delay - b.delay) < 6.1f, "a treated double gets no second low cut, de-essing, drive or reverb, and hardly any compression");
    check (std::abs (b.body) < std::abs (a.body) && b.body <= 0.0f, "its body cut goes from %.1f to %.1f dB, never past what was wanted", a.body, b.body);
    check (c.comp == d.comp && c.lowCut == d.lowCut && c.body == d.body && c.reverb == d.reverb && c.level == d.level, "the untreated double beside it is mixed as before");
    check (a.input == b.input && a.pan == b.pan && a.level == b.level, "volume, place and balance do not change");
}

TEST_GROUP ("track-cpu")
{
    const auto cost = [] (bool busy)
    {
        const auto x = phrase (kRate, 5.0);
        Desk d (std::vector<Buffer> (kTracks, x));
        d.blockSize = [] { return 128; };
        if (busy)
            for (int t = 0; t < kTracks; ++t)
            {
                d.set (t, T::lowCut, 100.0f); d.set (t, T::body, 2.0f); d.set (t, T::air, 2.0f); d.set (t, T::comp, 60.0f); d.set (t, T::deEss, 50.0f); d.set (t, T::drive, 30.0f);
                d.set (t, T::reverb, -10.0f); d.set (t, T::delay, -10.0f); d.set (t, T::width, -10.0f);
            }
        const auto start = std::chrono::steady_clock::now();
        d.play();
        return 100.0 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count() / 5.0;
    };
    const double idle = cost (false), busy = cost (true);
    check (busy < 15.0, "8 stereo tracks at 48 kHz: %.2f %% of one core with every effect on, %.2f %% neutral", busy, idle);
}

int main (int argc, char** argv) { return test::main (argc, argv); }
