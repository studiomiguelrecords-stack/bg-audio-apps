#include "Tools.h"

namespace bgvl::master
{
namespace
{
    using S = ParamSpec;
    constexpr auto kLog = S::Scale::logarithmic;

    /// Where a stage works and how much of it is heard next to what came in.
    std::vector<S> routed (std::vector<S> specs)
    {
        specs.push_back (S::choice ("route", "Route", { "Stereo", "Mid", "Side" }, 0));
        specs.push_back (S::number ("mix", "Mix", "%", 0.0f, 100.0f, 100.0f, 0));
        return specs;
    }

    std::vector<S> toneSpecs()
    {
        return routed ({ S::toggle ("on", "On", true),
                 S::number ("low_cut", "Low Cut", "Hz", 10.0f, 80.0f, 10.0f, 0, kLog, "Off"),
                 S::number ("low_gain", "Low Gain", "dB", -9.0f, 9.0f, 0.0f),
                 S::number ("low_freq", "Low Freq", "Hz", 40.0f, 250.0f, 90.0f, 0, kLog),
                 S::number ("body_gain", "Body Gain", "dB", -9.0f, 9.0f, 0.0f),
                 S::number ("body_freq", "Body Freq", "Hz", 150.0f, 800.0f, 300.0f, 0, kLog),
                 S::number ("presence_gain", "Presence Gain", "dB", -9.0f, 9.0f, 0.0f),
                 S::number ("presence_freq", "Presence Freq", "Hz", 1000.0f, 6000.0f, 3000.0f, 0, kLog),
                 S::number ("air_gain", "Air Gain", "dB", -9.0f, 9.0f, 0.0f),
                 S::number ("air_freq", "Air Freq", "Hz", 6000.0f, 16000.0f, 11000.0f, 0, kLog) });
    }

    std::vector<S> glueSpecs()
    {
        return routed ({ S::toggle ("on", "On", true),
                 S::number ("threshold", "Threshold", "dB", -40.0f, 0.0f, -18.0f),
                 S::number ("ratio", "Ratio", ":1", 1.0f, 10.0f, 2.0f, 1, kLog),
                 S::number ("attack", "Attack", "ms", 1.0f, 100.0f, 30.0f, 0, kLog),
                 S::number ("release", "Release", "ms", 30.0f, 1000.0f, 200.0f, 0, kLog),
                 S::number ("low_cut", "Ignore Below", "Hz", 20.0f, 300.0f, 100.0f, 0, kLog, "Off"),
                 S::number ("amount", "Amount", "%", 0.0f, 150.0f, 100.0f, 0) });
    }

    std::vector<S> warmthSpecs()
    {
        return routed ({ S::toggle ("on", "On", true),
                 S::number ("amount", "Amount", "%", 0.0f, 100.0f, 0.0f, 0, S::Scale::linear, "Clean"),
                 S::choice ("character", "Character", { "Tape", "Tube" }, 0) });
    }

    std::vector<S> widthSpecs()
    {
        return { S::toggle ("on", "On", true),
                 S::number ("width", "Width", "%", 0.0f, 200.0f, 100.0f, 0, S::Scale::linear, "Mono"),
                 S::number ("mono_below", "Mono Below", "Hz", 20.0f, 300.0f, 20.0f, 0, kLog, "Off") };
    }

    /// Slope 1 at the origin, reaches +-1 with zero slope at +-3.
    float saturate (float x) noexcept
    {
        x = std::clamp (x, -3.0f, 3.0f);
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }
}

// -------------------------------------------------------------------- ToneEq

ToneEq::ToneEq() : Module (toneSpecs()) {}

ToneEq::Settings ToneEq::current() const noexcept
{
    Settings s;
    for (int i = 0; i < numParams; ++i) s[static_cast<std::size_t> (i)] = get (i);
    return s;
}

BiquadCoeffs ToneEq::design (const Settings& s, int band, double sampleRate) noexcept
{
    if (s[on] < 0.5f) return {};
    const auto w = [sampleRate] (float hz) { return 2.0 * std::numbers::pi * hz / sampleRate; };
    switch (band)
    {
        case 0:  return s[lowCut] > 10.0f ? design::highPass (w (s[lowCut]), 0.707) : BiquadCoeffs {};
        case 1:  return s[lowGain] != 0.0f ? design::lowShelf (w (s[lowFreq]), 0.6, s[lowGain]) : BiquadCoeffs {};
        case 2:  return s[bodyGain] != 0.0f ? design::bell (w (s[bodyFreq]), 0.7, s[bodyGain]) : BiquadCoeffs {};
        case 3:  return s[presenceGain] != 0.0f ? design::bell (w (s[presenceFreq]), 0.6, s[presenceGain]) : BiquadCoeffs {};
        default: return s[airGain] != 0.0f ? design::highShelf (w (s[airFreq]), 0.6, s[airGain]) : BiquadCoeffs {};
    }
}

double ToneEq::responseDb (double hz) const noexcept
{
    const auto s = current();
    double gain = 1.0;
    for (int b = 0; b < kBands; ++b) gain *= design (s, b, rate).magnitude (2.0 * std::numbers::pi * hz / rate);
    return 20.0 * std::log10 (std::max (1.0e-6, gain));
}

void ToneEq::prepare (double sampleRate) { rate = sampleRate; reset(); }

void ToneEq::reset() noexcept
{
    used = current();
    for (int b = 0; b < kBands; ++b)
    {
        const auto c = design (used, b, rate);
        filters[static_cast<std::size_t> (b)].reset();
        filters[static_cast<std::size_t> (b)].snapTo (SvfCoeffs::from (c));
        active[static_cast<std::size_t> (b)] = c.b0 != 1.0 || c.a1 != 0.0;
    }
}

void ToneEq::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        // Values glide a part of the way per tick, so a jump in one of them is not heard as one.
        const auto wanted = current();
        const bool moved = wanted != used;
        for (std::size_t i = 0; moved && i < used.size(); ++i)
        {
            const float gap = wanted[i] - used[i];
            used[i] = std::abs (gap) < 1.0e-3f * std::max (1.0f, std::abs (wanted[i])) || i == on ? wanted[i] : used[i] + 0.08f * gap;
        }
        for (int b = 0; b < kBands; ++b)
        {
            const auto n = static_cast<std::size_t> (b);
            if (! moved) { filters[n].hold(); continue; }
            const auto c = design (used, b, rate);
            const bool flat = c.b0 == 1.0 && c.a1 == 0.0;
            if (flat && ! active[n]) continue;
            filters[n].glideTo (SvfCoeffs::from (c));
            active[n] = true;
        }
    }
    for (std::size_t b = 0; b < filters.size(); ++b)
        if (active[b]) filters[b].process (block, block.channels);
}

// ---------------------------------------------------------------------- Glue

Glue::Glue() : Module (glueSpecs()) {}

void Glue::prepare (double sampleRate)
{
    rate = sampleRate;
    amountGlide.prepare (rate, 0.020);
    energyCoeff = onePoleCoeff (0.005, rate);
    slowUp = onePoleCoeff (0.5, rate);
    designed.fill (-1.0f);
    reset();
}

void Glue::reset() noexcept
{
    for (auto& s : detectorState) s.reset();
    energy = 0.0;
    envelope = slow = 0.0f;
    amountGlide.snapTo (get (on) >= 0.5f ? 0.01f * get (amount) : 0.0f);
}

void Glue::updateTargets() noexcept
{
    thresholdDb = get (threshold);
    slope = 1.0f - 1.0f / get (ratio);
    amountGlide.tick (get (on) >= 0.5f ? 0.01f * get (amount) : 0.0f);
    const std::array<float, 3> now { get (attack), get (release), get (lowCut) };
    if (now == designed) return;
    designed = now;
    attackCoeff  = onePoleCoeff (0.001 * now[0], rate);
    releaseCoeff = onePoleCoeff (0.001 * now[1], rate);
    slowDown     = onePoleCoeff (0.004 * now[1], rate);
    detectorCoeffs = SvfCoeffs::from (now[2] > 20.0f ? design::highPass (2.0 * std::numbers::pi * now[2] / rate, 0.707) : BiquadCoeffs {});
}

void Glue::process (AudioBlock& block) noexcept
{
    if (block.controlTick) updateTargets();
    float most = 0.0f, loudest = 0.0f;
    for (int i = 0; i < block.numSamples; ++i)
    {
        double power = 0.0;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            const double x = detectorState[c].process (block.channels[c][i], detectorCoeffs);
            power += x * x;
        }
        // A sine reads its peak level, so the threshold means the same as on the meters.
        energy += energyCoeff * (2.0 * power / block.numChannels - energy);
        const float heard = powerToDb (static_cast<float> (energy));
        loudest = std::max (loudest, static_cast<float> (energy));

        const float wanted = slope * softKnee (heard - thresholdDb, 8.0f);
        slow += (wanted > slow ? slowUp : slowDown) * (wanted - slow);
        const float rest = std::max (wanted, 0.5f * slow);
        if (wanted > envelope) envelope += attackCoeff * (wanted - envelope);
        else if (rest < envelope) envelope += releaseCoeff * (rest - envelope);

        const float reduction = envelope * amountGlide.next();
        if (reduction > 1.0e-4f)
        {
            most = std::max (most, reduction);
            const float gain = dbToGain (-reduction);
            for (int ch = 0; ch < block.numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)][i] *= gain;
        }
    }
    reductionDb.raise (most);
    detector.raise (std::sqrt (loudest));
}

// -------------------------------------------------------------------- Warmth

Warmth::Warmth() : Module (warmthSpecs()) {}

void Warmth::prepare (double sampleRate)
{
    rate = sampleRate;
    oversampler.prepare (rate);
    delay.prepare (oversampler.latencySamples() + kControlInterval);
    amountGlide.prepare (rate, 0.020);
    tubeGlide.prepare (rate, 0.020);
    blockerCoeff = static_cast<float> (std::exp (-2.0 * std::numbers::pi * 8.0 / rate));
    reset();
}

void Warmth::reset() noexcept
{
    oversampler.reset();
    delay.reset();
    amountGlide.snapTo (get (on) >= 0.5f ? 0.01f * get (amount) : 0.0f);
    tubeGlide.snapTo (get (character));
    blockerIn.fill (0.0f);
    blockerOut.fill (0.0f);
    running = false;
}

void Warmth::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        amountGlide.tick (get (on) >= 0.5f ? 0.01f * get (amount) : 0.0f);
        tubeGlide.tick (get (character));
        const bool wanted = amountGlide.current() > 1.0e-4f || amountGlide.isMoving();
        if (wanted && ! running) { oversampler.reset(); blockerIn.fill (0.0f); blockerOut.fill (0.0f); }
        running = wanted;
    }

    std::array<std::array<float, kControlInterval>, kMaxChannels> added;
    AudioBlock extra = block;
    extra.channels = { added[0].data(), added[1].data() };
    if (running)
    {
        const auto& inner = oversampler.upsample (block);
        const int factor = oversampler.factor();
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float amountNow = amountGlide.next(), tube = tubeGlide.next();
            const float drive = 0.05f + 2.2f * amountNow, blend = std::min (1.0f, 20.0f * amountNow), bias = 0.35f * tube * amountNow;
            const float offset = saturate (bias);
            const float b2 = bias * bias, under = 27.0f + 9.0f * b2;
            const float slopeAtBias = ((27.0f + 3.0f * b2) * under - (27.0f * bias + bias * b2) * 18.0f * bias) / (under * under);
            const float reference = 0.25f * drive, match = reference / saturate (reference); // Loudness stays put at the usual level.
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                float* const x = inner[static_cast<std::size_t> (ch)] + i * factor;
                for (int k = 0; k < factor; ++k)
                    x[k] = blend * (match * (saturate (x[k] * drive + bias) - offset) / (slopeAtBias * drive) - x[k]);
            }
        }
        oversampler.downsample (extra);
    }

    delay.process (block, block.channels, oversampler.latencySamples());
    if (! running) return;
    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        const auto c = static_cast<std::size_t> (ch);
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float x = extra.channels[c][i];
            blockerOut[c] = x - blockerIn[c] + blockerCoeff * blockerOut[c];
            blockerIn[c] = x;
            block.channels[c][i] += blockerOut[c];
        }
    }
}

// --------------------------------------------------------------------- Width

Width::Width() : Module (widthSpecs()) {}

SvfCoeffs Width::coeffs() const noexcept
{
    return SvfCoeffs::from (usedHz > 20.0f ? design::highPass (2.0 * std::numbers::pi * usedHz / rate, 0.707) : BiquadCoeffs {});
}

void Width::prepare (double sampleRate) { rate = sampleRate; sideGlide.prepare (rate, 0.020); reset(); }

void Width::reset() noexcept
{
    const bool isOn = get (on) >= 0.5f;
    sideGlide.snapTo (isOn ? 0.01f * get (width) : 1.0f);
    usedHz = isOn ? get (monoBelow) : 20.0f;
    filter.reset();
    filter.snapTo (coeffs());
}

void Width::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        const bool isOn = get (on) >= 0.5f;
        sideGlide.tick (isOn ? 0.01f * get (width) : 1.0f);
        if (const float hz = isOn ? get (monoBelow) : 20.0f; hz != usedHz)
        {
            usedHz = std::abs (hz - usedHz) < 0.5f ? hz : usedHz + 0.08f * (hz - usedHz);
            filter.glideTo (coeffs());
        }
        else filter.hold();
    }
    if (block.numChannels < 2) return;

    std::array<float, kControlInterval> side, filtered, unused {};
    for (int i = 0; i < block.numSamples; ++i)
        side[static_cast<std::size_t> (i)] = 0.5f * (block.channels[0][i] - block.channels[1][i]);
    AudioBlock mono = block;
    mono.channels = { side.data(), nullptr };
    mono.numChannels = 1;
    filter.process (mono, { filtered.data(), unused.data() });
    for (int i = 0; i < block.numSamples; ++i)
    {
        const auto n = static_cast<std::size_t> (i);
        const float change = filtered[n] * sideGlide.next() - side[n]; // Zero while neutral, and then nothing changes at all.
        block.channels[0][i] += change;
        block.channels[1][i] -= change;
    }
}

} // namespace bgvl::master
