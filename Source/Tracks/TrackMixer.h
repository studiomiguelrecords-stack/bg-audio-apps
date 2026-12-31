#pragma once

#include "../Engine/ExternalProcessor.h"
#include "../Modules/DeEsser.h"
#include "../Modules/Delay.h"
#include "../Modules/Doubler.h"
#include "../Modules/ParametricEq.h"
#include "../Modules/Reverb.h"
#include "../Modules/Saturator.h"
#include "../Modules/SmoothCompressor.h"
#include "EasyMix.h"

namespace bgvl
{

/// Controls that work on every incoming track at once: how much of each kind of
/// effect there is, and the spaces that all tracks share.
class GlobalFx final : public Module
{
public:
    enum Param { on, eq, comp, deEss, drive, reverb, delay, width, reverbType, reverbDecay, delayNote, delayRepeats, duck, beatDuck, numParams };

    GlobalFx();
    void prepare (double) override {}
    void reset() noexcept override {}
    void process (AudioBlock&) noexcept override {}

    bool  isOn() const noexcept { return get (on) >= 0.5f; }
    float amount (Param p) const noexcept { return isOn() ? 0.01f * get (p) : 0.0f; }
};

/// One incoming track: input volume, effects of its own, and where it goes.
/// Zero latency. With the default settings the audio passes bit for bit.
class TrackStrip final : public Module
{
public:
    enum Param { input, role, pan, mute, solo, lowCut, body, presence, air, comp, deEss, drive, reverb, delay, width, level, style, beat, numParams };

    explicit TrackStrip (bool isFirst);

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void process (AudioBlock&) noexcept override {} ///< The mixer calls the steps below.

    void updateTargets (const GlobalFx&, bool silencedBySolo, bool stereo, bool fresh) noexcept; ///< At control ticks. `fresh`: without gliding.
    void applyInput (AudioBlock& block) noexcept; ///< Input volume, then the meter.
    void applyFx (AudioBlock& block) noexcept;
    void applyLevel (AudioBlock& block) noexcept; ///< Level, pan, mute and solo.

    /// Not a voice: it passes around everything, and only makes room for the lead.
    bool isBeat() const noexcept { return get (beat) >= 0.5f; }
    bool isSoloed() const noexcept { return get (solo) >= 0.5f; }
    bool arrived() const noexcept { return anySound; } ///< Audio thread. Louder than -60 dBFS at least once.
    void notice (float peak) noexcept { anySound = anySound || peak > 0.001f; }

    LevelMeter meter; ///< After the input volume, before the effects.
    enum Send { toReverb, toDelay, toWidth, numSends };
    std::array<ControlSmoother, numSends> sends;
    ControlSmoother toStyle; ///< 1: through the style's chain. 0: beside it.

private:
    /// Runs a module only while it has something to do. It starts from neutral
    /// settings and leaves only after it has come back to them.
    struct Effect
    {
        bool running = false;
        int  ticksLeft = 0;
        bool update (bool wanted, int tail) noexcept
        {
            if (wanted) ticksLeft = tail;
            else if (ticksLeft > 0) --ticksLeft;
            const bool starts = wanted && ! running;
            running = ticksLeft > 0;
            return starts;
        }
    };

    ParametricEq eqModule;
    SmoothCompressor compModule;
    DeEsser essModule;
    Saturator driveModule;
    Effect eqState, compState, essState, driveState;
    ControlSmoother inputGlide;
    std::array<ControlSmoother, kMaxChannels> levelGlides;
    int tailTicks = 1;
    bool anySound = false;
};

/// Turns up to eight incoming tracks into what the vocal chain hears, plus
/// everything that is mixed in beside it.
class TrackMixer
{
public:
    using Inputs = std::array<std::array<const float*, kMaxChannels>, kTracks>; ///< Null: not connected. Mono: the same pointer twice.

    TrackMixer();

    void prepare (double sampleRate);                 ///< Allocates.
    void restart() noexcept { startFresh.store (true, std::memory_order_release); }

    /// At most kMaxSegment samples. `rolling`: the song is playing.
    void process (const Inputs& in, int numChannels, int numSamples, bool rolling) noexcept;

    using Pointers = std::array<float*, kMaxChannels>;
    Pointers chain() const noexcept  { return pointers (chainAudio); }  ///< Into the style's chain.
    Pointers beside() const noexcept { return pointers (besideAudio); } ///< Around it, with the shared spaces.
    Pointers beat() const noexcept   { return pointers (beatAudio); }   ///< Goes around the whole plugin, its output stage too.
    void setBypassed (bool b) noexcept { bypassed = b; }               ///< Audio thread. Nothing is pushed down then.
    Pointers dry() const noexcept    { return pointers (dryAudio); }    ///< The plain sum, for the bypass.

    TrackStrip& strip (int track) noexcept             { return *strips[static_cast<std::size_t> (track)]; }
    const TrackStrip& strip (int track) const noexcept { return *strips[static_cast<std::size_t> (track)]; }
    GlobalFx& global() noexcept             { return globalFx; }
    const GlobalFx& global() const noexcept { return globalFx; }
    void setTempo (double bpm) noexcept { delay.setTempo (bpm); }
    double tailSeconds() const noexcept;

    // --- Listening for Easy Mix. One thread besides the audio thread. ---------

    void startListening();
    void stopListening() noexcept { listening.store (false, std::memory_order_release); }
    bool isListening() const noexcept { return listening.load (std::memory_order_acquire); }
    int  momentsHeard() const noexcept { return clearFirst.load (std::memory_order_acquire) ? 0 : count.load (std::memory_order_acquire); }
    std::vector<Moments> heard() const; ///< Call after stopListening().

private:
    using Audio = std::array<std::unique_ptr<float[]>, kMaxChannels>;
    static Pointers pointers (const Audio& a) noexcept { return { a[0].get(), a[1].get() }; }
    void beginFresh() noexcept;
    void listen (int track, const AudioBlock& block) noexcept;
    void finishMoment (int samples) noexcept;
    void updateSpaces (bool fresh) noexcept;

    std::array<std::unique_ptr<TrackStrip>, kTracks> strips;
    GlobalFx globalFx;
    Reverb  reverb;
    Delay   delay;
    Doubler doubler;
    std::array<ControlSmoother, TrackStrip::numSends> returns;
    /// Side-chain: the main voices push everything beside them down while they sing.
    void duckBeside (int from, int length, int numChannels) noexcept;
    float duckEnvelope = 0.0f, duckAttack = 0.0f, duckRelease = 0.0f, duckGlide = 0.0f, duckGain = 1.0f, beatGain = 1.0f;
    int  spaceSamplesLeft = 0;
    bool spacesRunning = false;

    Audio chainAudio, besideAudio, dryAudio, beatAudio;
    bool bypassed = false;
    double rate = 48000.0;
    int phase = 0;
    std::atomic<bool> startFresh { true };

    struct Ear
    {
        std::array<SvfState, 5> states;
        std::array<double, 5> power {};
        float peak = 0.0f;
    };
    std::array<Ear, kTracks> ears;
    std::array<SvfCoeffs, 5> earFilters;
    int momentLength = 4800, momentPosition = 0;
    std::vector<Moments> timeline;
    std::atomic<int>  count { 0 };
    std::atomic<bool> listening { false }, clearFirst { false };
};

} // namespace bgvl
