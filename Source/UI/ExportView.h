#pragma once

#include "../Plugin/PluginProcessor.h"
#include "../Plugin/StemExport.h"
#include "Controls.h"

namespace bgvl::ui
{

/// Recordings in, finished stems in a folder out. For the standalone app.
class ExportView final : public juce::Component
{
public:
    explicit ExportView (PluginProcessor&);

    void addFiles (const juce::StringArray& paths);
    void exportTo (const juce::File& parent);
    void refresh(); ///< Ten times a second.

    StemExport& exporter() noexcept { return work; }
    int count() const noexcept { return (int) rows.size(); }
    std::function<void()> onClose;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Row final : juce::Component
    {
        Row (ExportView&, const juce::File&, StemExport::Part);
        void paint (juce::Graphics&) override;
        void resized() override;
        ExportView& view;
        juce::File file;
        juce::ComboBox part;
        juce::TextButton remove { "x" };
    };
    void layOutRows();
    void chooseFiles();
    void chooseFolder();

    PluginProcessor& processor;
    StemExport work;
    std::vector<std::unique_ptr<Row>> rows;
    juce::Component list;
    juce::Viewport scroll;
    juce::TextButton add { "Add files" }, go { "Export to a folder" }, open { "Open the folder" }, close { "Close" };
    juce::ToggleButton space { "Reverb and echo in separate files" };
    juce::Label tempoName { {}, "Song tempo (BPM)" }, tempo { {}, "120" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String note, shown;
};

} // namespace bgvl::ui
