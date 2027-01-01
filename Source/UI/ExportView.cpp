#include "ExportView.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kPad = 24, kRow = 42, kHeader = 92, kFooter = 128;
    const juce::String kKinds = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg";
}

ExportView::Row::Row (ExportView& v, const juce::File& f, StemExport::Part p) : view (v), file (f)
{
    int id = 0;
    for (const char* const name : { "Lead", "Hook", "Ad-lib", "Music, unchanged" }) part.addItem (name, ++id);
    part.setSelectedId ((int) p + 1, juce::dontSendNotification);
    part.setTitle ("What " + f.getFileName() + " is");
    remove.setTitle ("Remove " + f.getFileName());
    remove.onClick = [this]
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ExportView> (&view), me = this]
        {
            if (safe == nullptr) return;
            std::erase_if (safe->rows, [me] (const auto& r) { return r.get() == me; });
            safe->layOutRows();
        });
    };
    addAndMakeVisible (part);
    addAndMakeVisible (remove);
}

void ExportView::Row::paint (juce::Graphics& g)
{
    g.setColour (colour::raised);
    g.fillRoundedRectangle (getLocalBounds().toFloat().withTrimmedBottom (6.0f), 7.0f);
    g.setColour (colour::text);
    g.setFont (font (16.0f));
    g.drawFittedText (file.getFileName(), getLocalBounds().withTrimmedBottom (6).withTrimmedLeft (14).withRight (part.getX() - 10), juce::Justification::centredLeft, 1, 0.8f);
}

void ExportView::Row::resized()
{
    auto area = getLocalBounds().withTrimmedBottom (6).reduced (6, 4);
    remove.setBounds (area.removeFromRight (30));
    area.removeFromRight (8);
    part.setBounds (area.removeFromRight (176));
}

ExportView::ExportView (PluginProcessor& p) : processor (p)
{
    scroll.setViewedComponent (&list, false);
    scroll.setScrollBarsShown (true, false);
    add.onClick = [this] { chooseFiles(); };
    go.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    go.onClick = [this] { if (work.isBusy()) work.cancel(); else chooseFolder(); };
    open.onClick = [this] { work.folder().startAsProcess(); };
    close.onClick = [this] { if (onClose) onClose(); };
    space.setTooltip ("Two files for each voice. Played together they are the finished voice, and the reverb stays adjustable in your DAW.");
    space.setColour (juce::ToggleButton::textColourId, colour::text);
    space.setColour (juce::ToggleButton::tickColourId, colour::gold);
    tempoName.setFont (font (15.0f));
    tempoName.setColour (juce::Label::textColourId, colour::textDim);
    tempoName.setJustificationType (juce::Justification::centredRight);
    tempo.setFont (font (16.0f));
    tempo.setEditable (true);
    tempo.setTitle ("Song tempo");
    tempo.setTooltip ("The echo follows it.");
    tempo.setJustificationType (juce::Justification::centred);
    tempo.setColour (juce::Label::backgroundColourId, colour::raised);
    tempo.setColour (juce::Label::textColourId, colour::text);
    tempo.onTextChange = [this]
    {
        const double v = tempo.getText().replaceCharacter (',', '.').getDoubleValue();
        tempo.setText (juce::String (v > 0.0 ? juce::jlimit (30.0, 300.0, v) : 120.0), juce::dontSendNotification);
    };
    for (juce::Component* c : std::initializer_list<juce::Component*> { &scroll, &add, &go, &close, &space, &tempoName, &tempo }) addAndMakeVisible (c);
    addChildComponent (open);
    refresh();
}

void ExportView::addFiles (const juce::StringArray& paths)
{
    if (work.isBusy()) return;
    note.clear();
    for (const auto& path : paths)
    {
        const juce::File file (path);
        if (! file.existsAsFile() || ! juce::WildcardFileFilter (kKinds, {}, {}).isFileSuitable (file)) { note = file.getFileName() + " is not a sound file."; continue; }
        if (count() >= StemExport::kMost) { note = "No more than " + juce::String (StemExport::kMost) + " files at once."; break; }
        if (std::any_of (rows.begin(), rows.end(), [&] (const auto& r) { return r->file == file; })) continue;
        const bool hasLead = std::any_of (rows.begin(), rows.end(), [] (const auto& r) { return r->part.getSelectedId() == StemExport::lead + 1; });
        rows.push_back (std::make_unique<Row> (*this, file, StemExport::partFromName (file.getFileNameWithoutExtension(), ! hasLead)));
        list.addAndMakeVisible (*rows.back());
    }
    layOutRows();
}

void ExportView::layOutRows()
{
    list.setSize (scroll.getMaximumVisibleWidth(), std::max (1, count() * kRow));
    for (std::size_t i = 0; i < rows.size(); ++i) rows[i]->setBounds (0, (int) i * kRow, scroll.getMaximumVisibleWidth(), kRow);
    refresh();
    repaint();
}

void ExportView::chooseFiles()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose the recordings of one song", juce::File(), kKinds);
    using Flags = juce::FileBrowserComponent;
    chooser->launchAsync (Flags::openMode | Flags::canSelectFiles | Flags::canSelectMultipleItems, [safe = juce::Component::SafePointer<ExportView> (this)] (const juce::FileChooser& c)
    {
        if (safe == nullptr) return;
        juce::StringArray paths;
        for (const auto& f : c.getResults()) paths.add (f.getFullPathName());
        safe->addFiles (paths);
    });
}

void ExportView::chooseFolder()
{
    if (rows.empty()) return;
    chooser = std::make_unique<juce::FileChooser> ("Choose where the folder with the stems goes", rows.front()->file.getParentDirectory());
    using Flags = juce::FileBrowserComponent;
    chooser->launchAsync (Flags::openMode | Flags::canSelectDirectories, [safe = juce::Component::SafePointer<ExportView> (this)] (const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->exportTo (c.getResult());
    });
}

void ExportView::exportTo (const juce::File& parent)
{
    note.clear();
    std::vector<StemExport::Item> items;
    for (const auto& r : rows) items.push_back ({ r->file, (StemExport::Part) (r->part.getSelectedId() - 1) });
    work.start (processor.captureSession(), items, { tempo.getText().getDoubleValue(), space.getToggleState() }, parent);
    refresh();
}

void ExportView::refresh()
{
    const bool busy = work.isBusy(), finished = ! busy && work.folder() != juce::File();
    go.setButtonText (busy ? "Stop" : "Export to a folder");
    go.setToggleState (! busy && ! rows.empty(), juce::dontSendNotification);
    go.setEnabled (busy || ! rows.empty());
    open.setVisible (finished);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &add, &space, &tempo }) c->setEnabled (! busy);
    for (auto& r : rows) r->setEnabled (! busy);
    const auto now = juce::String (work.progress(), 3) + work.problem() + note + juce::String (count()) + juce::String ((int) busy);
    if (now != shown) { shown = now; repaint(); }
}

void ExportView::resized()
{
    auto area = getLocalBounds().reduced (kPad, 0);
    close.setBounds (area.getRight() - 72, 20, 72, 30);
    add.setBounds (close.getX() - 104, 20, 96, 30);
    scroll.setBounds (area.withTrimmedTop (kHeader).withTrimmedBottom (kFooter));
    auto foot = area.removeFromBottom (kFooter).withTrimmedTop (42);
    auto line = foot.removeFromTop (30);
    space.setBounds (line.removeFromLeft (300));
    tempo.setBounds (line.removeFromRight (64));
    tempoName.setBounds (line.removeFromRight (150));
    foot.removeFromTop (8);
    line = foot.removeFromTop (34);
    go.setBounds (line.removeFromRight (190));
    line.removeFromRight (8);
    open.setBounds (line.removeFromRight (150));
    layOutRows();
}

void ExportView::paint (juce::Graphics& g)
{
    drawFaceplate (g, getLocalBounds().toFloat(), 10.0f, colour::gold);
    auto head = getLocalBounds().reduced (kPad, 0).withTrimmedTop (18).withRight (add.getX() - 12);
    g.setColour (colour::text);
    g.setFont (font (22.0f, true));
    g.drawText ("Export stems", head.removeFromTop (28), juce::Justification::centredLeft);
    g.setColour (colour::textDim);
    g.setFont (font (15.0f));
    const auto style = processor.presetName();
    g.drawFittedText ("Every voice goes through " + (style.isNotEmpty() ? style : juce::String ("the sound you have now")) + ". The files all start together and open in any DAW.",
                      head.removeFromTop (36), juce::Justification::topLeft, 2, 0.9f);
    if (rows.empty())
    {
        g.setFont (font (18.0f));
        g.drawText ("Drop the vocals here, and the beat if you want it in the folder too", scroll.getBounds(), juce::Justification::centred);
    }

    const auto status = getLocalBounds().reduced (kPad, 0).withTop (getHeight() - kFooter + 8).withHeight (26);
    g.setFont (font (15.0f));
    if (work.isBusy())
    {
        const auto bar = status.toFloat().withSizeKeepingCentre ((float) status.getWidth(), 6.0f);
        g.setColour (colour::line);
        g.fillRoundedRectangle (bar, 3.0f);
        g.setColour (colour::gold);
        g.fillRoundedRectangle (bar.withWidth (std::max (6.0f, bar.getWidth() * work.progress())), 3.0f);
        return;
    }
    const auto trouble = work.problem().isNotEmpty() ? work.problem() : note;
    juce::String text = trouble;
    if (text.isEmpty() && work.folder() != juce::File())
        text = juce::String (work.filesWritten()) + " files are ready: " + work.folder().getFullPathName() + ". Put them all at the start of a " + juce::String (work.sampleRate() / 1000.0) + " kHz project.";
    g.setColour (trouble.isNotEmpty() ? colour::warning : colour::text);
    g.drawFittedText (text, status, juce::Justification::centredLeft, 1, 0.75f);
}

} // namespace bgvl::ui
