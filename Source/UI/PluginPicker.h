#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Theme.h"

namespace bgvl::ui
{

/// The list of the user's own VST3 effects, as a menu grouped by folder.
class PluginPicker
{
public:
    static constexpr int kFirstId = 1000, kBrowseId = 999;

    /// Item IDs from kBrowseId upwards belong to this menu.
    juce::PopupMenu buildMenu();

    /// Empty for anything that is not a plugin from the last menu.
    juce::String pathFor (int menuResult) const;

private:
    std::vector<PluginCatalog::Entry> entries;
};

/// The window of a hosted plugin. Keeps the plugin alive while it is open.
class HostedWindow final : public juce::DocumentWindow
{
public:
    HostedWindow (std::shared_ptr<HostedPlugin> plugin, const juce::String& name, juce::Component& near);
    ~HostedWindow() override;

    std::function<void()> onClose;
    void closeButtonPressed() override { if (onClose) onClose(); }

    const HostedPlugin* plugin() const noexcept { return owner.get(); }

private:
    std::shared_ptr<HostedPlugin> owner;
};

} // namespace bgvl::ui
