#pragma once

#include "../Engine/ChainController.h"
#include "../Link/Link.h"
#include "../Modules/Cleanup.h"
#include "../Modules/DeEsser.h"
#include "../Modules/Delay.h"
#include "../Tracks/TrackMixer.h"
#include "../Voice/VoiceFit.h"
#include "BeatKey.h"
#include "HostedPlugin.h"
#include "HostTracks.h"
#include "MixAll.h"
#include "Presets.h"
#include "SlotParameter.h"
#include "VocalSync.h"
#include "VoiceCheck.h"

namespace bgvl
{

/// Connects the engine to the plugin host.
class PluginProcessor final : public juce::AudioProcessor, private juce::Timer, private juce::AudioProcessorListener
{
public:
    using ChangeDetails = juce::AudioProcessorListener::ChangeDetails; // Both bases have it.

    PluginProcessor();
    ~PluginProcessor() override;

    // --- For the interface ---------------------------------------------------

    ModulePool& modules() noexcept { return pool; }
    SlotParameter& parameter (int slot, int index) const { return *slotParameters[static_cast<std::size_t> (slot)][static_cast<std::size_t> (index)]; }
    SlotParameter& bypassParameter() const               { return *bypass; }
    SlotParameter* findParameter (const juce::String& id) const;
    LevelMeter& outputMeter() noexcept { return engine.outputMeter; }

    std::vector<int> chainOrder() const { return chain.order(); }
    Routing routing() const             { return chain.routing(); }
    Quality quality() const             { return chain.quality(); }

    /// All tell the host about the new latency and that the project changed.
    void setChainOrder (std::vector<int> order);
    void setRouting (Routing);
    void setQuality (Quality);

    juce::ChangeBroadcaster chainChanges; ///< Order or mode changed, from any source.

    std::atomic<float> interfaceScale { 0.0f };
    std::atomic<int>   selectedSlot { 0 };
    std::atomic<bool>  advancedView { false }, tracksView { false }, syncView { false }; ///< None: the simple view.

    // --- Undo, redo and two sounds to compare. Message thread only. -------------

    struct SoundState;

    /// Everything that changes while it lives is one step back. Nested ones count
    /// as part of the outermost.
    class Edit
    {
    public:
        Edit (PluginProcessor&, juce::String name);
        ~Edit();
    private:
        PluginProcessor& processor;
        juce::String label;
        std::unique_ptr<SoundState> before;
        JUCE_DECLARE_NON_COPYABLE (Edit)
    };
    /// Changes that are not the user's own make no step.
    struct Quiet
    {
        explicit Quiet (PluginProcessor& p) : processor (p) { ++p.quietly; }
        ~Quiet() { --processor.quietly; }
        PluginProcessor& processor;
        JUCE_DECLARE_NON_COPYABLE (Quiet)
    };

    bool canUndo() const;
    bool canRedo() const;
    juce::String undoLabel() const; ///< What would be undone.
    juce::String redoLabel() const;
    void undo();
    void redo();
    void undoMixAll();
    void wholeSongMixed (const SoundState& before); ///< Mix it all has finished.
    SoundState capture() const;

    int  side() const noexcept { return activeSide; } ///< 0 is A, 1 is B.
    void switchSide();
    void copySide();                ///< This sound to the other side as well.

    /// The untouched voice, as loud as the finished one. For the ear only: never saved, never in an export.
    void setComparing (bool c) noexcept { comparing.store (c, std::memory_order_relaxed); }
    bool isComparing() const noexcept   { return comparing.load (std::memory_order_relaxed); }

    // --- The voice itself, whatever the style ------------------------------------

    SlotParameter& voiceParameter (int index) const { return *voiceParameters[static_cast<std::size_t> (index)]; }
    const VoiceFit& voiceFit() const noexcept { return fit; }
    VoiceCheck& voiceCheck() noexcept { return check; }
    BeatKey& beatKey() noexcept { return keyOfBeat; }
    void openBeat (const juce::File& f) { keyOfBeat.open (f); }

    /// What every style takes from this voice. `before`: what the modules get back
    /// when a value goes away and no style says otherwise.
    VoiceProfile voiceProfile() const;
    void setVoiceProfile (const VoiceProfile&, const std::vector<std::pair<int, float>>& before = {});

    // --- Incoming tracks -------------------------------------------------------

    TrackMixer& tracks() noexcept { return mixer; }
    SlotParameter& trackParameter (int track, int index) const { return *trackParameters[static_cast<std::size_t> (track)][static_cast<std::size_t> (index)]; }
    SlotParameter& globalParameter (int index) const           { return *trackParameters.back()[static_cast<std::size_t> (index)]; }
    bool isTrackConnected (int track) const;   ///< The host has switched this input on.
    bool wasTrackHeard (int track) const noexcept { return trackSeen[static_cast<std::size_t> (track)].load (std::memory_order_relaxed); }
    bool isSongPlaying() const noexcept { return songPlaying.load (std::memory_order_relaxed); }

    /// A main voice goes through the style's chain and leads the mix. The others stand behind it.
    bool isMain (int track) const;
    void setMain (int track, bool main);
    void setRole (int track, Role role);
    bool isBeat (int track) const { return trackParameter (track, TrackStrip::beat).natural() >= 0.5f; }
    void setBeat (int track, bool); ///< The music instead of a voice.

    HostTracks& hostTracks() noexcept { return *songTracks; }
    void setHostTracks (std::unique_ptr<HostTracks> t) { songTracks = std::move (t); }

    /// Connects exactly these tracks of the song, and says which are main voices.
    /// `beats` are among `ids`: the music, which only makes room for the lead.
    bool useTracks (const std::vector<juce::String>& ids, const std::vector<juce::String>& mains, const std::vector<juce::String>& beats = {});

    /// Once per project, when the plugin has nothing to work with yet: connects
    /// the tracks whose names say that they are vocals.
    enum class Offer { nothing, connected, ask };
    Offer offerTracks();

    // --- The plugins on the tracks' own chains. Message thread only. -----------

    void readChain (int track);        ///< Looks again at what comes before this input.
    void watchReductions();            ///< While listening: notes how hard the compressors work.
    const chainreader::Report& chainOf (int track) const { return chains[static_cast<std::size_t> (track)]; }

    // --- Easy Mix. Message thread only. ----------------------------------------

    enum class EasyMode { automatic, presets, advanced };
    using EasyMix = Session::EasyMix;
    EasyMix easyMix() const;
    void setEasyMix (const EasyMix&);          ///< Remembers the choices. Changes no sound.
    void startEasyListening();
    int  finishEasyListening();                ///< Reads what was heard. Returns how many tracks sang.
    void applyEasyMix();                       ///< Sets every track that is in use.
    bool canUndoEasyMix() const { return ! beforeEasyMix.empty(); }
    void undoEasyMix();                        ///< Back to before the first change since the last undo or listening.

    // --- BG Master Lab in the same song. Message thread only. ------------------

    bool isLinked() const { return link.partners() > 0; }
    std::optional<SongKey> masterKey() const { return link.songKey(); }
    std::optional<SongKey> songKey() const { return keyOfBeat.key() ? keyOfBeat.key() : masterKey(); } ///< From the beat, or else from the master.
    std::optional<SongKey> offeredKey() const; ///< That key, while the user has neither set nor declined it.
    void useKey (SongKey);
    void declineKey (SongKey);
    void syncWithMaster();                     ///< Driven by a timer, or by tests.

    VocalSync& vocalSync() noexcept { return sync; }
    MixAll& mixAll() noexcept { return allInOne; }
    const void* song() const { return reaper.song(); }

    // --- Parallel lanes. Message thread only. --------------------------------

    /// Fills the first free lane from a template. Returns the lane, or -1.
    int  addLane (const LaneTemplate&);
    bool canAddLane (const LaneTemplate&) const; ///< A lane is free, and so are the modules it needs.
    void removeLane (int lane);
    juce::String laneName (int lane) const;      ///< Says what the lane does: "Echo", "Width".
    SlotParameter& laneParameter (int lane, int index) const { return parameter (pool.laneIndex (lane), index); }

    // --- Presets. Message thread only. ---------------------------------------

    /// The user's own plugins stay in the chain when a factory preset is loaded.
    void loadPreset (const ChainPreset&);
    void loadModulePreset (int slot, const ModulePreset&);

    juce::String presetId() const;
    juce::String presetName() const;           ///< Empty when the chain did not come from a preset.
    juce::String modulePresetName (int slot) const;
    bool isPresetEdited() const;               ///< Turning a module up or down does not count as editing.
    bool isModulePresetEdited (int slot) const;

    ModulePreset captureModule (int slot, const juce::String& name) const;

    // --- Amounts: one control for how much a module does ----------------------

    /// 1 is the module as designed, 0 is neutral. Scales the module's own
    /// settings, never a dry/wet blend, so nothing smears.
    static bool hasAmount (ModuleType) noexcept;
    float amount (int slot) const;
    void  setAmount (int slot, float newAmount);
    void  amountGesture (int slot, bool begin);

    // --- Other makers' plugins. Message thread only. ---------------------------

    PluginCatalog& catalog() { return *sharedCatalog; }

    /// Loads into the first free place, after `afterSlot`, on that module's lane
    /// unless one is named. Returns the slot, or
    /// -1 with a reason in `problem`.
    int  addHosted (const juce::PluginDescription&, int afterSlot, juce::String& problem, std::optional<int> lane = {});
    void removeHosted (int slot);

    std::shared_ptr<HostedPlugin> hosted (int slot) const; ///< Null while missing or empty.
    juce::String hostedName (int slot) const;
    juce::String hostedProblem (int slot) const;

    Session captureSession() const;
    void    applySession (const Session&);

    // --- For the host --------------------------------------------------------

    void prepareToPlay (double sampleRate, int maximumBlockSize) override;
    void releaseResources() override {}
    void reset() override { for (auto& line : beatLine) std::fill (line.begin(), line.end(), 0.0f); mixer.restart(); fit.reset(); fitPhase = 0; engine.restart(); }
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &reaper; }
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypass; }

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool   acceptsMidi() const override          { return false; }
    bool   producesMidi() const override         { return false; }
    double getTailLengthSeconds() const override;
    void   setNonRealtime (bool) noexcept override;

    int  getNumPrograms() override                               { return 1; }
    int  getCurrentProgram() override                            { return 0; }
    void setCurrentProgram (int) override                        {}
    const juce::String getProgramName (int) override             { return "Default"; }
    void changeProgramName (int, const juce::String&) override   {}

private:
    void applyRouting (Routing, Quality, bool editedByUser);
    void timerCallback() override;

    // What the user changes by hand. Automation makes no gestures: it is part of the song.
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override;
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index) override;

    /// Everything that is not input, output or bypass, unless `everything`.
    void applyValues (const std::vector<Session::Value>&, bool everything);
    Routing usableRouting (const Session&) const;
    bool isHosted (int slot) const { return pool[slot].info().type == ModuleType::hosted; }

    struct AmountState { float amount = 1.0f; std::vector<float> anchor; bool operator== (const AmountState&) const = default; };
    std::vector<float> moduleValues (int slot) const;
    std::vector<float> scaled (int slot, const std::vector<float>& anchor, float amount) const;
    bool holds (int slot, const std::vector<float>& values) const;
    float amountLocked (int slot) const;

    struct HostedState
    {
        std::shared_ptr<HostedPlugin> plugin;
        juce::PluginDescription description;
        juce::MemoryBlock savedState; ///< Kept while the plugin itself is missing.
        juce::String problem;
        bool used = false;
    };
    std::vector<SlotParameter*> soundParameters() const;
    void goTo (const SoundState& from, const SoundState& to);
    void record (const juce::String& label, SoundState before, SoundState after, bool whole = false);
    void forgetSteps();
    ChainPreset fitted (ChainPreset) const; ///< With what this voice needs.

    void restoreHosted (const std::vector<Session::Hosted>&);
    void bringBack (int slot);
    void clearHosted (int slot);

    /// The beat goes around the plugin and has to arrive as late as the voices.
    void addBeat (juce::AudioBuffer<float>&, int from, int length, int channels) noexcept;
    static constexpr int kBeatLine = 1 << 17;
    std::array<std::vector<float>, kMaxChannels> beatLine;
    int beatAt = 0, beatLeft = 0;

    static BusesProperties buses();
    float styleGainDb (float loudWordsDb) const; ///< How much louder the chain makes a voice.
    /// How much of a module of the style is still needed after the main voices' own plugins.
    float stillNeeded (int slot) const;
    void levelTrackFx (easymix::Result&, float loudWordsDb) const;

    ModulePool pool;
    Engine engine { pool };
    ChainController chain { pool, engine };

    std::vector<std::vector<SlotParameter*>> slotParameters; // Owned by the AudioProcessor base.
    SlotParameter* bypass = nullptr;

    VoiceFit fit;
    int fitPhase = 0;
    std::vector<SlotParameter*> voiceParameters;
    std::atomic<bool> comparing { false };

    TrackMixer mixer;
    std::vector<std::vector<SlotParameter*>> trackParameters; ///< One list per track, then the global one.
    std::array<std::atomic<bool>, kTracks> trackSeen {};
    std::atomic<bool> songPlaying { true };
    /// Belongs to the host's side of the plugin, so it stays when a test replaces `songTracks`.
    ReaperTracks reaper;
    struct Relay final : HostTracks
    {
        explicit Relay (HostTracks& t) : to (t) {}
        std::vector<Track> list() override { return to.list(); }
        bool connect (const std::vector<juce::String>& ids, const std::function<void()>& after) override { return to.connect (ids, after); }
        std::vector<chainreader::Plugin> chain (int input) override { return to.chain (input); }
        std::vector<float> reductions (int input) override { return to.reductions (input); }
        juce::String beatTrouble() override { return to.beatTrouble(); }
        HostTracks& to;
    };
    std::unique_ptr<HostTracks> songTracks = std::make_unique<Relay> (reaper);

    std::vector<Delay*> delays; ///< Follow the tempo of the song.

    mutable std::recursive_mutex notesLock; ///< Guards what follows. Never taken by the audio thread.
    std::vector<AmountState> amounts;
    std::vector<juce::String> modulePresetNames;
    juce::String currentPresetId, currentPresetName;
    std::shared_ptr<const ChainPreset> currentPreset;
    VoiceProfile profile;
    std::vector<HostedState> hostedStates;
    EasyMix easy;
    bool mainsChosen = false, tracksOffered = false;
    std::vector<Session::Value> beforeEasyMix;
    std::vector<std::pair<int, float>> amountsBeforeEasyMix;
    std::array<chainreader::Report, kTracks> chains;
    std::array<std::vector<std::vector<float>>, kTracks> reductionsSeen; ///< For every plugin of every chain.

    int declinedKey = -1;

    link::Member link { link::Member::Kind::voice };
    VocalSync sync { [this] (int track) { return isMain (track); }, [this] { link.voiceChanged(); updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); } };

    MixAll allInOne { *this };
    VoiceCheck check { *this };
    BeatKey keyOfBeat;

    struct Step;
    std::vector<Step> steps;
    std::size_t stepsDone = 0;               ///< Those after it can be redone.
    std::array<std::unique_ptr<SoundState>, 2> sides;
    int activeSide = 0, editDepth = 0;
    std::atomic<int> quietly { 0 };          ///< Some hosts open projects on a thread of their own.
    std::set<int> gestures, touched;         ///< Controls held now, and since the first was taken.
    std::unique_ptr<SoundState> gestureStart;
    juce::String gestureLabel;
    bool gestureChangedAll = false;

    std::map<int, float> beforeGesture;
    std::atomic<bool> wasLinked { false };
    juce::TimedCallback linkTimer { [this] { syncWithMaster(); } };

    juce::SharedResourcePointer<PluginCatalog> sharedCatalog;
    std::shared_ptr<PlayHeadRelay> playHeadRelay = std::make_shared<PlayHeadRelay>();

    JUCE_DECLARE_WEAK_REFERENCEABLE (PluginProcessor)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)
};

struct PluginProcessor::SoundState
{
    std::vector<float> values;
    Routing routing;
    std::vector<AmountState> amounts;
    std::vector<juce::String> moduleNames;
    juce::String presetId, presetName;
    std::shared_ptr<const ChainPreset> preset;
    std::vector<HostedState> hosted;
    VoiceProfile voice;
    int side = 0;

    bool sameAs (const SoundState&) const;
};

struct PluginProcessor::Step { juce::String label; SoundState before, after; double time = 0.0; bool whole = false; };

} // namespace bgvl
