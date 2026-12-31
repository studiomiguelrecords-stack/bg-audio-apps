#pragma once

#include <juce_events/juce_events.h>

#include <array>
#include <mutex>
#include <optional>
#include <vector>

namespace bgvl
{

class PluginProcessor;

/// One button for everything: plays along with the song once, and then sets, in
/// this order, input levels, timing, key, the balance around the chosen style,
/// the effects, and the side-chain. Message thread only.
class MixAll
{
public:
    explicit MixAll (PluginProcessor&);
    ~MixAll();

    enum class State { idle, waiting, hearing, working, done, failed };
    enum Step { levels, timing, key, mix, effects, sideChain, numSteps };
    static constexpr const char* stepNames[numSteps] { "Levels", "Timing", "Key", "Mix", "Effects", "Side-chain" };
    enum class Mark { open, set, skipped };

    void start();
    void finish();  ///< Enough heard: goes on with it.
    void cancel();
    void undo();    ///< Back to before start().
    bool canUndo() const { return ! joined.empty() && state == State::done; }
    void update();  ///< Ten times a second.

    State now() const { return state; }
    bool isBusy() const { return state == State::waiting || state == State::hearing || state == State::working; }
    double seconds() const { return heard; }
    const juce::String& text() const { return says; }
    const std::array<Mark, numSteps>& marks() const { return steps; }

private:
    struct Room { std::mutex lock; std::vector<PluginProcessor*> all; };
    struct Joined { PluginProcessor* plugin; int oldMode; float oldKey, oldScale; bool wasOn; std::vector<float> oldRoles; bool wasChecked = false; };

    std::vector<PluginProcessor*> others() const; ///< In the same song.
    bool stillOpen (const PluginProcessor*) const;
    void connectSong();  ///< Brings in the vocals and the beat of the song, where the host allows it.
    void disconnectSong();
    void apply();
    void fail (const juce::String&);
    void putBackModes();
    bool anyoneFollows() const; ///< Somebody besides the leads has sung, or has a plugin of their own.

    PluginProcessor& processor;
    juce::SharedResourcePointer<Room> room;
    State state = State::idle;
    std::array<Mark, numSteps> steps {};
    std::vector<Joined> joined; ///< This one first.
    struct Wiring { std::vector<juce::String> ids, mains, beats; };
    std::optional<Wiring> wiredBefore; ///< Empty: nothing was connected by the button.
    juce::String says, note;           ///< `note`: what could not be connected, and why.
    double heard = 0.0;
    int still = 0, lastMoments = 0;
    bool syncing = false;

    JUCE_DECLARE_NON_COPYABLE (MixAll)
};

} // namespace bgvl
