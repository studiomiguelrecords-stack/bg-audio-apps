#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"

namespace bgvl::ui
{

/// The view everyone starts with: pick a style, pick a role, sing. Below it one
/// knob per module, for more or less of what the style does.
class SimpleView final : public juce::Component
{
public:
    explicit SimpleView (PluginProcessor&);
    ~SimpleView() override;

    std::function<void (int slot)> onOpenModule;  ///< Show it in the detailed view.
    std::function<void (int slot)> onOpenWindow;  ///< A hosted plugin's own window.
    std::function<void (juce::Component& button)> onAddPlugin;
    std::function<void()> onChooseBeat;           ///< A beat file, to find the key.

    void refresh();
    void paint (juce::Graphics&) override;
    void resized() override;

    /// For the arrows: the next style, same role.
    void stepStyle (int direction);

private:
    class StyleTile;
    class MixButton;
    class ModuleControl;
    class LaneControl;

    void loadStyle (int style, int role);
    void rebuildModules();
    void showOwnPresets();
    void showOffer();
    void filterStyles();
    void layOutStyles();
    void refreshMix();
    void save();
    int  currentIndex() const; ///< Into the factory list, or -1.

    PluginProcessor& processor;
    int role = 0;

    juce::Rectangle<int> display, rack;
    juce::TextButton previous { "<" }, next { ">" };
    juce::OwnedArray<juce::TextButton> roleButtons;
    juce::TextButton ownButton { "My presets" }, saveButton { "Save" }, addPlugin { "+ Your plugin" };
    std::unique_ptr<ChoiceMenu> keyMenu, scaleMenu; ///< Shown while the chain is tuned.
    juce::TextButton useKey { "Yes" }, declineKey { "No" };
    std::optional<SongKey> offered; ///< Heard by BG Master Lab. The buttons are there while it is.
    juce::TextEditor search;
    juce::OwnedArray<juce::TextButton> genres; ///< The first shows all of them.
    int genre = 0;                             ///< Into `genres`.
    juce::TextButton starred { "star" }, beatFile { "Beat file..." };
    juce::String beatNote;                     ///< About the beat file, for a while.
    int beatNoteLeft = 0;
    juce::Viewport browser;
    juce::Component shelf;                     ///< Holds the tiles, inside the browser.
    std::unique_ptr<MixButton> mixButton;
    juce::TextButton undoMix { "Undo mix" };
    juce::String shownMix;
    std::vector<std::unique_ptr<StyleTile>> styles;
    std::vector<std::unique_ptr<ModuleControl>> controls;
    std::vector<std::unique_ptr<LaneControl>> lanes;

    juce::String shownId, shownName;
    bool shownEdited = false;
};

} // namespace bgvl::ui
