#pragma once

#include "../Link/HostSong.h"
#include "../Link/Link.h"
#include "../Plugin/SlotParameter.h"
#include "MasterPresets.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <map>
#include <mutex>

namespace bgvl::master
{

/// The mastering plugin.
///
/// The loudness of a song is only known once all of it has been heard. So the
/// song either comes from a file, or is remembered while the DAW plays it, and
/// is then mastered in memory within seconds. That gives the two levels that
/// the plugin needs, and a finished file on request.
class MasterProcessor final : public juce::AudioProcessor, private juce::Timer, private juce::AudioProcessorParameter::Listener
{
public:
    MasterProcessor();
    ~MasterProcessor() override;

    Chain& chain() noexcept { return processing; }
    SlotParameter& parameter (int stage, int index) const { return *stageParameters[(std::size_t) stage][(std::size_t) index]; }
    SlotParameter& bypassParameter() const { return *bypass; }

    // --- Everything below: message thread only, unless it says otherwise. ----

    enum class Phase { empty, loading, waiting, listening, working, ready, saving };

    Phase phase() const noexcept        { return currentPhase; }
    float progress() const noexcept     { return mastering.progress; }
    juce::String problem() const        { return lastProblem; }  ///< Empty when all is well.
    juce::String songName() const       { return name; }
    const Song* song() const noexcept   { return current.get(); }
    const Song* master() const noexcept { return finished.get(); } ///< As it was at the last measuring.
    double heardSeconds() const         { return heard.empty() ? 0.0 : (double) (heard.size() / 2) / heardRate; }

    void openSong (const juce::File&);
    void startListening();   ///< Remembers what the DAW plays from now on.
    void finishListening();
    void closeSong();
    void setLevel();         ///< Measures the song again and sets trim and push.
    void saveMaster (const juce::File&);
    juce::File lastSaved() const { return savedFile; }
    juce::String suggestedFileName() const;
    float originalStaysQuieterBy() const { return originalMissing; } ///< dB that the original has no room for.
    juce::File songFolder() const { return folder; }

    /// The report belongs to the current settings.
    bool hasReport() const;
    bool isEstimate() const { return estimate; } ///< Settings changed without the song at hand.
    Report report() const;

    // Playing the opened song through the plugin.
    bool canPlay() const { return current != nullptr && fromFile; }
    void play (bool shouldPlay);
    bool isPlaying() const noexcept { return playing; }
    double playPosition() const;                 ///< 0 to 1.
    void setPlayPosition (double part);

    void chooseDestination (const juce::String& id);
    void chooseStyle (const juce::String& id);
    void setStrength (float);
    juce::String destinationId() const;
    juce::String styleId() const;
    float strength() const;
    bool isStyleEdited() const;
    float highestShortTermAllowed() const;       ///< 0 where there is no rule.

    // The signal path between input and loudness.
    Order order() const noexcept { return processing.order(); }
    void setOrder (const Order&);
    struct Path { juce::String name, note; Order order; struct Routed { int stage; Route route; float mix; }; std::vector<Routed> routed; };
    static const std::vector<Path>& paths();     ///< Useful ones to start from. The first is the usual one.
    void choosePath (const Path&);
    bool isUsualPath() const;                    ///< Nothing about it has been changed.

    /// Listens to a song that sounds the way this one should, and sets the four
    /// tone gains to come as close as they can. Only the tone is taken from it.
    void matchTone (const juce::File& reference);
    bool canMatch() const { return current != nullptr && currentPhase == Phase::ready; }
    juce::String matchedTo() const;              ///< Name of that song. Empty once another style is chosen.

    /// The key of the song at hand, or of the last one. Empty while unknown or not clear.
    std::optional<SongKey> songKey() const;
    bool isKeyUnclear() const { return keySearched && current != nullptr && ! songKey(); }

    // --- BG Vocal Lab in the same song -----------------------------------------

    struct Vocals { int count = 0; float gainDb = 0.0f; }; ///< With several, the mean of their output gains.
    Vocals vocals() const;
    void nudgeVocals (float dB) { link.nudgeVoices (dB); }
    bool vocalHasChanged() const; ///< Since the song was heard, so its level is out of date.
    void syncWithVocals();        ///< Driven by a timer, or by tests.

    /// Brings the original to the loudness of the master, as far as it has room.
    void updateOriginalGain();

    std::atomic<float> interfaceScale { 0.0f };
    std::atomic<bool>  advancedView { false };

    // --- For the host --------------------------------------------------------

    void prepareToPlay (double sampleRate, int) override;
    void releaseResources() override {}
    void reset() override { processing.restart(); }
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypass; }
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &hostSong; }
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                              { return true; }
    const juce::String getName() const override                  { return JucePlugin_Name; }
    bool acceptsMidi() const override                            { return false; }
    bool producesMidi() const override                           { return false; }
    double getTailLengthSeconds() const override                 { return 0.0; }
    int  getNumPrograms() override                               { return 1; }
    int  getCurrentProgram() override                            { return 0; }
    void setCurrentProgram (int) override                        {}
    const juce::String getProgramName (int) override             { return "Default"; }
    void changeProgramName (int, const juce::String&) override   {}

private:
    void timerCallback() override;
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int index, bool starting) override;

    void applyValues (const std::vector<float>&);
    void takeSong (std::shared_ptr<const Song>, const juce::String& songName, bool isFile);
    void settingsChanged();
    void runInBackground (std::function<void()>);
    void stopWork();
    void remember (const juce::AudioBuffer<float>&, int samples) noexcept;
    void fillFromSong (juce::AudioBuffer<float>&) noexcept;
    void drainMemory();
    void fail (const juce::String&);

    Chain processing;
    std::vector<std::vector<SlotParameter*>> stageParameters; // Owned by the AudioProcessor base.
    SlotParameter* bypass = nullptr;

    mutable std::recursive_mutex notesLock; ///< Hosts may load and save on any thread. Guards the next lines.
    juce::String destination, style, matched;
    float styleStrength = 1.0f;
    std::optional<Report> measured;
    std::vector<float> measuredValues; ///< The settings that the report belongs to.
    bool estimate = false;
    std::optional<SongKey> foundKey;
    bool heardFromDaw = false, vocalChanged = false; ///< About the song that the report belongs to.

    Phase currentPhase = Phase::empty;
    juce::String lastProblem, name;
    juce::File savedFile, folder;
    float originalMissing = 0.0f;
    bool fromFile = false, applying = false;
    std::shared_ptr<const Song> current, finished;
    double changedAt = -1.0; ///< When the settings last changed, until the song is measured again.
    int work = 0;            ///< Number of the newest job. Results of older ones are dropped.
    bool keySearched = false;

    HostSong hostSong;
    link::Member link { link::Member::Kind::master };
    using Changes = std::map<std::uint32_t, std::uint32_t>; ///< How often each vocal has changed.
    std::optional<Changes> whileListening;
    Changes knownVocals;
    bool vocalsComplete = false; ///< No others belong to the song that was heard. Unknown after a project was opened.
    juce::TimedCallback linkTimer { [this] { syncWithVocals(); } };

    // Audio thread, playing.
    juce::SpinLock playLock;
    std::shared_ptr<const Song> playSong;
    std::int64_t playAt = 0;
    std::array<juce::WindowedSincInterpolator, 2> resamplers;
    std::atomic<bool> playing { false };
    std::atomic<double> playPart { 0.0 };

    // Audio thread to message thread, listening.
    std::unique_ptr<juce::AbstractFifo> memory;
    std::vector<float> memoryData;
    std::atomic<bool> remembering { false }, songStarted { false }, songEnded { false }, memoryOverflow { false };
    std::int64_t expectedPosition = -1;
    std::int64_t silentFor = 0;
    std::vector<float> heard; ///< Interleaved.
    double heardRate = 48000.0;

    Mastering mastering;
    juce::ThreadPool worker { juce::ThreadPoolOptions{}.withNumberOfThreads (1).withThreadName ("Mastering") };

    JUCE_DECLARE_WEAK_REFERENCEABLE (MasterProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterProcessor)
};

} // namespace bgvl::master
