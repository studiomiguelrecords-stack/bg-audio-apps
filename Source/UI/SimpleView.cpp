#include "SimpleView.h"

#include "../Modules/Stages.h"
#include "../Modules/Tune.h"
#include "PresetMenu.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kDisplayHeight = 128, kButtonRow = 32, kTileHeight = 52, kTileGap = 8, kGap = 10, kColumns = 5, kRowsShown = 3, kMixWidth = 206;
}

/// One style. A click is a finished sound.
class SimpleView::StyleTile final : public juce::Button
{
public:
    explicit StyleTile (const ChainPreset& preset) : Button (preset.name), direction (preset.direction), genre (preset.genre), accent (colourOf (preset.genre))
    {
        setTooltip (preset.description);
        words = (preset.name + " " + direction + " " + genre).toLowerCase();
        star.setTitle ("Favourite: " + preset.name);
        star.setTooltip ("Keep it among your favourites.");
        addAndMakeVisible (star);
    }

    /// Faint until the mouse is there, unless it is on.
    struct Star final : juce::Button
    {
        Star() : Button ("Favourite") {}
        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            if (getToggleState()) drawStar (g, getLocalBounds().toFloat(), 7.0f, colour::gold, true);
            else if (over || getParentComponent()->isMouseOver (true)) drawStar (g, getLocalBounds().toFloat(), 7.0f, over ? colour::gold : colour::textDim, false);
        }
    };
    Star star;
    juce::String id;     ///< Without the role.

    static juce::Colour colourOf (const juce::String& genre)
    {
        static const juce::Colour colours[presets::kGenres] { juce::Colour (0xffff5d52), juce::Colour (0xffffc94d), juce::Colour (0xffff7ec3), juce::Colour (0xffb693ff), juce::Colour (0xffff8a57),
                                                              juce::Colour (0xff4fd6a0), juce::Colour (0xff56c8ff), juce::Colour (0xff8f9bff), juce::Colour (0xffc9b28a) };
        for (int i = 0; i < presets::kGenres; ++i) if (genre == presets::genreNames[i]) return colours[i];
        return colour::gold;
    }

    const juce::String direction, genre;
    juce::String words; ///< What the search looks in.

private:
    void resized() override { star.setBounds (getLocalBounds().removeFromRight (26).removeFromTop (26)); }

    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        const bool on = getToggleState();
        const auto area = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (on ? colour::panel.interpolatedWith (accent, 0.22f) : over ? colour::line : colour::raised);
        g.fillRoundedRectangle (area, 9.0f);
        g.setColour (on ? accent : juce::Colours::white.withAlpha (0.06f));
        g.drawRoundedRectangle (area.reduced (0.5f), 9.0f, on ? 1.6f : 1.0f);
        g.setColour (accent.withAlpha (on ? 1.0f : 0.75f));
        g.fillRoundedRectangle (area.getX() + 9.0f, area.getY() + 12.0f, 3.0f, area.getHeight() - 24.0f, 1.5f);

        auto label = getLocalBounds().withTrimmedLeft (21).withTrimmedRight (6);
        g.setColour (colour::text);
        g.setFont (font (15.5f, true));
        g.drawFittedText (getName(), label.removeFromTop (29).withTrimmedTop (7).withTrimmedRight (16), juce::Justification::centredLeft, 1, 0.75f);
        g.setColour (colour::textDim);
        g.setFont (font (13.0f));
        g.drawFittedText (direction, label.removeFromTop (17), juce::Justification::centredLeft, 1, 0.7f);
    }

    const juce::Colour accent;
};

/// The big one: press it, play the song, done.
class SimpleView::MixButton final : public juce::Button
{
public:
    MixButton() : Button ("Mix it all") {}
    juce::String line;
    bool busy = false;

private:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto area = getLocalBounds().toFloat().reduced (1.0f).translated (0.0f, down ? 1.0f : 0.0f);
        const auto from = busy ? colour::raised : colour::gold, to = busy ? colour::raised : juce::Colour (0xffff7d4d);
        g.setGradientFill ({ from.brighter (over ? 0.15f : 0.0f), area.getX(), area.getY(), to.brighter (over ? 0.15f : 0.0f), area.getRight(), area.getBottom(), false });
        g.fillRoundedRectangle (area, 14.0f);
        if (busy) { g.setColour (colour::gold); g.drawRoundedRectangle (area.reduced (1.0f), 13.0f, 2.0f); }
        const auto ink = busy ? colour::text : juce::Colour (0xff1b1208);
        auto text = getLocalBounds().reduced (10, 0);
        g.setColour (ink);
        g.setFont (font (25.0f, true));
        g.drawFittedText (getButtonText(), text.removeFromTop (getHeight() * 3 / 5).withTrimmedTop (8), juce::Justification::centred, 1, 0.7f);
        g.setFont (font (13.5f));
        g.setColour (ink.withAlpha (0.8f));
        g.drawFittedText (line, text.withTrimmedBottom (10), juce::Justification::centredTop, 1, 0.75f);
    }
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
    const auto stars = presets::favourites();
    for (int i = 0; i < (int) factory.size(); i += presets::kRoles)
    {
        styles.push_back (std::make_unique<StyleTile> (factory[(std::size_t) i]));
        styles.back()->onClick = [this, style = i / presets::kRoles] { loadStyle (style, role); };
        styles.back()->id = factory[(std::size_t) i].id.upToFirstOccurrenceOf (".", false, false);
        styles.back()->star.setToggleState (stars.contains (styles.back()->id), juce::dontSendNotification);
        styles.back()->star.onClick = [this, tile = styles.back().get()]
        {
            const bool on = ! tile->star.getToggleState();
            tile->star.setToggleState (on, juce::dontSendNotification);
            presets::setFavourite (tile->id, on);
            if (starred.getToggleState()) filterStyles();
        };
        shelf.addAndMakeVisible (*styles.back());
    }
    browser.setViewedComponent (&shelf, false);
    browser.setScrollBarsShown (true, false);
    browser.setScrollBarThickness (8);
    browser.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, colour::line.brighter (0.25f));
    addAndMakeVisible (browser);
    for (int i = 0; i <= presets::kGenres; ++i)
    {
        auto* const b = genres.add (new juce::TextButton (i == 0 ? "All" : presets::genreNames[i - 1]));
        b->setTitle (i == 0 ? "All styles" : "Styles: " + b->getButtonText());
        b->setColour (juce::TextButton::buttonOnColourId, i == 0 ? colour::text : StyleTile::colourOf (presets::genreNames[i - 1]));
        b->setToggleState (i == 0, juce::dontSendNotification);
        b->onClick = [this, i] { genre = i; filterStyles(); };
        addAndMakeVisible (b);
    }
    starred.setTitle ("Only favourites");
    starred.setTooltip ("Only the styles with your star.");
    starred.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    starred.setClickingTogglesState (true);
    starred.onClick = [this] { filterStyles(); };
    addAndMakeVisible (starred);
    beatFile.setTitle ("Find the key of a beat file");
    beatFile.setTooltip ("Finds the key of the song in the beat. You can also drop the file anywhere on this window.");
    beatFile.onClick = [this] { if (onChooseBeat) onChooseBeat(); };
    addChildComponent (beatFile);
    search.setTitle ("Search styles");
    search.setTextToShowWhenEmpty ("Search artist or style", colour::textDim);
    search.setFont (font (15.0f));
    search.setIndents (10, 7);
    search.setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    search.setColour (juce::TextEditor::textColourId, colour::text);
    search.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack); // Drawn in paint(), with round corners.
    search.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    search.setSelectAllWhenFocused (true);
    search.onTextChange = [this] { filterStyles(); };
    search.onEscapeKey = [this] { search.clear(); };
    addAndMakeVisible (search);

    mixButton = std::make_unique<MixButton>();
    mixButton->setTooltip ("Pick a style, press this and play the song. In REAPER it brings in the vocals and the beat of the song by itself, so the other tracks need no plugin. Sets the levels, the timing, the key, the mix, the effects and the side-chain, in that order.");
    mixButton->onClick = [this]
    {
        auto& all = processor.mixAll();
        if (all.now() == MixAll::State::hearing) all.finish(); else if (all.isBusy()) all.cancel(); else all.start();
        refreshMix();
    };
    addAndMakeVisible (*mixButton);
    undoMix.setTooltip ("Puts everything back as it was before Mix it all.");
    undoMix.onClick = [this] { processor.undoMixAll(); refreshMix(); refresh(); };
    addChildComponent (undoMix);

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
    useKey.setTitle ("Use the key from the master");
    useKey.setTooltip ("Sets the key and the scale to what BG Master Lab heard in the song.");
    useKey.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    useKey.setToggleState (true, juce::dontSendNotification);
    useKey.onClick = [this] { if (offered) processor.useKey (*offered); showOffer(); };
    declineKey.setTitle ("Keep the present key");
    declineKey.setTooltip ("Keeps your key. This one is not offered again.");
    declineKey.onClick = [this] { if (offered) processor.declineKey (*offered); showOffer(); };
    addChildComponent (useKey);
    addChildComponent (declineKey);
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

void SimpleView::refreshMix()
{
    const auto& all = processor.mixAll();
    using State = MixAll::State;
    const auto now = all.now();
    mixButton->busy = all.isBusy();
    mixButton->setButtonText (now == State::hearing ? "Done, mix it" : now == State::waiting ? "Cancel" : now == State::working ? "Working..." : now == State::done ? "Mix it again" : "MIX IT ALL");
    mixButton->line = now == State::hearing ? juce::String (juce::roundToInt (all.seconds())) + " s heard" : now == State::waiting ? "Now play the song" : now == State::working ? "A moment" : "Press, then play the song";
    undoMix.setVisible (all.canUndo());
    juce::String state = mixButton->line + all.text() + juce::String ((int) now);
    for (const auto m : all.marks()) state << (int) m;
    if (state == shownMix) return;
    shownMix = state;
    mixButton->repaint();
    repaint (display);
}

void SimpleView::filterStyles()
{
    for (int i = 0; i < genres.size(); ++i) genres[i]->setToggleState (i == genre, juce::dontSendNotification);
    const auto wanted = juce::StringArray::fromTokens (search.getText().toLowerCase(), " ", {});
    for (auto& s : styles)
    {
        bool fits = (genre == 0 || s->genre == presets::genreNames[genre - 1]) && (! starred.getToggleState() || s->star.getToggleState());
        for (const auto& w : wanted) fits = fits && s->words.contains (w);
        s->setVisible (fits);
    }
    browser.setViewPosition (0, 0);
    layOutStyles();
    repaint();
}

void SimpleView::layOutStyles()
{
    const int width = browser.getWidth() - 12;
    int shown = 0;
    for (auto& s : styles)
    {
        if (! s->isVisible()) continue;
        const int column = shown % kColumns, left = column * (width + kTileGap) / kColumns, right = (column + 1) * (width + kTileGap) / kColumns - kTileGap;
        s->setBounds (left, shown / kColumns * (kTileHeight + kTileGap), right - left, kTileHeight);
        ++shown;
    }
    shelf.setSize (std::max (1, width), std::max (1, (shown + kColumns - 1) / kColumns * (kTileHeight + kTileGap)));
}

void SimpleView::refresh()
{
    refreshMix();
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
    showOffer();
    if (const auto note = processor.beatKey().text(); note != beatNote) { beatNote = note; beatNoteLeft = 100; repaint (rack); }
    else if (beatNoteLeft > 0 && ! processor.beatKey().isBusy() && --beatNoteLeft == 0) repaint (rack);

    const auto id = processor.presetId(), name = processor.presetName();
    const bool edited = processor.isPresetEdited();
    if (id == shownId && name == shownName && edited == shownEdited) return;
    shownId = id;
    shownName = name;
    shownEdited = edited;
    const int index = currentIndex();
    if (index >= 0) role = index % presets::kRoles;
    for (int i = 0; i < (int) styles.size(); ++i) styles[(std::size_t) i]->setToggleState (index >= 0 && i == index / presets::kRoles, juce::dontSendNotification);
    if (index >= 0) // The arrows can leave what is shown.
        if (const auto& tile = *styles[(std::size_t) (index / presets::kRoles)]; tile.isVisible() && ! browser.getViewArea().contains (tile.getBounds()))
            browser.setViewPosition (0, std::max (0, tile.getY() - (kTileHeight + kTileGap)));
    for (int r = 0; r < roleButtons.size(); ++r) roleButtons[r]->setToggleState (index >= 0 && r == role, juce::dontSendNotification);
    repaint();
}

/// Only where the key does something: while the chain is tuned.
void SimpleView::showOffer()
{
    const auto now = keyMenu->isVisible() ? processor.offeredKey() : std::nullopt;
    if (now == offered && useKey.isVisible() == now.has_value()) return;
    offered = now;
    beatFile.setVisible (keyMenu->isVisible() && ! offered);
    useKey.setVisible (offered.has_value());
    declineKey.setVisible (offered.has_value());
    repaint (rack);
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
    beatFile.setVisible (tuned && ! offered);
    resized();
    repaint();
}

void SimpleView::resized()
{
    auto area = getLocalBounds();
    display = area.removeFromTop (kDisplayHeight);
    auto inside = display.reduced (12, 14);
    mixButton->setBounds (inside.removeFromRight (kMixWidth));
    inside.removeFromRight (12);
    const auto arrows = [&] (juce::Rectangle<int> r) { return r.withSizeKeepingCentre (38, 56); };
    previous.setBounds (arrows (inside.removeFromLeft (38)));
    next.setBounds (arrows (inside.removeFromRight (38)));

    area.removeFromTop (kGap);
    auto row = area.removeFromTop (kButtonRow);
    auto middle = row.withSizeKeepingCentre (330, kButtonRow);
    for (int i = 0; i < roleButtons.size(); ++i) roleButtons[i]->setBounds (middle.removeFromLeft (110));
    ownButton.setBounds (row.removeFromLeft (120));
    saveButton.setBounds (row.removeFromRight (120));
    undoMix.setBounds (row.removeFromRight (110).withTrimmedRight (10));

    area.removeFromTop (kGap);
    row = area.removeFromTop (kButtonRow);
    search.setBounds (row.removeFromLeft (190));
    row.removeFromLeft (8);
    starred.setBounds (row.removeFromLeft (34));
    row.removeFromLeft (6);
    for (int i = 0; i < genres.size(); ++i) genres[i]->setBounds (row.removeFromLeft (row.getWidth() / (genres.size() - i)).withTrimmedRight (i + 1 < genres.size() ? 5 : 0));

    area.removeFromTop (kGap);
    browser.setBounds (area.removeFromTop (kRowsShown * (kTileHeight + kTileGap)));
    layOutStyles();

    area.removeFromTop (2);
    rack = area;
    auto plate = rack.reduced (26, 12);
    auto header = plate.removeFromTop (28);
    addPlugin.setBounds (header.removeFromRight (120));
    header.removeFromRight (16);
    scaleMenu->setBounds (header.removeFromRight (158));
    header.removeFromRight (6);
    keyMenu->setBounds (header.removeFromRight (68));
    beatFile.setBounds (header.withTrimmedRight (8).removeFromRight (92));
    header.removeFromLeft (262);
    useKey.setBounds (header.removeFromLeft (56));
    header.removeFromLeft (6);
    declineKey.setBounds (header.removeFromLeft (50));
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
    const int index = currentIndex();
    const auto* const preset = index >= 0 ? &presets::factoryChains()[(std::size_t) index] : nullptr;
    const auto accent = preset != nullptr ? StyleTile::colourOf (preset->genre) : colour::gold;
    g.setGradientFill ({ colour::panel.interpolatedWith (accent, 0.20f), glass.getX(), glass.getY(), colour::panel, glass.getX() + 0.6f * glass.getWidth(), glass.getBottom(), false });
    g.fillRoundedRectangle (glass, 14.0f);
    drawGlassEdge (g, glass, 14.0f);

    auto text = juce::Rectangle<int>::leftTopRightBottom (previous.getRight() + 14, display.getY() + 12, next.getX() - 14, display.getBottom() - 10);
    g.setColour (colour::text);
    g.setFont (font (34.0f, true));
    g.drawFittedText (shownName.isEmpty() ? juce::String ("Your own chain") : shownName, text.removeFromTop (40), juce::Justification::centredLeft, 1, 0.7f);
    g.setColour (shownEdited ? colour::warning : accent);
    g.setFont (font (15.0f, true));
    const auto note = shownEdited ? juce::String ("Changed by you. Pick the style again to go back.")
                    : index >= presets::kRoles ? juce::String ("In the direction of ") + preset->direction : juce::String();
    g.drawFittedText (note, text.removeFromTop (19), juce::Justification::centredLeft, 1, 0.8f);

    const auto& all = processor.mixAll();
    g.setColour (all.now() == MixAll::State::failed ? colour::warning : colour::textDim);
    g.setFont (font (14.5f));
    const auto description = all.text().isNotEmpty() ? all.text() : preset != nullptr ? preset->description : juce::String (shownName.isEmpty() ? "Pick a style below to start from a finished sound." : "Your own preset.");
    g.drawFittedText (description, text.removeFromTop (21), juce::Justification::centredLeft, 1, 0.75f);

    const auto field = search.getBounds().toFloat().reduced (0.5f);
    g.setColour (colour::panel);
    g.fillRoundedRectangle (field, 8.0f);
    g.setColour (juce::Colours::white.withAlpha (0.12f));
    g.drawRoundedRectangle (field, 8.0f, 1.0f);

    // What the big button does, in its order.
    text.removeFromTop (3);
    auto steps = text.removeFromTop (20);
    g.setFont (font (12.5f, true));
    for (int i = 0; i < MixAll::numSteps; ++i)
    {
        const auto chip = steps.removeFromLeft (steps.getWidth() / (MixAll::numSteps - i)).withTrimmedRight (5).toFloat();
        const auto mark = all.marks()[(std::size_t) i];
        const bool isSet = mark == MixAll::Mark::set;
        g.setColour (isSet ? juce::Colour (0xff4fd6a0).withAlpha (0.20f) : juce::Colours::white.withAlpha (0.05f));
        g.fillRoundedRectangle (chip, 10.0f);
        g.setColour (isSet ? juce::Colour (0xff4fd6a0) : colour::textDim.withAlpha (mark == MixAll::Mark::skipped ? 0.45f : 0.9f));
        g.drawFittedText (juce::String (i + 1) + " " + MixAll::stepNames[i], chip.toNearestInt(), juce::Justification::centred, 1, 0.7f);
    }

    if (std::none_of (styles.begin(), styles.end(), [] (const auto& t) { return t->isVisible(); }))
    {
        g.setColour (colour::textDim);
        g.setFont (font (16.0f));
        g.drawText (starred.getToggleState() ? "No favourites here yet. Press the star on a style to keep it." : "Nothing found. Try another name, or All.", browser.getBounds(), juce::Justification::centred);
    }

    drawFaceplate (g, rack.toFloat().reduced (2.0f), 9.0f, colour::gold);
    auto header = rack.reduced (26, 12).removeFromTop (28);
    g.setColour (colour::textDim);
    g.setFont (font (15.0f));
    if (offered) { g.setColour (colour::gold); g.drawText ((processor.beatKey().key() ? "Key from beat: " : "Key from master: ") + juce::String (offered->text()) + ". Use it?", header.withWidth (258), juce::Justification::centredLeft); }
    else if (beatNoteLeft > 0) { g.setColour (colour::gold); g.drawFittedText (beatNote, header.withRight (keyMenu->isVisible() ? beatFile.getX() - 10 : addPlugin.getX() - 10), juce::Justification::centredLeft, 1, 0.7f); }
    else g.drawText (controls.empty() ? "The chain is empty. Pick a style above." : keyMenu->isVisible() ? "More or less of each part." : "More or less of each part. 100 % is the preset.", header, juce::Justification::centredLeft);
    if (! lanes.empty())
    {
        const auto beside = rack.reduced (26, 12).removeFromBottom (30);
        g.setColour (colour::line.withAlpha (0.6f));
        g.drawHorizontalLine (beside.getY() - 7, (float) beside.getX(), (float) beside.getRight());
        g.setColour (colour::textDim);
        g.drawText ("Beside the voice", beside, juce::Justification::centredLeft);
    }
    if (keyMenu->isVisible() && ! offered && beatNoteLeft == 0)
    {
        g.setColour (colour::text);
        g.drawText ("Key of the song", header.withRight (beatFile.getX() - 10), juce::Justification::centredRight);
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
