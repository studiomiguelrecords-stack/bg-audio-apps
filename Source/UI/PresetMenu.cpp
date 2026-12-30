#include "PresetMenu.h"

namespace bgvl::ui
{
namespace
{
    class NameBox final : public juce::Component
    {
    public:
        NameBox (const juce::String& suggestion, std::function<void (const juce::String&)> onDone) : done (std::move (onDone))
        {
            field.setFont (font (16.0f));
            field.setText (suggestion, false);
            field.setSelectAllWhenFocused (true);
            field.setInputRestrictions (40);
            field.onReturnKey = [this] { finish(); };
            field.onEscapeKey = [this] { close(); };
            save.onClick = [this] { finish(); };
            save.setToggleState (true, juce::dontSendNotification);
            save.setColour (juce::TextButton::buttonOnColourId, colour::gold);
            addAndMakeVisible (field);
            addAndMakeVisible (save);
            setSize (300, 74);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (6).withTrimmedTop (24);
            save.setBounds (area.removeFromRight (70));
            area.removeFromRight (8);
            field.setBounds (area);
        }

        void paint (juce::Graphics& g) override
        {
            g.setColour (colour::textDim);
            g.setFont (font (14.0f));
            g.drawText ("Name of the preset", getLocalBounds().reduced (6).removeFromTop (20), juce::Justification::centredLeft);
        }

        void parentHierarchyChanged() override { if (isShowing()) field.grabKeyboardFocus(); }

    private:
        void close() { if (auto* const box = findParentComponentOfClass<juce::CallOutBox>()) box->dismiss(); }
        void finish()
        {
            const auto name = field.getText().trim();
            if (name.isEmpty()) return;
            close();
            done (name);
        }

        std::function<void (const juce::String&)> done;
        juce::TextEditor field;
        juce::TextButton save { "Save" };
    };
}

void askForName (juce::Component& target, const juce::String& suggestion, std::function<void (const juce::String&)> done)
{
    auto* const window = target.getTopLevelComponent();
    juce::CallOutBox::launchAsynchronously (std::make_unique<NameBox> (suggestion, std::move (done)), window->getLocalArea (&target, target.getLocalBounds()), window);
}

ModulePresetBar::ModulePresetBar (PluginProcessor& p, int s) : processor (p), slot (s)
{
    picker.setName ("Module preset");
    picker.setTooltip ("Ready-made settings for this module. Click for the list.");
    picker.onStep = [this] (int d) { step (d); };
    picker.onOpenList = [this] { showList(); };
    saveButton.setTooltip ("Keep these settings as your own preset.");
    saveButton.onClick = [this] { save(); };
    addAndMakeVisible (picker);
    addAndMakeVisible (saveButton);
    update();
}

void ModulePresetBar::update() { picker.show (processor.modulePresetName (slot), processor.isModulePresetEdited (slot)); }

void ModulePresetBar::resized()
{
    auto area = getLocalBounds();
    saveButton.setBounds (area.removeFromRight (66));
    area.removeFromRight (8);
    picker.setBounds (area);
}

std::vector<ModulePreset> ModulePresetBar::all() const
{
    const auto type = processor.modules()[slot].info().type;
    auto list = presets::factoryModules (type);
    for (auto& own : presets::userModules (type)) list.push_back (std::move (own));
    return list;
}

void ModulePresetBar::step (int direction)
{
    const auto list = all();
    if (list.empty()) return;
    const auto name = processor.modulePresetName (slot);
    const auto at = std::find_if (list.begin(), list.end(), [&] (const auto& p) { return p.name == name; });
    const int count = (int) list.size();
    const int next = at == list.end() ? (direction > 0 ? 0 : count - 1) : ((int) std::distance (list.begin(), at) + direction + count) % count;
    processor.loadModulePreset (slot, list[(std::size_t) next]);
    update();
}

void ModulePresetBar::showList()
{
    const auto list = all();
    const auto name = processor.modulePresetName (slot);
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    bool ownStarted = false;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        if (! list[i].isFactory && ! std::exchange (ownStarted, true)) menu.addSectionHeader ("Your own");
        menu.addItem ((int) i + 1, list[i].name, true, list[i].name == name);
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (picker).withMinimumWidth (picker.getWidth()),
                        [safe = juce::Component::SafePointer<ModulePresetBar> (this), list] (int result)
                        {
                            if (safe == nullptr || result <= 0) return;
                            safe->processor.loadModulePreset (safe->slot, list[(std::size_t) result - 1]);
                            safe->update();
                        });
}

void ModulePresetBar::save()
{
    askForName (saveButton, {}, [safe = juce::Component::SafePointer<ModulePresetBar> (this)] (const juce::String& name)
    {
        if (safe == nullptr) return;
        const auto preset = safe->processor.captureModule (safe->slot, name);
        if (presets::saveModule (safe->processor.modules()[safe->slot].info().type, preset)) safe->processor.loadModulePreset (safe->slot, preset);
        else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Preset not saved", "The preset folder cannot be written to:\n" + presets::folder().getFullPathName());
        safe->update();
    });
}

} // namespace bgvl::ui
