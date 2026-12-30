#include "Doubler.h"

#include <bit>

namespace bgvl
{
namespace
{
    constexpr double kWindowSeconds = 0.045;

    /// How much each copy takes of the detuning and of the delay, and where it sits.
    constexpr float kTune[]  = { 1.0f, -0.93f, -0.52f, 0.61f };
    constexpr float kLate[]  = { 0.82f, 1.0f, 1.55f, 1.8f };
    constexpr float kPlace[] = { -1.0f, 1.0f, -0.6f, 0.6f };

    std::vector<ParamSpec> specs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::number ("mix",    "Mix", "%", 0.0f, 100.0f, 35.0f, 0, S::Scale::linear, "Off"),
            S::choice ("voices", "Voices", { "2", "4" }, 0),
            S::number ("detune", "Detune", "ct", 0.0f, 40.0f, 9.0f, 1),
            S::number ("delay",  "Delay", "ms", 2.0f, 60.0f, 16.0f, 0),
            S::number ("width",  "Width", "%", 0.0f, 100.0f, 100.0f, 0),
        };
    }
} // namespace

Doubler::Doubler() : Module (bgvl::specs()) {}

void Doubler::prepare (double sampleRate)
{
    rate = sampleRate;
    window = static_cast<float> (kWindowSeconds * rate);
    const auto size = std::bit_ceil (static_cast<unsigned> ((0.060 * 1.8 + kWindowSeconds) * rate + 16.0));
    line.assign (size, 0.0f);
    mask = static_cast<int> (size) - 1;
    wetGlide.prepare (rate);
    moreGlide.prepare (rate, 0.020);
    delayGlide.prepare (rate, 0.080);
    widthGlide.prepare (rate);
    feedFade.prepare (rate, 0.005);
    lowCutFilter = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * 140.0 / rate, 0.707));
    reset();
}

void Doubler::reset() noexcept
{
    std::fill (line.begin(), line.end(), 0.0f);
    position = 0;
    for (std::size_t i = 0; i < phase.size(); ++i) phase[i] = 0.23 * static_cast<double> (i);
    lowCutState.reset();
    wetGlide.snapTo (0.01f * get (mix));
    moreGlide.snapTo (get (voices));
    delayGlide.snapTo (static_cast<float> (0.001 * get (delay) * rate));
    widthGlide.snapTo (0.01f * get (width));
    feedFade.snapTo (true);
}

float Doubler::read (float samplesAgo) const noexcept
{
    const int whole = static_cast<int> (samplesAgo);
    const float t = samplesAgo - static_cast<float> (whole);
    const auto at = [this] (int ago) { return line[static_cast<std::size_t> ((position - ago) & mask)]; };
    const float a = at (whole - 1), b = at (whole), c = at (whole + 1), d = at (whole + 2);
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

void Doubler::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        wetGlide.tick (0.01f * get (mix));
        moreGlide.tick (get (voices));
        delayGlide.tick (static_cast<float> (0.001 * get (delay) * rate));
        widthGlide.tick (0.01f * get (width));
        for (std::size_t i = 0; i < step.size(); ++i)
            step[i] = (1.0 - std::exp2 (get (detune) * kTune[i] / 1200.0)) / window;
    }

    const bool stereo = block.numChannels > 1;
    float loudest = 0.0f;
    for (int n = 0; n < block.numSamples; ++n)
    {
        const float middle = stereo ? 0.5f * (block.channels[0][n] + block.channels[1][n]) : block.channels[0][n];
        loudest = std::max (loudest, std::abs (middle));
        position = (position + 1) & mask;
        line[static_cast<std::size_t> (position)] = static_cast<float> (lowCutState.process (feedFade.next() * middle, lowCutFilter));

        const float late = delayGlide.next(), more = moreGlide.next(), wide = widthGlide.next(), wet = wetGlide.next();
        float left = 0.0f, right = 0.0f;
        for (std::size_t i = 0; i < kVoices; ++i)
        {
            // Two readers take turns. Each jumps back while the other is heard.
            phase[i] += step[i];
            phase[i] -= std::floor (phase[i]);
            const float level = i < 2 ? 1.0f - 0.25f * more : 0.75f * more;
            if (level <= 0.0f) continue;
            const float p = static_cast<float> (phase[i]), q = p < 0.5f ? p + 0.5f : p - 0.5f;
            const float rise = 1.0f - std::abs (2.0f * p - 1.0f), share = rise * rise * (3.0f - 2.0f * rise), base = 2.0f + late * kLate[i];
            const float x = level * (share * read (base + p * window) + (1.0f - share) * read (base + q * window));
            const float place = kPlace[i] * wide;
            left  += x * std::min (1.0f, 1.0f - place);
            right += x * std::min (1.0f, 1.0f + place);
        }
        if (stereo)
        {
            block.channels[0][n] = voice * block.channels[0][n] + wet * left;
            block.channels[1][n] = voice * block.channels[1][n] + wet * right;
        }
        else block.channels[0][n] = voice * block.channels[0][n] + 0.5f * wet * (left + right);
    }
    detector.raise (loudest);
}

} // namespace bgvl
