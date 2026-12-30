#include "Saturator.h"

namespace bgvl
{
namespace
{
    constexpr float kReferenceLevel = 0.3f; ///< Peaks at this level keep their loudness.

    std::vector<ParamSpec> specs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::choice ("type", "Type", { "Tape", "Tube", "Clip" }, 0),
            S::number ("drive",  "Drive",  "%", 0.0f, 100.0f, 30.0f, 0, S::Scale::linear, "Clean"),
            S::number ("tone",   "Tone",   "%", -100.0f, 100.0f, 0.0f, 0),
            S::number ("mix",    "Mix",    "%", 0.0f, 100.0f, 100.0f, 0),
            S::number ("output", "Output", "dB", -12.0f, 12.0f, 0.0f),
        };
    }
} // namespace

Saturator::Saturator() : Module (bgvl::specs()) {}

void Saturator::prepare (double sampleRate)
{
    rate = sampleRate;
    oversampler.prepare (rate);
    for (auto* g : { &driveGlide, &mixGlide, &lowGlide, &highGlide, &outputGlide }) g->prepare (rate);
    typeFade.prepare (rate, 0.008);
    tiltCoeff = onePoleCoeff (1.0 / (2.0 * std::numbers::pi * 1200.0), rate);
    updateRates();
    reset();
}

void Saturator::updateRates() noexcept
{
    innerRate = rate * (quality == Quality::mix ? oversampler.factor() : 1);
    blockerCoeff = static_cast<float> (std::exp (-2.0 * std::numbers::pi * 12.0 / innerRate));
}

void Saturator::setQuality (Quality q) noexcept
{
    if (q == quality) return;
    quality = q;
    oversampler.reset();
    blockerIn.fill (0.0f);
    blockerOut.fill (0.0f);
    updateRates();
}

void Saturator::reset() noexcept
{
    oversampler.reset();
    blockerIn.fill (0.0f);
    blockerOut.fill (0.0f);
    tilt.fill (0.0f);
    playing = static_cast<Type> (static_cast<int> (get (type)));
    typeFade.snapTo (true);
    driveGlide.snapTo (0.01f * get (drive));
    mixGlide.snapTo (0.01f * get (mix));
    lowGlide.snapTo (dbToGain (-0.05f * get (tone)));
    highGlide.snapTo (dbToGain (0.05f * get (tone)));
    outputGlide.snapTo (dbToGain (get (output)));
}

float Saturator::shape (float x) const noexcept
{
    if (playing == Type::clip)
    {
        const float x2 = x * x; // Straight for longer, then a firm corner.
        return x / std::sqrt (std::sqrt (1.0f + x2 * x2));
    }
    return std::tanh (x);
}

void Saturator::updateTargets() noexcept
{
    driveGlide.tick (0.01f * get (drive));
    mixGlide.tick (0.01f * get (mix));
    lowGlide.tick (dbToGain (-0.05f * get (tone)));
    highGlide.tick (dbToGain (0.05f * get (tone)));
    outputGlide.tick (dbToGain (get (output)));

    const auto wanted = static_cast<Type> (static_cast<int> (get (type)));
    typeFade.setTarget (wanted == playing);
    if (typeFade.isFullyOut()) playing = wanted;

    const float amount = driveGlide.current();
    push = 0.35f + 7.0f * amount * amount + 1.4f * amount;
    bias = playing == Type::tube ? 0.45f * std::min (1.0f, 1.5f * amount) : 0.0f;
    offset = shape (bias);
    match = 2.0f * kReferenceLevel / (shape (kReferenceLevel * push + bias) - shape (bias - kReferenceLevel * push));
}

void Saturator::process (AudioBlock& block) noexcept
{
    if (block.controlTick) updateTargets();

    const bool oversampled = quality == Quality::mix && oversampler.factor() > 1;
    const auto& inner = oversampled ? oversampler.upsample (block) : block.channels;
    const int factor = oversampled ? oversampler.factor() : 1;
    // The first few per cent fade the colour in: at zero nothing is touched at all.
    const float presence = std::min (1.0f, driveGlide.current() * 20.0f);
    float loudest = 0.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        const float wet = presence * mixGlide.next() * typeFade.next();
        driveGlide.next();
        for (int k = i * factor; k < (i + 1) * factor; ++k)
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                const auto c = static_cast<std::size_t> (ch);
                const float x = inner[c][k];
                loudest = std::max (loudest, std::abs (x));
                const float difference = match * (shape (x * push + bias) - offset) - x;
                const float blocked = difference - blockerIn[c] + blockerCoeff * blockerOut[c];
                blockerIn[c] = difference;
                blockerOut[c] = blocked;
                inner[c][k] = x + wet * blocked;
            }
    }
    if (oversampled) oversampler.downsample (block);

    const bool tilted = lowGlide.isMoving() || highGlide.isMoving() || lowGlide.current() != 1.0f || highGlide.current() != 1.0f;
    for (int i = 0; i < block.numSamples; ++i)
    {
        const float low = lowGlide.next(), high = highGlide.next(), g = outputGlide.next();
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            float& x = block.channels[c][i];
            tilt[c] += tiltCoeff * (x - tilt[c]);
            if (tilted) x = low * tilt[c] + high * (x - tilt[c]);
            x *= g;
        }
    }
    detector.raise (loudest);
}

} // namespace bgvl
