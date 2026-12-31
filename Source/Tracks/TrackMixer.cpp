#include "TrackMixer.h"

namespace bgvl
{
namespace
{
    using S = ParamSpec;

    constexpr int kMaxMoments = 6000; ///< Ten minutes.

    std::vector<S> globalSpecs()
    {
        return { S::toggle ("on", "FX On", true),
                 S::number ("eq",     "EQ",     "%", 0.0f, 150.0f, 100.0f, 0),
                 S::number ("comp",   "Comp",   "%", 0.0f, 150.0f, 100.0f, 0),
                 S::number ("deess",  "De-Ess", "%", 0.0f, 150.0f, 100.0f, 0),
                 S::number ("drive",  "Drive",  "%", 0.0f, 150.0f, 100.0f, 0),
                 S::number ("reverb", "Reverb Gain", "dB", -60.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::number ("delay",  "Delay Gain",  "dB", -60.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::number ("width",  "Width Gain",  "dB", -60.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::choice ("reverb_type",  "Reverb Type", { "Plate", "Room", "Hall" }, 0),
                 S::number ("reverb_decay", "Reverb Decay", "s", 0.2f, 10.0f, 1.6f, 2, S::Scale::logarithmic),
                 S::choice ("delay_note",   "Delay Note", { "1/16", "1/8 T", "1/8", "1/8 D", "1/4 T", "1/4", "1/4 D", "1/2" }, 5),
                 S::number ("delay_repeats", "Delay Repeats", "%", 0.0f, 90.0f, 25.0f, 0, S::Scale::linear, "One"),
                 S::number ("duck", "Side-chain", "dB", 0.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::number ("beat_duck", "Beat Side-chain", "dB", 0.0f, 12.0f, 0.0f, 1, S::Scale::linear, "Off") };
    }

    std::vector<S> trackSpecs (bool isFirst)
    {
        const auto send = [] (const char* id, const char* name) { return S::number (id, name, "dB", -60.0f, 6.0f, -60.0f, 1, S::Scale::linear, "Off"); };
        const auto tone = [] (const char* id, const char* name) { return S::number (id, name, "dB", -12.0f, 12.0f, 0.0f); };
        const auto share = [] (const char* id, const char* name) { return S::number (id, name, "%", 0.0f, 100.0f, 0.0f, 0, S::Scale::linear, "Off"); };
        return { S::number ("input", "Input", "dB", -60.0f, 24.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::choice ("role",  "Role", { "Lead", "Double", "Harmony", "Ad-lib", "Choir" }, isFirst ? 0 : 1),
                 S::number ("pan",   "Pan", "%", -100.0f, 100.0f, 0.0f, 0),
                 S::toggle ("mute",  "Mute", false),
                 S::toggle ("solo",  "Solo", false),
                 S::number ("low_cut", "Low Cut", "Hz", 20.0f, 500.0f, 20.0f, 0, S::Scale::logarithmic, "Off"),
                 tone ("body", "Body"), tone ("presence", "Presence"), tone ("air", "Air"),
                 share ("comp", "Comp"), share ("deess", "De-Ess"), share ("drive", "Drive"),
                 send ("reverb", "Reverb"), send ("delay", "Delay"), send ("width", "Width"),
                 S::number ("level", "Level", "dB", -60.0f, 24.0f, 0.0f, 1, S::Scale::linear, "Off"),
                 S::toggle ("style", "Style Chain", isFirst),
                 S::toggle ("beat", "Beat", false) };
    }

    /// The lowest setting is silence.
    float fader (float db) noexcept { return db <= -60.0f ? 0.0f : dbToGain (db); }

    void multiply (AudioBlock& block, ControlSmoother& glide) noexcept
    {
        if (! glide.isMoving() && glide.current() == 1.0f) return;
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float g = glide.next();
            for (int ch = 0; ch < block.numChannels; ++ch) block.channels[static_cast<std::size_t> (ch)][i] *= g;
        }
    }
} // namespace

GlobalFx::GlobalFx() : Module (globalSpecs()) {}

// --------------------------------------------------------------- One track

TrackStrip::TrackStrip (bool isFirst) : Module (trackSpecs (isFirst)) {}

void TrackStrip::prepare (double sampleRate)
{
    for (Module* const m : std::initializer_list<Module*> { &eqModule, &compModule, &essModule, &driveModule })
    {
        m->setQuality (Quality::live);
        m->prepare (sampleRate);
    }
    inputGlide.prepare (sampleRate);
    toStyle.prepare (sampleRate);
    for (auto& g : levelGlides) g.prepare (sampleRate);
    for (auto& g : sends) g.prepare (sampleRate);
    meter.prepare (sampleRate);
    tailTicks = std::max (1, static_cast<int> (0.25 * sampleRate / kControlInterval));

    using Band = ParametricEq::BandParam;
    const auto band = [this] (int b, Band p, float v) { eqModule.set (ParametricEq::bandParam (b, p), v); };
    band (2, Band::freq, 280.0f);  band (2, Band::q, 0.8f);
    band (5, Band::freq, 3500.0f); band (5, Band::q, 0.8f);
    band (6, Band::freq, 10000.0f);
    compModule.set (SmoothCompressor::mode, SmoothCompressor::clean);
    compModule.set (SmoothCompressor::attack, 7.0f);
    compModule.set (SmoothCompressor::release, 140.0f);
    reset();
}

void TrackStrip::reset() noexcept
{
    for (auto* const e : { &eqState, &compState, &essState, &driveState }) *e = {};
}

void TrackStrip::updateTargets (const GlobalFx& all, bool silencedBySolo, bool stereo, bool fresh) noexcept
{
    const auto to = [fresh] (ControlSmoother& glide, float v) { if (fresh) glide.snapTo (v); else glide.tick (v); };
    to (inputGlide, fader (get (input)));

    const float out = silencedBySolo || get (mute) >= 0.5f ? 0.0f : fader (get (level)), side = stereo ? 0.01f * get (pan) : 0.0f;
    to (levelGlides[0], out * std::min (1.0f, 1.0f - side));
    to (levelGlides[1], out * std::min (1.0f, 1.0f + side));
    to (toStyle, get (style) >= 0.5f ? 1.0f : 0.0f);
    to (sends[toReverb], all.isOn() ? fader (get (reverb)) : 0.0f);
    to (sends[toDelay], all.isOn() ? fader (get (delay))  : 0.0f);
    to (sends[toWidth], all.isOn() ? fader (get (width))  : 0.0f);

    // --- EQ
    const float eq = all.amount (GlobalFx::eq);
    const float gains[] { eq * get (body), eq * get (presence), eq * get (air) };
    const bool cuts = all.isOn() && get (lowCut) > 20.5f;
    if (eqState.update (cuts || gains[0] != 0.0f || gains[1] != 0.0f || gains[2] != 0.0f, tailTicks)) eqModule.reset();
    using Band = ParametricEq::BandParam;
    eqModule.set (ParametricEq::bandParam (0, Band::bandOn), cuts ? 1.0f : 0.0f);
    if (cuts) eqModule.set (ParametricEq::bandParam (0, Band::freq), get (lowCut));
    eqModule.set (ParametricEq::bandParam (2, Band::gain), gains[0]);
    eqModule.set (ParametricEq::bandParam (5, Band::gain), gains[1]);
    eqModule.set (ParametricEq::bandParam (6, Band::gain), gains[2]);

    // --- Compressor. One control moves threshold and ratio, and makes up for
    // what a voice at the usual level loses.
    const float squeeze = std::min (1.0f, all.amount (GlobalFx::comp) * 0.01f * get (comp));
    if (compState.update (squeeze > 0.0f, tailTicks))
    {
        compModule.set (SmoothCompressor::mix, 0.0f);
        compModule.set (SmoothCompressor::makeup, 0.0f);
        compModule.reset();
    }
    const float threshold = -12.0f - 20.0f * squeeze, ratio = 1.5f + 3.5f * squeeze, blend = std::min (1.0f, 10.0f * squeeze);
    compModule.set (SmoothCompressor::mix, 100.0f * blend);
    if (squeeze > 0.0f)
    {
        compModule.set (SmoothCompressor::threshold, threshold);
        compModule.set (SmoothCompressor::ratio, ratio);
    }
    compModule.set (SmoothCompressor::makeup, squeeze > 0.0f ? blend * SmoothCompressor::staticReductionDb (-13.0f, threshold, ratio) : 0.0f);

    // --- De-esser
    const float ess = std::min (1.0f, all.amount (GlobalFx::deEss) * 0.01f * get (deEss));
    if (essState.update (ess > 0.0f, tailTicks))
    {
        essModule.set (DeEsser::range, 0.0f);
        essModule.reset();
    }
    essModule.set (DeEsser::range, 12.0f * ess);
    if (ess > 0.0f) essModule.set (DeEsser::threshold, -8.0f - 7.0f * ess);

    // --- Drive
    const float dirt = std::min (1.0f, all.amount (GlobalFx::drive) * 0.01f * get (drive));
    if (driveState.update (dirt > 0.0f, tailTicks))
    {
        driveModule.set (Saturator::drive, 0.0f);
        driveModule.reset();
    }
    driveModule.set (Saturator::drive, 70.0f * dirt);

    if (fresh) // Everything holds from the first sample.
        for (const auto& [state, module] : std::initializer_list<std::pair<const Effect*, Module*>> { { &compState, &compModule }, { &essState, &essModule }, { &driveState, &driveModule } })
            if (state->running) module->reset();
}

void TrackStrip::applyInput (AudioBlock& block) noexcept
{
    multiply (block, inputGlide);
    meter.measure (block);
}

void TrackStrip::applyFx (AudioBlock& block) noexcept
{
    if (eqState.running)    eqModule.process (block);
    if (compState.running)  compModule.process (block);
    if (essState.running)   essModule.process (block);
    if (driveState.running) driveModule.process (block);
}

void TrackStrip::applyLevel (AudioBlock& block) noexcept
{
    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        auto& g = levelGlides[static_cast<std::size_t> (ch)];
        if (! g.isMoving() && g.current() == 1.0f) continue;
        for (int i = 0; i < block.numSamples; ++i) block.channels[static_cast<std::size_t> (ch)][i] *= g.next();
    }
}

// --------------------------------------------------------------- All tracks

TrackMixer::TrackMixer()
{
    for (int t = 0; t < kTracks; ++t) strips[static_cast<std::size_t> (t)] = std::make_unique<TrackStrip> (t == 0);
    reverb.set (Reverb::mix, 100.0f);
    reverb.set (Reverb::preDelay, 30.0f);
    reverb.set (Reverb::lowCut, 280.0f);
    delay.set (Delay::mix, 100.0f);
    delay.set (Delay::type, 1.0f);
    delay.set (Delay::lowCut, 300.0f);
    doubler.set (Doubler::mix, 100.0f);
    reverb.setWetOnly (true);
    delay.setWetOnly (true);
    doubler.setWetOnly (true);
}

void TrackMixer::prepare (double sampleRate)
{
    rate = sampleRate;
    for (auto& s : strips) s->prepare (rate);
    reverb.prepare (rate);
    delay.prepare (rate);
    doubler.prepare (rate);
    for (auto& r : returns) r.prepare (rate);
    for (auto* const a : { &chainAudio, &besideAudio, &dryAudio, &beatAudio })
        for (auto& channel : *a) channel = std::make_unique<float[]> (kMaxSegment);

    // Loudness (a simple version of the broadcast weighting), the whole voice, mud, presence, hiss.
    const auto w = [this] (double hz) { return 2.0 * std::numbers::pi * std::min (hz, 0.45 * rate) / rate; };
    earFilters = { SvfCoeffs::from (design::highShelf (w (1700.0), 0.707, 4.0)), SvfCoeffs::from (design::highPass (w (80.0), 0.707)),
                   SvfCoeffs::from (design::bandPass (w (300.0), 1.0)), SvfCoeffs::from (design::bandPass (w (3500.0), 1.4)), SvfCoeffs::from (design::highPass (w (6000.0), 0.707)) };
    const auto speed = [this] (double seconds) { return static_cast<float> (1.0 - std::exp (-1.0 / (seconds * rate))); };
    duckAttack = speed (0.004);
    duckRelease = speed (0.18);
    duckGlide = speed (0.012);
    momentLength = std::max (1, static_cast<int> (std::lround (kMomentSeconds * rate)));
    restart();
}

void TrackMixer::beginFresh() noexcept
{
    phase = 0;
    for (auto& s : strips) s->reset();
    spacesRunning = false;
    spaceSamplesLeft = 0;
    duckEnvelope = 0.0f;
    duckGain = beatGain = 1.0f;
}

void TrackMixer::duckBeside (int from, int length, int numChannels) noexcept
{
    const bool works = globalFx.isOn() && ! bypassed;
    const float most = works ? globalFx.get (GlobalFx::duck) : 0.0f, mostBeat = works ? globalFx.get (GlobalFx::beatDuck) : 0.0f;
    const bool backs = most > 0.0f || duckGain != 1.0f, beats = mostBeat > 0.0f || beatGain != 1.0f;
    if (! backs && ! beats) { duckEnvelope = 0.0f; return; } // Not touched at all.
    for (int i = from; i < from + length; ++i)
    {
        float x = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch) x = std::max (x, std::abs (chainAudio[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)]));
        duckEnvelope += (x > duckEnvelope ? duckAttack : duckRelease) * (x - duckEnvelope);
        // Nothing below -40 dBFS, all of it from -20: loud words and quiet ones push the same.
        const float share = duckEnvelope <= 0.01f ? 0.0f : std::min (1.0f, (gainToDb (duckEnvelope) + 40.0f) / 20.0f);
        const auto push = [&] (float& gain, float db, const Audio& audio)
        {
            gain += duckGlide * (dbToGain (-db * share) - gain);
            for (int ch = 0; ch < numChannels; ++ch) audio[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)] *= gain;
        };
        if (backs) push (duckGain, most, besideAudio);
        if (beats) push (beatGain, mostBeat, beatAudio);
    }
    if (most <= 0.0f && duckGain > 0.9999f) duckGain = 1.0f;
    if (mostBeat <= 0.0f && beatGain > 0.9999f) beatGain = 1.0f;
}

void TrackMixer::updateSpaces (bool fresh) noexcept
{
    const auto to = [fresh] (ControlSmoother& glide, float v) { if (fresh) glide.snapTo (v); else glide.tick (v); };
    reverb.set (Reverb::type, globalFx.get (GlobalFx::reverbType));
    reverb.set (Reverb::decay, globalFx.get (GlobalFx::reverbDecay));
    delay.set (Delay::note, globalFx.get (GlobalFx::delayNote));
    delay.set (Delay::feedback, globalFx.get (GlobalFx::delayRepeats));
    to (returns[TrackStrip::toReverb], fader (globalFx.get (GlobalFx::reverb)));
    to (returns[TrackStrip::toDelay], fader (globalFx.get (GlobalFx::delay)));
    to (returns[TrackStrip::toWidth], fader (globalFx.get (GlobalFx::width)));
}

double TrackMixer::tailSeconds() const noexcept
{
    double longest = 0.0;
    if (! globalFx.isOn()) return longest;
    for (const auto& s : strips)
    {
        if (s->get (TrackStrip::reverb) > -60.0f) longest = std::max (longest, 0.1 + globalFx.get (GlobalFx::reverbDecay));
        if (s->get (TrackStrip::delay) > -60.0f)
        {
            // Until the repeats are 60 dB down. The settings reach the delay itself with the next block.
            const double again = 0.01 * globalFx.get (GlobalFx::delayRepeats);
            longest = std::max (longest, std::min (30.0, delay.seconds() * (1.0 + std::log (0.001) / std::log (std::max (0.001, again)))));
        }
    }
    return longest;
}

void TrackMixer::process (const Inputs& in, int numChannels, int numSamples, bool rolling) noexcept
{
    const ScopedFlushDenormals flushDenormals;
    const bool stereo = numChannels > 1;
    const bool fresh = startFresh.load (std::memory_order_relaxed) && startFresh.exchange (false, std::memory_order_acquire);
    if (fresh) beginFresh();
    if (clearFirst.load (std::memory_order_acquire))
    {
        count.store (0, std::memory_order_release);
        momentPosition = 0;
        for (auto& e : ears) e = {};
        clearFirst.store (false, std::memory_order_release);
    }
    const bool hears = rolling && listening.load (std::memory_order_acquire);

    for (int done = 0; done < numSamples;)
    {
        const int length = std::min (numSamples - done, kControlInterval - phase);
        const bool tick = phase == 0;
        std::array<std::array<float, kControlInterval>, kMaxChannels> own;
        std::array<std::array<std::array<float, kControlInterval>, kMaxChannels>, TrackStrip::numSends> spaces {};
        const auto clear = [&] (const Audio& a) { for (int ch = 0; ch < numChannels; ++ch) std::fill_n (a[static_cast<std::size_t> (ch)].get() + done, length, 0.0f); };
        clear (chainAudio); clear (besideAudio); clear (dryAudio); clear (beatAudio);

        if (tick)
        {
            bool anySolo = false;
            for (int t = 0; t < kTracks; ++t) anySolo = anySolo || (in[static_cast<std::size_t> (t)][0] != nullptr && strips[static_cast<std::size_t> (t)]->isSoloed());
            for (auto& s : strips) s->updateTargets (globalFx, anySolo && ! s->isSoloed(), stereo, fresh && done == 0);
            updateSpaces (fresh && done == 0);
        }

        bool sending = false;
        for (int t = 0; t < kTracks; ++t)
        {
            const auto n = static_cast<std::size_t> (t);
            if (in[n][0] == nullptr) continue;
            auto& strip = *strips[n];
            const bool isBeat = strip.isBeat();

            AudioBlock block;
            block.numChannels = numChannels;
            block.numSamples  = length;
            block.controlTick = tick;
            float loudest = 0.0f;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const auto c = static_cast<std::size_t> (ch);
                const float* const source = in[n][c] + done;
                float* const plain = dryAudio[c].get() + done;
                for (int i = 0; i < length; ++i)
                {
                    float x = source[i];
                    if (! stereo && in[n][1] != in[n][0]) x = 0.5f * (x + in[n][1][done + i]); // A stereo track in a mono mix.
                    if (! std::isfinite (x)) x = 0.0f;
                    own[c][static_cast<std::size_t> (i)] = x;
                    loudest = std::max (loudest, std::abs (x));
                    if (! isBeat) plain[i] = t == 0 ? x : plain[i] + x;
                }
                block.channels[c] = own[c].data();
            }
            strip.notice (loudest);
            if (hears && ! isBeat) listen (t, block);

            strip.applyInput (block);
            if (! isBeat) strip.applyFx (block);
            strip.applyLevel (block);
            if (isBeat)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                    for (int i = 0; i < length; ++i) beatAudio[static_cast<std::size_t> (ch)][static_cast<std::size_t> (done + i)] += own[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)];
                continue;
            }

            for (std::size_t s = 0; s < spaces.size(); ++s)
            {
                auto& send = strip.sends[s];
                if (! send.isMoving() && send.current() == 0.0f) continue;
                sending = true;
                for (int i = 0; i < length; ++i)
                {
                    const float g = send.next();
                    for (int ch = 0; ch < numChannels; ++ch) spaces[s][static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)] += g * own[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)];
                }
            }

            const bool steady = ! strip.toStyle.isMoving();
            const float where = strip.toStyle.current();
            for (int i = 0; i < length; ++i)
            {
                const float share = steady ? where : strip.toStyle.next();
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    const auto c = static_cast<std::size_t> (ch);
                    const float x = own[c][static_cast<std::size_t> (i)];
                    if (share > 0.0f) chainAudio[c][static_cast<std::size_t> (done + i)] += share >= 1.0f ? x : share * x;
                    if (share < 1.0f) besideAudio[c][static_cast<std::size_t> (done + i)] += share <= 0.0f ? x : (1.0f - share) * x;
                }
            }
        }

        // The shared spaces rest while nobody uses them.
        if (sending)
        {
            spaceSamplesLeft = static_cast<int> (rate * 30.0);
            if (! spacesRunning) { reverb.reset(); delay.reset(); doubler.reset(); spacesRunning = true; }
        }
        else if (spacesRunning && (spaceSamplesLeft -= length) <= 0) spacesRunning = false;

        if (spacesRunning)
        {
            const std::array<Module*, TrackStrip::numSends> modules { &reverb, &delay, &doubler };
            for (std::size_t s = 0; s < spaces.size(); ++s)
            {
                AudioBlock block;
                block.numChannels = numChannels;
                block.numSamples  = length;
                block.controlTick = tick;
                for (std::size_t ch = 0; ch < spaces[s].size(); ++ch) block.channels[ch] = spaces[s][ch].data();
                modules[s]->process (block);
                for (int i = 0; i < length; ++i)
                {
                    const float g = returns[s].next();
                    for (int ch = 0; ch < numChannels; ++ch) besideAudio[static_cast<std::size_t> (ch)][static_cast<std::size_t> (done + i)] += g * spaces[s][static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)];
                }
            }
        }

        duckBeside (done, length, numChannels);
        if (hears) finishMoment (length);
        done += length;
        phase = (phase + length) % kControlInterval;
    }
}

// ---------------------------------------------------------------- Listening

void TrackMixer::startListening()
{
    if (timeline.empty()) timeline.resize (kMaxMoments); // Not while the audio thread listens: that starts below.
    clearFirst.store (true, std::memory_order_release);
    listening.store (true, std::memory_order_release);
}

void TrackMixer::listen (int track, const AudioBlock& block) noexcept
{
    auto& ear = ears[static_cast<std::size_t> (track)];
    for (int i = 0; i < block.numSamples; ++i)
    {
        float x = 0.0f;
        for (int ch = 0; ch < block.numChannels; ++ch)
        {
            const float y = block.channels[static_cast<std::size_t> (ch)][i];
            ear.peak = std::max (ear.peak, std::abs (y));
            x += y;
        }
        x /= static_cast<float> (block.numChannels);
        const double voice = ear.states[1].process (x, earFilters[1]);
        const std::array<double, 5> heard { ear.states[0].process (voice, earFilters[0]), voice, ear.states[2].process (voice, earFilters[2]),
                                            ear.states[3].process (voice, earFilters[3]), ear.states[4].process (voice, earFilters[4]) };
        for (std::size_t k = 0; k < heard.size(); ++k) ear.power[k] += heard[k] * heard[k];
    }
}

void TrackMixer::finishMoment (int samples) noexcept
{
    if ((momentPosition += samples) < momentLength) return;
    const int n = count.load (std::memory_order_relaxed);
    if (n < static_cast<int> (timeline.size()))
    {
        for (std::size_t t = 0; t < ears.size(); ++t)
        {
            const auto& e = ears[t];
            const auto mean = [&] (std::size_t k) { return static_cast<float> (e.power[k] / momentPosition); };
            timeline[static_cast<std::size_t> (n)][t] = { mean (0), mean (1), mean (2), mean (3), mean (4), e.peak };
        }
        count.store (n + 1, std::memory_order_release);
    }
    for (auto& e : ears) { e.power = {}; e.peak = 0.0f; }
    momentPosition = 0;
}

std::vector<Moments> TrackMixer::heard() const
{
    return { timeline.begin(), timeline.begin() + momentsHeard() };
}

} // namespace bgvl
