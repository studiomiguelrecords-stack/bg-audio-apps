#pragma once

#include "../UI/Controls.h"
#include "MasterProcessor.h"

namespace bgvl::ui
{

/// One choice in a grid: a name with a short line below it.
class Tile final : public juce::Button
{
public:
    Tile (const juce::String& name, const juce::String& line, const juce::String& help, juce::Colour accent);
private:
    void paintButton (juce::Graphics&, bool over, bool down) override;
    juce::String line;
    juce::Colour accent;
};

/// Illuminated needle: how far the last three seconds are from the target.
class LoudnessDial final : public juce::Component, public juce::SettableTooltipClient
{
public:
    void update (float shortTerm, float target, double frameSeconds);
    void paint (juce::Graphics&) override;
    void resized() override { face = {}; }
private:
    static float position (float distance); ///< 0 at -18 LU, 1 at +6 LU.
    void paintFace (juce::Graphics&) const;
    juce::Point<float> pivot() const { return { 0.5f * (float) getWidth(), 1.18f * (float) getHeight() }; }
    static float angleFor (float p) { return juce::jmap (juce::jlimit (-0.04f, 1.03f, p), -0.70f, 0.70f); }
    juce::Image face;
    float faceScale = 0.0f, shown = -0.04f, speed = 0.0f, drawn = -1.0f;
    juce::String reading;
};

/// The song before and after. Click to jump.
class SongView final : public juce::Component
{
public:
    explicit SongView (master::MasterProcessor& p) : processor (p) {}
    void refresh();
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent& e) override { mouseDrag (e); }
    void mouseDrag (const juce::MouseEvent&) override;
    bool hovering = false; ///< A file is being held over the window.
private:
    using Shape = std::vector<float>;
    static Shape shapeOf (const master::Song*, int columns);
    juce::String message() const;
    master::MasterProcessor& processor;
    const master::Song *shownSong = nullptr, *shownMaster = nullptr;
    Shape before, after;
    juce::String drawn;
};

/// What the master measures, against what the destination asks for.
class ResultView final : public juce::Component
{
public:
    explicit ResultView (master::MasterProcessor& p) : processor (p) {}
    void refresh();
    void paint (juce::Graphics&) override;

    enum class State { waiting, good, warning };
    struct Line { juce::String label, value, wanted; State state = State::waiting; };
    struct Content
    {
        juce::String loudness, scope, title, text;
        State state = State::waiting;
        std::vector<Line> lines;
        juce::String signature() const;
    };
    Content content() const;
private:
    master::MasterProcessor& processor;
    Content shown;
};

/// Response of the tone stage, 20 Hz to 20 kHz.
class ToneCurve final : public juce::Component
{
public:
    explicit ToneCurve (master::MasterProcessor& p) : processor (p) {}
    void refresh();
    void paint (juce::Graphics&) override;
private:
    master::MasterProcessor& processor;
    std::vector<float> drawn;
};

/// A plate with the controls of one stage.
class StagePlate final : public juce::Component
{
public:
    StagePlate (master::MasterProcessor&, int stage);
    void refresh (float reductionDb, double frameSeconds);
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    master::MasterProcessor& processor;
    const int stage;
    juce::Colour accent;
    std::unique_ptr<PowerButton> power;
    std::vector<std::unique_ptr<juce::Component>> controls;
    std::unique_ptr<ToneCurve> curve;
    std::unique_ptr<juce::TextButton> match;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String shownMatch;
    float reduction = 0.0f;
    int drawnReduction = -1;
};

/// The way of the song through the stages. Drag a stage to another place. Each
/// one can work on everything, the middle or the sides, and beside the untouched sound.
class PathStrip final : public juce::Component
{
public:
    static constexpr int kHeight = 62;

    explicit PathStrip (master::MasterProcessor&);
    ~PathStrip() override;
    void refresh();
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Chip;
    juce::Rectangle<int> placeOf (int position) const;
    void drag (Chip&, int x);
    void drop();
    void showPaths();
    Chip& chipFor (int stage) const;

    master::MasterProcessor& processor;
    juce::TextButton pathButton { "Path" };
    std::vector<std::unique_ptr<Chip>> chips; ///< Tone, glue, warmth, width.
    master::Order shown = master::kUsualOrder;
    const Chip* held = nullptr;
};

/// The window of the mastering plugin. Three questions from top to bottom, the
/// answer on the right.
class MasterEditor final : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    static constexpr int kBaseWidth = 1080, kBaseHeight = 730;

    explicit MasterEditor (master::MasterProcessor&);
    ~MasterEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh (double frameSeconds); ///< Driven by a timer, or by tests.
    void showAdvanced (bool);

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { songView.hovering = true; }
    void fileDragExit (const juce::StringArray&) override            { songView.hovering = false; }
    void filesDropped (const juce::StringArray&, int, int) override;

    ResultView& results() noexcept { return resultView; }

private:
    void timerCallback() override;
    void paintContent (juce::Graphics&);
    void layOut();
    void browse();
    void save();
    void updateButtons();

    struct Content final : juce::Component
    {
        explicit Content (MasterEditor& e) : editor (e) {}
        void paint (juce::Graphics& g) override { editor.paintContent (g); }
        MasterEditor& editor;
    };

    master::MasterProcessor& processor;
    Look look;
    Content content { *this };
    juce::TooltipWindow tooltips { this, 600 };

    juce::TextButton simpleButton { "Simple" }, advancedButton { "Advanced" }, original { "Hear Original" }, restart { "Reset Meter" }, bypassButton { "Bypass" };
    juce::ButtonParameterAttachment bypassAttachment;
    juce::TextButton mainButton, secondButton, closeButton { "Close Song" };

    // BG Vocal Lab in the same song. There while one is connected.
    juce::TextButton quieter { "-" }, louder { "+" }, vocalChanged { "Vocal changed, listen again" };
    juce::String connected, vocalLabel, vocalGain, shownKey;
    void refreshVocals();

    SongView songView;
    ResultView resultView;
    LoudnessDial dial;
    juce::String shownName;
    juce::OwnedArray<Tile> destinationTiles, styleTiles;
    juce::Slider strengthKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
    juce::OwnedArray<StagePlate> plates;
    PathStrip path;
    bool shownUsual = true;
    std::array<MeterReader, master::numStages> readers;
    std::unique_ptr<juce::FileChooser> chooser;
    double lastFrame = 0.0, sinceSlowChecks = 1.0;
};

} // namespace bgvl::ui
