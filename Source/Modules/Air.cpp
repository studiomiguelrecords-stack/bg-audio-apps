#include "Air.h"

namespace bgvl
{
namespace
{
    std::vector<ParamSpec> specs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::number ("amount", "Amount", "dB", 0.0f, 12.0f, 3.0f, 1, S::Scale::linear, "Off"),
            S::number ("freq",   "From", "Hz", 5000.0f, 16000.0f, 10000.0f, 0, S::Scale::logarithmic),
            S::number ("guard",  "S Guard", "%", 0.0f, 100.0f, 80.0f, 0, S::Scale::linear, "Off"),
        };
    }
} // namespace

Air::Air() : Module (bgvl::specs()) {}

void Air::prepare (double sampleRate)
{
    rate = sampleRate;
    hissFilter = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * 5000.0 / rate, 0.707));
    levelCoeff = onePoleCoeff (0.004, rate);
    closeCoeff = onePoleCoeff (0.002, rate);
    openCoeff  = onePoleCoeff (0.030, rate);
    reset();
}

void Air::updateFilter (bool snap) noexcept
{
    const float db = get (amount), hz = get (freq);
    if (! snap && db == shownAmount && hz == shownFreq) { shelf.hold(); return; }
    shownAmount = db;
    shownFreq = hz;
    const auto c = SvfCoeffs::from (design::highShelf (2.0 * std::numbers::pi * hz / rate, 0.6, db));
    if (snap) shelf.snapTo (c); else shelf.glideTo (c);
}

void Air::reset() noexcept
{
    shelf.reset();
    updateFilter (true);
    for (auto& s : hissState) s.reset();
    hiss = whole = 0.0f;
    open = 1.0f;
}

void Air::process (AudioBlock& block) noexcept
{
    if (block.controlTick) updateFilter (false);

    std::array<std::array<float, kControlInterval>, kMaxChannels> lifted;
    shelf.process (block, { lifted[0].data(), lifted[1].data() });

    const float strength = 0.01f * get (guard);
    const bool neutral = shownAmount == 0.0f;
    float loudest = 0.0f, closed = 1.0f;
    for (int i = 0; i < block.numSamples; ++i)
    {
        float high = 0.0f, all = 0.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            const float x = block.channels[c][i], h = static_cast<float> (hissState[c].process (x, hissFilter));
            high = std::max (high, h * h);
            all  = std::max (all, x * x);
        }
        hiss  += levelCoeff * (high - hiss);
        whole += levelCoeff * (all - whole);
        loudest = std::max (loudest, hiss);

        // In a vowel well under a tenth of the power is above 5 kHz, in an S nearly all of it.
        const float share = whole > 1.0e-9f ? hiss / whole : 0.0f;
        const float target = 1.0f - strength * std::clamp ((share - 0.15f) * 2.5f, 0.0f, 1.0f);
        open += (target < open ? closeCoeff : openCoeff) * (target - open);
        closed = std::min (closed, open);

        if (neutral) continue;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            float& x = block.channels[c][i];
            x += open * (lifted[c][static_cast<std::size_t> (i)] - x);
        }
    }
    detector.raise (std::sqrt (loudest));
    reductionDb.raise ((1.0f - closed) * shownAmount);
}

} // namespace bgvl
