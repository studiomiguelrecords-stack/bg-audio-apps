#pragma once

#include "../Tracks/ChainReader.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <optional>

namespace bgvl
{

/// The tracks of the song, for hosts that let a plugin see and connect them.
/// Message thread only.
class HostTracks
{
public:
    struct Track
    {
        juce::String id, name;
        int  input = -1;     ///< Input of this plugin that it arrives on, or -1.
        bool audio = false;  ///< Has recordings on it.
        bool own = false;    ///< The track that this plugin sits on.
        bool away = false;   ///< Does not go to the master, so somebody has already sent it elsewhere.
        bool lab = false;    ///< Has a BG Vocal Lab of its own, so it is left to that one.
    };

    virtual ~HostTracks() = default;

    /// In the order of the song. Leaves out tracks that would feed back.
    /// Empty when the host does not allow this.
    virtual std::vector<Track> list() = 0;

    /// Afterwards exactly these tracks arrive here, each on an input of its own
    /// and heard only through the plugin. The first new ones get the first free inputs.
    /// `after` runs when they are connected, still inside the host's undo step.
    virtual bool connect (const std::vector<juce::String>& ids, const std::function<void()>& after) = 0;

    /// The plugins that a voice passes before it reaches this input, in order.
    virtual std::vector<chainreader::Plugin> chain (int /*input*/) { return {}; }

    /// How far each of them turns the voice down at this moment, in dB. Negative: it does not say.
    virtual std::vector<float> reductions (int /*input*/) { return {}; }

    /// Why a beat should not go through this plugin: what comes after it would change the beat. Empty: it can.
    virtual juce::String beatTrouble() { return {}; }

    // --- What the names say --------------------------------------------------

    static std::optional<Role> roleFromName (const juce::String& name);
    static bool isVocal (const juce::String& name);
    static bool isBeat (const juce::String& name); ///< The whole music on one track.
    static bool isInstrument (const juce::String& name);

    /// Input 1 belongs to the plugin's own track if that has recordings.
    static int freeInputs (const std::vector<Track>&);

    struct Suggestion
    {
        std::vector<juce::String> ids;
        std::vector<juce::String> mains;
        std::vector<juce::String> beats; ///< Not among `ids`. Only what fits beside them.
        bool sure = false; ///< The names say that these are vocals.
    };
    static Suggestion suggest (const std::vector<Track>&);
};

/// REAPER hands its functions to VST3 plugins that ask for them.
class ReaperTracks final : public HostTracks, public juce::VST3ClientExtensions
{
public:
    ReaperTracks();
    ~ReaperTracks() override;

    void setIHostApplication (Steinberg::FUnknown*) override;
    std::vector<Track> list() override;
    bool connect (const std::vector<juce::String>& ids, const std::function<void()>& after) override;
    std::vector<chainreader::Plugin> chain (int input) override;
    std::vector<float> reductions (int input) override;
    juce::String beatTrouble() override;

    /// Tells the songs apart that are open at once. Null in other hosts.
    const void* song() const;

private:
    struct Api;
    std::unique_ptr<Api> api;
};

} // namespace bgvl
