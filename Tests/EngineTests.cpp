#include "Engine/ChainController.h"
#include "Modules/Cleanup.h"
#include "Modules/DeEsser.h"
#include "Modules/FetCompressor.h"
#include "Modules/ParametricEq.h"
#include "Signals.h"
#include "TestFramework.h"

#include <chrono>
#include <cstdlib>
#include <new>
#include <thread>

using namespace bgvl;
using namespace sig;
using test::check;
using test::info;

// Counts every heap operation made while a thread claims to be the audio thread.
namespace { thread_local bool onAudioThread = false; std::atomic<int> audioHeapUse { 0 }, livePlans { 0 }; }

void* operator new (std::size_t n)
{
    if (onAudioThread) ++audioHeapUse;
    if (void* p = std::malloc (n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept              { if (onAudioThread) ++audioHeapUse; std::free (p); }
void operator delete (void* p, std::size_t) noexcept { if (onAudioThread) ++audioHeapUse; std::free (p); }

namespace
{
    struct Rig
    {
        ModulePool pool;
        Engine engine { pool };
        ChainController chain { pool, engine };

        void set (const char* slot, const char* param, float v)
        {
            Module& m = pool[pool.find (slot)].module();
            const int i = m.indexOf (param);
            if (i < 0) { check (false, "test refers to unknown parameter %s.%s", slot, param); return; }
            m.set (i, v);
        }

        std::vector<int> slots (std::initializer_list<const char*> ids) const
        {
            std::vector<int> v;
            for (const auto* id : ids) v.push_back (pool.find (id));
            return v;
        }

        Routing routing (std::initializer_list<const char*> main) const
        {
            Routing r;
            r.main = slots (main);
            return r;
        }

        /// Any modules in any order on any lane.
        Routing randomRouting (std::mt19937& rng) const
        {
            std::vector<int> movable;
            for (int i = 0; i < pool.size(); ++i) if (pool[i].info().movable) movable.push_back (i);
            std::shuffle (movable.begin(), movable.end(), rng);
            auto next = movable.begin();
            const auto take = [&] (std::size_t most)
            {
                const auto n = std::min<std::size_t> (rng() % (most + 1), (std::size_t) (movable.end() - next));
                const std::vector<int> taken (next, next + (std::ptrdiff_t) n);
                next += (std::ptrdiff_t) n;
                return taken;
            };
            Routing r;
            r.main = take (9);
            for (auto& lane : r.lanes)
                if (rng() % 2)
                    lane = { true, take (4), r.main.empty() || rng() % 4 == 0 ? Routing::kFromInput : r.main[rng() % r.main.size()] };
            return r;
        }

        /// A busy, audible chain. Without drive, so clicks stand out.
        void busy()
        {
            set ("cleanup.1", "low_cut", 80.0f);
            set ("cleanup.1", "breath", 6.0f);
            set ("eq.1", "b3.gain", -4.0f);
            set ("eq.1", "b5.gain", 5.0f);
            set ("eq.2", "b7.gain", 5.0f);
            set ("eq.2", "b2.gain", 4.0f);
            set ("fet.1", "threshold", -26.0f);
            set ("fet.1", "makeup", 6.0f);
            set ("fet.1", "drive", 0.0f);
            set ("fet.2", "threshold", -20.0f);
            set ("fet.2", "ratio", 2.0f);
            set ("fet.2", "drive", 0.0f);
        }

        void process (std::array<Buffer, 2>& audio, int channels, const std::function<int()>& nextBlock,
                      const std::function<void (std::size_t)>& between = {})
        {
            for (std::size_t i = 0; i < audio[0].size();)
            {
                if (between) between (i);
                const int n = (int) std::min<std::size_t> ((std::size_t) nextBlock(), audio[0].size() - i);
                float* pointers[2] = { audio[0].data() + i, channels > 1 ? audio[1].data() + i : nullptr };
                onAudioThread = true;
                engine.process (pointers, channels, n);
                onAudioThread = false;
                i += (std::size_t) n;
            }
        }

        std::array<Buffer, 2> render (const Buffer& left, const Buffer& right = {}, int block = 256)
        {
            std::array<Buffer, 2> audio { left, right };
            process (audio, right.empty() ? 1 : 2, [=] { return block; });
            return audio;
        }
    };

    /// Loudest sample above 9 kHz: where clicks live and a low tone does not.
    double clickLevelDb (const Buffer& x, double rate, std::size_t from)
    {
        SvfState a, b;
        const auto hp = SvfCoeffs::from (design::highPass (2 * kPi * 9000.0 / rate, 0.707));
        double loudest = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (const double y = std::abs (b.process (a.process (x[i], hp), hp)); i >= from) loudest = std::max (loudest, y);
        return db (loudest);
    }

    bool allFinite (const Buffer& x)
    {
        for (const float v : x) if (! std::isfinite (v)) return false;
        return true;
    }
}

TEST_GROUP ("bypass")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const Quality q : { Quality::live, Quality::mix })
            for (const int channels : { 1, 2 })
            {
                Rig rig;
                rig.busy();
                rig.chain.apply (rig.slots ({ "cleanup.1", "eq.1", "fet.1", "deess.1", "eq.2", "fet.2" }), q);
                rig.engine.bypass = 1.0f;
                rig.engine.prepare (rate);
                const Buffer l = noise (0.9, 0.4, rate, 1), r = channels > 1 ? noise (0.9, 0.4, rate, 2) : Buffer {};
                const auto out = rig.render (l, r);
                const int latency = rig.chain.latencySamples();
                double d = maxDifference (l, out[0], latency);
                if (channels > 1) d = std::max (d, maxDifference (r, out[1], latency));
                check (d == 0.0, "%6.0f Hz %s %s: bit-identical, delayed by the reported %d samples",
                       rate, q == Quality::mix ? "Mix " : "Live", channels > 1 ? "stereo" : "mono  ", latency);
            }

    Rig rig;
    rig.busy();
    rig.engine.prepare (48000.0);
    std::array<Buffer, 2> tone { sine (220.0, 0.2, 6.0, 48000.0), {} };
    rig.process (tone, 1, [] { return 480; }, [&] (std::size_t i) { if (i % 9600 == 0) rig.engine.bypass = (i / 9600) % 2 ? 1.0f : 0.0f; });
    check (clickLevelDb (tone[0], 48000.0, 4800) < -70.0, "switching bypass 30 times on a tone: loudest click %.1f dBFS", clickLevelDb (tone[0], 48000.0, 4800));
}

TEST_GROUP ("latency")
{
    for (const Quality q : { Quality::live, Quality::mix })
    {
        Rig rig;
        rig.chain.apply (rig.slots ({ "cleanup.1", "eq.1", "fet.1", "fet.2", "deess.1", "deess.2", "eq.2" }), q);
        rig.engine.prepare (48000.0);
        const int all = rig.chain.latencySamples();
        const char* const ids[] = { "cleanup.1", "eq.1", "fet.1", "fet.2", "deess.1", "deess.2", "eq.2" };
        for (const auto* id : ids) rig.set (id, "on", 0.0f);
        check (rig.chain.latencySamples() == all, "%s: all modules off, reported latency stays %d samples", q == Quality::mix ? "Mix " : "Live", all);
        rig.engine.prepare (48000.0);
        const Buffer x = noise (0.5, 0.4, 48000.0);
        check (maxDifference (x, rig.render (x)[0], all) == 0.0, "%s: all modules off, signal is bit-identical after exactly %d samples", q == Quality::mix ? "Mix " : "Live", all);
    }

    // With the modules running, find the real delay by correlation.
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        Rig rig;
        rig.set ("cleanup.1", "low_cut", 20.0f);
        rig.set ("fet.1", "drive", 0.0f);
        rig.set ("fet.2", "drive", 0.0f);
        rig.chain.apply (rig.slots ({ "fet.1", "eq.1", "fet.2", "deess.1" }), Quality::mix);
        rig.engine.prepare (rate);
        const Buffer x = noise (0.05, 0.3, rate);
        const Buffer y = rig.render (x)[0];
        int best = 0;
        double bestSum = -1.0;
        for (int lag = 0; lag < 400; ++lag)
        {
            double sum = 0.0;
            for (std::size_t i = 2000; i + 400 < x.size(); ++i) sum += (double) x[i] * y[i + (std::size_t) lag];
            if (sum > bestSum) { bestSum = sum; best = lag; }
        }
        check (best == rig.chain.latencySamples(), "%6.0f Hz: reported %3d samples, measured %3d", rate, rig.chain.latencySamples(), best);
    }
}

TEST_GROUP ("order")
{
    const double rate = 48000.0;
    const Buffer voice = phrase (rate, 3.0);
    const auto setup = [] (Rig& rig)
    {
        rig.set ("eq.1", "b6.gain", 12.0f);
        rig.set ("eq.1", "b6.freq", 2500.0f);
        rig.set ("fet.1", "threshold", -30.0f);
    };
    Rig a, b;
    setup (a);
    setup (b);
    a.chain.apply (a.slots ({ "eq.1", "fet.1" }), Quality::live);
    b.chain.apply (b.slots ({ "fet.1", "eq.1" }), Quality::live);
    a.engine.prepare (rate);
    b.engine.prepare (rate);
    const Buffer eqFirst = a.render (voice)[0], compFirst = b.render (voice)[0];

    Buffer difference (voice.size());
    for (std::size_t i = 0; i < voice.size(); ++i) difference[i] = eqFirst[i] - compFirst[i];
    const double level = rmsDb (difference.data(), difference.size()) - rmsDb (eqFirst.data(), eqFirst.size());
    check (level > -20.0, "EQ then compressor differs from compressor then EQ by %.1f dB relative to the signal", level);

    // The engine must do what the list says: compare with running the modules by hand.
    const auto byHand = [&] (bool equaliserFirst)
    {
        Rig rig;
        setup (rig);
        auto& eq = rig.pool[rig.pool.find ("eq.1")].module();
        auto& fet = rig.pool[rig.pool.find ("fet.1")].module();
        auto& out = rig.pool[rig.pool.outputIndex()].module();
        rig.pool.prepare (rate);
        return run (out, equaliserFirst ? run (fet, run (eq, voice)) : run (eq, run (fet, voice)));
    };
    check (eqFirst == byHand (true) && compFirst == byHand (false), "both orders equal running the modules one after another by hand, bit for bit");
}

TEST_GROUP ("reorder")
{
    const double rate = 48000.0;
    audioHeapUse = 0;

    Rig rig;
    rig.busy();
    rig.engine.prepare (rate);
    const double seconds = 40.0;
    std::array<Buffer, 2> audio { sine (220.0, 0.2, seconds, rate), sine (220.0, 0.2, seconds, rate) };
    std::mt19937 rng (4);
    std::vector<int> movable;
    for (int i = 0; i < rig.pool.size(); ++i) if (rig.pool[i].info().movable) movable.push_back (i);

    // Reference: how much is there above 9 kHz when nobody touches anything?
    double calm = -200.0;
    {
        Rig still;
        still.busy();
        still.engine.prepare (rate);
        calm = clickLevelDb (still.render (sine (220.0, 0.2, 2.0, rate))[0], rate, 24000);
    }

    int reorders = 0, applied = 0;
    std::size_t nextChange = 24000;
    rig.process (audio, 2, [&] { return 1 + (int) (rng() % 700); }, [&] (std::size_t i)
    {
        if (i < nextChange) return;
        std::shuffle (movable.begin(), movable.end(), rng);
        std::vector<int> order (movable.begin(), movable.begin() + 1 + (std::ptrdiff_t) (rng() % movable.size()));
        ++reorders;
        applied += rig.chain.apply (order, rng() % 4 ? Quality::mix : Quality::live) ? 1 : 0;
        nextChange = i + 200 + rng() % 4500; // From rapid fire to relaxed.
    });

    const double click = std::max (clickLevelDb (audio[0], rate, 4800), clickLevelDb (audio[1], rate, 4800));
    check (applied == reorders && reorders > 500, "%d random reorders, additions, removals and mode switches during playback", reorders);
    check (allFinite (audio[0]) && allFinite (audio[1]), "no NaN or infinity in the output");
    check (click < -70.0, "loudest click %.1f dBFS above 9 kHz (untouched playback: %.1f)", click, calm);
    check (audioHeapUse == 0, "heap operations on the audio thread: %d", audioHeapUse.load());

    // One relaxed reorder: how long is the gap?
    Rig one;
    one.busy();
    one.engine.prepare (rate);
    std::array<Buffer, 2> tone { sine (440.0, 0.2, 2.0, rate), {} };
    one.process (tone, 1, [] { return 480; }, [&] (std::size_t i) { if (i == 48000) one.chain.setOrder (one.slots ({ "eq.2", "fet.1", "cleanup.1", "eq.1", "deess.1" })); });
    const std::size_t window = 110; // One period of 440 Hz.
    const double usual = rmsDb (tone[0].data() + 40000, 1100);
    int dipped = 0;
    for (std::size_t i = 47000; i < 55000; i += window)
        if (rmsDb (tone[0].data() + i, window) < usual - 6.0) ++dipped;
    info ("a single reorder dips the level by more than 6 dB for about %.0f ms", 1000.0 * dipped * (double) window / rate);
}

TEST_GROUP ("switches")
{
    // Toggling each module during playback: no clicks, no allocation.
    const double rate = 48000.0;
    audioHeapUse = 0;
    Rig rig;
    rig.busy();
    rig.engine.prepare (rate);
    std::array<Buffer, 2> audio { sine (220.0, 0.2, 12.0, rate), {} };
    std::mt19937 rng (7);
    const auto order = rig.chain.order();
    rig.process (audio, 1, [] { return 256; }, [&] (std::size_t i)
    {
        if (i < 24000 || (i / 256) % 9 != 0) return;
        auto& m = rig.pool[order[rng() % order.size()]].module();
        m.set (0, m.get (0) >= 0.5f ? 0.0f : 1.0f);
    });
    const double click = clickLevelDb (audio[0], rate, 4800);
    check (click < -70.0 && audioHeapUse == 0, "switching random modules every 48 ms: loudest click %.1f dBFS, %d heap operations", click, audioHeapUse.load());
}

TEST_GROUP ("blocks")
{
    // The result may not depend on how the host slices time.
    const double rate = 44100.0;
    const Buffer l = phrase (rate, 2.0), r = noise (0.1, 2.0, rate);
    const auto render = [&] (const std::function<int()>& next)
    {
        Rig rig;
        rig.busy();
        rig.set ("fet.1", "drive", 40.0f);
        rig.set ("eq.1", "b6.dyn_range", -6.0f);
        rig.set ("tune.1", "speed", 0.0f);
        rig.set ("tune.1", "formant", 2.0f);
        rig.chain.apply (rig.slots ({ "cleanup.1", "tune.1", "eq.1", "fet.1", "deess.1", "eq.2", "reverb.1" }), Quality::mix);
        rig.engine.prepare (rate);
        std::array<Buffer, 2> audio { l, r };
        rig.process (audio, 2, next);
        return audio;
    };
    const auto reference = render ([] { return 512; });
    for (const int size : { 1, 2, 31, 32, 33, 64, 480, 2048 })
        check (render ([=] { return size; }) == reference, "blocks of %4d: bit-identical to blocks of 512", size);
    std::mt19937 rng (3);
    check (render ([&] { return 1 + (int) (rng() % 2048); }) == reference, "random block sizes from 1 to 2048: bit-identical");
}

TEST_GROUP ("rates")
{
    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        Rig rig;
        rig.busy();
        rig.set ("fet.1", "drive", 60.0f);
        rig.engine.prepare (rate);

        const auto quiet = rig.render (silence (0.5, rate), silence (0.5, rate));
        const double floor = std::max (peakOf (quiet[0].data(), quiet[0].size()), peakOf (quiet[1].data(), quiet[1].size()));
        const auto loud = rig.render (noise (1.0, 0.5, rate, 1), noise (1.0, 0.5, rate, 2));
        const double peak = db (std::max (peakOf (loud[0].data(), loud[0].size()), peakOf (loud[1].data(), loud[1].size())));
        check (floor == 0.0 && allFinite (loud[0]) && allFinite (loud[1]) && peak <= -1.0 + 1.0e-4,
               "%6.0f Hz: silence stays silent, full-scale noise peaks at %.2f dBFS under a -1 ceiling", rate, peak);
    }

    // A host or another plugin may send garbage. The track must recover.
    Rig rig;
    rig.busy();
    rig.engine.prepare (48000.0);
    Buffer bad = sine (220.0, 0.2, 1.0, 48000.0);
    for (std::size_t i = 10000; i < 10100; ++i) bad[i] = i % 2 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
    const Buffer y = rig.render (bad)[0];
    check (allFinite (y) && rmsDb (y.data() + 30000, 10000) > -30.0, "NaN and infinity at the input: output stays finite and recovers");
}

TEST_GROUP ("stress")
{
    // Everything at once: random orders, parameters, switches, blocks and level.
    const double rate = 48000.0;
    audioHeapUse = 0;
    Rig rig;
    rig.engine.prepare (rate);
    std::mt19937 rng (12);
    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    std::array<Buffer, 2> audio { phrase (rate, 30.0), noise (0.5, 30.0, rate) };
    rig.process (audio, 2, [&] { return 1 + (int) (rng() % 900); }, [&] (std::size_t)
    {
        for (int k = 0; k < 6; ++k)
        {
            Module& m = rig.pool[(int) (rng() % (unsigned) rig.pool.size())].module();
            const int p = (int) (rng() % m.specs().size());
            if (&m == &rig.pool[rig.pool.outputIndex()].module() && p == 1) continue; // Keep the ceiling fixed for the check.
            m.set (p, m.specs()[(std::size_t) p].fromNormalised (u (rng)));
        }
        if (rng() % 8 == 0)
        {
            rig.chain.apply (rig.randomRouting (rng), rng() % 2 ? Quality::mix : Quality::live);
        }
        if (rng() % 40 == 0) rig.engine.bypass = rng() % 2 ? 1.0f : 0.0f;
    });
    check (allFinite (audio[0]) && allFinite (audio[1]), "30 s of random settings: output is always finite");
    check (audioHeapUse == 0, "heap operations on the audio thread: %d", audioHeapUse.load());
}

TEST_GROUP ("threads")
{
    // Real concurrency: the interface hammers the engine while audio runs.
    Rig rig;
    rig.busy();
    rig.engine.prepare (48000.0);
    audioHeapUse = 0;
    std::atomic<bool> stop { false };
    std::atomic<long> blocks { 0 };
    std::atomic<bool> finite { true };
    std::thread audio ([&]
    {
        Buffer l = phrase (48000.0, 1.0), r = l, wl (256), wr (256);
        for (std::size_t i = 0; ! stop; i = (i + 256) % (l.size() - 256))
        {
            std::copy_n (l.data() + i, 256, wl.data());
            std::copy_n (r.data() + i, 256, wr.data());
            float* p[2] = { wl.data(), wr.data() };
            onAudioThread = true;
            rig.engine.process (p, 2, 256);
            onAudioThread = false;
            if (! allFinite (wl) || ! allFinite (wr)) finite = false;
            ++blocks;
        }
    });
    std::mt19937 rng (8);
    std::vector<int> order = rig.chain.order();
    long submitted = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds (3);
    while (std::chrono::steady_clock::now() < end)
    {
        std::shuffle (order.begin(), order.end(), rng);
        rig.chain.apply (order, rng() % 2 ? Quality::mix : Quality::live);
        rig.set ("eq.1", "b5.freq", 200.0f + (float) (rng() % 9000));
        ++submitted;
        if (submitted % 64 == 0) std::this_thread::yield();
    }
    stop = true;
    audio.join();
    check (finite && audioHeapUse == 0, "%ld plans submitted against %ld audio blocks: finite output, %d heap operations on the audio thread",
           submitted, blocks.load(), audioHeapUse.load());
}

TEST_GROUP ("meters")
{
    // The screen draws 60 times a second. Audio may arrive in far larger lumps:
    // big buffers, or hosts that work ahead and then pause.
    struct Delivery { const char* name; double rate; int lump; };
    for (const auto& [name, rate, lump] : { Delivery { "blocks of   64 at  48.0 kHz", 48000.0, 64 }, Delivery { "blocks of 2048 at  44.1 kHz", 44100.0, 2048 },
                                            Delivery { "bursts of 200 ms at 48 kHz ", 48000.0, 9600 }, Delivery { "blocks of  256 at 192.0 kHz", 192000.0, 256 } })
    {
        Rig rig;
        rig.set ("fet.1", "threshold", -30.0f);
        rig.set ("fet.1", "release", 1100.0f);
        rig.chain.apply (rig.slots ({ "fet.1" }), Quality::live);
        rig.engine.prepare (rate);
        const Buffer tone = sine (500.0, 0.5, 4.0, rate);
        const auto& track = rig.pool[rig.pool.find ("fet.1")].track;

        MeterReader reader;
        std::size_t delivered = 0;
        int framesWithout = 0, wrong = 0, shown = 0;
        std::uint32_t backlogStart = 0;
        for (int frame = 0; frame < 230; ++frame)
        {
            const double now = frame / 60.0;
            for (; delivered + (std::size_t) lump <= tone.size() && (double) delivered / rate <= now; delivered += (std::size_t) lump)
            {
                Buffer part (tone.begin() + (std::ptrdiff_t) delivered, tone.begin() + (std::ptrdiff_t) delivered + lump);
                rig.render (part, {}, 512);
            }
            const bool settled = now > 1.0;
            if (now <= 1.0) backlogStart = track.written();
            int steps = 0;
            reader.advance (track, 1.0 / 60.0, [&] (const MeterTrack::Step& step)
            {
                ++steps;
                if (settled && (step.reductionDb < 15.0f || std::abs (step.detector - 0.5f) > 0.01f)) ++wrong;
            });
            if (settled) { shown += steps; framesWithout += steps == 0; }
        }
        const int measured = (int) (track.written() - backlogStart);
        check (wrong == 0 && framesWithout == 0 && std::abs (shown - measured) <= 30,
               "%s: %d of %d steps shown, %d false readings, %d frames without news", name, shown, measured, wrong, framesWithout);

        for (int frame = 0; frame < 60; ++frame) reader.advance (track, 1.0 / 60.0, [] (const MeterTrack::Step&) {});
        check (reader.now().reductionDb == 0.0f, "%s: readings return to zero when playback stops", name);
    }
}

TEST_GROUP ("cpu")
{
    const auto cost = [] (Quality q, double rate, bool everything)
    {
        Rig rig;
        rig.busy();
        rig.set ("fet.1", "drive", 30.0f);
        rig.set ("fet.2", "drive", 30.0f);
        rig.chain.apply (everything ? rig.slots ({ "cleanup.1", "eq.1", "fet.1", "fet.2", "deess.1", "deess.2", "eq.2", "tune.1", "reverb.1" })
                                    : rig.slots ({ "cleanup.1", "eq.1", "fet.1", "deess.1", "eq.2" }), q);
        rig.engine.prepare (rate);
        const Buffer x = phrase (rate, 6.0);
        std::array<Buffer, 2> audio { x, x };
        const auto start = std::chrono::steady_clock::now();
        rig.process (audio, 2, [] { return 128; });
        const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
        return 100.0 * took / 6.0;
    };
    const double live = cost (Quality::live, 48000.0, false), mix = cost (Quality::mix, 48000.0, false), all = cost (Quality::mix, 48000.0, true);
    check (mix < 10.0, "default chain, stereo 48 kHz, 128-sample blocks: Live %.2f %%, Mix %.2f %% of one core", live, mix);
    info ("every module in the pool at once, Mix: %.2f %%", all);

    // The heaviest thing that can be built: all four lanes and every module, the newer ones too.
    Rig rig;
    rig.busy();
    auto routing = rig.routing ({ "cleanup.1", "tune.1", "eq.1", "fet.1", "smooth.1", "sat.1", "deess.1", "air.1", "eq.2" });
    routing.lanes[0] = { true, rig.slots ({ "delay.1" }), Routing::kFromInput };
    routing.lanes[1] = { true, rig.slots ({ "reverb.1", "reverb.2" }), Routing::kFromInput };
    routing.lanes[2] = { true, rig.slots ({ "double.1", "deess.2" }), Routing::kFromInput };
    routing.lanes[3] = { true, rig.slots ({ "fet.2", "eq.3" }), Routing::kFromInput };
    check (rig.chain.apply (routing, Quality::mix), "the largest routing is accepted");
    rig.engine.prepare (48000.0);
    const Buffer x = phrase (48000.0, 6.0);
    std::array<Buffer, 2> audio { x, x };
    const auto start = std::chrono::steady_clock::now();
    rig.process (audio, 2, [] { return 128; });
    const double full = 100.0 * std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count() / 6.0;
    check (full < 20.0, "four lanes and all modules, Mix: %.2f %% of one core", full);
}

int main (int argc, char** argv) { return test::main (argc, argv); }

namespace
{
    /// Stands in for a hosted plugin: a gain with latency that counts its calls.
    struct FakePlugin final : ExternalProcessor
    {
        FakePlugin (int samplesOfLatency, float gainToApply) : latency (samplesOfLatency), gain (gainToApply)
        {
            line.prepare (samplesOfLatency);
            dryLine.prepare (samplesOfLatency + kMaxSegment);
            ++alive;
        }
        ~FakePlugin() override { --alive; }
        int latencySamples() const noexcept override { return latency; }
        void process (float* const* channels, int numChannels, int numSamples) noexcept override
        {
            ++calls;
            longest = std::max (longest, numSamples);
            for (int done = 0; done < numSamples; done += kControlInterval)
            {
                AudioBlock b;
                b.numChannels = numChannels;
                b.numSamples = std::min (kControlInterval, numSamples - done);
                for (int ch = 0; ch < numChannels; ++ch) b.channels[(std::size_t) ch] = channels[ch] + done;
                line.process (b, b.channels, latency);
                for (int ch = 0; ch < numChannels; ++ch) for (int i = 0; i < b.numSamples; ++i) channels[ch][done + i] *= gain;
            }
        }
        const int latency;
        const float gain;
        DelayLine line;
        int calls = 0, longest = 0;
        static inline std::atomic<int> alive { 0 };
    };
}

TEST_GROUP ("hosted")
{
    const double rate = 48000.0;
    const Buffer voice = phrase (rate, 1.0);
    for (const int latency : { 0, 7, 1000, 5000 })
    {
        Rig rig;
        rig.busy();
        const int host = rig.pool.find ("host.1");
        rig.chain.setExternal (host, std::make_shared<FakePlugin> (latency, 0.5f));
        rig.chain.apply (rig.slots ({ "cleanup.1", "fet.1", "host.1", "eq.1" }), Quality::mix);
        rig.engine.prepare (rate);
        const int total = rig.chain.latencySamples();
        Rig bare;
        bare.busy();
        bare.chain.apply (bare.slots ({ "cleanup.1", "fet.1", "eq.1" }), Quality::mix);
        bare.engine.prepare (rate);
        check (total == bare.chain.latencySamples() + latency, "hosted latency of %d samples is part of the reported %d", latency, total);

        rig.engine.bypass = 1.0f;
        rig.engine.restart();
        double d = 0.0;
        for (const int block : { 1, 64, 333, 512, 2048 }) { rig.engine.restart(); d = std::max (d, maxDifference (voice, rig.render (voice, voice, block)[0], total)); }
        check (d == 0.0, "bypass with it in the chain: bit-identical at five block sizes");
    }
    {
        // The modules around it must sound the same as without it.
        const auto run = [&] (bool withPlugin, int block)
        {
            Rig rig;
            rig.busy();
            if (withPlugin) rig.chain.setExternal (rig.pool.find ("host.2"), std::make_shared<FakePlugin> (0, 1.0f));
            rig.chain.setOrder (withPlugin ? rig.slots ({ "cleanup.1", "eq.1", "host.2", "fet.1", "deess.1" }) : rig.slots ({ "cleanup.1", "eq.1", "fet.1", "deess.1" }));
            rig.engine.prepare (rate);
            return rig.render (voice, voice, block);
        };
        const auto plain = run (false, 256);
        check (run (true, 256) == plain && run (true, 441) == plain && run (true, 2048) == plain, "a neutral plugin in the middle changes nothing, bit for bit, at any block size");
    }
    {
        Rig rig;
        const auto plugin = std::make_shared<FakePlugin> (0, 1.0f);
        rig.chain.setExternal (rig.pool.find ("host.1"), plugin);
        rig.chain.setOrder (rig.slots ({ "host.1" }));
        rig.engine.prepare (rate);
        rig.render (voice, voice, 2048);
        check (plugin->longest == kMaxSegment && plugin->calls <= (int) voice.size() / 400, "it gets ordinary buffers: %d calls of up to %d samples per second", plugin->calls, plugin->longest);
    }
    {
        // Loading, removing, switching and moving while a tone plays.
        audioHeapUse = 0;
        Rig rig;
        rig.busy();
        rig.engine.prepare (rate);
        std::mt19937 rng (6);
        std::array<Buffer, 2> tone { sine (220.0, 0.2, 20.0, rate), sine (220.0, 0.2, 20.0, rate) };
        int changes = 0;
        rig.process (tone, 2, [&] { return 1 + (int) (rng() % 900); }, [&] (std::size_t i)
        {
            if (i < 24000 || rng() % 12) return;
            ++changes;
            const int slot = rig.pool.find (rng() % 2 ? "host.1" : "host.2");
            switch (rng() % 4)
            {
                case 0:  rig.chain.setExternal (slot, std::make_shared<FakePlugin> ((int) (rng() % 700), 1.0f)); break;
                case 1:  rig.chain.setExternal (slot, nullptr); break;
                case 2:  rig.pool[slot].module().set (0, rng() % 2 ? 1.0f : 0.0f); break;
                default:
                {
                    auto order = rig.slots ({ "host.1", "eq.1", "fet.1", "host.2" });
                    std::shuffle (order.begin(), order.end(), rng);
                    rig.chain.setOrder (order);
                }
            }
        });
        const double click = clickLevelDb (tone[0], rate, 4800);
        check (changes > 60 && allFinite (tone[0]) && click < -70.0, "%d loads, removals, switches and moves while playing: loudest click %.1f dBFS", changes, click);
        check (audioHeapUse == 0, "heap operations on the audio thread: %d", audioHeapUse.load());
        rig.chain.setExternal (rig.pool.find ("host.1"), nullptr);
        rig.chain.setExternal (rig.pool.find ("host.2"), nullptr);
        rig.render (voice, voice);
        rig.engine.collectRetired();
        check (FakePlugin::alive == 0, "removed plugins are released: %d left", FakePlugin::alive.load());
    }
    check (FakePlugin::alive == 0, "closing the engine releases the rest");
}

TEST_GROUP ("lanes")
{
    const double rate = 48000.0;
    const Buffer x = noise (0.4, 0.5, rate);
    const auto doubled = [&] (float by) { Buffer b = x; for (auto& v : b) v *= by; return b; };
    {
        // Modules that are switched off are exact delays, so any misalignment shows as a difference.
        int exact = 0, tried = 0;
        std::mt19937 rng (31);
        for (int i = 0; i < 60; ++i)
        {
            Rig rig;
            auto routing = rig.randomRouting (rng);
            int lanes = 0;
            for (auto& lane : routing.lanes)
            {
                // Echoes and reverbs are silent in a lane when they are off. Here every lane has to sound.
                std::erase_if (lane.modules, [&] (int s) { return rig.pool[s].module().addsToVoice(); });
                lanes += lane.active;
            }
            for (int s = 0; s < rig.pool.size(); ++s) if (rig.pool[s].info().movable) rig.pool[s].module().set (0, 0.0f);
            for (int l = 0; l < ModulePool::kLanes; ++l) rig.pool[rig.pool.laneIndex (l)].module().set (LaneStrip::level, 0.0f);
            rig.pool[rig.pool.outputIndex()].module().set (OutputStage::gain, -12.0f);
            rig.chain.apply (routing, i % 4 ? Quality::mix : Quality::live);
            rig.engine.prepare (rate);
            const auto y = rig.render (x);
            const auto expected = doubled ((float) (1 + lanes) * dbToGain (-12.0f));
            ++tried;
            exact += maxDifference (expected, y[0], rig.chain.latencySamples()) < 1.0e-6;
        }
        check (exact == tried, "%d of %d random routings with everything off: each lane adds exactly one copy, in time", exact, tried);
    }
    for (const double r : { 44100.0, 48000.0, 96000.0 })
    {
        // The compressor works but does nothing here. Its oversampling is real.
        Rig rig;
        rig.set ("fet.1", "threshold", 0.0f);
        rig.set ("fet.1", "drive", 0.0f);
        auto routing = rig.routing ({ "eq.1" });
        routing.lanes[1] = { true, rig.slots ({ "fet.1" }), Routing::kFromInput };
        rig.chain.apply (routing, Quality::mix);
        rig.engine.prepare (r);
        Buffer impulse = silence (0.4, r);
        impulse[100] = 0.2f;
        auto y = rig.render (impulse)[0];
        for (auto& v : y) v *= 5.0f;
        double lowest = 100.0, highest = -100.0;
        for (double hz = 20.0; hz <= 20000.0; hz *= 1.05) { const double level = responseDb (y, hz, r); lowest = std::min (lowest, level); highest = std::max (highest, level); }
        check (lowest > 5.97 && highest < 6.07, "%6.0f Hz: a lane with an oversampled module at 0 dB: %+.3f to %+.3f dB from 20 Hz to 20 kHz (perfect: +6.021)", r, lowest, highest);
    }
    {
        Rig rig;
        auto routing = rig.routing ({ "cleanup.1", "fet.1", "eq.1" });
        rig.busy();
        routing.lanes[0] = { true, {}, rig.pool.find ("eq.1") };
        rig.set ("lane.1", "invert", 1.0f);
        rig.chain.apply (routing, Quality::mix);
        rig.engine.prepare (rate);
        const auto y = rig.render (x, x);
        check (peakOf (y[0].data(), y[0].size()) == 0.0, "an inverted copy of the main lane cancels it completely");

        rig.set ("lane.1", "invert", 0.0f);
        rig.set ("lane.1", "solo", 1.0f);
        rig.set ("lane.1", "pan", -100.0f);
        rig.engine.restart();
        const auto left = rig.render (x, x);
        rig.set ("lane.1", "solo", 0.0f);
        rig.set ("lane.1", "mute", 1.0f);
        rig.engine.restart();
        const auto muted = rig.render (x, x);
        Rig plain;
        plain.busy();
        plain.chain.setOrder (plain.slots ({ "cleanup.1", "fet.1", "eq.1" }));
        plain.engine.prepare (rate);
        const auto without = plain.render (x, x);
        check (left[0] == without[0] && peakOf (left[1].data(), left[1].size()) == 0.0, "solo with the pan hard left: the lane alone, on the left only");
        check (muted == without, "a muted lane changes nothing, bit for bit");
    }
    {
        // The same space, once on the main lane and once beside it.
        const auto spaced = [&] (bool beside, const char* id)
        {
            Rig rig;
            rig.busy();
            auto routing = rig.routing ({ "cleanup.1", "eq.1" });
            if (beside) routing.lanes[2] = { true, rig.slots ({ id }), rig.pool.find ("eq.1") };
            else        routing.main.push_back (rig.pool.find (id));
            rig.chain.apply (routing, Quality::mix);
            rig.engine.prepare (rate);
            return rig.render (x, x);
        };
        for (const char* id : { "reverb.1", "delay.1", "double.1" })
        {
            const auto a = spaced (false, id), b = spaced (true, id);
            check (std::max (maxDifference (a[0], b[0], 0), maxDifference (a[1], b[1], 0)) < 1.0e-6, "%s in a lane adds the effect only: the sum equals having it on the main lane", id);
        }
        Rig rig;
        auto routing = rig.routing ({ "eq.1" });
        routing.lanes[0] = { true, rig.slots ({ "reverb.1" }), Routing::kFromInput };
        rig.set ("reverb.1", "on", 0.0f);
        rig.chain.apply (routing, Quality::mix);
        rig.engine.prepare (rate);
        check (maxDifference (x, rig.render (x)[0], rig.chain.latencySamples()) == 0.0, "switched off, a reverb in a lane is silent instead of a second voice");
    }
    {
        Rig rig;
        auto routing = rig.routing ({ "cleanup.1", "eq.1", "fet.1" });
        const int tap = rig.pool.find ("eq.1");
        routing.lanes[0] = { true, rig.slots ({ "fet.2" }), tap };
        const bool good = rig.chain.apply (routing, Quality::mix);
        auto twice = routing, nowhere = routing;
        twice.lanes[1] = { true, rig.slots ({ "fet.2" }), tap };
        nowhere.lanes[0].tap = rig.pool.find ("reverb.1");
        const bool refused = ! rig.chain.apply (twice, Quality::mix) && ! rig.chain.apply (nowhere, Quality::mix) && rig.chain.routing() == routing;
        rig.chain.setOrder (rig.slots ({ "cleanup.1", "fet.1" }));
        const bool moved = rig.chain.routing().lanes[0].tap == rig.pool.find ("cleanup.1");
        rig.chain.setOrder (rig.slots ({ "fet.2" }));
        const auto last = rig.chain.routing().lanes[0];
        check (good && refused, "a module in two lanes, or a lane that starts nowhere, is refused and changes nothing");
        check (moved && last.active && last.modules.empty() && last.tap == Routing::kFromInput, "when the module a lane starts after goes away, the lane starts one earlier");
    }
    {
        const auto render = [&] (int block, bool hosted)
        {
            Rig rig;
            rig.busy();
            auto routing = rig.routing ({ "cleanup.1", "eq.1", "fet.1" });
            routing.lanes[0] = { true, rig.slots ({ "fet.2", "sat.1" }), rig.pool.find ("eq.1") };
            routing.lanes[3] = { true, rig.slots ({ "double.1", "delay.1", "reverb.2" }), rig.pool.find ("fet.1") };
            if (hosted)
            {
                rig.chain.setExternal (rig.pool.find ("host.1"), std::make_shared<FakePlugin> (0, 1.0f));
                routing.lanes[0].modules.push_back (rig.pool.find ("host.1"));
            }
            rig.chain.apply (routing, Quality::mix);
            rig.engine.prepare (rate);
            return rig.render (x, x, block);
        };
        const auto reference = render (256, false);
        bool same = true;
        for (const int block : { 1, 31, 32, 33, 480, 2048 }) same = same && render (block, false) == reference;
        check (same, "lanes at six block sizes: bit-identical");
        check (render (256, true) == reference && render (441, true) == reference && render (2048, true) == reference, "a neutral plugin inside a lane changes nothing, bit for bit");

        Rig rig;
        auto routing = rig.routing ({ "eq.1" });
        rig.set ("eq.1", "on", 0.0f);
        rig.chain.setExternal (rig.pool.find ("host.1"), std::make_shared<FakePlugin> (3000, 1.0f));
        routing.lanes[0] = { true, rig.slots ({ "host.1" }), Routing::kFromInput };
        rig.chain.apply (routing, Quality::mix);
        rig.engine.prepare (rate);
        const Buffer soft = noise (0.2, 0.5, rate);
        Buffer twice = soft;
        for (auto& v : twice) v *= 2.0f;
        check (rig.chain.latencySamples() >= 3000 && maxDifference (twice, rig.render (soft)[0], rig.chain.latencySamples()) < 1.0e-6, "a plugin with 3000 samples of latency in a lane: the main lane waits for it");
    }
    {
        audioHeapUse = 0;
        Rig rig;
        rig.busy();
        for (const char* id : { "sat.1", "sat.2" }) rig.set (id, "drive", 0.0f); // Harmonics would hide a click.
        for (const char* id : { "lane.1", "lane.2", "lane.3", "lane.4" }) rig.set (id, "level", -9.0f);
        rig.engine.prepare (rate);
        std::array<Buffer, 2> tone { sine (220.0, 0.1, 40.0, rate), sine (220.0, 0.1, 40.0, rate) };
        std::mt19937 rng (17);
        int changes = 0, applied = 0;
        std::size_t next = 24000;
        rig.process (tone, 2, [&] { return 1 + (int) (rng() % 700); }, [&] (std::size_t i)
        {
            if (i < next) return;
            next = i + 200 + rng() % 5000;
            ++changes;
            if (rng() % 3)
                applied += rig.chain.apply (rig.randomRouting (rng), rng() % 4 ? Quality::mix : Quality::live);
            else
            {
                auto& m = rig.pool[rig.pool.laneIndex ((int) (rng() % 4))].module();
                const int which = LaneStrip::mute + (int) (rng() % 3);
                m.set (which, m.get (which) >= 0.5f ? 0.0f : 1.0f);
                ++applied;
            }
        });
        const double click = std::max (clickLevelDb (tone[0], rate, 4800), clickLevelDb (tone[1], rate, 4800));
        check (applied == changes && changes > 500 && allFinite (tone[0]) && click < -70.0, "%d changes of routing, mute, solo and phase while playing: loudest click %.1f dBFS", changes, click);
        check (audioHeapUse == 0, "heap operations on the audio thread: %d", audioHeapUse.load());
    }
}
