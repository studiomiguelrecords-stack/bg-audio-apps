#pragma once

#include "../Modules/Module.h"

#include <optional>

namespace bgvl
{

/// The plugin's main input and seven more.
inline constexpr int kTracks = 8;

enum class Role { lead, dub, harmony, adlib, choir };

/// A tenth of a second of one track, before its input volume. Mean powers.
struct Moment { float loudness = 0.0f, total = 0.0f, mud = 0.0f, presence = 0.0f, hiss = 0.0f, peak = 0.0f; };
using Moments = std::array<Moment, kTracks>;
inline constexpr double kMomentSeconds = 0.1;

/// Sets the gain staging, the effects and their levels for all tracks.
///
/// Auto, the presets and the advanced view all end in the same list of inputs,
/// and the same rules turn that list and what was heard into settings.
namespace easymix
{
    enum Input
    {
        workingLevel, doubles, harmonies, adlibs, choir, spread, // Gain staging
        lowCut, body, presence, air, match, thin, comp, deEss, drive, // Effects
        reverb, delay, width,                                    // Level of the effects
        numInputs
    };
    using Inputs = std::array<float, numInputs>;

    const std::vector<ParamSpec>& inputSpecs();
    Inputs defaults();

    /// What was heard on one track.
    struct Reading
    {
        bool  heard = false;
        float loudness = -120.0f; ///< Of the sung parts, in dB, weighted like the ear.
        float peak = -120.0f;     ///< Loudest words, in dBFS, without a single pop deciding it.
        float seconds = 0.0f;     ///< How long somebody sings.
        float mud = 0.0f, presence = 0.0f, hiss = 0.0f; ///< Relative to the whole voice, in dB.
        float swing = 0.0f;       ///< Between quiet and loud words, in dB.
    };
    using Readings = std::array<Reading, kTracks>;
    using Roles = std::array<Role, kTracks>;

    Readings analyse (const std::vector<Moments>& heard);

    /// The voice that carries the song is the lead. The rest depends on when
    /// they sing compared with it. A guess: the user can correct it.
    /// `mains`: the voices that are known to be leads. Then nobody else is one.
    Roles guessRoles (const std::vector<Moments>& heard, const Readings&, const std::array<bool, kTracks>& mains = {});

    /// Settings for one track, in the units of its controls.
    struct TrackSettings
    {
        std::optional<float> input; ///< Empty when nothing was heard: stays as it is.
        float pan = 0, lowCut = 20, body = 0, presence = 0, air = 0, comp = 0, deEss = 0, drive = 0, reverb = -60, delay = -60, width = -60, level = 0;
        bool  style = false;        ///< Through the chain of the chosen style.
    };
    struct Result
    {
        std::array<std::optional<TrackSettings>, kTracks> tracks; ///< Empty: not in use, stays as it is.
        float chainSpace = 1.0f; ///< Amount for the style's own reverb, delay and doubler.
    };

    /// What other plugins did to a voice before it came here. Shares go from 0,
    /// nothing, to 1, as much as a voice usually needs.
    struct Already
    {
        float lowCut = 0.0f; ///< Hz
        float body = 0.0f, presence = 0.0f, air = 0.0f; ///< dB
        float comp = 0.0f, deEss = 0.0f, drive = 0.0f, reverb = 0.0f, delay = 0.0f, width = 0.0f;
        bool  tune = false;
    };

    struct Situation
    {
        std::array<Already, kTracks> before {};
        Readings readings;
        Roles roles {};
        std::array<bool, kTracks> inUse {};
        float styleGainDb = 0.0f;     ///< How much louder the style's chain makes a voice.
        bool  styleHasSpace = false;  ///< The style brings a reverb of its own.
    };
    Result solve (const Inputs&, const Situation&);

    // --- Presets. Each group sets its own share of the inputs. ----------------

    struct Group { const char* id; const char* name; const char* help; std::vector<float> values; };
    const std::vector<Group>& gainPresets(); ///< workingLevel to spread
    const std::vector<Group>& fxPresets();   ///< lowCut to drive
    const std::vector<Group>& levelPresets(); ///< reverb to width

    struct Mix { const char* id; const char* name; const char* help; int gain, fx, level; };
    const std::vector<Mix>& mixes();

    void applyGain (Inputs&, int preset);
    void applyFx (Inputs&, int preset);
    void applyLevel (Inputs&, int preset);
}

} // namespace bgvl
