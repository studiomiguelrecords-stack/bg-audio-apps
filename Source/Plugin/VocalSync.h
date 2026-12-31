#pragma once

#include "../Engine/ExternalProcessor.h"
#include "../Sync/Align.h"
#include "../Tracks/TrackMixer.h"
#include "Session.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <mutex>

namespace bgvl
{

/// Puts the voices of a song in time with its lead, across every open BG Vocal Lab.
///
/// Listen records what arrives while the song plays once. From then on the plugin
/// plays its own copy in the new timing, and that is why it adds no latency. The
/// copy is only used while the same sound still arrives at the same place.
class VocalSync
{
public:
    enum class Mode { off, lead, follow };
    enum class State { idle, waiting, hearing, working }; ///< Waiting: for the song to play.

    /// `isMain`: which inputs the others follow, when they all come into the lead's plugin.
    /// `changed`: the project needs saving, and the voice sounds different. Message thread.
    VocalSync (std::function<bool (int)> isMain, std::function<void()> changed);
    ~VocalSync();

    // --- Message thread ------------------------------------------------------

    void setMode (Mode);
    void setTightness (float); ///< 0 to 1.
    void setOn (bool);         ///< Off: hear the voice as it was sung.
    Mode  mode() const;
    float tightness() const;
    bool  isOn() const;

    /// Every voice of the song records from now on, until the song stops.
    void listen();
    void finish(); ///< Stops recording and works with what was heard.
    void cancel(); ///< Forgets it.

    void setSong (const void* id) { const std::scoped_lock guard (lock); song = id; }
    void update(); ///< Ten times a second.

    struct Result { bool heard = false; int phrases = 0, moved = 0; };
    struct Status
    {
        State state = State::idle;
        juce::String problem;
        double seconds = 0.0;         ///< Recorded so far.
        int leads = 0, followers = 0; ///< In this song, with this one.
        bool changed = false;         ///< What arrives is no longer what was recorded.
        std::array<Result, kTracks> results;
        bool hasResult() const { return std::any_of (results.begin(), results.end(), [] (const auto& r) { return r.heard; }); }
    };
    Status status() const;

    static juce::File folder();
    static void useFolder (const juce::File&); ///< For tests, so that they leave the real one alone.

    // --- Any thread but the audio thread ---------------------------------------

    Session::Sync save() const;
    void restore (const Session::Sync&);
    void prepare (double sampleRate);

    // --- Audio thread ----------------------------------------------------------

    /// Swaps the inputs for their copies in the new timing. At most kMaxSegment samples.
    /// `position`: of the first sample in the song, or negative. `offline`: may wait for work to finish.
    void process (TrackMixer::Inputs&, int numSamples, std::int64_t position, bool playing, bool offline, bool bypassed) noexcept;

private:
    using Shared = std::shared_ptr<const sync::Recording>;
    struct Kept;    ///< A file on disk, deleted again if no project was saved with it.
    struct Capture; ///< What is being recorded.
    struct Job;     ///< Work in the background.
    struct Room;    ///< All open plugins.
    struct Voice { Shared original; sync::Timing timing; std::shared_ptr<Kept> file; };
    struct Take
    {
        double rate = 0.0;
        float tightness = 1.0f;
        struct Track { Shared original, synced; };
        std::array<Track, kTracks> tracks;
    };

    void start (std::shared_ptr<Job>);
    void workIfNeeded(); ///< Another sample rate or tightness.
    bool collect();      ///< Takes over finished work. True if it came from listening.
    void drop();         ///< Ends recording without using it.
    std::vector<VocalSync*> ofThisSong() const; ///< With the room locked.
    void record (Capture&, const TrackMixer::Inputs&, int numSamples, std::int64_t position) noexcept;

    const std::function<bool (int)> isMain;
    const std::function<void()> onChange;
    juce::SharedResourcePointer<Room> room;

    mutable std::recursive_mutex lock; ///< Guards what follows. Taken after the room's, never by the audio thread in real time.
    const void* song = nullptr;
    float wantedTightness = 1.0f;
    std::array<Voice, kTracks> voices;
    std::array<juce::String, kTracks> missing; ///< Files that were not found. The project keeps their names.
    std::array<Result, kTracks> results;
    std::shared_ptr<Job> job;
    juce::String problem;

    std::atomic<int> currentMode { 0 };
    std::atomic<bool> on { true }, changedInput { false }, busy { false };
    std::atomic<double> rate { 0.0 };
    std::atomic<std::uint32_t> lastPlayed { 0 };

    juce::SpinLock audioLock; ///< Taken as well to swap these two. The audio thread tries, and never waits.
    std::shared_ptr<Capture> capture;
    std::shared_ptr<const Take> take;

    /// Whether an input still sounds as recorded, in short windows.
    struct Compare { double live = 0.0, kept = 0.0, off = 0.0; int count = 0, same = 0, different = 0, total = 0; bool use = true; float mix = 1.0f; };
    std::array<Compare, kTracks> compares;
    std::array<std::array<std::array<float, kMaxSegment>, kMaxChannels>, kTracks> made {};
    std::array<std::array<float, kMaxSegment>, kMaxChannels> kept {};
    bool wasPlaying = false;

    JUCE_DECLARE_NON_COPYABLE (VocalSync)
};

} // namespace bgvl
