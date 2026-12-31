#pragma once

#include "Signals.h"
#include "Tracks/TrackMixer.h"

/// A small synthetic song on several tracks.
namespace sig
{

constexpr double kSongRate = 48000.0;

/// Words at given times, each with its own loudness.
struct Word { double start, length, hz, gain; };
inline Buffer sing (const std::vector<Word>& words, double seconds, double gain, double shift = 1.0, double late = 0.0)
{
    Buffer out = silence (seconds, kSongRate);
    for (const auto& w : words)
    {
        auto v = vowel (w.hz * shift, 0.5 * w.gain * gain, w.length, kSongRate);
        const auto at = static_cast<std::size_t> ((w.start + late) * kSongRate);
        for (std::size_t i = 0; i < v.size() && at + i < out.size(); ++i)
        {
            const double x = static_cast<double> (i) / static_cast<double> (v.size());
            out[at + i] += v[i] * static_cast<float> (std::min (1.0, 12.0 * std::min (x, 1.0 - x)));
        }
    }
    return out;
}

inline std::vector<Word> melody (double seconds)
{
    const double notes[] { 196, 220, 247, 175, 262 }, lengths[] { 0.45, 0.3, 0.6, 0.25 }, gains[] { 1.0, 0.6, 0.85, 0.4, 0.7, 0.95, 0.5 };
    std::vector<Word> words;
    double t = 0.2;
    for (int i = 0; t < seconds - 1.0; ++i)
    {
        words.push_back ({ t, lengths[i % 4], notes[i % 5], gains[i % 7] });
        t += lengths[i % 4] + (i % 6 == 5 ? 1.1 : 0.08);
    }
    return words;
}

/// A small song: lead, two doubles, two harmonies, ad-libs, all recorded at different levels.
inline std::vector<Buffer> song (double seconds)
{
    const auto lead = melody (seconds);
    std::vector<Word> other, answers;
    for (double t = 0.5 * seconds; t < seconds - 1.0; t += 0.95) other.push_back ({ t, 0.9, 247.0, 0.8 }); // Held notes, only in the hook.
    for (std::size_t i = 5; i + 1 < lead.size(); i += 6) answers.push_back ({ lead[i].start + lead[i].length + 0.15, 0.75, 330.0, 0.9 });
    return { sing (lead, seconds, 0.30), sing (lead, seconds, 0.05, 1.004, 0.012), sing (lead, seconds, 0.9, 0.996, 0.02),
             sing (other, seconds, 0.1, 1.26), sing (other, seconds, 0.4, 0.75), sing (answers, seconds, 0.02) };
}

/// Loudness by the same measure that Easy Mix uses.
inline float loudness (const Buffer& x)
{
    bgvl::TrackMixer m;
    m.prepare (kSongRate);
    m.startListening();
    for (std::size_t at = 0; at + 512 <= x.size(); at += 512)
    {
        bgvl::TrackMixer::Inputs in {};
        in[0] = { x.data() + at, x.data() + at };
        m.process (in, 2, 512, true);
    }
    m.stopListening();
    return bgvl::easymix::analyse (m.heard())[0].loudness;
}

} // namespace sig
