#include "ParametricEq.h"

namespace bgvl
{
namespace
{
    constexpr double kButterworthQ[2] = { 0.541196100146197, 1.306562964876377 };
    constexpr float  kDetectorKneeDb = 6.0f;
    constexpr float  kDynamicSlope   = 0.75f; // dB of movement per dB over the threshold.

    using Type = ParametricEq::BandType;

    struct BandDefault { Type type; float freq; float q; bool on; };

    constexpr BandDefault kDefaults[ParametricEq::kNumBands] = {
        { Type::lowCut24,    60.0f, 0.707f, false },
        { Type::lowShelf,   140.0f, 0.707f, true  },
        { Type::bell,       300.0f, 1.2f,   true  },
        { Type::bell,       700.0f, 1.2f,   true  },
        { Type::bell,      1800.0f, 1.2f,   true  },
        { Type::bell,      4000.0f, 1.2f,   true  },
        { Type::highShelf, 10000.0f, 0.707f, true },
        { Type::highCut12, 18000.0f, 0.707f, false },
    };

    std::vector<ParamSpec> makeSpecs()
    {
        using S = ParamSpec;
        std::vector<S> specs;
        specs.push_back (S::toggle ("on", "On", true));

        for (int b = 0; b < ParametricEq::kNumBands; ++b)
        {
            const auto& d = kDefaults[b];
            const std::string id = "b" + std::to_string (b + 1) + ".", name = "Band " + std::to_string (b + 1) + " ";
            specs.push_back (S::toggle (id + "on", name + "On", d.on));
            specs.push_back (S::choice (id + "type", name + "Type",
                                        { "Low Cut 12", "Low Cut 24", "Low Shelf", "Bell",
                                          "High Shelf", "High Cut 12", "High Cut 24", "Notch" },
                                        static_cast<int> (d.type)));
            specs.push_back (S::number (id + "freq", name + "Freq", "Hz", 20.0f, 20000.0f, d.freq, 0, S::Scale::logarithmic));
            specs.push_back (S::number (id + "gain", name + "Gain", "dB", -18.0f, 18.0f, 0.0f));
            specs.push_back (S::number (id + "q", name + "Q", "", 0.2f, 18.0f, d.q, 2, S::Scale::logarithmic));
            specs.push_back (S::number (id + "dyn_range", name + "Dyn Range", "dB", -18.0f, 18.0f, 0.0f));
            specs.push_back (S::number (id + "dyn_threshold", name + "Dyn Threshold", "dB", -70.0f, 0.0f, -30.0f));
        }
        return specs;
    }

    double stagesResponseDb (std::span<const BiquadCoeffs> stages, double frequencyHz, double sampleRate) noexcept
    {
        const double w = 2.0 * std::numbers::pi * std::min (frequencyHz, 0.4999 * sampleRate) / sampleRate;
        double magnitude = 1.0;
        for (const auto& stage : stages) magnitude *= stage.magnitude (w);
        return 20.0 * std::log10 (std::max (magnitude, 1.0e-9));
    }
} // namespace

ParametricEq::ParametricEq() : Module (makeSpecs()) {}

bool ParametricEq::isCut (BandType t) noexcept
{
    return t == BandType::lowCut12 || t == BandType::lowCut24
        || t == BandType::highCut12 || t == BandType::highCut24;
}

bool ParametricEq::usesGain (BandType t) noexcept
{
    return t == BandType::lowShelf || t == BandType::bell || t == BandType::highShelf;
}

int ParametricEq::makeStages (const BandSettings& s, double sampleRate, std::array<BiquadCoeffs, 2>& stages) noexcept
{
    const double w0 = 2.0 * std::numbers::pi * s.freq / sampleRate;
    const double q = s.q;
    const double resonance = q / 0.707; // Scales the Butterworth pair of the 24 dB slopes.

    switch (s.type)
    {
        case BandType::lowCut12:  stages[0] = design::highPass (w0, q); return 1;
        case BandType::highCut12: stages[0] = design::lowPass (w0, q);  return 1;
        case BandType::lowCut24:
            stages[0] = design::highPass (w0, kButterworthQ[0]);
            stages[1] = design::highPass (w0, kButterworthQ[1] * resonance);
            return 2;
        case BandType::highCut24:
            stages[0] = design::lowPass (w0, kButterworthQ[0]);
            stages[1] = design::lowPass (w0, kButterworthQ[1] * resonance);
            return 2;
        case BandType::lowShelf:  stages[0] = design::lowShelf (w0, q, s.gainDb);  return 1;
        case BandType::highShelf: stages[0] = design::highShelf (w0, q, s.gainDb); return 1;
        case BandType::notch:     stages[0] = design::notch (w0, q);               return 1;
        case BandType::bell:      break;
    }
    stages[0] = design::bell (w0, q, s.gainDb);
    return 1;
}

double ParametricEq::bandResponseDb (const BandSettings& settings, double frequencyHz, double sampleRate) noexcept
{
    std::array<BiquadCoeffs, 2> stages;
    const int count = makeStages (settings, sampleRate, stages);
    return stagesResponseDb ({ stages.data(), static_cast<std::size_t> (count) }, frequencyHz, sampleRate);
}

void ParametricEq::bandResponseDb (const BandSettings& settings, double sampleRate,
                                   std::span<const float> frequenciesHz, std::span<float> responseDb) noexcept
{
    std::array<BiquadCoeffs, 2> stages;
    const int count = makeStages (settings, sampleRate, stages);
    for (std::size_t i = 0; i < std::min (frequenciesHz.size(), responseDb.size()); ++i)
        responseDb[i] = static_cast<float> (stagesResponseDb ({ stages.data(), static_cast<std::size_t> (count) }, frequenciesHz[i], sampleRate));
}

void ParametricEq::prepare (double sampleRate)
{
    rate = sampleRate;
    for (auto& band : bands)
        band.fade.prepare (rate, 0.008);
    reset();
}

void ParametricEq::reset() noexcept
{
    for (int i = 0; i < kNumBands; ++i)
    {
        auto& band = bands[static_cast<std::size_t> (i)];
        for (auto& stage : band.stages) stage.reset();
        for (auto& s : band.detectorState) s.reset();
        band.power = 0.0f;
        band.offsetDb = 0.0f;
        band.engaged = false;
        band.fade.snapTo (false);
        band.detectorFreq = -1.0f;
        shownOffset[static_cast<std::size_t> (i)].store (0.0f, std::memory_order_relaxed);
    }
}

void ParametricEq::redesign (Band& band, float totalGainDb, bool snap) noexcept
{
    BandSettings s = band.live;
    s.gainDb = totalGainDb;

    std::array<BiquadCoeffs, 2> designs;
    band.numStages = makeStages (s, rate, designs);

    for (int i = 0; i < band.numStages; ++i)
    {
        const auto c = SvfCoeffs::from (designs[static_cast<std::size_t> (i)]);
        auto& stage = band.stages[static_cast<std::size_t> (i)];
        if (snap) stage.snapTo (c); else stage.glideTo (c);
    }
}

void ParametricEq::updateBand (int index) noexcept
{
    auto& band = bands[static_cast<std::size_t> (index)];
    const auto param = [&] (BandParam p) { return get (bandParam (index, p)); };

    const auto  wantedType = static_cast<BandType> (static_cast<int> (param (type)));
    const float wantedGain = param (gain), wantedFreq = param (freq), wantedQ = param (q);
    const float range = usesGain (wantedType) ? param (dynRange) : 0.0f;
    const bool  audible = param (bandOn) >= 0.5f
                       && (! usesGain (wantedType) || wantedGain != 0.0f || range != 0.0f);

    // A new filter type fades the band out first, then back in with the new shape.
    const bool typeChange = band.engaged && wantedType != band.live.type;
    const bool wantIn = audible && ! typeChange;

    if (! band.engaged || (band.fade.isFullyOut() && ! wantIn))
    {
        band.engaged = false;
        band.dynamic = false;
        band.offsetDb = 0.0f;
        shownOffset[static_cast<std::size_t> (index)].store (0.0f, std::memory_order_relaxed);
        if (! audible) { band.fade.snapTo (false); return; }

        // Start fresh: nothing of this band has been heard yet.
        band.live = { wantedType, wantedFreq, wantedGain, wantedQ };
        for (auto& stage : band.stages) stage.reset();
        for (auto& s : band.detectorState) s.reset();
        band.power = 0.0f;
        band.dynamic = range != 0.0f;
        band.detectorFreq = -1.0f;
        redesign (band, wantedGain, true);
        band.engaged = true;
        band.fade.snapTo (false);
        band.fade.setTarget (true);
        return;
    }

    band.fade.setTarget (wantIn);

    // Glide the settings in perceptual units.
    constexpr float glide = 0.12f;
    const BandSettings before = band.live;
    if (! typeChange)
    {
        const auto approach = [] (float from, float to, float epsilon) noexcept
        {
            const float next = from + glide * (to - from);
            return std::abs (to - next) < epsilon ? to : next;
        };
        band.live.freq   = std::exp (approach (std::log (before.freq), std::log (wantedFreq), 1.0e-4f));
        if (std::abs (band.live.freq - wantedFreq) < 1.0e-3f * wantedFreq) band.live.freq = wantedFreq;
        band.live.q      = approach (before.q, wantedQ, 1.0e-3f);
        band.live.gainDb = approach (before.gainDb, wantedGain, 1.0e-3f);
    }

    // Dynamic part: how far the level inside the band exceeds the threshold.
    const float previousOffset = band.offsetDb;
    band.dynamic = range != 0.0f || band.offsetDb != 0.0f;

    if (band.dynamic)
    {
        if (band.detectorFreq != band.live.freq || band.detectorQ != band.live.q || band.detectorType != band.live.type)
        {
            band.detectorFreq = band.live.freq;
            band.detectorQ    = band.live.q;
            band.detectorType = band.live.type;
            band.powerCoeff   = onePoleCoeff (std::max (0.005, 1.5 / band.live.freq), rate);
            const double w0 = 2.0 * std::numbers::pi * band.live.freq / rate;
            band.detector = SvfCoeffs::from (
                band.live.type == BandType::lowShelf  ? design::lowPass (w0, 0.707)
              : band.live.type == BandType::highShelf ? design::highPass (w0, 0.707)
                                                      : design::bandPass (w0, std::clamp (band.live.q, 0.5f, 6.0f)));
        }

        // Mean power to sine-peak level, so the threshold reads like a peak meter.
        const float levelDb = powerToDb (2.0f * band.power);
        const float over = softKnee (levelDb - param (dynThreshold), kDetectorKneeDb);
        const float amount = std::min (std::abs (range), kDynamicSlope * over);
        const float goal = range < 0.0f ? -amount : amount;

        const double tickRate = rate / kControlInterval;
        const bool deeper = std::abs (goal) > std::abs (band.offsetDb);
        band.offsetDb += onePoleCoeff (deeper ? 0.004 : 0.080, tickRate) * (goal - band.offsetDb);
        if (std::abs (goal - band.offsetDb) < 1.0e-3f) band.offsetDb = goal;
    }
    shownOffset[static_cast<std::size_t> (index)].store (band.offsetDb, std::memory_order_relaxed);

    const bool changed = band.live.freq != before.freq || band.live.q != before.q
                      || band.live.gainDb != before.gainDb || band.offsetDb != previousOffset;
    if (changed)
        redesign (band, band.live.gainDb + band.offsetDb, false);
    else
        for (auto& stage : band.stages) stage.hold();
}

void ParametricEq::process (AudioBlock& block) noexcept
{
    const float* const left  = block.channels[0];
    const float* const right = block.numChannels > 1 ? block.channels[1] : left;

    for (int i = 0; i < block.numSamples; ++i)
        inputScope.push (0.5f * (left[i] + right[i]));

    if (block.controlTick)
        for (int i = 0; i < kNumBands; ++i)
            updateBand (i);

    // Detectors listen to the EQ input, so bands do not influence each other.
    for (auto& band : bands)
    {
        if (! band.engaged || ! band.dynamic) continue;

        for (int i = 0; i < block.numSamples; ++i)
        {
            float instant = 0.0f;
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                const auto c = static_cast<std::size_t> (ch);
                const auto y = static_cast<float> (band.detectorState[c].process (block.channels[c][i], band.detector));
                instant = std::max (instant, y * y);
            }
            band.power += band.powerCoeff * (instant - band.power);
        }
    }

    for (auto& band : bands)
    {
        if (! band.engaged) continue;

        if (band.fade.isFullyIn())
        {
            for (int s = 0; s < band.numStages; ++s)
                band.stages[static_cast<std::size_t> (s)].process (block, block.channels);
            continue;
        }

        std::array<std::array<float, kControlInterval>, kMaxChannels> wet;
        const std::array<float*, kMaxChannels> wetPointers { wet[0].data(), wet[1].data() };
        AudioBlock source = block;
        for (int s = 0; s < band.numStages; ++s)
        {
            band.stages[static_cast<std::size_t> (s)].process (source, wetPointers);
            source.channels = wetPointers;
        }

        for (int i = 0; i < block.numSamples; ++i)
        {
            const float mix = band.fade.next();
            for (int ch = 0; ch < block.numChannels; ++ch)
            {
                const auto c = static_cast<std::size_t> (ch);
                float& x = block.channels[c][i];
                x = crossfade (x, wet[c][static_cast<std::size_t> (i)], mix);
            }
        }
    }

    for (int i = 0; i < block.numSamples; ++i)
        outputScope.push (0.5f * (left[i] + right[i]));
}

} // namespace bgvl
