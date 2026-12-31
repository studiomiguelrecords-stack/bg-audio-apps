#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"

namespace bgvl::ui
{

/// Easy Mix on top, below it one strip for every track that comes in, and on
/// the right the controls that work on all of them.
class TracksView final : public juce::Component
{
public:
    explicit TracksView (PluginProcessor&);
    ~TracksView() override;

    /// The list of the song's tracks. Where the host does not give one, how to connect them by hand.
    void showChooser();

    void refresh (double frameSeconds); ///< Every frame, also while hidden: listening goes on.
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Strip;
    class AllTracks;
    class EasyPanel;
    class Chooser;
    class Chains;

    PluginProcessor& processor;
    std::unique_ptr<EasyPanel> easy;
    std::vector<std::unique_ptr<Strip>> strips;
    std::unique_ptr<AllTracks> all;
    std::unique_ptr<Chooser> chooser;
    std::unique_ptr<Chains> chains;
    double sinceNames = 1.0;
    int nextChain = 0;
};

} // namespace bgvl::ui
