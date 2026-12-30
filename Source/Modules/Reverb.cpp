#include "Reverb.h"

#include <bit>

namespace bgvl
{
namespace
{
    std::vector<ParamSpec> reverbSpecs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::choice ("type",      "Type", { "Plate", "Room", "Hall" }, 0),
            S::number ("mix",       "Mix",       "%", 0.0f, 100.0f, 18.0f, 0, S::Scale::linear, "Off"),
            S::number ("pre_delay", "Pre-Delay", "ms", 0.0f, 200.0f, 30.0f, 0),
            S::number ("decay",     "Decay",     "s", 0.2f, 10.0f, 1.6f, 2, S::Scale::logarithmic),
            S::number ("size",      "Size",      "%", 0.0f, 100.0f, 50.0f, 0),
            S::number ("damping",   "Damping",   "Hz", 1000.0f, 16000.0f, 7000.0f, 0, S::Scale::logarithmic),
            S::number ("low_cut",   "Low Cut",   "Hz", 20.0f, 1500.0f, 220.0f, 0, S::Scale::logarithmic),
            S::number ("high_cut",  "High Cut",  "Hz", 1500.0f, 20000.0f, 9000.0f, 0, S::Scale::logarithmic),
            S::number ("width",     "Width",     "%", 0.0f, 100.0f, 100.0f, 0),
            S::number ("duck",      "Ducking",   "dB", 0.0f, 18.0f, 4.0f, 1, S::Scale::linear, "Off"),
        };
    }

    constexpr double kMaxPreDelaySeconds = 0.200, kLongestLineSeconds = 0.180;

    /// What makes the three spaces different. Times in milliseconds.
    struct Character
    {
        float lines[8];
        float diffusion, modulationMs, early, onset;
    };
    constexpr Character kCharacters[] = {
        { { 29.7f, 34.9f, 39.1f, 44.3f, 50.9f, 57.1f, 63.7f, 71.3f }, 0.70f, 0.22f, 0.0f,  0.50f }, // Plate: dense at once, no walls.
        { { 11.3f, 13.9f, 16.7f, 19.1f, 22.3f, 25.7f, 28.9f, 33.1f }, 0.58f, 0.07f, 0.75f, 0.20f }, // Room: short, with audible walls.
        { { 53.9f, 61.7f, 70.1f, 78.7f, 87.1f, 95.3f, 104.9f, 113.3f }, 0.66f, 0.38f, 0.35f, 0.25f }, // Hall: wide and slow.
    };
    constexpr float kDiffuserMs[2][4] = { { 2.1f, 3.7f, 6.1f, 9.7f }, { 2.3f, 3.5f, 6.5f, 9.1f } };
    constexpr float kTapMs[2][6]   = { { 7.1f, 13.3f, 19.7f, 28.1f, 37.9f, 49.3f }, { 8.9f, 11.7f, 22.9f, 31.3f, 35.1f, 53.7f } };
    constexpr float kTapGain[6]    = { 0.72f, -0.60f, 0.52f, 0.41f, -0.33f, 0.26f };

    // Two orthogonal sign patterns: left and right share the space, not the waveform.
    constexpr float kLeft[8]  = { 1.0f, 1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, -1.0f };
    constexpr float kRight[8] = { 1.0f, -1.0f, 1.0f, 1.0f, 1.0f, -1.0f, -1.0f, -1.0f };

    /// Hadamard matrix, scaled to keep the energy.
    void scatter (std::array<float, 8>& v) noexcept
    {
        for (int half = 1; half < 8; half *= 2)
            for (int i = 0; i < 8; i += 2 * half)
                for (int j = i; j < i + half; ++j)
                {
                    const auto a = static_cast<std::size_t> (j), b = static_cast<std::size_t> (j + half);
                    const float x = v[a], y = v[b];
                    v[a] = x + y;
                    v[b] = x - y;
                }
        for (auto& x : v) x *= 0.353553391f;
    }

    float sizeFactor (float percent) noexcept { return 0.6f + 0.8f * percent * 0.01f; }
} // namespace

void Reverb::Ring::prepare (int longest)
{
    const auto size = std::bit_ceil (static_cast<unsigned> (longest + 8));
    data.assign (size, 0.0f);
    mask = static_cast<int> (size) - 1;
    position = 0;
}

float Reverb::Ring::smooth (float delay) const noexcept
{
    const int whole = static_cast<int> (delay);
    const float t = delay - static_cast<float> (whole);
    const float a = at (whole - 1), b = at (whole), c = at (whole + 1), d = at (whole + 2);
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

Reverb::Reverb() : Module (reverbSpecs()) {}

void Reverb::prepare (double sampleRate)
{
    rate = sampleRate;
    const auto samples = [sampleRate] (double seconds) { return static_cast<int> (std::ceil (seconds * sampleRate)); };

    for (auto& ring : input) ring.prepare (samples (kMaxPreDelaySeconds + 0.080));
    for (std::size_t ch = 0; ch < kMaxChannels; ++ch)
        for (std::size_t i = 0; i < kDiffusers; ++i)
        {
            diffuserLengths[ch][i] = std::max (1, samples (0.001 * kDiffuserMs[ch][i]));
            diffusers[ch][i].prepare (diffuserLengths[ch][i]);
        }
    for (auto& line : lines) line.prepare (samples (kLongestLineSeconds));

    preDelayGlide.prepare (sampleRate, 0.060);
    sizeGlide.prepare (sampleRate, 0.150);
    wetGlide.prepare (sampleRate);
    widthGlide.prepare (sampleRate);
    tankLevel.prepare (sampleRate, 0.050);
    typeFade.prepare (sampleRate, 0.015);
    feedFade.prepare (sampleRate, 0.005);
    attackCoeff  = onePoleCoeff (0.004, sampleRate);
    releaseCoeff = onePoleCoeff (0.180, sampleRate);
    duckCoeff    = onePoleCoeff (0.030, sampleRate);
    reset();
}

void Reverb::clearTank() noexcept
{
    for (auto& ring : input) ring.clear();
    for (auto& channel : diffusers) for (auto& ring : channel) ring.clear();
    for (auto& line : lines) line.clear();
    for (auto& channel : toneState) for (auto& s : channel) s.reset();
    dampingState.fill (0.0f);
}

void Reverb::adoptType() noexcept
{
    playing = static_cast<Type> (static_cast<int> (get (type)));
    const auto& c = kCharacters[static_cast<int> (playing)];
    diffusion = c.diffusion;
    earlyLevel = c.early;
    onsetLevel = c.onset;
    modulationDepth = static_cast<float> (0.001 * c.modulationMs * rate);
}

void Reverb::reset() noexcept
{
    clearTank();
    adoptType();
    typeFade.snapTo (true);
    feedFade.snapTo (true);
    lfoPhase = 0.0;
    envelope = 0.0f;
    duckGain = 1.0f;
    shownLowCut = shownHighCut = -1.0f;
    updateTargets (true);
}

void Reverb::updateTargets (bool snap) noexcept
{
    const auto aim = [snap] (ControlSmoother& s, float v) { if (snap) s.snapTo (v); else s.tick (v); };
    aim (preDelayGlide, std::max (1.0f, static_cast<float> (0.001 * get (preDelay) * rate)));
    aim (sizeGlide, sizeFactor (get (size)));
    aim (wetGlide, 0.01f * get (mix));
    aim (widthGlide, 0.01f * get (width));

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

    // Each line loses exactly as much per round trip as its length asks for, so
    // the whole tail falls by 60 dB in the decay time.
    const auto& c = kCharacters[static_cast<int> (playing)];
    const float scale = sizeGlide.current(), seconds = get (decay);
    dampingCoeff = onePoleCoeff (1.0 / (2.0 * std::numbers::pi * get (damping)), rate);
    float power = 0.0f;
    lfoPhase += 2.0 * std::numbers::pi * 0.7 * kControlInterval / rate;
    if (lfoPhase > 200.0 * std::numbers::pi) lfoPhase -= 200.0 * std::numbers::pi;
    for (std::size_t i = 0; i < kLines; ++i)
    {
        const float ms = c.lines[i] * scale;
        lineGain[i] = std::exp (-6.9077553f * 0.001f * ms / seconds);
        power += lineGain[i] * lineGain[i] / kLines;

        const double wobble = std::sin (lfoPhase * (1.0 + 0.09 * static_cast<double> (i)) + 0.785 * static_cast<double> (i));
        const float target = static_cast<float> (0.001 * ms * rate) + modulationDepth * static_cast<float> (1.0 + wobble) + 2.0f;
        if (snap) lineDelay[i] = target;
        lineStep[i] = (target - lineDelay[i]) / static_cast<float> (kControlInterval);
    }
    // A longer tail holds more energy. Take most of that back, so that turning
    // up the decay makes the space longer and not simply louder.
    aim (tankLevel, 0.62f * std::pow (1.0f - power, 0.42f));
}

void Reverb::process (AudioBlock& block) noexcept
{
    if (block.controlTick)
    {
        typeFade.setTarget (static_cast<int> (get (type)) == static_cast<int> (playing));
        if (typeFade.isFullyOut())
        {
            clearTank();
            adoptType();
            updateTargets (true);
        }
        else updateTargets (false);
    }

    const bool stereo = block.numChannels > 1;
    const float duckDb = get (duck), early = earlyLevel;
    float loudest = 0.0f, deepest = 1.0f;

    for (int n = 0; n < block.numSamples; ++n)
    {
        const std::array<float, 2> dry { block.channels[0][n], stereo ? block.channels[1][n] : block.channels[0][n] };
        const float level = std::max (std::abs (dry[0]), std::abs (dry[1]));
        loudest = std::max (loudest, level);

        // The voice pushes the space down. From -46 dB up to -22 dB it comes in gradually.
        envelope += (level > envelope ? attackCoeff : releaseCoeff) * (level - envelope);
        if (duckDb > 0.0f || duckGain != 1.0f)
        {
            const float presence = std::clamp ((envelope - 0.005f) * 13.3f, 0.0f, 1.0f);
            const float goal = 1.0f - presence * (1.0f - dbToGain (-duckDb));
            duckGain += duckCoeff * (goal - duckGain);
            deepest = std::min (deepest, duckGain);
        }

        const float pre = preDelayGlide.next(), scale = sizeGlide.next(), listening = feedFade.next();
        std::array<float, 2> feed, walls {};
        for (std::size_t ch = 0; ch < 2; ++ch)
        {
            double x = toneState[ch][0].process (dry[ch], lowCutFilter);
            x = toneState[ch][1].process (x, highCutFilter);
            auto& ring = input[ch];
            ring.push (listening * static_cast<float> (x));
            float y = ring.smooth (pre);

            if (early > 0.0f)
                for (std::size_t t = 0; t < kTaps; ++t)
                    walls[ch] += kTapGain[t] * ring.at (static_cast<int> (pre + scale * kTapMs[ch][t] * 0.001f * static_cast<float> (rate)));

            for (std::size_t i = 0; i < kDiffusers; ++i)
            {
                auto& d = diffusers[ch][i];
                const float held = d.at (diffuserLengths[ch][i] - 1);
                const float v = y - diffusion * held;
                d.push (v);
                y = held + diffusion * v;
            }
            feed[ch] = y;
        }

        std::array<float, kLines> v;
        float left = 0.0f, right = 0.0f;
        for (std::size_t i = 0; i < kLines; ++i)
        {
            const float out = lines[i].smooth (lineDelay[i]);
            lineDelay[i] += lineStep[i];
            left  += kLeft[i] * out;
            right += kRight[i] * out;
            dampingState[i] += dampingCoeff * (out - dampingState[i]);
            v[i] = dampingState[i] * lineGain[i];
        }
        scatter (v);
        for (std::size_t i = 0; i < kLines; ++i)
            lines[i].push (v[i] + feed[i & 1]);

        const float tank = tankLevel.next();
        left  = left  * tank + early * 0.8f * walls[0] + onsetLevel * feed[0];
        right = right * tank + early * 0.8f * walls[1] + onsetLevel * feed[1];

        const float middle = 0.5f * (left + right), side = 0.5f * (left - right) * widthGlide.next();
        const float gain = wetGlide.next() * duckGain * typeFade.next();
        if (stereo)
        {
            block.channels[0][n] = voice * block.channels[0][n] + gain * (middle + side);
            block.channels[1][n] = voice * block.channels[1][n] + gain * (middle - side);
        }
        else block.channels[0][n] = voice * block.channels[0][n] + gain * middle;
    }

    detector.raise (loudest);
    if (deepest < 0.999f) reductionDb.raise (-gainToDb (deepest));
}

} // namespace bgvl
