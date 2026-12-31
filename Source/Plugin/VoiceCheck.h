#pragma once

#include "../Voice/Recorder.h"
#include "../Voice/VoiceAnalysis.h"
#include "SlotParameter.h"

#include <juce_events/juce_events.h>

namespace bgvl
{

class PluginProcessor;

/// Work for one background thread at a time. Waits for it when destroyed.
class Job final : private juce::Thread
{
public:
    explicit Job (const juce::String& name) : Thread (name) {}
    ~Job() override { cancel(); }

    /// The work looks at the flag from time to time and stops when it is set.
    void run (std::function<void (const std::atomic<bool>& stop)> w)
    {
        cancel();
        work = std::move (w);
        stop = false;
        startThread (Priority::low);
    }
    void cancel() { stop = true; stopThread (-1); }
    bool isBusy() const { return isThreadRunning(); }

private:
    void run() override { work (stop); }
    std::function<void (const std::atomic<bool>&)> work;
    std::atomic<bool> stop { false };
};

/// Listens to the voice for about ten seconds and fits the chain to it: level,
/// tone, harshness, where the "s" begins, and the noise of the room. Says what
/// it did, and every point can be switched off again. Message thread only.
class VoiceCheck
{
public:
    explicit VoiceCheck (PluginProcessor&);

    enum class State { idle, listening, thinking, done, failed };
    enum class Kind { level, tone, harsh, ess, noise };

    struct Item
    {
        Kind kind;
        juce::String title, detail;
        struct Set { SlotParameter* parameter; float before, after; };
        std::vector<Set> sets;               ///< For everything but `ess` and `noise`.
        float value = 0.0f;                  ///< For those two.
        std::vector<std::pair<int, float>> old; ///< What the modules had, by slot.
    };

    void start (bool applyWhenDone = true);
    void finish();  ///< Enough heard.
    void cancel();
    void update();  ///< Ten times a second.

    State now() const { return state; }
    bool isBusy() const { return state == State::listening || state == State::thinking; }
    float progress() const;                  ///< 0 to 1 while listening.
    bool canFinish() const { return state == State::listening && recorder.seconds() >= kLeast; }
    const juce::String& text() const { return says; }

    const std::vector<Item>& items() const { return found; }
    bool isOn (std::size_t item) const;
    void setOn (std::size_t item, bool);

    /// For Mix it all, which waits for the result and sets the levels itself.
    int  apply (bool withLevel);             ///< Returns the number of changes.
    void takeBack();

    static constexpr double kEnough = 10.0, kLeast = 3.0; ///< Seconds of voice.
    static constexpr float kTargetDb = -9.0f;

    // --- Audio thread
    void hear (const float* left, const float* right, int length) noexcept { recorder.write (left, right, length); }

private:
    void set (const Item&, bool on);

    PluginProcessor& processor;
    Recorder recorder;
    State state = State::idle;
    juce::String says;
    std::vector<Item> found;
    voice::Report report;
    std::atomic<bool> ready { false };
    bool applies = true, waits = false;
    double lastSeconds = 0.0, lastSound = 0.0;
    Job job { "BG Vocal Lab voice check" };      ///< Last, so that it ends first.

    JUCE_DECLARE_NON_COPYABLE (VoiceCheck)
};

} // namespace bgvl
