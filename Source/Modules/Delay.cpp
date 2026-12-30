#include "Delay.h"

#include <bit>

namespace bgvl
{
namespace
{
    constexpr float kBeats[] = { 0.25f, 1.0f / 3.0f, 0.5f, 0.75f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f };

    std::vector<ParamSpec> specs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::number ("mix",      "Mix", "%", 0.0f, 100.0f, 18.0f, 0, S::Scale::linear, "Off"),
            S::choice ("type",     "Type", { "Stereo", "Ping-Pong" }, 0),
            S::toggle ("sync",     "Sync", true),
            S::choice ("note",     "Note", { "1/16", "1/8 T", "1/8", "1/8 D", "1/4 T", "1/4", "1/4 D", "1/2" }, 5),
            S::number ("time",     "Time", "ms", 20.0f, 2000.0f, 350.0f, 0, S::Scale::logarithmic),
            S::number ("feedback", "Repeats", "%", 0.0f, 90.0f, 30.0f, 0, S::Scale::linear, "One"),
            S::number ("low_cut",  "Low Cut", "Hz", 20.0f, 1500.0f, 250.0f, 0, S::Scale::logarithmic),
            S::number ("high_cut", "High Cut", "Hz", 1000.0f, 20000.0f, 5000.0f, 0, S::Scale::logarithmic),
            S::number ("duck",     "Ducking", "dB", 0.0f, 24.0f, 9.0f, 1, S::Scale::linear, "Off"),
        };
    }
} // namespace

Delay::Delay() : Module (bgvl::specs()) {}

double Delay::seconds() const noexcept
{
    const double s = get (sync) >= 0.5f ? 60.0 / tempo.load (std::memory_order_relaxed) * kBeats[static_cast<std::size_t> (get (note))]
                                        : 0.001 * get (time);
    return std::min (s, kMaxSeconds);
}

void Delay::prepare (double sampleRate)
{
    rate = sampleRate;
    const auto size = std::bit_ceil (static_cast<unsigned> (kMaxSeconds * rate + 2 * kControlInterval));
    for (auto& line : lines) line.assign (size, 0.0f);
    mask = static_cast<int> (size) - 1;
    lengthFade.prepare (rate, 0.030);
    feedFade.prepare (rate, 0.005);
    for (auto* g : { &wetGlide, &feedbackGlide, &crossGlide }) g->prepare (rate);
    attackCoeff  = onePoleCoeff (0.004, rate);
    releaseCoeff = onePoleCoeff (0.100, rate);
    duckCoeff    = onePoleCoeff (0.030, rate);
    reset();
}

void Delay::updateFilters() noexcept
{
    if (const float hz = get (lowCut); hz != shownLowCut)
    {
        shownLowCut = hz;
        lowCutFilter = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * hz / rate, 0.707));
    }
    if (const float hz = get (highCut); hz != shownHighCut)
    {
        shownHighCut = hz;
        highCutFilter = SvfCoeffs::from (design::lowPass (2.0 * std::numbers::pi * std::min (static_cast<double> (hz), 0.45 * rate) / rate, 0.707));
    }
}

void Delay::reset() noexcept
{
    for (auto& line : lines) std::fill (line.begin(), line.end(), 0.0f);
    for (auto& channel : toneState) for (auto& s : channel) s.reset();
    position = 0;
    length = previousLength = wantedLength();
    lengthFade.snapTo (true);
    feedFade.snapTo (true);
    wetGlide.snapTo (0.01f * get (mix));
    feedbackGlide.snapTo (0.01f * get (feedback));
    crossGlide.snapTo (get (type));
    shownLowCut = shownHighCut = -1.0f;
    updateFilters();
    envelope = 0.0f;
    duckGain = 1.0f;
}

void Delay::process (AudioBlock& block) noexcept
{
    const bool stereo = block.numChannels > 1;
    if (block.controlTick)
    {
        updateFilters();
        wetGlide.tick (0.01f * get (mix));
        feedbackGlide.tick (0.01f * get (feedback));
        crossGlide.tick (get (type));
        if (lengthFade.isFullyIn())
        {
            previousLength = length;
            if (const int wanted = wantedLength(); wanted != length)
            {
                length = wanted;
                lengthFade.snapTo (false);
                lengthFade.setTarget (true);
            }
        }
    }

    const float duckedTo = dbToGain (-get (duck));
    float loudest = 0.0f, deepest = 1.0f;
    for (int n = 0; n < block.numSamples; ++n)
    {
        const std::array<float, 2> dry { block.channels[0][n], stereo ? block.channels[1][n] : block.channels[0][n] };
        const float level = std::max (std::abs (dry[0]), std::abs (dry[1]));
        loudest = std::max (loudest, level);
        envelope += (level > envelope ? attackCoeff : releaseCoeff) * (level - envelope);
        const float presence = std::clamp ((envelope - 0.005f) * 13.3f, 0.0f, 1.0f);
        duckGain += duckCoeff * (1.0f - presence * (1.0f - duckedTo) - duckGain);
        deepest = std::min (deepest, duckGain);

        const float fresh = lengthFade.next(), again = feedbackGlide.next(), cross = stereo ? crossGlide.next() : 0.0f, listening = feedFade.next();
        position = (position + 1) & mask;
        std::array<float, 2> echo;
        for (std::size_t ch = 0; ch < 2; ++ch)
        {
            const auto& line = lines[ch];
            const float now = line[static_cast<std::size_t> ((position - length) & mask)];
            echo[ch] = fresh >= 1.0f ? now : crossfade (line[static_cast<std::size_t> ((position - previousLength) & mask)], now, fresh);
        }

        // Ping-pong: the voice enters on the left only, and the sides feed each other.
        const float middle = 0.5f * (dry[0] + dry[1]);
        const std::array<float, 2> in { dry[0] + cross * (middle - dry[0]), dry[1] * (1.0f - cross) };
        for (std::size_t ch = 0; ch < 2; ++ch)
        {
            const float back = echo[ch] + cross * (echo[1 - ch] - echo[ch]);
            double x = listening * in[ch] + (cross > 0.0f && ch == 1 ? crossfade (again, 1.0f, cross) : again) * back;
            x = toneState[ch][0].process (x, lowCutFilter);
            lines[ch][static_cast<std::size_t> (position)] = static_cast<float> (toneState[ch][1].process (x, highCutFilter));
        }

        const float gain = wetGlide.next() * duckGain;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            block.channels[c][n] = voice * dry[c] + gain * (stereo ? echo[c] : 0.5f * (echo[0] + echo[1]));
        }
    }
    detector.raise (loudest);
    if (deepest < 0.999f) reductionDb.raise (-gainToDb (deepest));
}

} // namespace bgvl
