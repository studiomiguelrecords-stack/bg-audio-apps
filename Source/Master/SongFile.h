#pragma once

#include "Mastering.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace bgvl::master
{

/// Null with a reason when the file cannot be used.
std::shared_ptr<const Song> readSong (const juce::File&, const std::atomic<bool>& cancel, juce::String& problem);

} // namespace bgvl::master
