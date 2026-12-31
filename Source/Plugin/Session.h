#pragma once

#include "../Tracks/EasyMix.h"

#include <juce_core/juce_core.h>

#include <array>
#include <optional>
#include <vector>

namespace bgvl
{

/// What Voice Check found out about the voice and every factory style takes over.
struct VoiceProfile
{
    std::optional<float> essFreq; ///< Where the de-esser starts.
    std::optional<float> gate;    ///< Where Cleanup closes.
    bool checked = false;
    bool operator== (const VoiceProfile&) const = default;
};

/// The contents of a saved project, independent of the running engine.
///
/// Rules that keep old projects loading:
///   - Values are stored in natural units under permanent IDs.
///   - A value missing from an old project falls back to the parameter's
///     default, so a new parameter's default must leave the sound unchanged.
///   - Unknown modules and values (from a newer version) are skipped.
///   - `<module kind="internal">` names a slot of the pool, `kind="hosted"` one
///     that holds another maker's plugin with its own saved state.
struct Session
{
    static constexpr int kSchema = 1;

    struct Value { juce::String id; float value; };

    /// A plugin of another maker, exactly as needed to bring it back.
    struct Hosted
    {
        juce::String slot;
        std::shared_ptr<const juce::XmlElement> description;
        juce::MemoryBlock state;
    };

    /// How far a module is turned up or down in the simple view, and the
    /// settings that stand for 100 %.
    struct Amount { juce::String slot; float amount = 1.0f; std::vector<float> anchor; };

    /// A parallel lane: what is on it, and the main lane's module it starts
    /// after. No module: it starts at the input.
    struct Lane { bool active = false; std::vector<juce::String> chain; juce::String tap; };
    static constexpr int kLanes = 4;

    std::vector<juce::String> chain; ///< Slot IDs of the main lane, in order.
    std::array<Lane, kLanes> lanes;
    bool knowsLanes = true;          ///< False for projects from before version 0.2.
    std::vector<Hosted> hosted;
    std::vector<Amount> amounts;
    Quality quality = Quality::mix;
    std::vector<Value> values;

    float interfaceScale = 0.0f;     ///< 0: not chosen yet.
    juce::String selectedSlot;
    bool advancedView = false;
    bool tracksView = false;
    bool syncView = false;

    /// What Easy Mix was asked for and what it heard, so that it can go on
    /// after the project is opened again.
    struct EasyMix
    {
        int mode = 0, mix = -1, gain = 0, fx = 0, level = 2;
        easymix::Inputs inputs = easymix::defaults();
        easymix::Readings readings;
        bool chains = true; ///< Leave out what the tracks' own plugins already do.
    };
    EasyMix easyMix;
    bool mainsChosen = false; ///< The user, or a track name, said who is a main voice.
    bool tracksOffered = false; ///< The song's tracks were connected or offered once.

    /// Vocal sync. The recordings are files of their own, and these are their names.
    struct Sync
    {
        int mode = 0;            ///< Off, lead, follow.
        float tightness = 1.0f;
        bool on = true;
        std::array<juce::String, kTracks> files;
    };
    Sync sync;

    VoiceProfile voice;

    int declinedKey = -1; ///< SongKey::index of the key from the master that the user did not want.

    juce::String presetId, presetName;
    std::vector<std::pair<juce::String, juce::String>> modulePresets; ///< Slot, preset name.

    std::unique_ptr<juce::XmlElement> toXml() const;

    /// Empty when the data does not belong to this plugin.
    static std::optional<Session> fromXml (const juce::XmlElement& xml);

};

} // namespace bgvl
