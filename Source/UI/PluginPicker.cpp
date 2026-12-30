#include "PluginPicker.h"

namespace bgvl::ui
{

juce::PopupMenu PluginPicker::buildMenu()
{
    entries = PluginCatalog::find();

    juce::PopupMenu menu;
    std::map<juce::String, juce::PopupMenu> folders;
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (entries[i].folder.isNotEmpty()) folders[entries[i].folder].addItem (kFirstId + (int) i, entries[i].name);
    for (const auto& [name, sub] : folders) menu.addSubMenu (name, sub);
    if (! folders.empty()) menu.addSeparator();
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (entries[i].folder.isEmpty()) menu.addItem (kFirstId + (int) i, entries[i].name);
    if (entries.empty()) menu.addItem (-1, "No VST3 plugins found in the usual folders", false);
    menu.addSeparator();
    menu.addItem (kBrowseId, "Find a .vst3 file...");
    return menu;
}

juce::String PluginPicker::pathFor (int result) const
{
    const auto i = (std::size_t) (result - kFirstId);
    return result >= kFirstId && i < entries.size() ? entries[i].path : juce::String();
}

HostedWindow::HostedWindow (std::shared_ptr<HostedPlugin> pluginToShow, const juce::String& name, juce::Component& near)
    : DocumentWindow (name, colour::background, closeButton, false), owner (std::move (pluginToShow))
{
    auto& instance = owner->instance();
    juce::AudioProcessorEditor* view = instance.hasEditor() ? instance.createEditorAndMakeActive() : nullptr;
    if (view == nullptr) view = new juce::GenericAudioProcessorEditor (instance); // Plain sliders for plugins without a window.

    setUsingNativeTitleBar (true);
    setResizable (view->isResizable(), false);
    setContentOwned (view, true);

    // A plugin's window has no owner in the host, so it would vanish behind it.
    setAlwaysOnTop (true);
    addToDesktop (getDesktopWindowStyleFlags());
    const auto screen = near.getScreenBounds();
    auto place = getBounds().withCentre (screen.getCentre());
    if (const auto* const display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (screen)) place = place.constrainedWithin (display->userBounds.toNearestInt());
    setBounds (place);
    setVisible (true);
}

HostedWindow::~HostedWindow()
{
    clearContentComponent(); // The view goes before the plugin it belongs to.
}

} // namespace bgvl::ui
