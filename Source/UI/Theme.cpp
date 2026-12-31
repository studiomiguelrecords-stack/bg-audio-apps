#include "Theme.h"

namespace bgvl::ui
{

juce::Colour colour::forModule (ModuleType type)
{
    switch (type)
    {
        case ModuleType::cleanup: return juce::Colour (0xff5fd0c5);
        case ModuleType::eq:      return juce::Colour (0xfff4c550);
        case ModuleType::fet:     return juce::Colour (0xffff7a66);
        case ModuleType::deEsser: return juce::Colour (0xffb9a3ff);
        case ModuleType::reverb:  return juce::Colour (0xff6fb4ff);
        case ModuleType::tune:    return juce::Colour (0xffa9dc6c);
        case ModuleType::hosted:  return juce::Colour (0xffd9d3c7);
        case ModuleType::smooth:    return juce::Colour (0xffffa98f);
        case ModuleType::saturator: return juce::Colour (0xffe8894a);
        case ModuleType::air:       return juce::Colour (0xff9be7f5);
        case ModuleType::delay:     return juce::Colour (0xff8f9bff);
        case ModuleType::doubler:   return juce::Colour (0xffff8fc7);
        case ModuleType::lane:
        case ModuleType::input:
        case ModuleType::output:  break;
    }
    return text;
}

juce::String noteName (float midiNote)
{
    static constexpr const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return names[((juce::roundToInt (midiNote) % 12) + 12) % 12];
}

juce::Font font (float height, bool strong)
{
   #if JUCE_WINDOWS
    static const juce::String family = juce::Font::findAllTypefaceNames().contains ("Bahnschrift") ? "Bahnschrift" : "Segoe UI";
   #else
    static const juce::String family = juce::Font::getDefaultSansSerifFontName();
   #endif
    return juce::FontOptions (family, height, strong ? juce::Font::bold : juce::Font::plain);
}

void drawFaceplate (juce::Graphics& g, juce::Rectangle<float> area, float corner, juce::Colour tint)
{
    const auto base = colour::panel.interpolatedWith (tint, 0.035f);
    g.setGradientFill ({ base.brighter (0.05f), area.getX(), area.getY(), base.darker (0.12f), area.getX(), area.getBottom(), false });
    g.fillRoundedRectangle (area, corner);
    g.setGradientFill ({ juce::Colours::white.withAlpha (0.13f), area.getX(), area.getY(), juce::Colours::white.withAlpha (0.04f), area.getX(), area.getBottom(), false });
    g.drawRoundedRectangle (area.reduced (0.5f), corner, 1.0f);
}

void drawGlassEdge (juce::Graphics& g, juce::Rectangle<float> area, float corner)
{
    g.setColour (juce::Colours::white.withAlpha (0.09f));
    g.drawRoundedRectangle (area.reduced (0.5f), corner, 1.0f);
}

void drawName (juce::Graphics& g, const juce::String& name, const juce::String& connected, int height)
{
    g.setColour (colour::text);
    g.setFont (font (22.0f, true).withExtraKerningFactor (0.04f));
    g.drawText (name, 58, connected.isEmpty() ? 0 : -8, 260, height, juce::Justification::centredLeft);
    if (connected.isEmpty()) return;
    g.setColour (juce::Colour (0xffa9dc6c));
    g.fillEllipse (59.0f, 38.0f, 6.0f, 6.0f);
    g.setFont (font (13.0f));
    g.drawText (connected, 70, 33, 224, 16, juce::Justification::centredLeft);
}

void drawStar (juce::Graphics& g, juce::Rectangle<float> area, float radius, juce::Colour c, bool filled)
{
    juce::Path star;
    star.addStar (area.getCentre(), 5, 0.45f * radius, radius);
    g.setColour (c);
    if (filled) g.fillPath (star); else g.strokePath (star, juce::PathStrokeType (1.2f));
}

void drawMark (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour c)
{
    static constexpr const char* rows[] = { "...#...",
                                            "..#.#..",
                                            ".#.#.#.",
                                            "#.###.#",
                                            ".#.#.#.",
                                            "..#.#..",
                                            "...#..." };
    const float cell = std::min (area.getWidth(), area.getHeight()) / 7.0f;
    const auto origin = area.withSizeKeepingCentre (cell * 7.0f, cell * 7.0f).getPosition();
    g.setColour (c);
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 7; ++x)
            if (rows[y][x] == '#')
                g.fillRect (juce::Rectangle<float> (origin.x + cell * (float) x, origin.y + cell * (float) y, cell, cell).reduced (cell * 0.08f));
}

Look::Look()
{
    setColour (juce::ResizableWindow::backgroundColourId, colour::background);
    setColour (juce::Slider::textBoxTextColourId, colour::text);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Label::textColourId, colour::text);
    setColour (juce::Label::backgroundWhenEditingColourId, colour::background);
    setColour (juce::Label::textWhenEditingColourId, colour::text);
    setColour (juce::Label::outlineWhenEditingColourId, colour::textDim);
    setColour (juce::TextEditor::highlightColourId, colour::line);
    setColour (juce::TextEditor::highlightedTextColourId, colour::text);
    setColour (juce::TextEditor::focusedOutlineColourId, colour::textDim);
    setColour (juce::CaretComponent::caretColourId, colour::text);
    setColour (juce::ComboBox::textColourId, colour::text);
    setColour (juce::ComboBox::arrowColourId, colour::textDim);
    setColour (juce::PopupMenu::backgroundColourId, colour::raised);
    setColour (juce::PopupMenu::textColourId, colour::text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, colour::line);
    setColour (juce::PopupMenu::highlightedTextColourId, colour::text);
    setColour (juce::TextButton::textColourOffId, colour::textDim);
    setColour (juce::TextButton::textColourOnId, colour::background);
}

juce::Typeface::Ptr Look::getTypefaceForFont (const juce::Font& f)
{
    // Stock widgets ask for the generic sans serif. Give them ours.
    if (f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        return juce::Typeface::createSystemTypefaceFor (font (f.getHeight(), f.isBold()));
    return LookAndFeel_V4::getTypefaceForFont (f);
}

void Look::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float position,
                             float startAngle, float endAngle, juce::Slider& slider)
{
    const auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
    const float radius = 0.5f * std::min (area.getWidth(), area.getHeight());
    const auto centre = area.getCentre();
    const auto angleAt = [&] (float p) { return startAngle + p * (endAngle - startAngle); };
    const bool enabled = slider.isEnabled(), hot = slider.isMouseOverOrDragging();
    const bool metal = slider.getProperties().contains ("metal");
    const auto accent = slider.findColour (juce::Slider::rotarySliderFillColourId).withMultipliedAlpha (enabled ? 1.0f : 0.3f);
    const float line = std::max (2.2f, radius * 0.075f), arcRadius = radius - line;

    const auto arc = [&] (float from, float to, juce::Colour c, float thickness)
    {
        juce::Path path;
        path.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, from, to, true);
        g.setColour (c);
        g.strokePath (path, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };

    if (metal)
        for (int i = 0; i <= 10; ++i) // Printed scale, as on hardware.
        {
            const float a = angleAt ((float) i / 10.0f);
            g.setColour (colour::text.withAlpha (i % 5 == 0 ? 0.75f : 0.35f));
            g.drawLine ({ centre.getPointOnCircumference (radius - 0.5f, a), centre.getPointOnCircumference (radius - (i % 5 == 0 ? 6.0f : 4.0f), a) }, 1.3f);
        }
    else arc (startAngle, endAngle, juce::Colours::black.withAlpha (0.55f), line);

    // The arc grows from where the parameter does nothing: the middle for
    // gains, the lower end for everything else.
    const float origin = (float) slider.getProperties().getWithDefault ("origin", 0.0f);
    if (! metal && std::abs (position - origin) > 0.002f)
    {
        const float from = angleAt (std::min (origin, position)), to = angleAt (std::max (origin, position));
        arc (from, to, accent.withMultipliedAlpha (0.25f), line * 2.6f);
        arc (from, to, accent, line);
    }

    const float body = arcRadius - line * (metal ? 2.6f : 1.7f);
    const auto cap = juce::Rectangle<float> (2.0f * body, 2.0f * body).withCentre (centre);
    g.setGradientFill ({ juce::Colours::black.withAlpha (0.55f), centre.x, centre.y + body * 0.25f, juce::Colours::transparentBlack, centre.x, centre.y + body * 1.45f, true });
    g.fillEllipse (cap.expanded (body * 0.16f).translated (0.0f, body * 0.14f));

    if (metal)
    {
        // Black skirt, ribbed edge, spun aluminium top.
        g.setGradientFill ({ juce::Colour (0xff3b383f), cap.getX(), cap.getY(), juce::Colour (0xff0c0b0e), cap.getRight(), cap.getBottom(), false });
        g.fillEllipse (cap);
        g.setColour (juce::Colours::white.withAlpha (0.09f));
        for (int i = 0; i < 36; ++i)
        {
            const float a = angleAt (position) + juce::MathConstants<float>::twoPi * (float) i / 36.0f;
            g.drawLine ({ centre.getPointOnCircumference (body * 0.99f, a), centre.getPointOnCircumference (body * 0.84f, a) }, 1.0f);
        }
        const float top = body * 0.74f;
        const auto disc = juce::Rectangle<float> (2.0f * top, 2.0f * top).withCentre (centre);
        juce::ColourGradient spun (juce::Colour (0xfff1ede6), disc.getX(), disc.getY(), juce::Colour (0xff77727a), disc.getRight(), disc.getBottom(), false);
        spun.addColour (0.38, juce::Colour (0xffaaa5a9));
        spun.addColour (0.55, juce::Colour (0xffd9d4cf));
        g.setGradientFill (spun);
        g.fillEllipse (disc);
        g.setColour (juce::Colours::black.withAlpha (0.10f));
        for (float r = top * 0.25f; r < top; r += 2.2f) g.drawEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (centre), 0.6f);
        g.setColour (hot ? accent : juce::Colour (0xff17151a));
        g.drawLine ({ centre.getPointOnCircumference (top * 0.30f, angleAt (position)), centre.getPointOnCircumference (body * 0.97f, angleAt (position)) }, std::max (2.4f, body * 0.11f));
        return;
    }

    juce::ColourGradient dome (juce::Colour (hot ? 0xff4b5468 : 0xff3a4152), centre.x - body * 0.35f, centre.y - body * 0.7f, juce::Colour (0xff161920), centre.x + body * 0.4f, centre.y + body, false);
    g.setGradientFill (dome);
    g.fillEllipse (cap);
    g.setGradientFill ({ juce::Colours::white.withAlpha (0.28f), centre.x, cap.getY(), juce::Colours::transparentWhite, centre.x, centre.y, false });
    g.drawEllipse (cap.reduced (0.7f), 1.1f);
    const auto tip = centre.getPointOnCircumference (body * 0.86f, angleAt (position)), inner = centre.getPointOnCircumference (body * 0.42f, angleAt (position));
    g.setColour (colour::text.withMultipliedAlpha (enabled ? 1.0f : 0.35f));
    g.drawLine ({ inner, tip }, std::max (2.0f, radius * 0.075f));
}

/// Value bars: a dark slot that fills up from the left, or from the middle for a balance.
void Look::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float position, float minimum, float maximum,
                             juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (! slider.isBar()) { LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, position, minimum, maximum, style, slider); return; }
    const auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (0.5f);
    juce::Path slot;
    slot.addRoundedRectangle (area, 6.0f);
    g.setColour (slider.findColour (juce::Slider::backgroundColourId));
    g.fillPath (slot);
    {
        const juce::Graphics::ScopedSaveState saved (g);
        g.reduceClipRegion (slot);
        const float from = slider.getProperties().contains ("centred") ? area.getCentreX() : area.getX();
        g.setColour (slider.findColour (juce::Slider::trackColourId));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (std::min (from, position), area.getY(), std::max (from, position), area.getBottom()));
    }
    g.setColour (slider.isMouseOverOrDragging() ? colour::textDim : colour::line);
    g.strokePath (slot, juce::PathStrokeType (1.0f));
}

juce::Label* Look::createSliderTextBox (juce::Slider& slider)
{
    auto* const label = LookAndFeel_V4::createSliderTextBox (slider);
    const bool captioned = slider.getProperties().contains ("captioned"); // Leaves room for the name on the left.
    label->setFont (font (captioned ? 13.5f : 15.0f));
    label->setJustificationType (captioned ? juce::Justification::centredRight : juce::Justification::centred);
    label->setColour (juce::Label::textColourId, colour::text);
    label->setColour (juce::TextEditor::textColourId, colour::text);
    label->setColour (juce::TextEditor::backgroundColourId, colour::background);
    label->setMouseCursor (juce::MouseCursor::IBeamCursor);
    label->onEditorShow = [this, label]
    {
        if (auto* const editor = label->getCurrentTextEditor()) editor->addMouseListener (&selectWholeValue, false);
    };
    return label;
}

void Look::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool)
{
    // Neighbours in a group share an outline, so only the outer corners are round.
    const auto area = b.getLocalBounds().toFloat().reduced (0.5f);
    constexpr float corner = 8.0f;
    juce::Path shape;
    shape.addRoundedRectangle (area.getX(), area.getY(), area.getWidth(), area.getHeight(), corner, corner,
                               ! b.isConnectedOnLeft(), ! b.isConnectedOnRight(), ! b.isConnectedOnLeft(), ! b.isConnectedOnRight());

    const bool on = b.getToggleState();
    const auto fill = on ? b.findColour (juce::TextButton::buttonOnColourId) : over ? colour::line : colour::raised;
    g.setColour (fill);
    g.fillPath (shape);
    g.setColour (juce::Colours::white.withAlpha (on ? 0.0f : 0.07f));
    g.strokePath (shape, juce::PathStrokeType (1.0f));
}

void Look::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool over, bool)
{
    const bool on = b.getToggleState();
    g.setColour (on ? colour::background : over ? colour::text : colour::textDim);
    if (const auto text = b.getButtonText(); text == "<" || text == ">")
    {
        const float d = text == "<" ? -1.0f : 1.0f, r = std::min (0.2f * (float) std::min (b.getWidth(), b.getHeight()), 11.0f);
        const auto c = b.getLocalBounds().toFloat().getCentre();
        juce::Path arrow;
        arrow.startNewSubPath (c.x - 0.45f * d * r, c.y - r);
        arrow.lineTo (c.x + 0.55f * d * r, c.y);
        arrow.lineTo (c.x - 0.45f * d * r, c.y + r);
        g.strokePath (arrow, juce::PathStrokeType (std::max (1.8f, r * 0.33f), juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
        return;
    }
    if (const auto text = b.getButtonText(); text == "undo" || text == "redo")
    {
        // A turn to the left, or its mirror image.
        g.setColour (! b.isEnabled() ? colour::textDim.withAlpha (0.35f) : over ? colour::gold : colour::text);
        const auto c = b.getLocalBounds().toFloat().getCentre();
        juce::Path turn, tip;
        turn.addCentredArc (0.0f, 1.0f, 6.5f, 6.0f, 0.0f, -1.25f, 2.35f, true);
        tip.addTriangle (-10.5f, -0.5f, -2.5f, -1.0f, -7.0f, -7.0f);
        const auto place = juce::AffineTransform::scale (text == "undo" ? 1.0f : -1.0f, 1.0f).translated (c.x + (text == "undo" ? 1.0f : -1.0f), c.y);
        g.strokePath (turn, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), place);
        g.fillPath (tip, place);
        return;
    }
    if (b.getButtonText() == "star") { drawStar (g, b.getLocalBounds().toFloat(), 8.0f, on ? colour::background : colour::gold, true); return; }
    g.setFont (font (14.5f, on));
    if (! b.isEnabled()) g.setColour (colour::textDim.withAlpha (0.4f));
    g.drawText (b.getButtonText(), b.getLocalBounds(), juce::Justification::centred);
}

void Look::drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    const auto area = juce::Rectangle<int> (w, h).toFloat().reduced (0.5f);
    const auto fill = box.isMouseOver (true) ? colour::line : colour::raised;
    g.setColour (fill);
    g.fillRoundedRectangle (area, 8.0f);
    g.setColour (juce::Colours::white.withAlpha (0.07f));
    g.drawRoundedRectangle (area, 8.0f, 1.0f);

    juce::Path arrow;
    const float cx = (float) w - 14.0f, cy = 0.5f * (float) h;
    arrow.addTriangle (cx - 4.0f, cy - 2.0f, cx + 4.0f, cy - 2.0f, cx, cy + 3.5f);
    g.setColour (colour::textDim);
    g.fillPath (arrow);
}

juce::Font Look::getComboBoxFont (juce::ComboBox&) { return font (15.0f); }

void Look::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (6, 1, box.getWidth() - 28, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

juce::Font Look::getPopupMenuFont() { return font (16.0f); }

void Look::drawPopupMenuBackground (juce::Graphics& g, int w, int h)
{
    g.fillAll (colour::raised);
    g.setColour (colour::line);
    g.drawRect (0, 0, w, h);
}

namespace
{
    juce::TextLayout layOutTooltip (const juce::String& text)
    {
        juce::AttributedString s;
        s.setJustification (juce::Justification::topLeft);
        s.append (text, font (14.5f), colour::text);
        juce::TextLayout layout;
        layout.createLayoutWithBalancedLineLengths (s, 300.0f);
        return layout;
    }
}

juce::Rectangle<int> Look::getTooltipBounds (const juce::String& text, juce::Point<int> mouse, juce::Rectangle<int> parent)
{
    const auto layout = layOutTooltip (text);
    const int w = juce::roundToInt (layout.getWidth()) + 20, h = juce::roundToInt (layout.getHeight()) + 14;
    return juce::Rectangle<int> (mouse.x > parent.getCentreX() ? mouse.x - (w + 12) : mouse.x + 16,
                                 mouse.y > parent.getCentreY() ? mouse.y - (h + 8) : mouse.y + 16, w, h)
               .constrainedWithin (parent);
}

void Look::drawTooltip (juce::Graphics& g, const juce::String& text, int w, int h)
{
    g.fillAll (colour::raised);
    g.setColour (colour::line);
    g.drawRect (0, 0, w, h);
    layOutTooltip (text).draw (g, juce::Rectangle<int> (w, h).toFloat().reduced (10.0f, 7.0f));
}

} // namespace bgvl::ui
