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
      strip (p), simple (p), tracks (p), syncPage (p), card (p), stems (p)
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
    advancedButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    tracksButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    syncButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &simpleButton, &advancedButton, &tracksButton, &syncButton }) b->setColour (juce::TextButton::buttonOnColourId, colour::gold);
    simpleButton.setTooltip ("Pick a style and sing.");
    advancedButton.setTooltip ("Every module with all its controls.");
    simpleButton.onClick   = [this] { showAdvanced (false); };
    advancedButton.onClick = [this] { showAdvanced (true); };
    tracksButton.setTooltip ("Input volume and effects for up to eight tracks, and Easy Mix.");
    tracksButton.onClick = [this] { showTracks(); };
    syncButton.setTooltip ("Puts doubles and ad-libs in time with the lead.");
    syncButton.onClick = [this] { showSync(); };
    chooseButton.setTooltip ("Which tracks of the song come into the plugin, and which of them are main voices.");
    chooseButton.onClick = [this] { tracks.showChooser(); };
    voiceButton.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    voiceButton.setTooltip ("Press, then sing or play the vocal for ten seconds. Sets the level and fits the chain to this voice and this microphone.");
    voiceButton.onClick = [this] { startVoiceCheck(); };
    card.onHeightChanged = [this] { placeCard(); };
    simple.onChooseBeat = [this] { chooseBeat(); };

    exportButton.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    exportButton.setTooltip ("Runs your recordings through this sound and saves them in a folder, ready for any DAW.");
    exportButton.onClick = [this] { showExport (! stems.isVisible()); };
    stems.onClose = [this] { showExport (false); };

    undoButton.setTitle ("Undo last change");
    redoButton.setTitle ("Redo change");
    undoButton.onClick = [this] { processor.undo(); showHistory(); strip.syncWithEngine(); simple.refresh(); };
    redoButton.onClick = [this] { processor.redo(); showHistory(); strip.syncWithEngine(); simple.refresh(); };
    undoButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    redoButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &sideA, &sideB })
    {
        b->setColour (juce::TextButton::buttonOnColourId, colour::text);
        b->setTooltip ("Two sounds to choose from. B starts as a copy of A.");
        b->onClick = [this, b] { if ((processor.side() == 0) != (b == &sideA)) processor.switchSide(); showHistory(); strip.syncWithEngine(); simple.refresh(); };
    }
    sideA.setConnectedEdges (juce::Button::ConnectedOnRight);
    sideB.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    copySide.setConnectedEdges (juce::Button::ConnectedOnLeft);
    copySide.setTitle ("Copy to the other side");
    copySide.setTooltip ("Copies this sound to the other letter.");
    copySide.onClick = [this] { processor.copySide(); };
    compareButton.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    compareButton.setTooltip ("Hear the voice without the plugin, just as loud. So you judge the sound and not the volume. Never goes into an export.");
    compareButton.onClick = [this] { processor.setComparing (! processor.isComparing()); showHistory(); };

    for (juce::Component* c : std::initializer_list<juce::Component*> { &liveButton, &mixButton, &bypassButton, &latencyLabel, &inputLevel,
                                                                        &outputLevel, &trimKnob, &gainKnob, &ceilingKnob, &strip,
                                                                        &simple, &simpleButton, &advancedButton, &tracksButton, &chooseButton, &voiceButton, &tracks, &syncButton, &syncPage,
                                                                        &undoButton, &redoButton, &sideA, &sideB, &copySide, &compareButton })
        content.addAndMakeVisible (c);
    content.addChildComponent (card);
    content.addChildComponent (stems);
    content.addChildComponent (dropHint);
    content.addChildComponent (exportButton);

    content.setSize (kBaseWidth, kBaseHeight);
    layOutContent();
    showMode();
    showHistory();

    const auto order = processor.chainOrder();
    const int remembered = processor.selectedSlot;
    const bool stillThere = processor.routing().laneOf (remembered) != -2 && processor.modules()[remembered].info().movable;
    selectSlot (stillThere ? remembered : order.empty() ? -1 : order.front());
    showView();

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
    processor.setComparing (false); // Nobody could switch it off again.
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
    processor.tracksView = false;
    processor.syncView = false;
    showView();
}

void Editor::showTracks()
{
    processor.advancedView = false;
    processor.tracksView = true;
    processor.syncView = false;
    showView();
}

void Editor::showSync()
{
    processor.advancedView = false;
    processor.tracksView = false;
    processor.syncView = true;
    showView();
}

void Editor::showExport (bool visible)
{
    stems.setVisible (visible);
    exportButton.setToggleState (visible, juce::dontSendNotification);
    if (visible) { stems.refresh(); stems.toFront (false); }
}

void Editor::showView()
{
    showExport (false);
    const bool advanced = processor.advancedView, mixing = processor.tracksView && ! advanced, syncing = processor.syncView && ! advanced && ! mixing;
    simpleButton.setToggleState (! advanced && ! mixing && ! syncing, juce::dontSendNotification);
    advancedButton.setToggleState (advanced, juce::dontSendNotification);
    tracksButton.setToggleState (mixing, juce::dontSendNotification);
    syncButton.setToggleState (syncing, juce::dontSendNotification);
    simple.setVisible (! advanced && ! mixing && ! syncing);
    syncPage.setVisible (syncing);
    if (syncing) syncPage.refresh();
    tracks.setVisible (mixing);
    exportButton.setVisible (isStandalone()); // There are no tracks to choose there, and nobody to compensate latency.
    chooseButton.setVisible (mixing && ! isStandalone());
    latencyLabel.setVisible (! mixing && ! isStandalone());
    if (mixing) card.setVisible (false);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &inputLevel, &trimKnob, &voiceButton }) c->setVisible (! mixing); // Every strip has its own.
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

// ------------------------------------------------------------- Voice Check

void Editor::startVoiceCheck()
{
    auto& check = processor.voiceCheck();
    if (check.now() == VoiceCheck::State::listening) { if (check.canFinish()) check.finish(); else check.cancel(); }
    else if (! check.isBusy() && (card.isVisible() || ! processor.voiceProfile().checked)) check.start();
    card.setVisible (check.isBusy() || check.now() != VoiceCheck::State::idle || processor.voiceProfile().checked);
    card.refresh();
    placeCard();
    card.toFront (false);
}

/// Beside its button, over the page.
void Editor::placeCard()
{
    const int height = card.neededHeight();
    card.setBounds (kSideColumn + 8, voiceButton.getBottom() + 60 - height, 500, height);
}

void Editor::showHistory()
{
    const auto state = processor.undoLabel() + "|" + processor.redoLabel() + "|" + juce::String ((int) processor.canUndo()) + juce::String ((int) processor.canRedo())
                     + juce::String (processor.side()) + juce::String ((int) processor.isComparing());
    if (state == shownHistory) return;
    shownHistory = state;
    undoButton.setEnabled (processor.canUndo());
    redoButton.setEnabled (processor.canRedo());
    undoButton.setTooltip (processor.canUndo() ? "Undo: " + processor.undoLabel() : juce::String ("Nothing to undo."));
    redoButton.setTooltip (processor.canRedo() ? "Redo: " + processor.redoLabel() : juce::String ("Nothing to redo."));
    sideA.setToggleState (processor.side() == 0, juce::dontSendNotification);
    sideB.setToggleState (processor.side() == 1, juce::dontSendNotification);
    compareButton.setToggleState (processor.isComparing(), juce::dontSendNotification);
}

// -------------------------------------------------------- Key from the beat

namespace { const juce::String kSongFiles = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg"; }

bool Editor::isInterestedInFileDrag (const juce::StringArray& files)
{
    if (files.size() > 1 || stems.isVisible()) return isStandalone() || stems.isVisible();
    return files.size() == 1 && juce::WildcardFileFilter (kSongFiles, {}, {}).isFileSuitable (juce::File (files[0]));
}

void Editor::fileDragEnter (const juce::StringArray& files, int, int)
{
    dropHint.text = files.size() > 1 || stems.isVisible() ? "Drop the recordings to export them as stems" : "Drop the beat to find the key of the song";
    dropHint.setVisible (true);
    dropHint.toFront (false);
}

void Editor::filesDropped (const juce::StringArray& files, int, int)
{
    dropHint.setVisible (false);
    if (files.size() > 1 || stems.isVisible()) { if (! stems.isVisible()) showExport(); stems.addFiles (files); return; }
    if (files.size() == 1) processor.openBeat (juce::File (files[0]));
}

void Editor::chooseBeat()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose the beat of the song", juce::File(), kSongFiles);
    using Flags = juce::FileBrowserComponent;
    chooser->launchAsync (Flags::openMode | Flags::canSelectFiles, [safe = juce::Component::SafePointer<Editor> (this)] (const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->processor.openBeat (c.getResult());
    });
}

void Editor::DropHint::paint (juce::Graphics& g)
{
    g.fillAll (colour::background.withAlpha (0.86f));
    g.setColour (colour::gold);
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (18.0f), 16.0f, 3.0f);
    g.setFont (font (30.0f, true));
    g.drawText (text, getLocalBounds(), juce::Justification::centred);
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
        });
        strip.update (i, reader.now().reductionDb, frameSeconds);
    }
    if (panel != nullptr && panel->isVisible()) panel->update (frameSeconds);
    if ((sinceSlowChecks += frameSeconds) >= 0.1) // Comparing with presets is too much work for every frame.
    {
        sinceSlowChecks = 0.0;
        if (presetBar != nullptr && presetBar->isVisible()) presetBar->update();
        if (simple.isVisible()) simple.refresh();
        if (syncPage.isVisible()) syncPage.refresh();
        closeStaleWindows();
        showHistory();
        if (card.isVisible()) card.refresh();
        if (stems.isVisible()) stems.refresh();
        const auto checking = processor.voiceCheck().now();
        voiceButton.setToggleState (checking == VoiceCheck::State::listening && card.isVisible(), juce::dontSendNotification);
        const auto key = processor.masterKey();
        const auto now = ! processor.isLinked() ? juce::String() : key ? "Connected, key " + juce::String (key->text()) : juce::String ("Master Lab connected");
        if (now != connected) { connected = now; content.repaint (0, 0, 228, kTopBar); }
    }

    tracks.refresh (frameSeconds);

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
    dropHint.setBounds (0, 0, kBaseWidth, kBaseHeight);
    top.removeFromRight (kMargin);
    const auto put = [&top] (juce::Component& c, int width) { c.setBounds (top.removeFromLeft (width).withSizeKeepingCentre (width, 30)); };
    bypassButton.setBounds (top.removeFromRight (72).withSizeKeepingCentre (72, 30));
    top.removeFromRight (6);
    compareButton.setBounds (top.removeFromRight (78).withSizeKeepingCentre (78, 30));
    top.removeFromLeft (228);
    for (auto* b : { &simpleButton, &advancedButton, &tracksButton, &syncButton }) put (*b, b == &advancedButton ? 76 : 58);
    top.removeFromLeft (12);
    for (auto* b : { &undoButton, &redoButton }) put (*b, 36);
    top.removeFromLeft (10);
    for (auto* b : { &sideA, &sideB }) put (*b, 32);
    put (copySide, 46);
    top.removeFromLeft (12);
    for (auto* b : { &liveButton, &mixButton }) put (*b, 48);
    latencyLabel.setBounds (top.withTrimmedLeft (4).withTrimmedRight (4));
    exportButton.setBounds (top.withSizeKeepingCentre (top.getWidth() - 10, 30));
    chooseButton.setBounds (top.withSizeKeepingCentre (top.getWidth() - 10, 30));

    auto body = juce::Rectangle<int> (kBaseWidth, kBaseHeight).withTrimmedTop (kTopBar).withTrimmedBottom (kMargin);
    auto left = body.removeFromLeft (kSideColumn), right = body.removeFromRight (kSideColumn);

    left.removeFromTop (28);
    trimKnob.setBounds (left.removeFromBottom (112).reduced (8, 0));
    voiceButton.setBounds (left.removeFromBottom (40).withSizeKeepingCentre (kSideColumn - 10, 28));
    inputLevel.setBounds (left);

    right.removeFromTop (28);
    ceilingKnob.setBounds (right.removeFromBottom (112).reduced (8, 0));
    gainKnob.setBounds (right.removeFromBottom (116).reduced (8, 0).withTrimmedBottom (4));
    outputLevel.setBounds (right.withTrimmedBottom (8));

    simple.setBounds (body.withTrimmedTop (8));
    syncPage.setBounds (simple.getBounds());
    stems.setBounds (simple.getBounds().expanded (2, 4)); // Nothing of the page behind it looks out.
    tracks.setBounds (juce::Rectangle<int>::leftTopRightBottom (10, kTopBar + 8, body.getRight(), body.getBottom()));
    placePanel();
    placeCard();
}

void Editor::paintContent (juce::Graphics& g)
{
    drawMark (g, juce::Rectangle<float> (18.0f, 13.0f, 28.0f, 28.0f), colour::signature);
    drawName (g, "BG VOCAL LAB", connected, kTopBar);

    g.setFont (font (14.0f, true));
    g.setColour (colour::textDim);
    if (! tracks.isVisible()) g.drawText ("INPUT", 0, kTopBar, kSideColumn, 28, juce::Justification::centred);
    g.drawText ("OUTPUT", kBaseWidth - kSideColumn, kTopBar, kSideColumn, 28, juce::Justification::centred);
    if (! processor.advancedView) return;

    const auto frame = panelFrame().toFloat();
    drawFaceplate (g, frame, 8.0f, selected >= 0 ? colour::forModule (processor.modules()[selected].info().type) : colour::text);
    if (panel == nullptr)
    {
        g.setColour (colour::textDim);
        g.setFont (font (17.0f));
        g.drawText ("The chain is empty. Press + to add a module.", frame, juce::Justification::centred);
    }
}

} // namespace bgvl::ui
