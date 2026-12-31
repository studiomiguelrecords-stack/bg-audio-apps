#pragma once

#include "EasyMix.h"

#include <functional>
#include <string>
#include <vector>

namespace bgvl
{

/// Understands the plugins that a voice has already gone through, from their
/// names and from what their controls say. No sound is needed.
namespace chainreader
{
    enum class Kind { eq, compressor, multiband, deEsser, gate, limiter, reverb, delay, saturation, tune, doubler, repair, strip, other };

    /// One plugin as the host shows it.
    struct Plugin
    {
        std::string name;
        bool on = true;
        std::vector<std::string> controls;
        std::function<std::string (int)> text;            ///< What a control shows now, such as "-18.0 dB".
        std::function<std::string (const char*)> config;  ///< Special values of REAPER's own plugins. May be empty.
        float reduction = -1.0f; ///< Gain reduction seen while the song played, in dB. Negative: not known.
    };

    struct Found
    {
        std::string name;    ///< Without format and maker.
        Kind kind = Kind::other;
        bool on = true;
        bool read = false;   ///< Its controls were understood. Otherwise ordinary settings are assumed.
        std::string summary; ///< "low cut 100 Hz, body -3 dB"
        float compression = 0.0f; ///< In dB on loud words.
        bool measured = false;    ///< `compression` was seen and not worked out.
        easymix::Already work;
    };

    struct Report
    {
        std::vector<Found> plugins;
        easymix::Already work;       ///< Of all plugins that are on.
        float compression = 0.0f;    ///< In dB, all compressors together.
        std::vector<std::string> advice; ///< What usually sounds better another way.
    };

    Kind kindOf (const std::string& name);
    const char* nameOf (Kind) noexcept;
    Found read (const Plugin&);
    Report read (const std::vector<Plugin>& chain);

    /// What Easy Mix leaves out because the chain already does it. Empty: nothing.
    std::string savings (const easymix::Already&, bool isMain);
}

} // namespace bgvl
