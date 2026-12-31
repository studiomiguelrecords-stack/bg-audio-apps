#pragma once

#include "../Engine/ModulePool.h"
#include "Session.h"

namespace bgvl
{

/// A complete vocal chain: modules, order and settings.
///
/// Input trim, output, mode, bypass and the key of the song are never part of a
/// preset. They belong to the voice and the project, not to the style.
struct ChainPreset
{
    juce::String id;          ///< Permanent, e.g. "raw_street.lead". Saved in projects.
    juce::String name;        ///< For display. May change.
    juce::String role;        ///< "Lead", "Hook" or "Ad-lib". Empty for the user's own.
    juce::String direction;   ///< The artist or style that inspired it. Display only.
    juce::String genre;       ///< One of presets::genres(). Empty for the user's own.
    juce::String description;
    Session session;
    bool isFactory = true;
};

/// Settings for a single module. Parameters that are not listed go to their defaults.
struct ModulePreset
{
    juce::String name;
    std::vector<Session::Value> values; ///< Parameter IDs without the slot, e.g. "b3.gain".
    bool isFactory = true;
};

/// A parallel lane ready to use.
struct LaneTemplate
{
    juce::String name, help;
    std::vector<juce::String> chain;
    std::vector<Session::Value> values; ///< "delay.1.mix", and "lane.level" for the lane itself.
};

namespace presets
{
    const std::vector<LaneTemplate>& laneTemplates();

    inline constexpr int kRoles = 3;
    inline const char* const roleNames[kRoles] = { "Lead", "Hook", "Ad-lib" };

    inline constexpr int kGenres = 9;
    inline const char* const genreNames[kGenres] = { "Bulgaria", "Rap", "Pop", "R&B", "Rock", "Latin", "Dance", "Asia", "Folk" };

    /// Ordered by style, three roles each: index = style * kRoles + role.
    const std::vector<ChainPreset>&  factoryChains();
    const std::vector<ModulePreset>& factoryModules (ModuleType);

    /// Everything of the user's own lives in this folder. Tests point it elsewhere.
    juce::File folder();
    /// Styles with a star, without the role: "raw_street". Kept beside the user's presets.
juce::StringArray favourites();
void setFavourite (const juce::String& style, bool);

void setFolder (const juce::File&);

    std::vector<ChainPreset>  userChains();
    std::vector<ModulePreset> userModules (ModuleType);

    /// Both replace a preset of the same name. False when the disk refuses.
    bool saveChain  (const juce::String& name, const Session&);
    bool saveModule (ModuleType, const ModulePreset&);
}

} // namespace bgvl
