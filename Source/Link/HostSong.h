#pragma once

#include "ReaperHost.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace bgvl
{

/// Asks the host which of its open songs a plugin belongs to. Only REAPER says.
class HostSong final : public juce::VST3ClientExtensions
{
public:
    HostSong() = default;
    ~HostSong() override { letGo(); }

    void setIHostApplication (Steinberg::FUnknown* application) override
    {
        letGo();
        host = HostObject::from (application);
    }
    const void* song() const { return host != nullptr ? host->getReaperParent (3) : nullptr; }

private:
    void letGo() { if (host != nullptr) host->release(); host = nullptr; }
    HostObject* host = nullptr;

    JUCE_DECLARE_NON_COPYABLE (HostSong)
};

} // namespace bgvl
