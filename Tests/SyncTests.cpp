// Vocal sync against voices whose timing is known.

#include "SyncSignals.h"
#include "TestFramework.h"

using namespace bgvl::sync;
using test::check;
using test::info;

namespace
{
    const std::atomic<bool> never { false };

    /// How far each word lands from the lead, in ms, if the voice is read with this timing.
    std::vector<double> errors (const Timing& t, const std::vector<Word>& lead, const std::vector<Word>& voice)
    {
        std::vector<double> ms;
        for (std::size_t i = 0; i < lead.size(); ++i)
            for (const double part : { 0.15, 0.85 })
            {
                const double song = lead[i].start + part * lead[i].length, wanted = voice[i].start + part * voice[i].length;
                ms.push_back (1000.0 * std::abs (song + t.at (song) - wanted));
            }
        std::sort (ms.begin(), ms.end());
        return ms;
    }
    double at (const std::vector<double>& sorted, double part) { return sorted[static_cast<std::size_t> (part * static_cast<double> (sorted.size() - 1))]; }
}

TEST_GROUP ("sync-timing")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
        for (const double reach : { 0.03, 0.12 })
        {
            const auto lead = words (40, 1), voice = performed (lead, reach, 7);
            const auto timing = findTiming (sing (lead, rate, 1.0, 1), sing (voice, rate, 1.0, 2), never);
            const auto before = errors (Timing {}, lead, voice), after = errors (timing, lead, voice);
            check (at (after, 0.5) < 10.0 && at (after, 0.9) < 25.0 && timing.moved == timing.phrases, "%.1f kHz, up to %.0f ms off: middle %.0f -> %.1f ms, worst tenth %.0f -> %.1f ms, %d of %d phrases", rate / 1000.0, reach * 1000.0,
                   at (before, 0.5), at (after, 0.5), at (before, 0.9), at (after, 0.9), timing.moved, timing.phrases);
        }
    {
        const auto lead = words (40, 1), voice = performed (lead, 0.08, 9);
        const auto timing = findTiming (sing (lead, 48000.0, 1.0, 1), sing (voice, 48000.0, 1.26, 2, 0.1), never);
        const auto after = errors (timing, lead, voice);
        check (at (after, 0.5) < 12.0 && at (after, 0.9) < 30.0, "sung a third higher and 20 dB quieter: middle %.1f ms, worst tenth %.1f ms", at (after, 0.5), at (after, 0.9));
    }
    {
        auto lead = words (30, 1), voice = lead;
        for (auto& w : voice) w.start += 0.3;
        const auto after = errors (findTiming (sing (lead, 48000.0, 1.0, 1), sing (voice, 48000.0, 1.0, 2), never), lead, voice);
        check (at (after, 0.5) < 10.0, "a whole take 300 ms late: middle %.1f ms", at (after, 0.5));
    }
    {
        const auto lead = words (40, 1);
        const auto same = sing (lead, 48000.0, 1.0, 1);
        const auto timing = findTiming (same, same, never);
        check (std::all_of (timing.offsets.begin(), timing.offsets.end(), [] (float o) { return o == 0.0f; }), "a voice that is in time is not moved at all");
    }
    {
        // Other words at the same time, and a voice where the lead is silent.
        int moved = 0, all = 0;
        for (unsigned seed = 20; seed < 28; ++seed)
        {
            const auto timing = findTiming (sing (words (40, 1), 48000.0, 1.0, 1), sing (words (40, seed), 48000.0, 1.0, seed), never);
            moved += timing.moved;
            all += timing.phrases;
        }
        check (moved * 5 <= all, "other words: %d of %d phrases are moved by mistake", moved, all);
        auto late = words (10, 3);
        for (auto& w : late) w.start += 40.0;
        const auto timing = findTiming (sing (words (20, 1), 48000.0, 1.0, 1), sing (late, 48000.0, 1.0, 2), never);
        check (timing.phrases > 0 && timing.moved == 0, "an ad-lib while the lead is silent stays: %d of %d phrases moved", timing.moved, timing.phrases);
    }
    {
        Recording none;
        const std::atomic<bool> stopped { true };
        const auto voice = sing (words (10, 1), 48000.0, 1.0, 1);
        check (findTiming (none, voice, never).moved == 0 && findTiming (voice, none, never).moved == 0 && findTiming (none, none, never).moved == 0, "nothing to go by: nothing moves");
        check (findTiming (voice, voice, stopped).moved == 0, "stops when asked to");
    }
}

TEST_GROUP ("sync-render")
{
    const double rate = 48000.0;
    const auto lead = words (40, 1), voice = performed (lead, 0.12, 7);
    const auto sung = sing (voice, rate, 1.0, 2);
    const auto timing = findTiming (sing (lead, rate, 1.0, 1), sung, never);
    const auto length = static_cast<int> (sung.length());
    std::vector<float> a (static_cast<std::size_t> (length)), b (a);
    sung.read (0, 0, a.data(), length);
    render (sung, timing, 0.0).read (0, 0, b.data(), length);
    check (a == b, "tightness 0 is bit-identical");
    {
        const auto again = findTiming (sing (lead, rate, 1.0, 1), render (sung, timing, 1.0), never);
        const auto left = errors (again, lead, lead), half = errors (findTiming (sing (lead, rate, 1.0, 1), render (sung, timing, 0.5), never), lead, lead), before = errors (Timing {}, lead, voice);
        check (at (left, 0.5) < 10.0 && at (left, 0.9) < 25.0, "heard again after it was moved: middle %.1f ms, worst tenth %.1f ms", at (left, 0.5), at (left, 0.9));
        check (at (half, 0.5) > 0.25 * at (before, 0.5) && at (half, 0.5) < 0.75 * at (before, 0.5), "half tightness: middle %.0f of %.0f ms are left", at (half, 0.5), at (before, 0.5));
    }
    {
        // A held note, made longer and shorter. The pitch has to stay and nothing may click.
        for (const double hz : { 90.0, 220.0, 700.0 })
            for (const double slope : { 0.3, -0.3 })
            {
                std::vector<float> note (static_cast<std::size_t> (3.0 * rate));
                for (std::size_t n = 0; n < note.size(); ++n) for (int h = 1; h <= 6; ++h) note[n] += static_cast<float> (0.3 / h * std::sin (2.0 * std::numbers::pi * hz * h * static_cast<double> (n) / rate));
                Recording r;
                r.write (0, 0, note.data(), static_cast<std::int64_t> (note.size()));
                Timing t;
                for (int i = 0; i < 600; ++i) t.offsets.push_back (static_cast<float> (std::clamp (slope * (i * Timing::kStep - 1.0), -0.3, 0.3)));
                std::vector<float> out (static_cast<std::size_t> (rate));
                render (r, t, 1.0).read (0, static_cast<std::int64_t> (1.0 * rate), out.data(), static_cast<int> (out.size()));
                const auto step = [] (const std::vector<float>& x, std::size_t from, std::size_t to) { float most = 0.0f; for (std::size_t n = from + 1; n < to; ++n) most = std::max (most, std::abs (x[n] - x[n - 1])); return most; };
                const float usual = step (note, 48000, 96000), now = step (out, 0, out.size());
                // How strong the note is at its own pitch, next to all of the sound.
                double re = 0.0, im = 0.0, power = 0.0;
                std::size_t whole = 0;
                double pure = 0.0;
                const std::size_t piece = 4800; // Splices may turn the phase a little, so in short pieces.
                for (std::size_t n = 0; n < out.size(); ++n)
                {
                    const double w = 2.0 * std::numbers::pi * hz * static_cast<double> (n) / rate;
                    re += out[n] * std::cos (w); im += out[n] * std::sin (w); power += out[n] * out[n];
                    if ((n + 1) % piece == 0) { pure += 2.0 * (re * re + im * im) / (piece * power); ++whole; re = im = power = 0.0; }
                }
                double before = 0.0;
                re = im = power = 0.0;
                for (std::size_t n = 0; n < piece; ++n) { const double w = 2.0 * std::numbers::pi * hz * static_cast<double> (n) / rate; re += note[n] * std::cos (w); im += note[n] * std::sin (w); power += note[n] * note[n]; }
                before = 2.0 * (re * re + im * im) / (piece * power);
                check (now < 1.25f * usual && pure / static_cast<double> (whole) > 0.93 * before, "%.0f Hz, %s by 30 %%: %.1f %% stays on its pitch, steepest step %.2f of the usual", hz, slope > 0.0 ? "faster" : "slower", 100.0 * pure / static_cast<double> (whole) / before, now / usual);
            }
    }
    {
        // Stereo stays in place: the same splices on both sides.
        Recording two;
        two.channels = 2;
        std::vector<float> softer (a);
        for (auto& v : softer) v *= -0.5f;
        two.write (0, 0, a.data(), length);
        two.write (1, 0, softer.data(), length);
        const auto out = render (two, timing, 1.0);
        std::vector<float> l (a), r (a);
        out.read (0, 0, l.data(), length);
        out.read (1, 0, r.data(), length);
        double off = 0.0;
        for (std::size_t n = 0; n < l.size(); ++n) off = std::max (off, static_cast<double> (std::abs (r[n] + 0.5f * l[n])));
        check (off < 1.0e-6, "both channels move together");
    }
    {
        std::vector<float> tone (static_cast<std::size_t> (rate)), back (tone);
        for (std::size_t n = 0; n < tone.size(); ++n) tone[n] = static_cast<float> (0.5 * std::sin (2.0 * std::numbers::pi * 5000.0 * static_cast<double> (n) / rate));
        Recording r;
        r.write (0, 0, tone.data(), static_cast<std::int64_t> (tone.size()));
        const auto other = resample (r, 44100.0);
        double worst = 0.0;
        for (int n = 4000; n < 40000; ++n)
        {
            float v = 0.0f;
            other.read (0, n, &v, 1);
            worst = std::max (worst, std::abs (v - 0.5 * std::sin (2.0 * std::numbers::pi * 5000.0 * n / 44100.0)));
        }
        check (other.rate == 44100.0 && worst < 0.001, "at another sample rate: %.0f dB of error", 20.0 * std::log10 (worst / 0.5));
    }
    {
        Recording far;
        far.write (0, 100 * Recording::kChunk + 5, a.data(), 1000);
        float v[4] {};
        far.read (0, -2, v, 4);
        check (far.chunks.size() == 101 && ! far.has (3) && v[0] == 0.0f && v[3] == 0.0f, "silence takes no room, and before the song there is silence");
    }
}

int main (int argc, char** argv) { return test::main (argc, argv); }
