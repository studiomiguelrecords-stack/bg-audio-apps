#pragma once

#include "../Plugin/PluginProcessor.h"
#include "ChainStrip.h"
#include "ExportView.h"
#include "ModulePanel.h"
#include "PresetMenu.h"
#include "SimpleView.h"
#include "SyncView.h"
#include "TracksView.h"
#include "VoiceCard.h"

namespace bgvl::ui
{

/// The plugin window. Laid out once at a fixed base size and scaled as a whole,
/// so it stays sharp and keeps its proportions at any size.
class Editor final : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer, private juce::ChangeListener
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

    /// Easy Mix and a strip for every incoming track.
    void showTracks();

    /// Doubles in time with the lead.
    void showSync();

    /// Recordings in, finished stems out. The standalone app has a button for it.
    void showExport (bool visible = true);
    ExportView& exportView() noexcept { return stems; }

    /// Opens a VST3 file into the chain and shows its window. Returns the slot, or -1.
    int addPluginFile (const juce::String& path, std::optional<int> lane = {});
    void openHostedWindow (int slot);

    /// Listens to the voice, then fits the chain to it. Shows the last result if there is one.
    void startVoiceCheck();
    VoiceCard& voiceCard() noexcept { return card; }

    // The beat of the song, dropped anywhere on the window: its key is found.
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override            { dropHint.setVisible (false); }
    void filesDropped (const juce::StringArray&, int, int) override;

    ChainStrip& chainStrip() noexcept { return strip; }
    SimpleView& simpleView() noexcept { return simple; }
    TracksView& tracksView() noexcept { return tracks; }

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void showMode();
    void showView();
    void paintContent (juce::Graphics&);
    void layOutContent();
    void browseForPlugin (std::optional<int> lane = {});
    void addPlugin (const juce::PluginDescription&, std::optional<int> lane);
    void placePanel();
    juce::Rectangle<int> panelFrame() const;
    void showProblem (const juce::String& title, const juce::String& text);
    void closeStaleWindows();
    void placeCard();
    void showHistory();
    void chooseBeat();
    bool isStandalone() const { return processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone; }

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

    juce::TextButton simpleButton { "Simple" }, advancedButton { "Advanced" }, tracksButton { "Tracks" }, syncButton { "Sync" }, chooseButton { "Choose tracks" }, voiceButton { "Voice Check" };
    juce::TextButton undoButton { "undo" }, redoButton { "redo" }, sideA { "A" }, sideB { "B" }, copySide { "Copy" }, compareButton { "Compare" };
    juce::TextButton liveButton { "Live" }, mixButton { "Mix" }, bypassButton { "Bypass" }, exportButton { "Export stems" };
    juce::ButtonParameterAttachment bypassAttachment;
    juce::Label latencyLabel;

    LevelView inputLevel, outputLevel;
    Knob trimKnob, gainKnob, ceilingKnob;
    ChainStrip strip;
    SimpleView simple;
    TracksView tracks;
    SyncView syncPage;
    VoiceCard card;
    ExportView stems;
    struct DropHint final : juce::Component { void paint (juce::Graphics&) override; juce::String text; } dropHint;
    std::unique_ptr<ModulePanel> panel;
    std::unique_ptr<ModulePresetBar> presetBar;
    std::map<int, std::unique_ptr<HostedWindow>> hostedWindows;
    PluginPicker picker;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<MeterReader> readers { (std::size_t) processor.modules().size() };

    double sinceSlowChecks = 0.0;
    juce::String shownHistory;

    int selected = -1;
    int shownLatency = -1;
    juce::String connected; ///< What the top bar says about BG Master Lab.
    double shownRate = 0.0, lastFrame = 0.0;
};

} // namespace bgvl::ui
