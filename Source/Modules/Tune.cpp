#include "Tune.h"

namespace bgvl
{
namespace
{
    std::vector<ParamSpec> tuneSpecs()
    {
        using S = ParamSpec;
        return {
            S::toggle ("on", "On", true),
            S::choice ("key",   "Key", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0),
            S::choice ("scale", "Scale", { "Chromatic", "Major", "Minor", "Harmonic Minor", "Hijaz", "Dorian", "Major Pentatonic", "Minor Pentatonic" }, 0),
            S::number ("speed",     "Retune Speed", "ms", 0.0f, 200.0f, 25.0f, 0, S::Scale::linear, "Instant"),
            S::number ("flex",      "Flex",         "%", 0.0f, 100.0f, 0.0f, 0, S::Scale::linear, "Off"),
            S::number ("humanize",  "Humanize",     "%", 0.0f, 100.0f, 20.0f, 0, S::Scale::linear, "Off"),
            S::number ("transpose", "Transpose",    "st", -12.0f, 12.0f, 0.0f, 0),
            S::number ("formant",   "Formant",      "st", -6.0f, 6.0f, 0.0f, 1),
            S::number ("mix",       "Mix",          "%", 0.0f, 100.0f, 100.0f, 0, S::Scale::linear, "Off"),
        };
    }

    constexpr double kLookAheadSeconds = 0.016, kReadingDelaySeconds = 0.010, kUntouchedSeconds = 0.0025;
    constexpr int kTaps = 16, kPhases = 1024;

    /// One bit per note of the octave, the key note first.
    constexpr unsigned notes (std::initializer_list<int> list)
    {
        unsigned mask = 0;
        for (const int n : list) mask |= 1u << n;
        return mask;
    }
    constexpr unsigned kScaleNotes[Tune::kScales] = {
        0xfffu,
        notes ({ 0, 2, 4, 5, 7, 9, 11 }), notes ({ 0, 2, 3, 5, 7, 8, 10 }), notes ({ 0, 2, 3, 5, 7, 8, 11 }),
        notes ({ 0, 1, 4, 5, 7, 8, 10 }), notes ({ 0, 2, 3, 5, 7, 9, 10 }), notes ({ 0, 2, 4, 7, 9 }), notes ({ 0, 3, 5, 7, 10 }),
    };

    /// Rises from 0 to 1 as x goes from 0 to 1.
    double bump (double x) noexcept { return 0.5 - 0.5 * std::cos (std::numbers::pi * std::clamp (x, 0.0, 1.0)); }
}

Tune::Tune() : Module (tuneSpecs()) {}

bool Tune::isAllowed (int note, int keyNote, int scaleIndex) noexcept
{
    return (kScaleNotes[std::clamp (scaleIndex, 0, kScales - 1)] >> (((note - keyNote) % 12 + 12) % 12) & 1u) != 0;
}

int Tune::latencySamples (Quality q) const noexcept
{
    return q == Quality::mix ? static_cast<int> (std::lround (kLookAheadSeconds * rate)) : 0;
}

void Tune::prepare (double sampleRate)
{
    rate = sampleRate;
    tracker.prepare (rate);
    for (auto& ring : source) ring.prepare (static_cast<int> (0.12 * rate));
    mixGlide.prepare (rate);

    // Band-limited reading between samples. Phase zero is exactly the sample.
    sinc.assign (static_cast<std::size_t> (kTaps * (kPhases + 1)), 0.0f);
    for (int p = 0; p <= kPhases; ++p)
        for (int t = 0; t < kTaps; ++t)
        {
            const double x = t - (kTaps / 2 - 1) - static_cast<double> (p) / kPhases;
            const double window = std::pow (std::cos (0.5 * std::numbers::pi * std::clamp (x / (kTaps / 2), -1.0, 1.0)), 1.5);
            const double angle = std::numbers::pi * x;
            const bool onSample = p % kPhases == 0;
            sinc[static_cast<std::size_t> (p * kTaps + t)] = static_cast<float> (onSample ? (std::abs (x) < 0.5 ? 1.0 : 0.0) : window * std::sin (angle) / angle);
        }
    latency = latencySamples (quality);
    reset();
}

void Tune::reset() noexcept
{
    tracker.reset();
    for (auto& ring : source) ring.clear();
    numReadings = 0;
    time = -latency;
    current = next = {};
    current.centre = static_cast<double> (time) - 1.0;
    next.centre = static_cast<double> (time);
    target = -1;
    correction = heldSeconds = drifted = 0.0;
    mixGlide.snapTo (0.01f * get (mix));
    heardNote = sungNote = 0.0f;
}

void Tune::setQuality (Quality q) noexcept
{
    if (q == quality) return;
    quality = q;
    latency = latencySamples (q);
    reset();
}

/// Decides, about 750 times a second, how far the voice has to move.
void Tune::follow() noexcept
{
    auto& reading = readings[static_cast<std::size_t> (numReadings++ % static_cast<std::int64_t> (readings.size()))];
    if (! tracker.isVoiced())
    {
        reading = {};
        target = -1;
        correction = heldSeconds = drifted = 0.0;
        heardNote = sungNote = 0.0f;
        return;
    }

    const double sung = 69.0 + 12.0 * std::log2 (rate / tracker.period() / 440.0);
    const int keyNote = static_cast<int> (get (key)), scaleIndex = static_cast<int> (get (scale));

    int closest = static_cast<int> (std::lround (sung));
    double distance = 100.0, otherDistance = 100.0; // To the nearest note, and to the nearest that is not being held.
    for (int n = closest - 4; n <= closest + 4; ++n)
    {
        if (! isAllowed (n, keyNote, scaleIndex)) continue;
        const double d = std::abs (sung - n);
        if (n != target) otherDistance = std::min (otherDistance, d);
        if (d < distance) { distance = d; closest = n; }
    }

    // A held note lets go a little late, or the voice would flutter between
    // two. It lets go at once when clearly left, and soon when left by little.
    // In the first moments of a note the singer has not settled either.
    const double seconds = tracker.hop() / rate;
    const double past = target < 0 ? 0.0 : std::abs (sung - target) - otherDistance;
    drifted += static_cast<double> (onePoleCoeff (0.080, 1.0 / seconds)) * (past - drifted);
    const bool letGo = target < 0 || ! isAllowed (target, keyNote, scaleIndex) || past > (heldSeconds < 0.05 ? 0.04 : 0.24) || drifted > 0.06;
    if (letGo && closest != target) { target = closest; heldSeconds = drifted = 0.0; }
    heldSeconds += seconds;

    // Flex leaves alone what is far from the note: slides, bends, blue notes.
    const double error = target - sung, freedom = 0.01 * get (flex);
    const double reach = 0.75 - 0.60 * freedom;
    const double grip = freedom <= 0.0 ? 1.0 : 1.0 - bump ((std::abs (error) - reach) / 0.25);

    // Humanize relaxes the correction on long notes, which keeps their vibrato.
    const double relaxed = 0.01 * get (humanize) * bump ((heldSeconds - 0.10) / 0.30);
    const double timeConstant = 0.001 * get (speed) + 0.150 * relaxed;
    correction += static_cast<double> (onePoleCoeff (timeConstant, 1.0 / seconds)) * (grip * error - correction);

    const double shift = correction + std::round (get (transpose));
    reading = { tracker.period(), std::exp2 (-shift / 12.0) };
    heardNote = static_cast<float> (sung);
    sungNote = static_cast<float> (sung + shift);
}

/// The current piece has begun. Finds the one that follows it.
void Tune::choose() noexcept
{
    const auto lookAt = [&] (double moment) -> const Reading&
    {
        static constexpr Reading silent {};
        const std::int64_t wanted = static_cast<std::int64_t> ((moment + kReadingDelaySeconds * rate) / tracker.hop()) - 1;
        const std::int64_t index = std::min (wanted, numReadings - 1);
        return index < 0 ? silent : readings[static_cast<std::size_t> (index % static_cast<std::int64_t> (readings.size()))];
    };
    const auto& reading = lookAt (current.centre + current.length);
    const double untouched = std::round (kUntouchedSeconds * rate);
    const bool wasPitched = current.length > 0.0, isPitched = reading.period > 0.0;

    if (! wasPitched && ! isPitched)
    {
        next = { current.centre + untouched, 0.0, 1.0, 0.0 };
        return;
    }

    if (wasPitched != isPitched)
    {
        // Change over on a marked wave, where both sides are in step.
        const double period = isPitched ? reading.period : current.length;
        next.centre = tracker.markBefore (current.centre + 1.25 * period, period);
        if (next.centre < current.centre + 0.2 * period) next.centre += period;
    }
    else next.centre = current.centre + reading.period * reading.ratio;

    next.length = reading.period;
    next.offset = 0.0;
    next.stretch = 1.0;
    if (! isPitched) return;

    next.stretch = std::exp2 (get (formant) / 12.0);
    if (! wasPitched && next.stretch == 1.0) return;

    // The wave must have arrived by the time it is played.
    const double newest = latency - kTaps / 2 - 1 - std::abs (next.stretch - 1.0) * next.length;
    next.offset = tracker.markBefore (next.centre + std::min (newest, 0.5 * next.length), next.length) - next.centre;
}

float Tune::readAt (std::size_t channel, const Grain& grain, std::int64_t moment) const noexcept
{
    const double drift = grain.offset + (grain.stretch - 1.0) * (static_cast<double> (moment) - grain.centre);
    const double whole = std::floor (drift);
    const auto phase = static_cast<std::size_t> ((drift - whole) * kPhases + 0.5);
    const std::int64_t first = moment + static_cast<std::int64_t> (whole);
    if (phase == 0) return *source[channel].from (first);
    return dotProduct (source[channel].from (first - (kTaps / 2 - 1)), sinc.data() + phase * kTaps, kTaps);
}

void Tune::process (AudioBlock& block) noexcept
{
    if (block.controlTick) mixGlide.tick (0.01f * get (mix));

    const auto channels = static_cast<std::size_t> (block.numChannels);
    float loudest = 0.0f;
    for (int i = 0; i < block.numSamples; ++i, ++time)
    {
        float voice = 0.0f;
        for (std::size_t ch = 0; ch < channels; ++ch)
        {
            const float x = block.channels[ch][i];
            source[ch].write (tracker.now(), x);
            voice += x;
        }
        voice /= static_cast<float> (channels);
        loudest = std::max (loudest, std::abs (voice));
        if (tracker.push (voice)) follow();

        while (static_cast<double> (time) >= next.centre)
        {
            current = next;
            choose();
        }

        const float amount = mixGlide.next();
        const double distance = next.centre - current.centre, since = static_cast<double> (time) - current.centre;
        const double shorter = std::min (current.length > 0.0 ? current.length : distance, next.length > 0.0 ? next.length : distance);
        const double width = std::min (distance, shorter);
        const auto rising = static_cast<float> (bump (1.0 - (distance - since) / width));
        const auto falling = static_cast<float> (1.0 - bump (since / width));

        for (std::size_t ch = 0; ch < channels; ++ch)
        {
            const float dry = *source[ch].from (time);
            float wet = dry;
            if (current.offset != 0.0 || next.offset != 0.0 || current.stretch != 1.0 || next.stretch != 1.0)
                wet = falling * readAt (ch, current, time) + rising * readAt (ch, next, time);
            block.channels[ch][i] = crossfade (dry, wet, amount);
        }
    }
    detector.raise (loudest);
}

} // namespace bgvl
