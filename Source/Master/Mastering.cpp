#include "Mastering.h"

#include <thread>

namespace bgvl::master
{
namespace
{
    constexpr int kBlock = 512;

    /// Calls `work` with samples `from` to `to` in blocks. What lies past the end of the song is silence.
    template <typename Work>
    bool stream (const Song& song, std::size_t from, std::size_t to, const std::atomic<bool>& cancel, Work&& work)
    {
        std::array<std::array<float, kBlock>, 2> buffer;
        float* const channels[] = { buffer[0].data(), buffer[1].data() };
        for (std::size_t at = from; at < to; at += kBlock)
        {
            if (cancel.load (std::memory_order_relaxed)) return false;
            const auto count = std::min<std::size_t> (kBlock, to - at);
            for (std::size_t ch = 0; ch < 2; ++ch)
                for (std::size_t i = 0; i < count; ++i)
                    buffer[ch][i] = at + i < song.length() ? song.channels[ch][at + i] : 0.0f;
            work (channels, static_cast<int> (count), at);
        }
        return true;
    }

    template <typename Work>
    bool stream (const Song& song, int tail, const std::atomic<bool>& cancel, Work&& work)
    {
        return stream (song, 0, song.length() + static_cast<std::size_t> (tail), cancel, work);
    }

    /// Runs work (0) to work (count - 1) side by side and waits for all of them.
    template <typename Work>
    void sideBySide (int count, Work&& work)
    {
        std::vector<std::thread> threads;
        for (int i = 1; i < count; ++i) threads.emplace_back ([&work, i] { work (i); });
        work (0);
        for (auto& t : threads) t.join();
    }

    /// Leaves at least half of the processor to whatever else is playing.
    int numWorkers() { return std::clamp (static_cast<int> (std::thread::hardware_concurrency()) / 2, 1, 4); }

    /// Cuts a run of audio into control periods. `at` starts one.
    template <typename Work>
    void inPeriods (float* const* channels, int count, Work&& work)
    {
        for (int done = 0; done < count; done += kControlInterval)
        {
            AudioBlock block;
            block.numChannels = 2;
            block.numSamples = std::min (kControlInterval, count - done);
            block.controlTick = true;
            for (std::size_t ch = 0; ch < 2; ++ch) block.channels[ch] = channels[ch] + done;
            work (block);
        }
    }

    /// Writes a block, leaving out the first `skip` samples of the whole run.
    void store (Song& song, float* const* channels, int count, std::size_t at, std::size_t skip)
    {
        for (int i = 0; i < count; ++i)
        {
            const auto n = at + static_cast<std::size_t> (i);
            if (n < skip || n - skip >= song.length()) continue;
            for (std::size_t ch = 0; ch < 2; ++ch) song.channels[ch][n - skip] = channels[ch][i];
        }
    }

    Song sameSize (const Song& song)
    {
        Song s;
        s.rate = song.rate;
        for (auto& c : s.channels) c.resize (song.length());
        return s;
    }
}

int Mastering::indexOf (int stage, int parameter)
{
    static const std::array<int, numStages> starts = []
    {
        Chain chain;
        std::array<int, numStages> s {};
        for (int i = 1; i < numStages; ++i) s[static_cast<std::size_t> (i)] = s[static_cast<std::size_t> (i - 1)] + static_cast<int> (chain[i - 1].specs().size());
        return s;
    }();
    return starts[static_cast<std::size_t> (stage)] + parameter;
}

bool Mastering::measure (const Song& song, LoudnessMeter& meter) const
{
    meter.prepare (song.rate, false);
    return stream (song, 0, cancel, [&] (float* const* channels, int count, std::size_t) { inPeriods (channels, count, [&] (AudioBlock& b) { meter.process (b); }); });
}

/// The part before the limiter, with the song cut into pieces that run side by
/// side. Each piece starts early enough for the compressor to have settled.
bool Mastering::runUpToLimiter (const Song& song, const std::vector<float>& values, Song& result, std::vector<float>& peaks)
{
    result = sameSize (song);
    peaks.assign (song.length() + PeakInterpolator::kDelay, 0.0f);
    const int workers = numWorkers();
    const std::size_t piece = (song.length() / static_cast<std::size_t> (workers) + kBlock) / kBlock * kBlock;
    const std::size_t runUp = static_cast<std::size_t> (8.0 * song.rate) / kBlock * kBlock;
    std::atomic<int> finished { 0 };
    sideBySide (workers, [&] (int w)
    {
        const std::size_t begin = std::min (song.length(), static_cast<std::size_t> (w) * piece), end = std::min (song.length(), begin + piece);
        if (begin == end) { ++finished; return; }
        auto chain = std::make_unique<Chain>();
        chain->setValues (values);
        chain->prepare (song.rate);
        std::array<PeakInterpolator, 2> interpolators;
        for (auto& i : interpolators) i.prepare (song.rate);
        const auto early = static_cast<std::size_t> (chain->latencyBeforeLimiter());
        constexpr auto more = static_cast<std::size_t> (PeakInterpolator::kDelay);
        const std::size_t from = begin > runUp ? begin - runUp : 0;
        const bool last = end == song.length();
        const bool ok = stream (song, from, end + early + (last ? more : 0), cancel, [&] (float* const* channels, int count, std::size_t at)
        {
            const ScopedFlushDenormals flushDenormals;
            chain->processUpToLimiter (channels, 2, count);
            for (int i = 0; i < count; ++i)
            {
                const auto n = at + static_cast<std::size_t> (i);
                const float peak = std::max (interpolators[0].push (channels[0][i]), interpolators[1].push (channels[1][i]));
                if (n < begin + early) continue;
                const auto target = n - early;
                if (target >= end && ! last) continue;
                peaks[target] = peak;
                if (target < end) for (std::size_t ch = 0; ch < 2; ++ch) result.channels[ch][target] = channels[ch][i];
            }
            if (w == 0) progress = 0.05f + 0.55f * static_cast<float> (static_cast<double> (at) / static_cast<double> (end + early));
        });
        if (ok) ++finished;
    });
    return finished == workers;
}

bool Mastering::solve (const Song& song, std::vector<float>& values, Report& report, Song* result)
{
    progress = 0.0f;
    LoudnessMeter meter;
    if (! measure (song, meter) || meter.integrated <= -70.0f) return false;
    report.inputLoudness = meter.integrated;
    float highestInput = 0.0f;
    for (const auto& c : song.channels) for (const float x : c) highestInput = std::max (highestInput, std::abs (x));
    report.inputPeak = gainToDb (highestInput);
    progress = 0.05f;

    // Everything before the limiter depends only on the trim, so it runs once.
    const Chain chain;
    auto& trim = values[static_cast<std::size_t> (indexOf (inputStage, InputStage::trim))];
    trim = chain[inputStage].specs()[InputStage::trim].clamp (kWorkingLoudness - report.inputLoudness);
    Song before;
    std::vector<float> peaks;
    if (! runUpToLimiter (song, values, before, peaks)) return false;
    if (! measure (before, meter) || meter.integrated <= -70.0f) return false;
    const float loudnessBefore = meter.integrated;
    progress = 0.65f;

    struct Try { float push = 0.0f; Report result; bool done = false; };
    const auto attempt = [&] (Try& t, Song* output)
    {
        Limiter limiter;
        for (int p = 0; p < Limiter::numParams; ++p) limiter.set (p, values[static_cast<std::size_t> (indexOf (loudnessStage, p))]);
        limiter.set (Limiter::push, t.push);
        limiter.prepare (song.rate);
        LoudnessMeter heard;
        heard.prepare (song.rate, false);
        const int latency = limiter.latencySamples (Quality::mix);
        std::array<float, kControlInterval> still {};
        const ScopedFlushDenormals flushDenormals;
        t.done = stream (before, latency, cancel, [&] (float* const* channels, int count, std::size_t at)
        {
            auto n = at;
            inPeriods (channels, count, [&] (AudioBlock& b)
            {
                limiter.process (b, n + kControlInterval <= peaks.size() ? peaks.data() + n : still.data());
                n += kControlInterval;
                heard.process (b);
            });
            if (output != nullptr) store (*output, channels, count, at, static_cast<std::size_t> (latency));
        });
        t.result.loudness = heard.integrated;
        t.result.range = heard.range;
        t.result.highestShortTerm = heard.highestShortTerm;
        t.result.highestReduction = limiter.reductionDb.take();
        t.result.lost = std::max (0.0f, loudnessBefore + t.push - t.result.loudness);
    };

    // The limiter takes some loudness back, so the push that is needed can
    // only be found by trying. Three tries run side by side.
    const float target = values[static_cast<std::size_t> (indexOf (loudnessStage, Limiter::target))];
    const auto& spec = chain[loudnessStage].specs()[Limiter::push];
    std::vector<Try> tries;
    const auto runTogether = [&] (std::vector<float> pushes)
    {
        std::vector<Try> round;
        for (const float p : pushes) { Try t; t.push = spec.clamp (p); round.push_back (t); }
        sideBySide (static_cast<int> (round.size()), [&] (int i) { attempt (round[static_cast<std::size_t> (i)], nullptr); });
        for (const auto& t : round) tries.push_back (t);
        std::sort (tries.begin(), tries.end(), [] (const Try& a, const Try& b) { return a.push < b.push; });
        return ! cancel.load();
    };
    /// Where a line through the two tries around the target crosses it.
    const auto estimate = [&]
    {
        std::size_t upper = 1;
        while (upper + 1 < tries.size() && tries[upper].result.loudness < target) ++upper;
        const auto &a = tries[upper - 1], &b = tries[upper];
        const float rise = b.result.loudness - a.result.loudness, run = b.push - a.push;
        if (run < 1.0e-4f) return b.push;
        const float slope = std::max (0.1f, rise / run); // Hardly any louder: more would only hurt.
        return std::clamp (a.push + (target - a.result.loudness) / slope, a.push - 3.0f, b.push + 6.0f);
    };

    const float start = target - loudnessBefore;
    if (! runTogether ({ start, start + 1.0f, start + 3.0f })) return false;
    progress = 0.75f;
    float guess = estimate();
    if (! runTogether ({ guess, guess - 0.15f, guess + 0.15f })) return false;
    progress = 0.85f;
    guess = estimate();
    if (const auto nearest = std::min_element (tries.begin(), tries.end(), [&] (const Try& a, const Try& b) { return std::abs (a.push - guess) < std::abs (b.push - guess); });
        std::abs (nearest->push - guess) > 1.0f)
    {
        if (! runTogether ({ guess, guess - 0.3f, guess + 0.3f })) return false;
        guess = estimate();
    }

    Try last;
    last.push = spec.clamp (guess);
    Song master = sameSize (song);
    attempt (last, &master);
    if (! last.done) return false;

    std::array<float, 4> highest {};
    const int workers = numWorkers();
    sideBySide (workers, [&] (int w)
    {
        const std::size_t piece = song.length() / static_cast<std::size_t> (workers) + 1, begin = static_cast<std::size_t> (w) * piece;
        std::array<PeakInterpolator, 2> interpolators;
        for (auto& i : interpolators) i.prepare (song.rate);
        const std::size_t from = begin > PeakInterpolator::kTaps ? begin - PeakInterpolator::kTaps : 0;
        stream (master, from, begin + piece + PeakInterpolator::kTaps, cancel, [&] (float* const* channels, int count, std::size_t)
        {
            for (std::size_t ch = 0; ch < 2; ++ch)
                for (int i = 0; i < count; ++i) highest[static_cast<std::size_t> (w)] = std::max (highest[static_cast<std::size_t> (w)], interpolators[ch].push (channels[ch][i]));
        });
    });
    last.result.truePeak = gainToDb (*std::max_element (highest.begin(), highest.end()));
    if (cancel) return false;
    const float input = report.inputLoudness, inputPeak = report.inputPeak;
    report = last.result;
    report.inputLoudness = input;
    report.inputPeak = inputPeak;
    report.reached = std::abs (report.loudness - target) <= 0.1f;
    values[static_cast<std::size_t> (indexOf (loudnessStage, Limiter::push))] = last.push;
    if (result != nullptr) *result = std::move (master);
    progress = 1.0f;
    return true;
}

bool Mastering::render (const Song& song, const std::vector<float>& values, Song& result)
{
    progress = 0.0f;
    auto chain = std::make_unique<Chain>();
    chain->setValues (values);
    chain->prepare (song.rate);
    result = sameSize (song);
    const int latency = chain->latencySamples();
    const double all = static_cast<double> (song.length());
    return stream (song, latency, cancel, [&] (float* const* channels, int count, std::size_t at)
    {
        chain->process (channels, 2, count);
        store (result, channels, count, at, static_cast<std::size_t> (latency));
        progress = static_cast<float> (static_cast<double> (at) / all);
    });
}

} // namespace bgvl::master
