#include "SimpleView.h"

#include "../Modules/Stages.h"
#include "../Modules/Tune.h"
#include "PresetMenu.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kDisplayHeight = 122, kButtonRow = 34, kTileHeight = 62, kGap = 10, kColumns = 5;
}

/// One style. A click is a finished sound.
class SimpleView::StyleTile final : public juce::Button
{
public:
    explicit StyleTile (const ChainPreset& preset) : Button (preset.name), direction (preset.direction)
    {
        setTooltip (preset.description);
    }

private:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const bool on = getToggleState();
        const auto area = getLocalBounds().toFloat().reduced (1.5f).translated (0.0f, down ? 1.0f : 0.0f);
        const auto base = on ? colour::gold.interpolatedWith (colour::raised, 0.80f) : over ? colour::raised.brighter (0.08f) : colour::raised;
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (area.translated (0.0f, 2.0f), 7.0f);
        g.setGradientFill ({ base.brighter (0.12f), 0.0f, area.getY(), base.darker (0.28f), 0.0f, area.getBottom(), false });
        g.fillRoundedRectangle (area, 7.0f);
        g.setColour (on ? colour::gold : juce::Colours::white.withAlpha (0.10f));
        g.drawRoundedRectangle (area.reduced (0.5f), 7.0f, on ? 1.6f : 1.0f);

        // A small lamp, as on a hardware selector.
        const auto lamp = juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ area.getX() + 14.0f, area.getY() + 21.0f });
        if (on)
        {
            g.setGradientFill ({ colour::gold.withAlpha (0.55f), lamp.getCentreX(), lamp.getCentreY(), colour::gold.withAlpha (0.0f), lamp.getCentreX() + 13.0f, lamp.getCentreY(), true });
            g.fillEllipse (lamp.expanded (10.0f));
        }
        g.setColour (on ? colour::gold.brighter (0.4f) : colour::background);
        g.fillEllipse (lamp);

        auto label = getLocalBounds().withTrimmedLeft (28).withTrimmedRight (8);
        g.setColour (colour::text);
        g.setFont (font (16.5f, true));
        g.drawFittedText (getName(), label.removeFromTop (34).withTrimmedTop (8), juce::Justification::centredLeft, 1, 0.8f);
        g.setColour (colour::textDim);
        g.setFont (font (13.0f));
        g.drawFittedText (direction, label.removeFromTop (18), juce::Justification::centredLeft, 1, 0.75f);
    }

    const juce::String direction;
};

/// Switch, name and amount of one module. Hosted plugins get a button for
/// their window instead of an amount.
class SimpleView::ModuleControl final : public juce::Component
{
public:
    ModuleControl (SimpleView& owner, PluginProcessor& p, int s)
        : slot (s), view (owner), processor (p), accent (colour::forModule (p.modules()[s].info().type)),
          power (p.parameter (s, Slot::kSwitchParam), accent, "Switch it on or off.")
    {
        setName (juce::String (p.modules()[s].info().name));
        addAndMakeVisible (power);

        name.setTooltip (isHosted() ? "Open its window." : "See everything inside.");
        name.onClick = [this] { if (auto& f = isHosted() ? view.onOpenWindow : view.onOpenModule) f (slot); };
        addAndMakeVisible (name);

        if (PluginProcessor::hasAmount (p.modules()[s].info().type))
        {
            amount.setTitle ("Amount of " + getName());
            amount.getProperties().set ("metal", true);
            amount.setColour (juce::Slider::rotarySliderFillColourId, accent);
            amount.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            amount.setRange (0.0, 150.0);
            amount.setSkewFactorFromMidPoint (100.0);
            amount.setDoubleClickReturnValue (true, 100.0);
            amount.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 22);
            amount.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; };
            amount.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue(); };
            amount.setTooltip ("How much this part does. 100 % is the preset, 0 % does nothing. Double-click for 100 %.");
            amount.setValue (100.0f * p.amount (s), juce::dontSendNotification);
            amount.updateText();
            amount.onDragStart = [this] { processor.amountGesture (slot, true); };
            amount.onDragEnd   = [this] { processor.amountGesture (slot, false); };
            amount.onValueChange = [this] { processor.setAmount (slot, (float) amount.getValue() * 0.01f); };
            addAndMakeVisible (amount);
        }
        else if (isHosted())
        {
            open.setTooltip ("Open its own window.");
            open.onClick = [this] { if (view.onOpenWindow) view.onOpenWindow (slot); };
            addAndMakeVisible (open);
        }
    }

    const int slot;

    void refresh()
    {
        if (amount.isVisible() && ! amount.isMouseButtonDown())
            if (const double now = 100.0 * processor.amount (slot); std::abs (now - amount.getValue()) > 0.05) amount.setValue (now, juce::dontSendNotification);
        const auto title = isHosted() ? processor.hostedName (slot) : getName();
        const bool on = processor.modules()[slot].isOn();
        if (title != name.title || on != name.on) { name.title = title; name.on = on; name.repaint(); }
        if (isHosted()) open.setEnabled (processor.hosted (slot) != nullptr);
    }

private:
    bool isHosted() const { return processor.modules()[slot].info().type == ModuleType::hosted; }

    void resized() override
    {
        auto area = getLocalBounds().reduced (2, 0);
        power.setBounds (area.removeFromTop (28).withSizeKeepingCentre (26, 26));
        name.setBounds (area.removeFromTop (38));
        const int size = std::min (area.getWidth(), 112);
        amount.setBounds (area.withSizeKeepingCentre (size, std::min (area.getHeight(), size + 20)));
        open.setBounds (area.withSizeKeepingCentre (std::min (area.getWidth() - 4, 76), 32));
    }

    struct NameButton final : juce::Button
    {
        NameButton() : Button ("Open") {}
        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            g.setColour (over ? colour::gold : on ? colour::text : colour::textDim.withAlpha (0.6f));
            g.setFont (font (15.0f, true));
            g.drawFittedText (title, getLocalBounds(), juce::Justification::centred, 2, 0.8f);
        }
        juce::String title;
        bool on = true;
    };

    SimpleView& view;
    PluginProcessor& processor;
    const juce::Colour accent;
    PowerButton power;
    NameButton name;
    juce::Slider amount { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
    juce::TextButton open { "Open" };
};

/// One parallel lane: a lamp to switch it off, its name, and how loud it is.
class SimpleView::LaneControl final : public juce::Component
{
public:
    LaneControl (PluginProcessor& p, int l)
        : lane (l), processor (p), muteAttachment (p.laneParameter (l, LaneStrip::mute), [this] (float v) { lamp.setToggleState (v < 0.5f, juce::dontSendNotification); }),
          levelAttachment (p.laneParameter (l, LaneStrip::level), level)
    {
        lamp.setTooltip ("Switch it on or off.");
        lamp.onClick = [this] { muteAttachment.setValueAsCompleteGesture (lamp.getToggleState() ? 1.0f : 0.0f); };
        lamp.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        addAndMakeVisible (lamp);
        auto& parameter = p.laneParameter (l, LaneStrip::level);
        level.textFromValueFunction = [&parameter] (double v) { return SlotParameter::describe (parameter.spec(), (float) v); };
        level.valueFromTextFunction = [&parameter] (const juce::String& t) { return (double) parameter.spec().fromNormalised (parameter.getValueForText (t)); };
        level.setTooltip ("How loud it is beside the voice.");
        level.setColour (juce::Slider::trackColourId, colour::gold.withAlpha (0.28f));
        level.setColour (juce::Slider::backgroundColourId, colour::background);
        level.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        level.updateText();
        addAndMakeVisible (level);
        muteAttachment.sendInitialUpdate();
    }

    const int lane;

    void refresh()
    {
        const auto name = processor.laneName (lane);
        if (name != lamp.getButtonText()) { lamp.setButtonText (name); lamp.setTitle ("Lane " + name); level.setTitle (name + " level"); }
        level.setAlpha (lamp.getToggleState() ? 1.0f : 0.4f);
    }

private:
    void resized() override
    {
        auto area = getLocalBounds();
        lamp.setBounds (area.removeFromLeft (74));
        level.setBounds (area.withTrimmedLeft (6));
    }

    PluginProcessor& processor;
    juce::TextButton lamp;
    juce::Slider level { juce::Slider::LinearBar, juce::Slider::TextBoxBelow };
    juce::ParameterAttachment muteAttachment;
    juce::SliderParameterAttachment levelAttachment;
};

SimpleView::SimpleView (PluginProcessor& p) : processor (p)
{
    const auto& factory = presets::factoryChains();
    for (int i = 0; i < (int) factory.size(); i += presets::kRoles)
    {
        styles.push_back (std::make_unique<StyleTile> (factory[(std::size_t) i]));
        styles.back()->onClick = [this, style = i / presets::kRoles] { loadStyle (style, role); };
        addAndMakeVisible (*styles.back());
    }
    for (int r = 0; r < presets::kRoles; ++r)
    {
        auto* const b = roleButtons.add (new juce::TextButton (presets::roleNames[r]));
        b->setColour (juce::TextButton::buttonOnColourId, colour::gold);
        b->setConnectedEdges ((r > 0 ? juce::Button::ConnectedOnLeft : 0) | (r + 1 < presets::kRoles ? juce::Button::ConnectedOnRight : 0));
        b->onClick = [this, r] { loadStyle (std::max (0, currentIndex() / presets::kRoles), r); };
        addAndMakeVisible (b);
    }
    roleButtons[0]->setTooltip ("The main voice.");
    roleButtons[1]->setTooltip ("The hook: bigger and wider.");
    roleButtons[2]->setTooltip ("Ad-libs and doubles: they stay behind the main voice.");

    previous.setTitle ("Previous style");
    next.setTitle ("Next style");
    previous.onClick = [this] { stepStyle (-1); };
    next.onClick     = [this] { stepStyle (1); };
    ownButton.setTooltip ("Presets that you saved.");
    ownButton.onClick = [this] { showOwnPresets(); };
    saveButton.setTooltip ("Keep the whole chain as your own preset.");
    saveButton.onClick = [this] { save(); };
    addPlugin.setTooltip ("Put one of your own VST3 plugins into the chain.");
    addPlugin.onClick = [this] { if (onAddPlugin) onAddPlugin (addPlugin); };
    const int tune = p.modules().find ("tune.1");
    keyMenu = std::make_unique<ChoiceMenu> (p.parameter (tune, Tune::key), "", "The key of the song. Look for it in the name of the beat. Presets never change it.");
    scaleMenu = std::make_unique<ChoiceMenu> (p.parameter (tune, Tune::scale), "", "Chromatic is safe when you do not know the key. With the right key and scale, wrong notes are fixed too.");
    addChildComponent (*keyMenu);
    addChildComponent (*scaleMenu);
    for (auto* b : { &previous, &next, &ownButton, &saveButton, &addPlugin }) addAndMakeVisible (*b);
}

SimpleView::~SimpleView() = default;

int SimpleView::currentIndex() const
{
    const auto& factory = presets::factoryChains();
    const auto id = processor.presetId();
    const auto at = std::find_if (factory.begin(), factory.end(), [&] (const auto& p) { return p.id == id; });
    return at == factory.end() ? -1 : (int) std::distance (factory.begin(), at);
}

void SimpleView::loadStyle (int style, int newRole)
{
    role = newRole;
    processor.loadPreset (presets::factoryChains()[(std::size_t) (style * presets::kRoles + newRole)]);
    refresh();
}

void SimpleView::stepStyle (int direction)
{
    const int count = (int) styles.size(), index = currentIndex();
    loadStyle (index < 0 ? (direction > 0 ? 0 : count - 1) : (index / presets::kRoles + direction + count) % count, role);
}

void SimpleView::refresh()
{
    const auto routing = processor.routing();
    const auto sameLanes = [&]
    {
        std::vector<int> active, shown;
        for (int l = 0; l < ModulePool::kLanes; ++l) if (routing.lanes[(std::size_t) l].active) active.push_back (l);
        for (const auto& l : lanes) shown.push_back (l->lane);
        return active == shown;
    };
    const auto order = processor.chainOrder();
    if (! std::equal (order.begin(), order.end(), controls.begin(), controls.end(), [] (int s, const auto& c) { return c->slot == s; })
        || ! sameLanes()) rebuildModules();
    for (auto& l : lanes) l->refresh();
    for (auto& c : controls) c->refresh();

    const auto id = processor.presetId(), name = processor.presetName();
    const bool edited = processor.isPresetEdited();
    if (id == shownId && name == shownName && edited == shownEdited) return;
    shownId = id;
    shownName = name;
    shownEdited = edited;
    const int index = currentIndex();
    if (index >= 0) role = index % presets::kRoles;
    for (int i = 0; i < (int) styles.size(); ++i) styles[(std::size_t) i]->setToggleState (index >= 0 && i == index / presets::kRoles, juce::dontSendNotification);
    for (int r = 0; r < roleButtons.size(); ++r) roleButtons[r]->setToggleState (index >= 0 && r == role, juce::dontSendNotification);
    repaint();
}

void SimpleView::rebuildModules()
{
    controls.clear();
    lanes.clear();
    const auto routing = processor.routing();
    for (int l = 0; l < ModulePool::kLanes; ++l)
        if (routing.lanes[(std::size_t) l].active) { lanes.push_back (std::make_unique<LaneControl> (processor, l)); lanes.back()->refresh(); addAndMakeVisible (*lanes.back()); }
    for (const int slot : processor.chainOrder())
    {
        controls.push_back (std::make_unique<ModuleControl> (*this, processor, slot));
        addAndMakeVisible (*controls.back());
    }
    const auto order = processor.chainOrder();
    const bool tuned = std::find (order.begin(), order.end(), processor.modules().find ("tune.1")) != order.end();
    keyMenu->setVisible (tuned);
    scaleMenu->setVisible (tuned);
    resized();
    repaint();
}

void SimpleView::resized()
{
    auto area = getLocalBounds();
    display = area.removeFromTop (kDisplayHeight);
    auto inside = display.reduced (10, 26);
    previous.setBounds (inside.removeFromLeft (46));
    next.setBounds (inside.removeFromRight (46));

    area.removeFromTop (kGap);
    auto row = area.removeFromTop (kButtonRow);
    auto middle = row.withSizeKeepingCentre (330, kButtonRow);
    for (int i = 0; i < roleButtons.size(); ++i) roleButtons[i]->setBounds (middle.removeFromLeft (110));
    ownButton.setBounds (row.removeFromLeft (120));
    saveButton.setBounds (row.removeFromRight (120));

    area.removeFromTop (kGap + 2);
    for (int first = 0; first < (int) styles.size(); first += kColumns)
    {
        auto line = area.removeFromTop (kTileHeight);
        for (int c = 0; c < kColumns && first + c < (int) styles.size(); ++c)
            styles[(std::size_t) (first + c)]->setBounds (line.removeFromLeft ((line.getWidth() - kGap * (kColumns - 1 - c)) / (kColumns - c)).withTrimmedRight (0)),
            line.removeFromLeft (kGap);
        area.removeFromTop (kGap);
    }

    area.removeFromTop (2);
    rack = area;
    auto plate = rack.reduced (26, 12);
    auto header = plate.removeFromTop (28);
    addPlugin.setBounds (header.removeFromRight (120));
    header.removeFromRight (16);
    scaleMenu->setBounds (header.removeFromRight (158));
    header.removeFromRight (6);
    keyMenu->setBounds (header.removeFromRight (68));
    plate.removeFromTop (8);
    if (! lanes.empty())
    {
        auto bottom = plate.removeFromBottom (30).withTrimmedLeft (124);
        plate.removeFromBottom (12);
        const int each = std::min (230, bottom.getWidth() / (int) lanes.size());
        for (auto& l : lanes) l->setBounds (bottom.removeFromLeft (each).withTrimmedRight (16));
    }
    if (controls.empty()) return;
    const int width = std::min (128, plate.getWidth() / (int) controls.size());
    plate = plate.withSizeKeepingCentre (width * (int) controls.size(), plate.getHeight());
    for (auto& c : controls) c->setBounds (plate.removeFromLeft (width));
}

void SimpleView::paint (juce::Graphics& g)
{
    const auto glass = display.toFloat();
    g.setGradientFill ({ juce::Colour (0xff201b16), glass.getCentreX(), glass.getCentreY(), juce::Colour (0xff0b0a0c), glass.getX(), glass.getY(), true });
    g.fillRoundedRectangle (glass, 9.0f);
    drawGlassEdge (g, glass, 9.0f);

    const int index = currentIndex();
    auto text = display.reduced (66, 0);
    g.setColour (colour::gold);
    g.setFont (font (42.0f, true));
    const auto title = shownName.isEmpty() ? juce::String ("Your own chain") : shownName;
    g.drawFittedText (title, text.removeFromTop (66).withTrimmedTop (16), juce::Justification::centred, 1, 0.7f);
    g.setColour (colour::text);
    g.setFont (font (16.5f));
    const auto description = index >= 0 ? presets::factoryChains()[(std::size_t) index].description : juce::String (shownName.isEmpty() ? "Pick a style below to start from a finished sound." : "Your own preset.");
    g.drawFittedText (description, text.removeFromTop (24), juce::Justification::centred, 1, 0.8f);
    g.setColour (shownEdited ? colour::warning : colour::textDim);
    g.setFont (font (14.0f));
    const auto note = shownEdited ? juce::String ("Changed by you. Pick the style again to go back.")
                    : index >= presets::kRoles ? juce::String ("In the direction of ") + presets::factoryChains()[(std::size_t) index].direction : juce::String();
    g.drawFittedText (note, text.removeFromTop (20), juce::Justification::centred, 1, 0.8f);

    drawFaceplate (g, rack.toFloat().reduced (2.0f), 9.0f, colour::gold, true);
    auto header = rack.reduced (26, 12).removeFromTop (28);
    g.setColour (colour::textDim);
    g.setFont (font (15.0f));
    g.drawText (controls.empty() ? "The chain is empty. Pick a style above." : keyMenu->isVisible() ? "More or less of each part." : "More or less of each part. 100 % is the preset.", header, juce::Justification::centredLeft);
    if (! lanes.empty())
    {
        const auto beside = rack.reduced (26, 12).removeFromBottom (30);
        g.setColour (colour::line.withAlpha (0.6f));
        g.drawHorizontalLine (beside.getY() - 7, (float) beside.getX(), (float) beside.getRight());
        g.setColour (colour::textDim);
        g.drawText ("Beside the voice", beside, juce::Justification::centredLeft);
    }
    if (keyMenu->isVisible())
    {
        g.setColour (colour::text);
        g.drawText ("Key of the song", header.withRight (keyMenu->getX() - 10), juce::Justification::centredRight);
    }
}

void SimpleView::showOwnPresets()
{
    const auto own = presets::userChains();
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    if (own.empty()) menu.addItem (-1, "Nothing saved yet. Press Save to keep a chain here.", false);
    for (std::size_t i = 0; i < own.size(); ++i) menu.addItem ((int) i + 1, own[i].name, true, own[i].name == processor.presetName());
    menu.addSeparator();
    constexpr int kShowFolder = 100000;
    menu.addItem (kShowFolder, "Show the preset folder");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (ownButton),
                        [safe = juce::Component::SafePointer<SimpleView> (this), own] (int result)
                        {
                            if (safe == nullptr || result <= 0) return;
                            if (result == kShowFolder) { presets::folder().createDirectory(); presets::folder().revealToUser(); return; }
                            safe->processor.loadPreset (own[(std::size_t) result - 1]);
                            safe->refresh();
                        });
}

void SimpleView::save()
{
    askForName (saveButton, currentIndex() >= 0 ? juce::String() : processor.presetName(), [safe = juce::Component::SafePointer<SimpleView> (this)] (const juce::String& name)
    {
        if (safe == nullptr) return;
        if (! presets::saveChain (name, safe->processor.captureSession()))
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Preset not saved", "The preset folder cannot be written to:\n" + presets::folder().getFullPathName());
            return;
        }
        for (const auto& own : presets::userChains()) if (own.name == name) safe->processor.loadPreset (own);
        safe->refresh();
    });
}

} // namespace bgvl::ui
