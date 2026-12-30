#pragma once

#include "../Engine/ModulePool.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace bgvl::ui
{

namespace colour
{
    inline const juce::Colour background { 0xff131216 };
    inline const juce::Colour panel      { 0xff1d1b21 };
    inline const juce::Colour raised     { 0xff2a272f };
    inline const juce::Colour line       { 0xff45404c };
    inline const juce::Colour text       { 0xfff5f0e6 };
    inline const juce::Colour textDim    { 0xffb3acb4 };
    inline const juce::Colour gold       { 0xffffc94d };
    inline const juce::Colour signature  { 0xffff5d52 };
    inline const juce::Colour warning    { 0xffffb84d };

    /// One colour per kind of module, so the chain can be read at a glance.
    juce::Colour forModule (ModuleType type);
}

/// Condensed enough for tight labels, and covers Cyrillic.
/// "F#" for 66.4. Without the octave, which every program counts differently.
juce::String noteName (float midiNote);

juce::Font font (float height, bool strong = false);

/// Fine horizontal grain for the metal, drawn once and tiled.
///
/// Must not be a static: an image that lives until the DLL unloads takes the
/// graphics driver down with it, and the host hangs.
struct BrushedGrain
{
    BrushedGrain();
    juce::Image image;
};

/// Dark brushed metal with a lit upper edge. `tint` colours it slightly.
void drawFaceplate (juce::Graphics& g, juce::Rectangle<float> area, float corner, juce::Colour tint, bool screws);

/// A recessed glass window, for graphs and meters.
void drawGlassEdge (juce::Graphics& g, juce::Rectangle<float> area, float corner);

/// The woven diamond used as the plugin's mark.
void drawMark (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour c);

class Look final : public juce::LookAndFeel_V4
{
public:
    Look();

    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;

    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float position,
                           float startAngle, float endAngle, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float position, float minimum, float maximum,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;

    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;

    void drawComboBox (juce::Graphics&, int w, int h, bool down, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground (juce::Graphics&, int w, int h) override;

    void drawTooltip (juce::Graphics&, const juce::String&, int w, int h) override;
    juce::Rectangle<int> getTooltipBounds (const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;

private:
    /// A double-click on a value selects all of it, unit included, so that
    /// typing replaces it instead of adding to it.
    struct SelectWholeValue final : juce::MouseListener
    {
        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (auto* const editor = dynamic_cast<juce::TextEditor*> (e.eventComponent)) editor->selectAll();
        }
    };
    SelectWholeValue selectWholeValue;
    juce::SharedResourcePointer<BrushedGrain> grain; // Kept while any window is open.
};

} // namespace bgvl::ui
