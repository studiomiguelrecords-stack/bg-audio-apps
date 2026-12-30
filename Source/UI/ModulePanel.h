#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"

namespace bgvl::ui
{

/// Everything one module can do, shown when its tile is selected.
/// Height at the bottom of the EQ graph that belongs to the floating controls.
inline constexpr int kEqControlsHeight = 138;

class ModulePanel : public juce::Component
{
public:
    /// What the module measured, step by step. Several may come per frame, or none.
    virtual void push (const MeterTrack::Step&) {}

    /// Called once per frame, after push().
    virtual void update (double frameSeconds) = 0;

    /// Opens the window of a hosted plugin. Set by the editor.
    std::function<void()> onOpenWindow;

    static std::unique_ptr<ModulePanel> create (PluginProcessor& processor, int slot);
};

std::unique_ptr<ModulePanel> createEqPanel (PluginProcessor& processor, int slot);

/// Saturator, air, delay and doubler: a picture above a row of controls.
std::unique_ptr<ModulePanel> createGraphPanel (PluginProcessor& processor, int slot);

} // namespace bgvl::ui
