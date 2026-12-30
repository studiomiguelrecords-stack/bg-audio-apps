#pragma once

#include "../Plugin/PluginProcessor.h"
#include "ChainStrip.h"
#include "ModulePanel.h"
#include "PresetMenu.h"
#include "SimpleView.h"

namespace bgvl::ui
{

/// The plugin window. Laid out once at a fixed base size and scaled as a whole,
/// so it stays sharp and keeps its proportions at any size.
class Editor final : public juce::AudioProcessorEditor, private juce::Timer, private juce::ChangeListener
{
public:
    static constexpr int kBaseWidth = 1080, kBaseHeight = 760;

    explicit Editor (PluginProcessor&);
    ~Editor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /// Opens a module. -1 shows the empty state.
    void selectSlot (int slot);

    /// Moves meters and displays forward. Driven by a timer, or by tests.
    void refresh (double frameSeconds);

    /// Simple: styles and one knob per module. Advanced: everything.
    void showAdvanced (bool advanced);

    /// Opens a VST3 file into the chain and shows its window. Returns the slot, or -1.
    int addPluginFile (const juce::String& path, std::optional<int> lane = {});
    void openHostedWindow (int slot);

    /// Listens to the voice for a few seconds, then sets the trim.
    void startAutoLevel();

    ChainStrip& chainStrip() noexcept { return strip; }
    SimpleView& simpleView() noexcept { return simple; }

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void showMode();
    void paintContent (juce::Graphics&);
    void layOutContent();
    void browseForPlugin (std::optional<int> lane = {});
    void addPlugin (const juce::PluginDescription&, std::optional<int> lane);
    void placePanel();
    juce::Rectangle<int> panelFrame() const;
    void showProblem (const juce::String& title, const juce::String& text);
    void closeStaleWindows();
    void listenForLevel (float peakDb);
    void finishAutoLevel();

    struct Content final : juce::Component
    {
        explicit Content (Editor& e) : editor (e) {}
        void paint (juce::Graphics& g) override { editor.paintContent (g); }
        Editor& editor;
    };

    PluginProcessor& processor;
    Look look;
    Content content { *this };
    juce::TooltipWindow tooltips { this, 700 };

    juce::TextButton simpleButton { "Simple" }, advancedButton { "Advanced" }, autoLevel { "Auto Level" };
    juce::TextButton liveButton { "Live" }, mixButton { "Mix" }, bypassButton { "Bypass" };
    juce::ButtonParameterAttachment bypassAttachment;
    juce::Label latencyLabel;

    LevelView inputLevel, outputLevel;
    Knob trimKnob, gainKnob, ceilingKnob;
    ChainStrip strip;
    SimpleView simple;
    std::unique_ptr<ModulePanel> panel;
    std::unique_ptr<ModulePresetBar> presetBar;
    std::map<int, std::unique_ptr<HostedWindow>> hostedWindows;
    PluginPicker picker;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<MeterReader> readers { (std::size_t) processor.modules().size() };

    static constexpr std::size_t kLevelSteps = 600;  // Six seconds of voice, in steps of 10 ms.
    static constexpr double kLevelPatience = 25.0;   // Give up after this many seconds.
    static constexpr float kLevelTargetDb = -9.0f;
    std::vector<float> heardPeaks;
    double listening = -1.0; ///< Seconds since the start, or negative.
    double messageLeft = 0.0, sinceSlowChecks = 0.0;

    int selected = -1;
    int shownLatency = -1;
    double shownRate = 0.0, lastFrame = 0.0;
};

} // namespace bgvl::ui
