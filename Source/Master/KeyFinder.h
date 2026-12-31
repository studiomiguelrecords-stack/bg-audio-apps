#pragma once

#include "../Link/SongKey.h"
#include "Mastering.h"

namespace bgvl::master
{

/// Major or minor key of a whole song. Empty when cancelled, or when the song
/// has no clear key: drums alone, speech, silence.
std::optional<SongKey> findKey (const Song&, const std::atomic<bool>& cancel);

} // namespace bgvl::master
