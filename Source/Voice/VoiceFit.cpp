#include "VoiceFit.h"

namespace bgvl
{
namespace
{
    constexpr double kBandQ = 4.0, kEarQ = 3.5;
    constexpr float kFloorDb = -75.0f; // Below this there is only noise.

    std::vector<ParamSpec> makeSpecs()
    {
        using S = ParamSpec;
        std::vector<S> specs { S::toggle ("on", "On", true) };
        constexpr float places[] { 300.0f, 600.0f, 1200.0f };
        for (int i = 0; i < VoiceFit::kFixes; ++i)
        {
            const auto n = std::to_string (i + 1);
            specs.push_back (S::number ("fix" + n + ".freq", "Fix " + n + " Freq", "Hz", 80.0f, 12000.0f, places[i], 0, S::Scale::logarithmic));
            specs.push_back (S::number ("fix" + n + ".gain", "Fix " + n + " Gain", "dB", -12.0f, 6.0f, 0.0f));
            specs.push_back (S::number ("fix" + n + ".q", "Fix " + n + " Q", "", 0.4f, 6.0f, 1.4f, 2, S::Scale::logarithmic));
        }
        specs.push_back (S::number ("smooth", "Smooth", "%", 0.0f, 100.0f, 0.0f, 0, S::Scale::linear, "Off"));
        return specs;
    }
}

VoiceFit::VoiceFit() : Module (makeSpecs())
{
    using Eq = ParametricEq;
    for (int b = 0; b < Eq::kNumBands; ++b)
    {
        eq.set (Eq::bandParam (b, Eq::bandOn), b < kFixes ? 1.0f : 0.0f);
        eq.set (Eq::bandParam (b, Eq::type), static_cast<float> (Eq::BandType::bell));
        eq.set (Eq::bandParam (b, Eq::gain), 0.0f);
    }
}

void VoiceFit::prepare (double sampleRate)
{
    rate = sampleRate;
    eq.prepare (sampleRate);
    usable = 0;
    for (int i = 0; i < kBands; ++i)
    {
        auto& b = bands[static_cast<std::size_t> (i)];
        const double hz = kFirstHz * std::exp2 (0.25 * i);
        if (hz < 0.42 * rate) usable = i + 1;
        b.w0 = 2.0 * std::numbers::pi * std::min (hz, 0.42 * rate) / rate;
        b.listen = SvfCoeffs::from (design::bandPass (b.w0, kEarQ));
    }
    powerCoeff = onePoleCoeff (0.012, rate);
    attack  = onePoleCoeff (0.012, rate / kControlInterval);
    release = onePoleCoeff (0.080, rate / kControlInterval);
    reset();
}

void VoiceFit::reset() noexcept
{
    eq.reset();
    for (auto& b : bands)
    {
        for (auto& e : b.ear) e.reset();
        b.filter.reset();
        b.filter.snapTo ({});
        b.power = b.reduction = b.applied = 0.0f;
    }
    smoothing = false;
    shownDb.store (0.0f, std::memory_order_relaxed);
}

/// A resonance is a band that stands above the line through all the others.
/// The line takes the brightness of the voice out of the comparison, and an "s",
/// which is broad, bends it instead of standing out.
void VoiceFit::updateSmooth() noexcept
{
    const float amount = get (on) >= 0.5f ? 0.01f * get (smooth) : 0.0f;
    std::array<float, kBands> level {};
    float loudest = kSilenceDb;
    for (int i = 0; i < usable; ++i)
    {
        level[static_cast<std::size_t> (i)] = powerToDb (bands[static_cast<std::size_t> (i)].power);
        loudest = std::max (loudest, level[static_cast<std::size_t> (i)]);
    }
    const float margin = 10.0f - 5.5f * amount - 2.0f * amount * amount;
    // An "s" gets louder towards the top. That one is for the de-esser.
    float vowel = 1.0f;
    if (usable > 1)
    {
        const float middle = 0.5f * static_cast<float> (usable - 1);
        float up = 0.0f, over = 0.0f;
        for (int i = 0; i < usable; ++i)
        {
            const float at = static_cast<float> (i) - middle;
            up += at * std::max (level[static_cast<std::size_t> (i)], loudest - 50.0f);
            over += at * at;
        }
        vowel = std::clamp (1.0f - up / over, 0.0f, 1.0f);
    }
    float most = 0.0f;
    bool any = false;
    for (int i = 0; i < usable; ++i)
    {
        auto& b = bands[static_cast<std::size_t> (i)];
        float goal = 0.0f;
        if (amount > 0.0f && loudest > kFloorDb)
        {
            float n = 0.0f, x = 0.0f, y = 0.0f, xx = 0.0f, xy = 0.0f;
            for (int j = 0; j < usable; ++j)
            {
                if (std::abs (i - j) <= 2) continue; // Its own skirts.
                const auto at = static_cast<float> (j);
                const float l = std::max (level[static_cast<std::size_t> (j)], loudest - 50.0f);
                n += 1.0f; x += at; y += l; xx += at * at; xy += at * l;
            }
            const float spread = n * xx - x * x;
            if (n >= 4.0f && spread > 0.0f)
            {
                // Few points say little about the slope, so it leans on what voices usually have.
                constexpr float kUsual = -1.5f, kTrust = 15.0f;
                const float slope = ((n * xy - x * y) / n + kTrust * kUsual) / (spread / n + kTrust), line = (y - slope * x) / n + slope * static_cast<float> (i);
                goal = std::min (kMostDb, 0.85f * softKnee (level[static_cast<std::size_t> (i)] - line - margin, 4.0f)) * std::min (1.0f, 0.4f + amount) * vowel;
            }
        }
        b.reduction += (goal > b.reduction ? attack : release) * (goal - b.reduction);
        if (b.reduction < 0.01f && goal <= 0.0f) b.reduction = 0.0f;
        any = any || b.reduction > 0.0f || b.applied > 0.0f;
        most = std::max (most, b.reduction);

        if (b.reduction != b.applied)
        {
            b.applied = b.reduction;
            b.filter.glideTo (b.applied > 0.0f ? SvfCoeffs::from (design::bell (b.w0, kBandQ, -b.applied)) : SvfCoeffs {});
        }
        else b.filter.hold();
    }
    smoothing = amount > 0.0f || any;
    shownDb.store (most, std::memory_order_relaxed);
}

void VoiceFit::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        using Eq = ParametricEq;
        const bool active = get (on) >= 0.5f;
        for (int i = 0; i < kFixes; ++i)
        {
            eq.set (Eq::bandParam (i, Eq::freq), get (freqParam (i)));
            eq.set (Eq::bandParam (i, Eq::gain), active ? get (freqParam (i) + 1) : 0.0f);
            eq.set (Eq::bandParam (i, Eq::q), get (freqParam (i) + 2));
        }
    }
    eq.process (block);

    if (smoothing || get (smooth) > 0.0f)
        for (int i = 0; i < block.numSamples; ++i)
        {
            float x = block.channels[0][i];
            if (block.numChannels > 1) x = 0.5f * (x + block.channels[1][i]);
            for (int b = 0; b < usable; ++b)
            {
                auto& band = bands[static_cast<std::size_t> (b)];
                const auto y = static_cast<float> (band.ear[1].process (band.ear[0].process (x, band.listen), band.listen));
                band.power += powerCoeff * (y * y - band.power);
            }
        }
    if (block.controlTick) updateSmooth();
    if (! smoothing) return;
    for (int b = 0; b < usable; ++b) bands[static_cast<std::size_t> (b)].filter.process (block, block.channels); // At rest they pass audio bit for bit.
}

} // namespace bgvl
