#pragma once

#include "../Link/SongKey.h"
#include "VoiceCheck.h"

namespace bgvl
{

/// The key of the song from its beat: a file, or what Mix it all hears on the
/// beat's track. Message thread only.
class BeatKey
{
public:
    void open (const juce::File&);
    void listen (double sampleRate);         ///< Until finish().
    void finish();
    void cancel();

    /// True once, when a file has been read to the end.
    bool takeNews();

    bool isBusy() const { return job.isBusy() || recorder.isActive(); }
    bool isReading() const { return fromFile && job.isBusy(); }
    std::optional<SongKey> key() const { return found; }
    juce::String text() const { return says; }

    void hear (const float* left, const float* right, int length) noexcept { recorder.write (left, right, length); }

private:
    void collect();
    struct Result { std::optional<SongKey> key; juce::String problem; };

    Recorder recorder;
    std::optional<SongKey> found;
    juce::String says;
    bool fromFile = false, news = false;
    Result result;
    std::atomic<bool> ready { false };
    Job job { "BG Vocal Lab key" };
    friend class PluginProcessor;
};

} // namespace bgvl
