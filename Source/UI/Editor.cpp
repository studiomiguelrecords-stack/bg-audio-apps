#include "Editor.h"

#include "../Modules/Stages.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kTopBar = 54, kSideColumn = 104, kMargin = 16;
    constexpr float kTargetLowDb = -14.0f, kTargetHighDb = -6.0f; // Where the starting chain expects the peaks.

    constexpr int kPresetBar = 32;
}

juce::Rectangle<int> Editor::panelFrame() const
{
    return juce::Rectangle<int> (kBaseWidth, kBaseHeight).withTrimmedTop (kTopBar + strip.neededHeight()).withTrimmedBottom (kMargin).reduced (kSideColumn, 0);
}

Editor::Editor (PluginProcessor& p)
    : AudioProcessorEditor (p), processor (p),
      bypassAttachment (p.bypassParameter(), bypassButton),
      trimKnob (p.parameter (p.modules().inputIndex(), InputStage::trim), "Trim", colour::text,
                "Set this so that the loudest words reach the marked zone. Every threshold after it relies on that."),
      gainKnob (p.parameter (p.modules().outputIndex(), OutputStage::gain), "Gain", colour::text, "Level after the whole chain."),
      ceilingKnob (p.parameter (p.modules().outputIndex(), OutputStage::ceiling), "Ceiling", colour::text,
                   "Nothing leaves the plugin above this level. A safety net, not a loudness tool."),
      strip (p), simple (p)
{
    setLookAndFeel (&look);
    addAndMakeVisible (content);

    liveButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    mixButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &liveButton, &mixButton }) b->setColour (juce::TextButton::buttonOnColourId, colour::text);
    liveButton.setTooltip ("For recording through the plugin. Adds no latency.");
    mixButton.setTooltip ("For mixing and export. Cleaner drive and faster attacks, with a little latency that the DAW compensates.");
    liveButton.onClick = [this] { processor.setQuality (Quality::live); showMode(); };
    mixButton.onClick  = [this] { processor.setQuality (Quality::mix); showMode(); };

    bypassButton.setClickingTogglesState (true);
    bypassButton.setColour (juce::TextButton::buttonOnColourId, colour::warning);
    bypassButton.setTooltip ("Hear the untouched input, in time with the processed sound.");

    latencyLabel.setFont (font (14.0f));
    latencyLabel.setColour (juce::Label::textColourId, colour::textDim);
    latencyLabel.setJustificationType (juce::Justification::centredLeft);

    inputLevel.setTarget (kTargetLowDb, kTargetHighDb);
    inputLevel.setTooltip ("Level after the trim. Aim the loudest words at the marked zone. Click to clear the peak.");
    outputLevel.setTooltip ("Level leaving the plugin. Click to clear the peak.");

    strip.onSelect = [this] (int slot) { selectSlot (slot); };
    strip.onAddPlugin = [this] (const juce::String& path, int lane) { if (path.isEmpty()) browseForPlugin (lane); else addPluginFile (path, lane); };
    strip.onHeightChanged = [this] { placePanel(); };

    simple.onOpenModule = [this] (int slot) { selectSlot (slot); showAdvanced (true); };
    simple.onOpenWindow = [this] (int slot) { openHostedWindow (slot); };
    simple.onAddPlugin = [this] (juce::Component& button)
    {
        auto menu = picker.buildMenu();
        menu.setLookAndFeel (&look);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (button), [safe = juce::Component::SafePointer<Editor> (this)] (int result)
        {
            if (safe == nullptr || result <= 0) return;
            if (result == PluginPicker::kBrowseId) safe->browseForPlugin(); else safe->addPluginFile (safe->picker.pathFor (result));
        });
    };

    simpleButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    advancedButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &simpleButton, &advancedButton }) b->setColour (juce::TextButton::buttonOnColourId, colour::gold);
    simpleButton.setTooltip ("Pick a style and sing.");
    advancedButton.setTooltip ("Every module with all its controls.");
    simpleButton.onClick   = [this] { showAdvanced (false); };
    advancedButton.onClick = [this] { showAdvanced (true); };
    autoLevel.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    autoLevel.setTooltip ("Press, then sing or play your loudest part. The trim is set for you.");
    autoLevel.onClick = [this] { startAutoLevel(); };

    for (juce::Component* c : std::initializer_list<juce::Component*> { &liveButton, &mixButton, &bypassButton, &latencyLabel, &inputLevel,
                                                                        &outputLevel, &trimKnob, &gainKnob, &ceilingKnob, &strip,
                                                                        &simple, &simpleButton, &advancedButton, &autoLevel })
        content.addAndMakeVisible (c);

    content.setSize (kBaseWidth, kBaseHeight);
    layOutContent();
    showMode();

    const auto order = processor.chainOrder();
    const int remembered = processor.selectedSlot;
    const bool stillThere = processor.routing().laneOf (remembered) != -2 && processor.modules()[remembered].info().movable;
    selectSlot (stillThere ? remembered : order.empty() ? -1 : order.front());
    showAdvanced (processor.advancedView);

    // Remembered size, or one that fits comfortably on this screen.
    float scale = processor.interfaceScale;
    if (scale <= 0.0f)
    {
        scale = 1.0f;
        if (const auto* const display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            scale = std::min ({ 1.0f, 0.8f * (float) display->userBounds.getHeight() / (float) kBaseHeight,
                                      0.8f * (float) display->userBounds.getWidth() / (float) kBaseWidth });
    }
    scale = juce::jlimit (0.65f, 2.0f, scale);
    setResizable (true, true);
    getConstrainer()->setFixedAspectRatio ((double) kBaseWidth / kBaseHeight);
    setResizeLimits (juce::roundToInt (0.65 * kBaseWidth), juce::roundToInt (0.65 * kBaseHeight), 2 * kBaseWidth, 2 * kBaseHeight);
    setSize (juce::roundToInt (scale * (float) kBaseWidth), juce::roundToInt (scale * (float) kBaseHeight));

    processor.chainChanges.addChangeListener (this);
    lastFrame = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (60);
}

Editor::~Editor()
{
    processor.chainChanges.removeChangeListener (this);
    hostedWindows.clear();
    presetBar.reset();
    panel.reset();
    setLookAndFeel (nullptr);
}

void Editor::selectSlot (int slot)
{
    if (slot == selected && panel != nullptr) return;
    selected = slot;
    processor.selectedSlot = std::max (0, slot);
    strip.setSelected (slot);
    panel = slot >= 0 ? ModulePanel::create (processor, slot) : nullptr;
    presetBar.reset();
    if (panel != nullptr)
    {
        panel->onOpenWindow = [this, slot] { openHostedWindow (slot); };
        content.addChildComponent (*panel);
        if (processor.modules()[slot].info().type != ModuleType::hosted) // Those have presets of their own.
        {
            presetBar = std::make_unique<ModulePresetBar> (processor, slot);
            content.addChildComponent (*presetBar);
            presetBar->setVisible (processor.advancedView);
        }
        panel->setVisible (processor.advancedView);
    }
    placePanel();
    content.repaint();
}

/// The lanes take their space from the panel.
void Editor::placePanel()
{
    strip.setBounds (kSideColumn, kTopBar, kBaseWidth - 2 * kSideColumn, strip.neededHeight());
    auto area = panelFrame().reduced (kMargin).withTrimmedBottom (-6).withTrimmedTop (-4);
    if (presetBar != nullptr)
    {
        presetBar->setBounds (area.removeFromTop (kPresetBar).withSizeKeepingCentre (430, kPresetBar));
        area.removeFromTop (6);
    }
    if (panel != nullptr) panel->setBounds (area);
    content.repaint();
}

void Editor::showAdvanced (bool advanced)
{
    processor.advancedView = advanced;
    simpleButton.setToggleState (! advanced, juce::dontSendNotification);
    advancedButton.setToggleState (advanced, juce::dontSendNotification);
    simple.setVisible (! advanced);
    strip.setVisible (advanced);
    if (panel != nullptr) panel->setVisible (advanced);
    if (presetBar != nullptr) presetBar->setVisible (advanced);
    simple.refresh();
    content.repaint();
}

// ------------------------------------------------- The user's own plugins

void Editor::showProblem (const juce::String& title, const juce::String& text)
{
    juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon).withTitle (title).withMessage (text)
                                      .withButton ("OK", 1).withAssociatedComponent (this), nullptr);
}

void Editor::browseForPlugin (std::optional<int> lane)
{
    chooser = std::make_unique<juce::FileChooser> ("Choose a VST3 plugin", juce::File::getSpecialLocation (juce::File::globalApplicationsDirectory).getChildFile ("Common Files/VST3"), "*.vst3");
    using Flags = juce::FileBrowserComponent;
    chooser->launchAsync (Flags::openMode | Flags::canSelectFiles, [safe = juce::Component::SafePointer<Editor> (this), lane] (const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->addPluginFile (c.getResult().getFullPathName(), lane);
    });
}

int Editor::addPluginFile (const juce::String& path, std::optional<int> lane)
{
    juce::String problem;
    juce::MouseCursor::showWaitCursor();
    const auto found = processor.catalog().open (path, problem);
    juce::MouseCursor::hideWaitCursor();
    if (found.empty()) { showProblem ("This plugin cannot be used here", problem); return -1; }
    if (found.size() == 1) { addPlugin (found.front(), lane); return selected; }

    // One file with several effects.
    juce::PopupMenu menu;
    menu.setLookAndFeel (&look);
    for (std::size_t i = 0; i < found.size(); ++i) menu.addItem ((int) i + 1, found[i].name);
    menu.showMenuAsync (juce::PopupMenu::Options().withParentComponent (this), [safe = juce::Component::SafePointer<Editor> (this), found, lane] (int result)
    {
        if (safe != nullptr && result > 0) safe->addPlugin (found[(std::size_t) result - 1], lane);
    });
    return -1;
}

void Editor::addPlugin (const juce::PluginDescription& description, std::optional<int> lane)
{
    // In the simple view nothing is selected, so it goes to the end of the chain.
    const auto order = processor.chainOrder();
    juce::String problem;
    const int slot = processor.addHosted (description, processor.advancedView || order.empty() ? selected : order.back(), problem, lane);
    if (slot < 0) { showProblem ("The plugin did not load", problem); return; }
    strip.syncWithEngine();
    selectSlot (slot);
    simple.refresh();
    openHostedWindow (slot);
}

void Editor::openHostedWindow (int slot)
{
    if (const auto open = hostedWindows.find (slot); open != hostedWindows.end()) { open->second->toFront (true); return; }
    const auto plugin = processor.hosted (slot);
    if (plugin == nullptr) { showProblem (processor.hostedName (slot), processor.hostedProblem (slot)); return; }
    if (! isShowing()) return;

    auto& window = hostedWindows[slot];
    window = std::make_unique<HostedWindow> (plugin, processor.hostedName (slot), *this);
    window->onClose = [safe = juce::Component::SafePointer<Editor> (this), slot]
    {
        juce::MessageManager::callAsync ([safe, slot] { if (safe != nullptr) safe->hostedWindows.erase (slot); });
    };
}

void Editor::closeStaleWindows()
{
    std::erase_if (hostedWindows, [this] (const auto& w) { return processor.hosted (w.first).get() != w.second->plugin(); });
}

// -------------------------------------------------------------- Auto Level

void Editor::startAutoLevel()
{
    if (listening >= 0.0) { listening = -1.0; autoLevel.setToggleState (false, juce::dontSendNotification); autoLevel.setButtonText ("Auto Level"); return; }
    heardPeaks.clear();
    listening = 0.0;
    messageLeft = 0.0;
    autoLevel.setToggleState (true, juce::dontSendNotification);
    autoLevel.setButtonText ("Sing now");
}

void Editor::listenForLevel (float peakDb)
{
    const float untrimmed = peakDb - processor.parameter (processor.modules().inputIndex(), InputStage::trim).natural();
    if (listening >= 0.0 && untrimmed > -55.0f && heardPeaks.size() < kLevelSteps) heardPeaks.push_back (untrimmed);
}

void Editor::finishAutoLevel()
{
    listening = -1.0;
    messageLeft = 2.5;
    autoLevel.setToggleState (false, juce::dontSendNotification);
    if (heardPeaks.size() < 100) { autoLevel.setButtonText ("No voice heard"); return; }

    // The loudest words, without a single pop deciding everything.
    const auto at = heardPeaks.begin() + (std::ptrdiff_t) (0.98 * (double) (heardPeaks.size() - 1));
    std::nth_element (heardPeaks.begin(), at, heardPeaks.end());
    auto& trim = processor.parameter (processor.modules().inputIndex(), InputStage::trim);
    trim.beginChangeGesture();
    trim.setNatural (trim.spec().clamp (kLevelTargetDb - *at));
    trim.endChangeGesture();
    autoLevel.setButtonText ("Level set");
}

void Editor::showMode()
{
    const bool live = processor.quality() == Quality::live;
    liveButton.setToggleState (live, juce::dontSendNotification);
    mixButton.setToggleState (! live, juce::dontSendNotification);
}

void Editor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    showMode();
    strip.syncWithEngine();
    const auto order = processor.chainOrder();
    if (selected < 0 || processor.routing().laneOf (selected) == -2)
        selectSlot (order.empty() ? -1 : order.front());
}

void Editor::timerCallback()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    refresh (juce::jlimit (0.001, 0.2, 0.001 * (now - lastFrame)));
    lastFrame = now;
}

void Editor::refresh (double frameSeconds)
{
    auto& modules = processor.modules();
    if (auto* const input = modules.as<InputStage> (modules.inputIndex()))
        inputLevel.update (input->meter, processor.getMainBusNumInputChannels(), frameSeconds);
    outputLevel.update (processor.outputMeter(), processor.getMainBusNumOutputChannels(), frameSeconds);

    for (int i = 0; i < modules.size(); ++i)
    {
        auto& reader = readers[(std::size_t) i];
        reader.advance (modules[i].track, frameSeconds, [&] (const MeterTrack::Step& step)
        {
            if (i == selected && panel != nullptr) panel->push (step);
            if (i == modules.inputIndex()) listenForLevel (gainToDb (step.detector));
        });
        strip.update (i, reader.now().reductionDb, frameSeconds);
    }
    if (panel != nullptr && panel->isVisible()) panel->update (frameSeconds);
    if ((sinceSlowChecks += frameSeconds) >= 0.1) // Comparing with presets is too much work for every frame.
    {
        sinceSlowChecks = 0.0;
        if (presetBar != nullptr && presetBar->isVisible()) presetBar->update();
        if (simple.isVisible()) simple.refresh();
        closeStaleWindows();
    }

    if (listening >= 0.0)
    {
        listening += frameSeconds;
        if (heardPeaks.size() >= kLevelSteps || listening > kLevelPatience) finishAutoLevel();
        else if (! heardPeaks.empty()) autoLevel.setButtonText ("Sing... " + juce::String (1 + (int) (kLevelSteps - 1 - heardPeaks.size()) / 100));
    }
    else if (messageLeft > 0.0 && (messageLeft -= frameSeconds) <= 0.0) autoLevel.setButtonText ("Auto Level");

    const int latency = processor.getLatencySamples();
    const double rate = processor.getSampleRate();
    if (latency != shownLatency || rate != shownRate)
    {
        shownLatency = latency;
        shownRate = rate;
        latencyLabel.setText ("Latency " + (rate > 0.0 ? juce::String (1000.0 * latency / rate, 1) + " ms" : juce::String (latency) + " samples"),
                              juce::dontSendNotification);
    }
}

void Editor::paint (juce::Graphics& g) { g.fillAll (colour::background); }

void Editor::resized()
{
    const float scale = (float) getWidth() / (float) kBaseWidth;
    content.setTransform (juce::AffineTransform::scale (scale));
    processor.interfaceScale = scale;
}

void Editor::layOutContent()
{
    auto top = juce::Rectangle<int> (kBaseWidth, kTopBar);
    bypassButton.setBounds (top.removeFromRight (kSideColumn + kMargin).withSizeKeepingCentre (88, 30));
    auto middle = top.withTrimmedLeft (300);
    simpleButton.setBounds (middle.removeFromLeft (92).withSizeKeepingCentre (92, 30));
    advancedButton.setBounds (middle.removeFromLeft (92).withSizeKeepingCentre (92, 30));
    middle.removeFromLeft (60);
    liveButton.setBounds (middle.removeFromLeft (70).withSizeKeepingCentre (70, 30));
    mixButton.setBounds (middle.removeFromLeft (70).withSizeKeepingCentre (70, 30));
    latencyLabel.setBounds (middle.removeFromLeft (180).withTrimmedLeft (12));

    auto body = juce::Rectangle<int> (kBaseWidth, kBaseHeight).withTrimmedTop (kTopBar).withTrimmedBottom (kMargin);
    auto left = body.removeFromLeft (kSideColumn), right = body.removeFromRight (kSideColumn);

    left.removeFromTop (28);
    trimKnob.setBounds (left.removeFromBottom (112).reduced (8, 0));
    autoLevel.setBounds (left.removeFromBottom (40).withSizeKeepingCentre (kSideColumn - 14, 28));
    inputLevel.setBounds (left);

    right.removeFromTop (28);
    ceilingKnob.setBounds (right.removeFromBottom (112).reduced (8, 0));
    gainKnob.setBounds (right.removeFromBottom (116).reduced (8, 0).withTrimmedBottom (4));
    outputLevel.setBounds (right.withTrimmedBottom (8));

    simple.setBounds (body.withTrimmedTop (8));
    placePanel();
}

void Editor::paintContent (juce::Graphics& g)
{
    drawMark (g, juce::Rectangle<float> (18.0f, 13.0f, 28.0f, 28.0f), colour::signature);
    g.setColour (colour::text);
    g.setFont (font (22.0f, true).withExtraKerningFactor (0.04f));
    g.drawText ("BG VOCAL LAB", 58, 0, 260, kTopBar, juce::Justification::centredLeft);

    g.setFont (font (14.0f, true));
    g.setColour (colour::textDim);
    g.drawText ("INPUT", 0, kTopBar, kSideColumn, 28, juce::Justification::centred);
    g.drawText ("OUTPUT", kBaseWidth - kSideColumn, kTopBar, kSideColumn, 28, juce::Justification::centred);
    if (! processor.advancedView) return;

    const auto frame = panelFrame().toFloat();
    drawFaceplate (g, frame, 8.0f, selected >= 0 ? colour::forModule (processor.modules()[selected].info().type) : colour::text, panel != nullptr);
    if (panel == nullptr)
    {
        g.setColour (colour::textDim);
        g.setFont (font (17.0f));
        g.drawText ("The chain is empty. Press + to add a module.", frame, juce::Justification::centred);
    }
}

} // namespace bgvl::ui
