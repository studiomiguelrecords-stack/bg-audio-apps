#pragma once

#include "../Modules/Stages.h"
#include "../Plugin/SlotParameter.h"
#include "Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace bgvl::ui
{

/// Name, dial and editable value for one parameter.
/// Double-click resets, shift-drag is fine, the wheel works.
class Knob final : public juce::Component
{
public:
    /// `metal` draws it as an aluminium hardware knob with a printed scale.
    Knob (SlotParameter& parameter, const juce::String& title, juce::Colour accent, const juce::String& help, bool metal = false);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String title;
    juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
    juce::SliderParameterAttachment attachment;
};

/// A small horizontal bar with its name inside. Drag it, or click the number to type.
class ValueBar final : public juce::Slider
{
public:
    ValueBar (SlotParameter& parameter, const juce::String& title, juce::Colour accent, const juce::String& help);

    void paintOverChildren (juce::Graphics&) override;
    void parentHierarchyChanged() override { lookAndFeelChanged(); } ///< Bars are added while the window is open.

private:
    juce::String title;
    juce::SliderParameterAttachment attachment;
};

/// Joined buttons for a parameter with a few named options.
class ChoiceBar final : public juce::Component
{
public:
    /// `stacked` places the buttons above each other, highest value on top.
    ChoiceBar (SlotParameter& parameter, const juce::String& title, juce::Colour accent, const juce::String& help, bool stacked = false);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String title;
    const bool stacked;
    juce::OwnedArray<juce::TextButton> buttons;
    juce::ParameterAttachment attachment;
};

/// Drop-down list for a parameter with many named options.
class ChoiceMenu final : public juce::Component
{
public:
    ChoiceMenu (SlotParameter& parameter, const juce::String& title, const juce::String& help);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String title; ///< Above the box. May be empty.
    juce::ComboBox box;
    std::unique_ptr<juce::ComboBoxParameterAttachment> attachment;
};

/// Round on/off switch for a module or band.
class PowerButton final : public juce::Button
{
public:
    PowerButton (SlotParameter& parameter, juce::Colour accent, const juce::String& help);

private:
    void paintButton (juce::Graphics&, bool over, bool down) override;

    juce::Colour accent;
    juce::ButtonParameterAttachment attachment;
};

/// Illuminated needle meter for gain reduction. Rests at 0 on the right and
/// swings to the left, with the inertia of a real one.
class NeedleMeter final : public juce::Component, public juce::SettableTooltipClient
{
public:
    void push (float reductionDb) { newest = std::max (newest, reductionDb); }
    void update (double frameSeconds);

    void paint (juce::Graphics&) override;
    void resized() override;

    /// Needle position for a reduction: 1 at rest, 0 at 20 dB.
    static float position (float reductionDb);

private:
    void paintFace (juce::Graphics&) const;
    juce::Point<float> pivot() const;
    float angleFor (float position) const;

    juce::Image face; ///< Everything that does not move.
    float faceScale = 0.0f;
    float newest = 0.0f, target = 0.0f, shown = 1.0f, speed = 0.0f, held = 0.0f;
    double heldAge = 0.0;
};

/// Previous, name, next. Click the name for the whole list.
class PresetPicker final : public juce::Component, public juce::SettableTooltipClient
{
public:
    PresetPicker();

    std::function<void (int direction)> onStep;
    std::function<void()> onOpenList;

    void show (const juce::String& name, bool edited);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;

    juce::Component& list() noexcept { return *this; }

private:
    juce::String shownName;
    bool shownEdited = false;
    juce::TextButton previous { "<" }, next { ">" };
};

/// Stitched level meter: bright up to the average, dim up to the peak, with a
/// hold line and the highest peak in numbers. Click to clear the number.
class LevelView final : public juce::Component, public juce::SettableTooltipClient
{
public:
    /// Marks the zone that peaks should land in.
    void setTarget (float lowDb, float highDb);

    /// Takes the newest measurement. Call once per frame.
    void update (LevelMeter& source, int numChannels, double frameSeconds);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    struct Channel { float peak = kSilenceDb, average = kSilenceDb, hold = kSilenceDb; double holdAge = 0.0; };

    std::array<Channel, kMaxChannels> channels;
    std::array<int, 2 + 3 * kMaxChannels> drawn {};
    int   shownChannels = 1;
    float highest = kSilenceDb, targetLow = 0.0f, targetHigh = 0.0f;
    std::uint32_t seen = 0;
    double sinceUpdate = 0.0, sinceAudio = 0.0;
};

/// Scrolling view of a dynamics module: what it hears (grey, from below), its
/// threshold (line, can be dragged) and what it takes away (colour, from above).
class DynamicsView final : public juce::Component, public juce::SettableTooltipClient
{
public:
    DynamicsView (SlotParameter& threshold, juce::Colour accent, juce::String heardLabel, float lowestDb, float highestDb, float reductionSpanDb);

    void push (const MeterTrack::Step&);
    void update (double frameSeconds);

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    juce::Rectangle<float> plotArea() const;
    float yForLevel (float db) const;
    bool  isNearThreshold (float y) const;

    struct Moment { float detectorDb = kSilenceDb, reductionDb = 0.0f; };
    static constexpr std::size_t kMoments = 600; // Six seconds.

    std::array<Moment, kMoments> history {};
    std::size_t newest = 0;

    SlotParameter& threshold;
    juce::Colour accent;
    juce::String heardLabel;
    float lowest, highest, reductionSpan;
    std::size_t stillSteps = 0;
    float shownReduction = 0.0f, drawnReduction = 0.0f;
    double shownAge = 0.0, waited = 0.0;
    bool  dragging = false, hovering = false;
    float grabOffset = 0.0f;
    juce::ParameterAttachment attachment;
};

} // namespace bgvl::ui
