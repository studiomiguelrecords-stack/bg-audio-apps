#pragma once

#include "Mastering.h"

#include <juce_core/juce_core.h>

namespace bgvl::master
{

/// Where the song is going: how loud, and how close to full scale.
struct Destination
{
    juce::String id;   ///< Permanent, used in saved projects.
    juce::String name;
    float target;      ///< LUFS, over the whole song.
    float ceiling;     ///< dBTP
    float highestShortTerm; ///< LUFS that no 3 s may exceed. 0 where there is no such rule.
    juce::String note; ///< Where the numbers come from.
};

/// How it should sound. Everything but the levels, made for a mix at Mastering::kWorkingLoudness.
struct Style
{
    juce::String id, name, note;
    struct Value { int stage, parameter; float value; };
    std::vector<Value> values; ///< Whatever is not listed goes to its default.
};

const std::vector<Destination>& destinations(); ///< The last one is "Custom" and changes nothing.
const std::vector<Style>& styles();
const Destination* findDestination (const juce::String& id);
const Style* findStyle (const juce::String& id);

/// Settings of a style at a strength: 1 as designed, 0 neutral, 1.5 half as much again.
/// Trim, push, ceiling and target stay as they are in `values`, and so does the
/// signal path: order, routes and mixes belong to the user, not to a style.
std::vector<float> withStyle (std::vector<float> values, const Style&, float strength);

/// Moves hand-made settings from one strength to another.
std::vector<float> withStrength (std::vector<float> values, float from, float to);

} // namespace bgvl::master
