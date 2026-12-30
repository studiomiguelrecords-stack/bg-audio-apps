#include "Controls.h"

namespace bgvl::ui
{
namespace
{
    void drawTitle (juce::Graphics& g, const juce::String& title, juce::Rectangle<int> area)
    {
        g.setColour (colour::textDim);
        g.setFont (font (14.0f));
        g.drawText (title, area, juce::Justification::centred);
    }

    constexpr int kTitleHeight = 20;
}

// ---------------------------------------------------------------------- Knob

Knob::Knob (SlotParameter& p, const juce::String& knobTitle, juce::Colour accent, const juce::String& help, bool metal)
    : title (knobTitle), attachment (p, slider)
{
    if (metal) slider.getProperties().set ("metal", true);
    slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    const auto& spec = p.spec();
    const bool twoSided = spec.min < 0.0f && spec.max > 0.0f && spec.def == 0.0f;
    slider.getProperties().set ("origin", twoSided ? spec.toNormalised (0.0f) : 0.0f);
    slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    slider.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    slider.setMouseDragSensitivity (220);
    slider.setVelocityModeParameters (0.6, 1, 0.0, true, juce::ModifierKeys::shiftModifier);
    slider.textFromValueFunction = [&p] (double v) { return SlotParameter::describe (p.spec(), (float) v); };
    slider.valueFromTextFunction = [&p] (const juce::String& t) { return (double) p.spec().fromNormalised (p.getValueForText (t)); };
    slider.updateText();
    slider.setTooltip (help);
    slider.setTitle (title);
    addAndMakeVisible (slider);
}

void Knob::paint (juce::Graphics& g) { drawTitle (g, title, getLocalBounds().removeFromTop (kTitleHeight)); }

void Knob::resized()
{
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, getWidth(), 22);
    slider.setBounds (getLocalBounds().withTrimmedTop (kTitleHeight));
}

// ------------------------------------------------------------------ ValueBar

ValueBar::ValueBar (SlotParameter& p, const juce::String& name, juce::Colour accent, const juce::String& help)
    : Slider (LinearBar, TextBoxBelow), title (name), attachment (p, *this)
{
    getProperties().set ("captioned", true);
    setTitle (p.getName (64));
    setTooltip (help);
    setColour (trackColourId, accent.withAlpha (0.30f));
    setColour (backgroundColourId, colour::background);
    setColour (textBoxOutlineColourId, juce::Colours::transparentBlack);
    textFromValueFunction = [&p] (double v) { return SlotParameter::describe (p.spec(), (float) v); };
    valueFromTextFunction = [&p] (const juce::String& t) { return (double) p.spec().fromNormalised (p.getValueForText (t)); };
    setDoubleClickReturnValue (true, p.spec().def);
    updateText();
}

void ValueBar::paintOverChildren (juce::Graphics& g)
{
    g.setColour (colour::textDim);
    g.setFont (font (12.0f));
    g.drawText (title, getLocalBounds().withTrimmedLeft (6), juce::Justification::centredLeft);
}

// ----------------------------------------------------------------- ChoiceBar

ChoiceBar::ChoiceBar (SlotParameter& p, const juce::String& barTitle, juce::Colour accent, const juce::String& help, bool isStacked)
    : title (barTitle), stacked (isStacked),
      attachment (p, [this] (float v)
                  {
                      for (int i = 0; i < buttons.size(); ++i)
                          buttons[i]->setToggleState (i == juce::roundToInt (v), juce::dontSendNotification);
                  })
{
    const auto& choices = p.spec().choices;
    for (std::size_t i = 0; i < choices.size(); ++i)
    {
        auto* const b = buttons.add (new juce::TextButton (choices[i]));
        if (! stacked) b->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                              | (i + 1 < choices.size() ? juce::Button::ConnectedOnRight : 0));
        b->setColour (juce::TextButton::buttonOnColourId, accent);
        b->setTooltip (help);
        b->onClick = [this, i] { attachment.setValueAsCompleteGesture ((float) i); };
        addAndMakeVisible (b);
    }
    attachment.sendInitialUpdate();
}

void ChoiceBar::paint (juce::Graphics& g) { drawTitle (g, title, getLocalBounds().removeFromTop (kTitleHeight)); }

void ChoiceBar::resized()
{
    auto area = getLocalBounds().withTrimmedTop (kTitleHeight);
    if (stacked)
    {
        for (int i = buttons.size(); --i >= 0;) buttons[i]->setBounds (area.removeFromTop (area.getHeight() / (i + 1)).reduced (0, 2));
        return;
    }
    area = area.withSizeKeepingCentre (area.getWidth(), 30);
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setBounds (area.removeFromLeft (area.getWidth() / (buttons.size() - i)));
}

// ---------------------------------------------------------------- ChoiceMenu

ChoiceMenu::ChoiceMenu (SlotParameter& p, const juce::String& menuTitle, const juce::String& help) : title (menuTitle)
{
    int id = 0;
    for (const auto& choice : p.spec().choices) box.addItem (choice, ++id);
    box.setTitle (p.getName (64));
    box.setTooltip (help);
    attachment = std::make_unique<juce::ComboBoxParameterAttachment> (p, box);
    addAndMakeVisible (box);
}

void ChoiceMenu::paint (juce::Graphics& g) { if (title.isNotEmpty()) drawTitle (g, title, getLocalBounds().removeFromTop (kTitleHeight)); }
void ChoiceMenu::resized() { box.setBounds (getLocalBounds().withTrimmedTop (title.isNotEmpty() ? kTitleHeight : 0)); }

// --------------------------------------------------------------- PowerButton

PowerButton::PowerButton (SlotParameter& p, juce::Colour c, const juce::String& help)
    : Button (p.getName (64)), accent (c), attachment (p, *this)
{
    setClickingTogglesState (true);
    setTooltip (help);
}

void PowerButton::paintButton (juce::Graphics& g, bool over, bool)
{
    const auto area = getLocalBounds().toFloat();
    const float r = 0.32f * std::min (area.getWidth(), area.getHeight());
    const auto c = area.getCentre();
    g.setColour (getToggleState() ? accent : over ? colour::text : colour::textDim.withMultipliedAlpha (0.7f));

    juce::Path icon;
    icon.addCentredArc (c.x, c.y, r, r, 0.0f, 0.7f, juce::MathConstants<float>::twoPi - 0.7f, true);
    icon.startNewSubPath (c.x, c.y - r * 1.15f);
    icon.lineTo (c.x, c.y - r * 0.1f);
    g.strokePath (icon, juce::PathStrokeType (std::max (1.6f, r * 0.26f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// --------------------------------------------------------------- NeedleMeter

float NeedleMeter::position (float reductionDb)
{
    // Printed like a VU scale: fine near rest, compressed towards 20 dB.
    static constexpr std::pair<float, float> marks[] = { { 0.0f, 1.0f }, { 1.0f, 0.88f }, { 2.0f, 0.775f }, { 3.0f, 0.68f }, { 5.0f, 0.52f }, { 7.0f, 0.395f }, { 10.0f, 0.255f }, { 20.0f, 0.0f } };
    for (std::size_t i = 1; i < std::size (marks); ++i)
        if (reductionDb <= marks[i].first)
            return juce::jmap (reductionDb, marks[i - 1].first, marks[i].first, marks[i - 1].second, marks[i].second);
    return 0.0f;
}

juce::Point<float> NeedleMeter::pivot() const { return { 0.5f * (float) getWidth(), 1.12f * (float) getHeight() }; }
float NeedleMeter::angleFor (float p) const   { return juce::jmap (juce::jlimit (-0.04f, 1.03f, p), -0.68f, 0.68f); }

void NeedleMeter::update (double frameSeconds)
{
    target = std::max (std::exchange (newest, 0.0f), target - (float) (60.0 * frameSeconds));
    heldAge += frameSeconds;
    if (target >= held || heldAge > 1.2) { held = target; heldAge = 0.0; }

    // A damped spring, in small steps so that slow frames stay stable.
    const float goal = position (target), before = shown;
    for (double left = frameSeconds; left > 0.0; left -= 0.002)
    {
        const float dt = (float) std::min (0.002, left);
        speed += dt * (900.0f * (goal - shown) - 48.0f * speed);
        shown += dt * speed;
    }
    if (std::abs (shown - before) > 1.0e-4f || std::abs (speed) > 1.0e-3f) repaint();
}

void NeedleMeter::resized() { face = {}; }

void NeedleMeter::paintFace (juce::Graphics& g) const
{
    const auto area = getLocalBounds().toFloat();
    g.setGradientFill ({ juce::Colour (0xff3a373d), 0.0f, 0.0f, juce::Colour (0xff0a090b), 0.0f, area.getBottom(), false });
    g.fillRoundedRectangle (area, 9.0f);
    const auto dial = area.reduced (9.0f);

    // Lit from below by a warm bulb.
    juce::ColourGradient light (juce::Colour (0xfffff0c2), dial.getCentreX(), dial.getBottom() - 6.0f, juce::Colour (0xffb96f1c), dial.getX() - 10.0f, dial.getY() - 20.0f, true);
    light.addColour (0.45, juce::Colour (0xfff8cf79));
    g.setGradientFill (light);
    g.fillRoundedRectangle (dial, 5.0f);

    const auto c = pivot();
    const float r = c.y - dial.getY() - 0.24f * dial.getHeight();
    const auto ink = juce::Colour (0xff2a1a0c), red = juce::Colour (0xffb3271c);
    juce::Path scale, hotZone;
    scale.addCentredArc (c.x, c.y, r, r, 0.0f, angleFor (0.0f), angleFor (1.0f), true);
    hotZone.addCentredArc (c.x, c.y, r + 4.0f, r + 4.0f, 0.0f, angleFor (0.0f), angleFor (position (10.0f)), true);
    g.setColour (ink);
    g.strokePath (scale, juce::PathStrokeType (1.6f));
    g.setColour (red);
    g.strokePath (hotZone, juce::PathStrokeType (6.0f));
    for (const int db : { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 20 })
    {
        const bool major = db == 0 || db == 1 || db == 2 || db == 3 || db == 5 || db == 7 || db == 10 || db == 20;
        const float a = angleFor (position ((float) db));
        g.setColour (db >= 10 ? red : ink);
        g.drawLine ({ c.getPointOnCircumference (r, a), c.getPointOnCircumference (r + (major ? 11.0f : 6.0f), a) }, major ? 1.7f : 1.0f);
        if (! major) continue;
        g.setFont (font (std::max (12.0f, 0.10f * dial.getHeight()), true));
        g.drawText (juce::String (db), juce::Rectangle<float> (30.0f, 16.0f).withCentre (c.getPointOnCircumference (r + 21.0f, a)), juce::Justification::centred);
    }
    g.setColour (ink.withAlpha (0.85f));
    g.setFont (font (std::max (12.0f, 0.10f * dial.getHeight()), true).withExtraKerningFactor (0.10f));
    g.drawText ("GAIN REDUCTION  dB", dial.withTrimmedTop (dial.getHeight() * 0.56f).removeFromTop (18.0f), juce::Justification::centred);
}

void NeedleMeter::paint (juce::Graphics& g)
{
    const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    if (! face.isValid() || scale != faceScale)
    {
        faceScale = scale;
        face = juce::Image (juce::Image::ARGB, juce::roundToInt (scale * (float) getWidth()), juce::roundToInt (scale * (float) getHeight()), true);
        juce::Graphics into (face);
        into.addTransform (juce::AffineTransform::scale (scale));
        paintFace (into);
    }
    g.drawImage (face, getLocalBounds().toFloat());

    const auto dial = getLocalBounds().toFloat().reduced (9.0f);
    {
        const juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (dial.toNearestInt());
        const auto c = pivot();
        const float r = c.y - dial.getY() - 0.13f * dial.getHeight(), a = angleFor (shown);
        g.setColour (juce::Colours::black.withAlpha (0.22f));
        g.drawLine ({ c.translated (3.0f, 3.0f), c.getPointOnCircumference (r, a).translated (3.0f, 3.0f) }, 2.4f);
        g.setColour (juce::Colour (0xff160d06));
        g.drawLine ({ c, c.getPointOnCircumference (r, a) }, 2.0f);
    }
    const auto plate = dial.withTop (dial.getBottom() - 25.0f);
    g.setGradientFill ({ juce::Colour (0xff343137), 0.0f, plate.getY(), juce::Colour (0xff121014), 0.0f, plate.getBottom(), false });
    g.fillRect (plate);
    g.setColour (held > 0.05f ? colour::gold : colour::textDim);
    g.setFont (font (15.0f, true));
    g.drawText (held > 0.05f ? "-" + juce::String (held, 1) + " dB" : juce::String ("0.0 dB"), plate, juce::Justification::centred);
    g.setGradientFill ({ juce::Colours::white.withAlpha (0.20f), dial.getX(), dial.getY(), juce::Colours::transparentWhite, dial.getX() + dial.getWidth() * 0.45f, dial.getBottom(), false });
    g.fillRoundedRectangle (dial.withTrimmedBottom (26.0f), 5.0f);
    drawGlassEdge (g, dial, 5.0f);
}

// -------------------------------------------------------------- PresetPicker

PresetPicker::PresetPicker()
{
    previous.onClick = [this] { if (onStep) onStep (-1); };
    next.onClick     = [this] { if (onStep) onStep (1); };
    previous.setTitle ("Previous preset");
    next.setTitle ("Next preset");
    addAndMakeVisible (previous);
    addAndMakeVisible (next);
}

void PresetPicker::show (const juce::String& name, bool edited)
{
    if (name == shownName && edited == shownEdited) return;
    shownName = name;
    shownEdited = edited;
    repaint();
}

void PresetPicker::resized()
{
    previous.setBounds (getLocalBounds().removeFromLeft (28));
    next.setBounds (getLocalBounds().removeFromRight (28));
}

void PresetPicker::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced (31.0f, 0.5f);
    g.setColour (colour::background.withAlpha (0.9f));
    g.fillRoundedRectangle (area, 5.0f);
    drawGlassEdge (g, area, 5.0f);
    g.setColour (shownName.isEmpty() ? colour::textDim : colour::text);
    g.setFont (font (15.0f, true));
    const auto label = shownName.isEmpty() ? juce::String ("Choose a preset") : shownName + (shownEdited ? " (edited)" : "");
    g.drawFittedText (label, area.reduced (10.0f, 0.0f).withTrimmedRight (14.0f).toNearestInt(), juce::Justification::centred, 1, 0.8f);
    juce::Path arrow;
    const float x = area.getRight() - 14.0f, y = area.getCentreY();
    arrow.addTriangle (x - 4.0f, y - 2.0f, x + 4.0f, y - 2.0f, x, y + 3.5f);
    g.setColour (colour::textDim);
    g.fillPath (arrow);
}

void PresetPicker::mouseUp (const juce::MouseEvent& e) { if (getLocalBounds().contains (e.getPosition()) && onOpenList) onOpenList(); }

// ----------------------------------------------------------------- LevelView

namespace
{
    constexpr float kMeterFloor = -60.0f;

    /// More room for the range that matters: the top 24 dB get 60 % of the height.
    float meterPosition (float db)
    {
        db = juce::jlimit (kMeterFloor, 0.0f, db);
        return db >= -24.0f ? 0.4f + 0.6f * (db + 24.0f) / 24.0f : 0.4f * (db - kMeterFloor) / (-24.0f - kMeterFloor);
    }
}

void LevelView::setTarget (float lowDb, float highDb)
{
    targetLow = lowDb;
    targetHigh = highDb;
}

void LevelView::update (LevelMeter& source, int numChannels, double frameSeconds)
{
    // Hosts hand over audio in lumps, so a frame without any is not silence yet.
    sinceUpdate += frameSeconds;
    sinceAudio  += frameSeconds;
    if (const auto measured = source.measurements.load (std::memory_order_acquire); measured != seen)
    {
        seen = measured;
        sinceAudio = 0.0;
    }
    else if (sinceAudio < MeterReader::kPatienceSeconds) return;

    const float fall = (float) (26.0 * std::exchange (sinceUpdate, 0.0));
    shownChannels = juce::jlimit (1, kMaxChannels, numChannels);
    for (int ch = 0; ch < kMaxChannels; ++ch)
    {
        const auto n = (std::size_t) ch;
        auto& c = channels[n];
        const float peak = gainToDb (source.peak[n].take());
        // A sine reads the same on both scales. Without audio the average sinks.
        const float average = peak > kSilenceDb ? powerToDb (2.0f * source.meanSquare[n].load (std::memory_order_relaxed)) : kSilenceDb;
        c.peak    = std::max (peak, c.peak - fall);
        c.average = std::max (std::min (average, c.peak), c.average - fall);
        c.holdAge += fall / 26.0;
        if (peak >= c.hold) { c.hold = peak; c.holdAge = 0.0; }
        else if (c.holdAge > 1.5) c.hold = std::max (c.peak, c.hold - fall);
        highest = std::max (highest, peak);
    }

    // Draw only what the eye could notice. In silence that is nothing at all.
    decltype (drawn) now { shownChannels, juce::roundToInt (10.0f * highest) };
    for (std::size_t ch = 0; ch < channels.size(); ++ch)
    {
        now[2 + 3 * ch] = juce::roundToInt (5.0f * channels[ch].peak);
        now[3 + 3 * ch] = juce::roundToInt (5.0f * channels[ch].average);
        now[4 + 3 * ch] = juce::roundToInt (5.0f * channels[ch].hold);
    }
    if (now != drawn) { drawn = now; repaint(); }
}

void LevelView::mouseDown (const juce::MouseEvent&) { highest = kSilenceDb; repaint(); }

void LevelView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();
    const auto readout = area.removeFromTop (22);
    const bool tooHot = highest > -0.05f;
    g.setFont (font (14.5f, tooHot));
    g.setColour (tooHot ? colour::signature : colour::textDim);
    g.drawText (highest > kMeterFloor ? juce::String (highest, 1) : juce::String ("-inf"), readout, juce::Justification::centred);

    const auto meter = area.toFloat().reduced (0.0f, 4.0f);
    const auto yFor = [&] (float db) { return meter.getBottom() - meterPosition (db) * meter.getHeight(); };

    const float barWidth = 12.0f, gap = 3.0f;
    const float barsWidth = barWidth * (float) shownChannels + gap * (float) (shownChannels - 1);
    const float left = meter.getCentreX() - 0.5f * barsWidth + 6.0f;

    g.setFont (font (12.0f));
    for (const int db : { 0, -6, -12, -18, -24, -36, -48 })
    {
        const float y = yFor ((float) db);
        g.setColour (colour::textDim.withAlpha (0.75f));
        g.drawText (juce::String (db), juce::Rectangle<float> (left - 34.0f, y - 7.0f, 28.0f, 14.0f), juce::Justification::centredRight);
    }

    if (targetHigh < 0.0f)
    {
        const auto zone = juce::Rectangle<float>::leftTopRightBottom (left - 4.0f, yFor (targetHigh), left + barsWidth + 4.0f, yFor (targetLow));
        g.setColour (colour::text.withAlpha (0.10f));
        g.fillRoundedRectangle (zone, 3.0f);
        g.setColour (colour::text.withAlpha (0.65f));
        g.drawRoundedRectangle (zone, 3.0f, 1.2f);
    }

    constexpr float stitch = 5.0f;
    const int numStitches = (int) (meter.getHeight() / stitch);
    for (int ch = 0; ch < shownChannels; ++ch)
    {
        const auto& c = channels[(std::size_t) ch];
        const float x = left + (barWidth + gap) * (float) ch;
        for (int i = 0; i < numStitches; ++i)
        {
            const float position = ((float) i + 0.5f) / (float) numStitches;
            const float db = position >= 0.4f ? (position - 0.4f) / 0.6f * 24.0f - 24.0f
                                              : kMeterFloor + position / 0.4f * (-24.0f - kMeterFloor);
            const auto lit = db > -1.0f ? colour::signature : db > -6.0f ? colour::warning : colour::text;
            const bool on = db <= c.average, dim = db <= c.peak;
            g.setColour (on ? lit : dim ? lit.withAlpha (0.42f) : colour::raised);
            g.fillRect (x, meter.getBottom() - stitch * (float) (i + 1) + 1.0f, barWidth, stitch - 1.5f);
        }
        if (c.hold > kMeterFloor)
        {
            g.setColour (colour::text);
            g.fillRect (x, yFor (c.hold) - 1.0f, barWidth, 2.0f);
        }
    }
}

// -------------------------------------------------------------- DynamicsView

DynamicsView::DynamicsView (SlotParameter& thresholdParameter, juce::Colour c, juce::String heard, float lowestDb, float highestDb, float reductionSpanDb)
    : threshold (thresholdParameter), accent (c), heardLabel (std::move (heard)),
      lowest (lowestDb), highest (highestDb), reductionSpan (reductionSpanDb),
      attachment (thresholdParameter, [this] (float) { repaint(); })
{
}

void DynamicsView::push (const MeterTrack::Step& step)
{
    newest = (newest + 1) % kMoments;
    history[newest] = { gainToDb (step.detector), step.reductionDb };

    // The number holds the recent maximum so that it can be read.
    shownAge += MeterTrack::kStepSeconds;
    if (step.reductionDb >= shownReduction || shownAge > 1.2) { shownReduction = step.reductionDb; shownAge = 0.0; }
    waited = 0.0;
    const bool something = step.reductionDb > 0.0f || history[newest].detectorDb > lowest;
    stillSteps = something ? 0 : std::min (stillSteps + 1, kMoments + 1);
}

void DynamicsView::update (double frameSeconds)
{
    waited += frameSeconds;
    if (waited > MeterReader::kPatienceSeconds) shownReduction = 0.0f; // Playback has stopped.
    if (stillSteps <= kMoments || shownReduction != drawnReduction) repaint(); // An empty picture need not scroll.
    drawnReduction = shownReduction;
}

juce::Rectangle<float> DynamicsView::plotArea() const { return getLocalBounds().toFloat().withTrimmedLeft (36.0f).withTrimmedRight (36.0f); }

float DynamicsView::yForLevel (float db) const
{
    const auto plot = plotArea();
    return juce::jmap (juce::jlimit (lowest, highest, db), lowest, highest, plot.getBottom(), plot.getY());
}

bool DynamicsView::isNearThreshold (float y) const { return std::abs (y - yForLevel (threshold.natural())) < 12.0f; }

void DynamicsView::paint (juce::Graphics& g)
{
    const auto plot = plotArea();
    g.setGradientFill ({ colour::background.brighter (0.06f), 0.0f, plot.getY(), colour::background.darker (0.3f), 0.0f, plot.getBottom(), false });
    g.fillRoundedRectangle (plot, 5.0f);

    // Scales: heard level on the left, reduction on the right.
    g.setFont (font (12.0f));
    const float levelStep = highest - lowest > 40.0f ? 12.0f : 6.0f;
    for (float db = highest; db >= lowest; db -= levelStep)
    {
        const float y = yForLevel (db);
        g.setColour (colour::line.withAlpha (0.45f));
        g.drawHorizontalLine (juce::roundToInt (y), plot.getX(), plot.getRight());
        g.setColour (colour::textDim.withAlpha (0.8f));
        g.drawText (juce::String (juce::roundToInt (db)), juce::Rectangle<float> (0.0f, juce::jlimit (plot.getY(), plot.getBottom() - 14.0f, y - 7.0f), 30.0f, 14.0f), juce::Justification::centredRight);
    }
    const auto yForReduction = [&] (float db) { return plot.getY() + plot.getHeight() * juce::jlimit (0.0f, 1.0f, db / reductionSpan); };
    g.setColour (accent.withAlpha (0.85f));
    for (float db = 0.0f; db <= reductionSpan; db += reductionSpan > 12.0f ? 6.0f : 3.0f)
        g.drawText (juce::String (juce::roundToInt (-db)), juce::Rectangle<float> (plot.getRight() + 5.0f, juce::jlimit (plot.getY(), plot.getBottom() - 14.0f, yForReduction (db) - 7.0f), 30.0f, 14.0f), juce::Justification::centredLeft);

    // History, oldest on the left.
    juce::Path heard, taken;
    heard.startNewSubPath (plot.getBottomLeft());
    taken.startNewSubPath (plot.getTopLeft());
    for (std::size_t i = 0; i < kMoments; ++i)
    {
        const auto& m = history[(newest + 1 + i) % kMoments];
        const float x = plot.getX() + plot.getWidth() * (float) i / (float) (kMoments - 1);
        heard.lineTo (x, yForLevel (m.detectorDb));
        taken.lineTo (x, yForReduction (m.reductionDb));
    }
    heard.lineTo (plot.getBottomRight());
    taken.lineTo (plot.getTopRight());
    heard.closeSubPath();
    taken.closeSubPath();
    {
        const juce::Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion (plot.toNearestInt());
        g.setColour (colour::textDim.withAlpha (0.30f));
        g.fillPath (heard);
        g.setColour (accent.withAlpha (0.45f)); // The voice stays visible behind it.
        g.fillPath (taken);
        g.setColour (accent);
        g.strokePath (taken, juce::PathStrokeType (1.5f));
    }

    drawGlassEdge (g, plot, 5.0f);

    const float y = yForLevel (threshold.natural());
    const bool active = dragging || hovering;
    g.setColour (colour::text.withAlpha (active ? 1.0f : 0.8f));
    const float dashes[] = { 5.0f, 4.0f };
    g.drawDashedLine ({ plot.getX(), y, plot.getRight(), y }, dashes, 2, active ? 2.0f : 1.4f);
    juce::Path handle;
    handle.addTriangle (plot.getX(), y - 7.0f, plot.getX(), y + 7.0f, plot.getX() + 10.0f, y);
    g.fillPath (handle);

    // Labels sit on their own dark plate, readable over any signal.
    const auto plate = [&] (const juce::String& label, juce::Font f, juce::Colour c, juce::Rectangle<float> where, juce::Justification side)
    {
        const auto box = side.appliedToRectangle (juce::Rectangle<float> (juce::GlyphArrangement::getStringWidth (f, label) + 14.0f, f.getHeight() + 7.0f), where);
        g.setColour (colour::background.withAlpha (0.82f));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (c);
        g.setFont (f);
        g.drawText (label, box, juce::Justification::centred);
    };
    const bool below = y < plot.getY() + 30.0f;
    plate ("Threshold " + SlotParameter::describe (threshold.spec(), threshold.natural()), font (13.5f), colour::text,
           { plot.getX() + 14.0f, below ? y + 4.0f : y - 25.0f, 200.0f, 21.0f }, juce::Justification::centredLeft);
    plate (heardLabel, font (13.5f), colour::textDim, plot.reduced (8.0f), juce::Justification::bottomRight);
    plate (shownReduction > 0.05f ? "-" + juce::String (shownReduction, 1) + " dB" : juce::String ("0.0 dB"), font (21.0f, true),
           shownReduction > 0.05f ? colour::text : colour::textDim, plot.reduced (8.0f), juce::Justification::topRight);
}

void DynamicsView::mouseMove (const juce::MouseEvent& e)
{
    const bool near = isNearThreshold (e.position.y);
    if (near != hovering) { hovering = near; repaint(); }
    setMouseCursor (near ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void DynamicsView::mouseExit (const juce::MouseEvent&) { hovering = false; repaint(); }

void DynamicsView::mouseDown (const juce::MouseEvent& e)
{
    dragging = isNearThreshold (e.position.y);
    if (! dragging) return;
    grabOffset = yForLevel (threshold.natural()) - e.position.y;
    attachment.beginGesture();
}

void DynamicsView::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    const auto plot = plotArea();
    attachment.setValueAsPartOfGesture (juce::jmap (e.position.y + grabOffset, plot.getBottom(), plot.getY(), lowest, highest));
}

void DynamicsView::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    attachment.endGesture();
    repaint();
}

void DynamicsView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! dragging) return; // The second press has already opened a gesture.
    attachment.setValueAsPartOfGesture (threshold.spec().def);
    grabOffset = yForLevel (threshold.natural()) - e.position.y;
}

} // namespace bgvl::ui
