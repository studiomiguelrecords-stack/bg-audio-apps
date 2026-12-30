#pragma once

#include "../DSP/PitchTracker.h"
#include "../DSP/Smoothing.h"
#include "Module.h"

namespace bgvl
{

/// Pitch correction for one voice.
///
/// The voice is cut into single waves which are laid down again at the wanted
/// distance. Their shape stays as it was, so the singer keeps their own tone
/// even when the note moves. Consonants, breaths and pauses pass unchanged.
///
/// Live adds no latency: a corrected wave repeats the one before it. Mix looks
/// 16 ms ahead, so that notes are caught from their first moment.
class Tune final : public Module
{
public:
    enum Param { on, key, scale, speed, flex, humanize, transpose, formant, mix, numParams };
    static constexpr int kScales = 8;

    Tune();

    void prepare (double sampleRate) override;
    void reset() noexcept override;
    void setQuality (Quality) noexcept override;
    int  latencySamples (Quality) const noexcept override;
    void process (AudioBlock& block) noexcept override;

    /// Whether a note (0 = C) belongs to the scale on this key.
    static bool isAllowed (int note, int keyNote, int scaleIndex) noexcept;

    /// What is being sung and what comes out, as MIDI note numbers with
    /// decimals. Zero while there is no pitch. For the interface.
    std::atomic<float> heardNote { 0.0f }, sungNote { 0.0f };

private:
    /// One wave, or a run of untouched sound, and where it goes.
    struct Grain
    {
        double centre = 0.0; ///< In output time.
        double offset = 0.0; ///< Added to output time to find the source.
        double stretch = 1.0; ///< Above 1 raises the formants.
        double length = 0.0; ///< Repeat length of the source. Zero: untouched sound.
    };
    struct Reading { double period = 0.0, ratio = 1.0; }; ///< Period zero: no pitch.

    void  follow() noexcept;
    void  choose() noexcept;
    float readAt (std::size_t channel, const Grain& grain, std::int64_t time) const noexcept;

    double rate = 48000.0;
    Quality quality = Quality::live;
    int latency = 0;

    PitchTracker tracker;
    std::array<HistoryRing, kMaxChannels> source;
    std::vector<float> sinc;
    std::array<Reading, 64> readings {};
    std::int64_t numReadings = 0;

    Grain current, next;
    std::int64_t time = 0; ///< Output position.

    int    target = -1;    ///< The note being held, -1 for none.
    double correction = 0.0, heldSeconds = 0.0, drifted = 0.0;
    ControlSmoother mixGlide;
};

} // namespace bgvl
