#pragma once

#include "Session.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <memory>
#include <thread>

namespace bgvl
{

class PluginProcessor;

/// Runs recordings through the plugin's sound and writes one WAV for each, for any DAW.
/// All files begin at the same moment, have the same length and the same sample rate,
/// so they fit together when they are put at the start of a project. Message thread only.
class StemExport final : private juce::Timer
{
public:
    enum Part { lead, hook, adlib, music, numParts }; ///< The first three are the roles of a style. Music stays as it is.
    struct Item { juce::File file; Part part = lead; };

    static constexpr int kMost = 32;

    StemExport();
    ~StemExport() override;

    /// What the name of a file says. The first voice without a telling name is the lead.
    static Part partFromName (const juce::String& name, bool first);

    struct Options
    {
        double tempo = 120.0;       ///< For echoes in time with the song.
        bool separateSpace = false; ///< Reverb and echo in files of their own. Both together are the finished voice.
    };

    /// Writes into a new folder inside `parent`. Nothing that exists is ever replaced.
    /// False with a reason in problem() when it can't begin.
    bool start (const Session& sound, const std::vector<Item>&, Options, const juce::File& parent);
    void cancel();

    bool isBusy() const noexcept { return ! jobs.empty(); }
    float progress() const noexcept;
    juce::String problem() const  { return trouble; }
    juce::File folder() const     { return target; }   ///< Of the last export that finished.
    int filesWritten() const noexcept { return written; }
    double sampleRate() const noexcept { return rate; }

    void advance(); ///< Driven by a timer, or by tests.

private:
    struct Job;
    void timerCallback() override { advance(); }
    void finish();
    std::unique_ptr<PluginProcessor> makeProcessor (Part, bool withoutSpace) const;

    std::vector<std::unique_ptr<Job>> jobs;
    Session session;
    Options options;
    juce::File target, working;
    juce::String trouble;
    double rate = 48000.0;
    juce::int64 length = 0;
    int written = 0;
    std::atomic<bool> stop { false };
};

} // namespace bgvl
