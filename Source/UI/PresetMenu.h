#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"

namespace bgvl::ui
{

/// Asks for a name in a small bubble next to `target`. `done` runs only for a
/// name that is not empty.
void askForName (juce::Component& target, const juce::String& suggestion, std::function<void (const juce::String&)> done);

/// The preset row above every module: previous, name, next, save.
class ModulePresetBar final : public juce::Component
{
public:
    ModulePresetBar (PluginProcessor&, int slot);

    void update();
    void resized() override;

private:
    std::vector<ModulePreset> all() const;
    void step (int direction);
    void showList();
    void save();

    PluginProcessor& processor;
    const int slot;
    PresetPicker picker;
    juce::TextButton saveButton { "Save" };
};

} // namespace bgvl::ui
