#include "MasterEditor.h"

namespace bgvl::ui
{
namespace
{
    using namespace master;
    using Phase = MasterProcessor::Phase;

    constexpr int kTop = 54, kMargin = 16, kLeftWidth = 732, kGap = 10;
    constexpr int kSongHeight = 128, kWhereHeight = 206;
    const juce::Colour good { 0xffa9dc6c };

    constexpr float kVocalStep = 0.5f; // dB
    const juce::Rectangle<int> kVocalLabel { 524, 0, 66, kTop }, kVocalGain { 624, 0, 66, kTop };

    juce::Rectangle<int> songPlate()   { return { kMargin, kTop, kLeftWidth, kSongHeight }; }
    juce::Rectangle<int> wherePlate()  { return { kMargin, kTop + kSongHeight + kGap, kLeftWidth, kWhereHeight }; }
    juce::Rectangle<int> stylePlate()  { return { kMargin, wherePlate().getBottom() + kGap, kLeftWidth, MasterEditor::kBaseHeight - kMargin - wherePlate().getBottom() - kGap }; }
    juce::Rectangle<int> resultPlate() { return juce::Rectangle<int>::leftTopRightBottom (kMargin + kLeftWidth + kGap, kTop, MasterEditor::kBaseWidth - kMargin, MasterEditor::kBaseHeight - kMargin); }

    juce::Colour stageColour (int stage)
    {
        static const juce::Colour colours[] = { colour::text, juce::Colour (0xfff4c550), juce::Colour (0xffff7a66), juce::Colour (0xffffa24d), juce::Colour (0xff6fb4ff), juce::Colour (0xff5fd0c5) };
        return colours[stage];
    }

    juce::String oneDecimal (float v) { const auto t = juce::String (v, 1); return t == "-0.0" ? juce::String ("0.0") : t; }
    juce::String lufs (float v)       { return v <= -70.0f ? juce::String ("--") : oneDecimal (v); }

    juce::String clock (double seconds)
    {
        const int s = (int) seconds;
        return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2);
    }

    void drawStep (juce::Graphics& g, juce::Rectangle<int> plate, int number, const juce::String& title, int width = 500)
    {
        const auto circle = juce::Rectangle<float> (22.0f, 22.0f).withPosition ((float) plate.getX() + 14.0f, (float) plate.getY() + 9.0f);
        g.setColour (colour::gold);
        g.fillEllipse (circle);
        g.setColour (colour::background);
        g.setFont (font (15.0f, true));
        g.drawText (juce::String (number), circle, juce::Justification::centred);
        g.setColour (colour::text);
        g.setFont (font (16.0f, true));
        g.drawText (title, plate.getX() + 46, plate.getY() + 8, width, 24, juce::Justification::centredLeft);
    }
}

// ---------------------------------------------------------------------- Tile

Tile::Tile (const juce::String& name, const juce::String& secondLine, const juce::String& help, juce::Colour c) : Button (name), line (secondLine), accent (c) { setTooltip (help); }

void Tile::paintButton (juce::Graphics& g, bool over, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced (1.0f);
    const bool on = getToggleState();
    const auto fill = on ? accent : over ? colour::line : colour::raised;
    g.setGradientFill ({ fill.brighter (on ? 0.10f : 0.08f), 0.0f, area.getY(), fill.darker (down ? 0.35f : on ? 0.15f : 0.25f), 0.0f, area.getBottom(), false });
    g.fillRoundedRectangle (area, 6.0f);
    g.setColour (on ? juce::Colours::white.withAlpha (0.35f) : juce::Colours::black.withAlpha (0.6f));
    g.drawRoundedRectangle (area, 6.0f, 1.0f);
    auto inner = area.reduced (6.0f, 5.0f);
    g.setColour (on ? colour::background : colour::text);
    g.setFont (font (15.5f, true));
    if (line.isEmpty()) { g.drawFittedText (getName(), inner.toNearestInt(), juce::Justification::centred, 1, 0.8f); return; }
    g.drawFittedText (getName(), inner.removeFromTop (inner.getHeight() * 0.55f).toNearestInt(), juce::Justification::centred, 1, 0.8f);
    g.setColour (on ? colour::background.withAlpha (0.8f) : colour::textDim);
    g.setFont (font (13.0f));
    g.drawText (line, inner, juce::Justification::centred);
}

// -------------------------------------------------------------- LoudnessDial

float LoudnessDial::position (float d) { return d < -6.0f ? juce::jmap (std::max (-18.0f, d), -18.0f, -6.0f, 0.0f, 0.30f) : juce::jmap (std::min (6.0f, d), -6.0f, 6.0f, 0.30f, 1.0f); }

void LoudnessDial::update (float shortTerm, float target, double frameSeconds)
{
    const bool silent = shortTerm < -70.0f;
    const float goal = silent ? -0.04f : position (shortTerm - target);
    const auto text = silent ? juce::String ("--") : oneDecimal (shortTerm) + " LUFS";
    for (double left = frameSeconds; left > 0.0; left -= 0.002)
    {
        const float dt = (float) std::min (0.002, left);
        speed += dt * (160.0f * (goal - shown) - 24.0f * speed);
        shown += dt * speed;
    }
    if (std::abs (shown - drawn) > 0.0008f || text != reading) { drawn = shown; reading = text; repaint(); }
}

void LoudnessDial::paintFace (juce::Graphics& g) const
{
    const auto area = getLocalBounds().toFloat();
    g.setGradientFill ({ juce::Colour (0xff3a373d), 0.0f, 0.0f, juce::Colour (0xff0a090b), 0.0f, area.getBottom(), false });
    g.fillRoundedRectangle (area, 9.0f);
    const auto dial = area.reduced (9.0f);
    juce::ColourGradient light (juce::Colour (0xfffff0c2), dial.getCentreX(), dial.getBottom() - 6.0f, juce::Colour (0xffb96f1c), dial.getX() - 10.0f, dial.getY() - 20.0f, true);
    light.addColour (0.45, juce::Colour (0xfff8cf79));
    g.setGradientFill (light);
    g.fillRoundedRectangle (dial, 5.0f);

    const auto c = pivot();
    const float r = c.y - dial.getY() - 40.0f;
    const auto ink = juce::Colour (0xff2a1a0c), red = juce::Colour (0xffb3271c), green = juce::Colour (0xff3f7a2a);
    const auto arc = [&] (float from, float to, float radius, juce::Colour colourOfArc, float width)
    {
        juce::Path p;
        p.addCentredArc (c.x, c.y, radius, radius, 0.0f, angleFor (position (from)), angleFor (position (to)), true);
        g.setColour (colourOfArc);
        g.strokePath (p, juce::PathStrokeType (width));
    };
    arc (-18.0f, 6.0f, r, ink, 1.6f);
    arc (-1.0f, 1.0f, r + 4.0f, green, 6.0f);
    arc (3.0f, 6.0f, r + 4.0f, red, 6.0f);
    for (const int d : { -18, -12, -9, -6, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6 })
    {
        const bool major = d == -18 || d == -12 || d == -6 || d == -3 || d == 0 || d == 3 || d == 6;
        const float a = angleFor (position ((float) d));
        g.setColour (d > 3 ? red : ink);
        g.drawLine ({ c.getPointOnCircumference (r, a), c.getPointOnCircumference (r + (major ? 11.0f : 6.0f), a) }, major ? 1.7f : 1.0f);
        if (! major) continue;
        g.setFont (font (14.0f, true));
        g.drawText ((d > 0 ? "+" : "") + juce::String (d), juce::Rectangle<float> (34.0f, 16.0f).withCentre (c.getPointOnCircumference (r + 21.0f, a)), juce::Justification::centred);
    }
    g.setColour (ink.withAlpha (0.85f));
    g.setFont (font (13.0f, true).withExtraKerningFactor (0.08f));
    g.drawText ("LU FROM TARGET", dial.withTrimmedTop (dial.getHeight() * 0.52f).removeFromTop (18.0f), juce::Justification::centred);
}

void LoudnessDial::paint (juce::Graphics& g)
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
        const float r = c.y - dial.getY() - 24.0f, a = angleFor (shown);
        g.setColour (juce::Colours::black.withAlpha (0.22f));
        g.drawLine ({ c.translated (3.0f, 3.0f), c.getPointOnCircumference (r, a).translated (3.0f, 3.0f) }, 2.4f);
        g.setColour (juce::Colour (0xff160d06));
        g.drawLine ({ c, c.getPointOnCircumference (r, a) }, 2.0f);
    }
    const auto plate = dial.withTop (dial.getBottom() - 25.0f);
    g.setGradientFill ({ juce::Colour (0xff343137), 0.0f, plate.getY(), juce::Colour (0xff121014), 0.0f, plate.getBottom(), false });
    g.fillRect (plate);
    g.setColour (reading == "--" ? colour::textDim : colour::gold);
    g.setFont (font (15.0f, true));
    g.drawText ("Now  " + reading, plate, juce::Justification::centred);
    g.setGradientFill ({ juce::Colours::white.withAlpha (0.20f), dial.getX(), dial.getY(), juce::Colours::transparentWhite, dial.getX() + dial.getWidth() * 0.45f, dial.getBottom(), false });
    g.fillRoundedRectangle (dial.withTrimmedBottom (26.0f), 5.0f);
    drawGlassEdge (g, dial, 5.0f);
}

// ------------------------------------------------------------------ SongView

SongView::Shape SongView::shapeOf (const Song* song, int columns)
{
    Shape shape;
    if (song == nullptr || columns < 1) return shape;
    shape.resize ((std::size_t) columns);
    for (std::size_t c = 0; c < shape.size(); ++c)
        for (const auto& channel : song->channels)
        {
            const auto from = c * song->length() / shape.size(), to = std::max (from + 1, (c + 1) * song->length() / shape.size());
            const auto range = juce::FloatVectorOperations::findMinAndMax (channel.data() + from, (int) (to - from));
            shape[c] = std::max ({ shape[c], -range.getStart(), range.getEnd() });
        }
    return shape;
}

juce::String SongView::message() const
{
    const bool standalone = processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
    if (hovering) return "Let go to open this song";
    switch (processor.phase())
    {
        case Phase::empty:     return processor.problem().isNotEmpty() ? processor.problem() : standalone ? "Drop your mix here" : "Drop your mix here, or press Listen and play the whole song in your DAW";
        case Phase::loading:   return "Opening...";
        case Phase::waiting:   return "Now play the whole song in your DAW, from start to end";
        case Phase::listening: return "Listening...  " + clock (processor.heardSeconds());
        case Phase::working:   return "Mastering...";
        case Phase::saving:    return "Saving...";
        case Phase::ready:     break;
    }
    if (processor.problem().isNotEmpty()) return processor.problem();
    return processor.lastSaved() != juce::File() ? "Saved as " + processor.lastSaved().getFileName() : juce::String();
}

void SongView::refresh()
{
    const auto phase = processor.phase();
    const bool busy = phase == Phase::working || phase == Phase::saving;
    const auto now = message() + "|" + juce::String ((int) phase) + "|" + juce::String (busy ? juce::roundToInt (200.0f * processor.progress()) : 0) + "|"
                   + juce::String (juce::roundToInt (processor.playPosition() * 2000.0)) + "|" + processor.songName();
    if (processor.song() == shownSong && processor.master() == shownMaster && now == drawn) return;
    if (processor.song() != shownSong)     { shownSong = processor.song();     before = shapeOf (shownSong, getWidth() / 2); }
    if (processor.master() != shownMaster) { shownMaster = processor.master(); after = shapeOf (shownMaster, getWidth() / 2); }
    drawn = now;
    repaint();
}

void SongView::mouseDrag (const juce::MouseEvent& e)
{
    if (processor.canPlay()) processor.setPlayPosition (juce::jlimit (0.0, 0.999, (double) e.position.x / getWidth()));
}

void SongView::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    g.setColour (colour::background.darker (0.2f));
    g.fillRoundedRectangle (area, 5.0f);
    const float middle = area.getCentreY(), half = 0.5f * area.getHeight() - 5.0f;
    const auto draw = [&] (const Shape& shape, juce::Colour c)
    {
        g.setColour (c);
        for (std::size_t i = 0; i < shape.size(); ++i)
        {
            const float h = std::max (0.7f, half * std::min (1.0f, shape[i]));
            g.fillRect (area.getX() + 2.0f * (float) i, middle - h, 1.5f, 2.0f * h);
        }
    };
    draw (after, colour::gold.withAlpha (0.50f));
    draw (before, after.empty() ? colour::textDim.withAlpha (0.6f) : colour::background.withAlpha (0.55f));
    if (shownSong != nullptr && processor.canPlay())
    {
        g.setColour (colour::text);
        g.fillRect ((float) processor.playPosition() * area.getWidth(), area.getY() + 2.0f, 2.0f, area.getHeight() - 4.0f);
    }
    drawGlassEdge (g, area, 5.0f);

    const auto phase = processor.phase();
    if (phase == Phase::working || phase == Phase::saving)
    {
        const auto bar = area.reduced (12.0f).removeFromBottom (5.0f);
        g.setColour (colour::background);
        g.fillRoundedRectangle (bar, 2.5f);
        g.setColour (colour::gold);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.02f, 1.0f, processor.progress())), 2.5f);
    }
    if (const auto text = message(); text.isNotEmpty())
    {
        const auto f = font (16.0f, true);
        const auto box = juce::Rectangle<float> (std::min (area.getWidth() - 8.0f, juce::GlyphArrangement::getStringWidth (f, text) + 26.0f), 28.0f).withCentre (area.getCentre());
        g.setColour (colour::background.withAlpha (0.88f));
        g.fillRoundedRectangle (box, 5.0f);
        g.setColour (processor.problem().isNotEmpty() ? colour::warning : hovering ? colour::gold : colour::text);
        g.setFont (f);
        g.drawFittedText (text, box.reduced (8.0f, 0.0f).toNearestInt(), juce::Justification::centred, 1, 0.75f);
    }
}

// ---------------------------------------------------------------- ResultView

juce::String ResultView::Content::signature() const
{
    juce::String s = loudness + scope + title + text + juce::String ((int) state);
    for (const auto& l : lines) s << l.label << l.value << l.wanted << (int) l.state;
    return s;
}

ResultView::Content ResultView::content() const
{
    Content c;
    const float target = processor.parameter (loudnessStage, Limiter::target).natural(), ceiling = processor.parameter (loudnessStage, Limiter::ceiling).natural();
    const float allowed = processor.highestShortTermAllowed();
    const auto* const d = findDestination (processor.destinationId());
    const auto where = d == nullptr || d->id == "custom" ? juce::String ("your target") : d->name;
    const bool estimate = processor.hasReport() && processor.isEstimate(), measured = processor.hasReport() && ! estimate;
    const auto phase = processor.phase();
    const bool busy = phase == Phase::loading || phase == Phase::working;

    // The whole song where it is known, and otherwise what has been heard so far.
    auto& live = processor.chain().outputLoudness;
    Report r = processor.report();
    if (! measured) { r.loudness = live.integrated; r.truePeak = live.truePeak; r.range = live.range; r.highestShortTerm = live.highestShortTerm; }
    const bool any = r.loudness > -70.0f;
    const bool loudnessOk = std::abs (r.loudness - target) <= 0.5f, peakOk = r.truePeak <= ceiling + 0.05f, shortOk = allowed >= 0.0f || r.highestShortTerm <= allowed + 0.2f;

    c.loudness = lufs (r.loudness);
    c.scope = measured ? "LUFS, whole song" : any ? "LUFS, heard so far" : "LUFS";
    const auto state = [any] (bool ok) { return ! any ? State::waiting : ok ? State::good : State::warning; };
    c.lines.push_back ({ "Target", oneDecimal (target) + " LUFS", {}, measured ? state (loudnessOk) : State::waiting });
    c.lines.push_back ({ "True peak", any ? oneDecimal (r.truePeak) + " dBTP" : juce::String ("--"), "max " + oneDecimal (ceiling), state (peakOk) });
    if (allowed < 0.0f) c.lines.push_back ({ "Loudest 3 s", r.highestShortTerm > -70.0f ? oneDecimal (r.highestShortTerm) + " LUFS" : juce::String ("--"), "max " + oneDecimal (allowed), state (shortOk) });
    c.lines.push_back ({ "Loudness range", any ? oneDecimal (r.range) + " LU" : juce::String ("--"), {}, State::waiting });
    if (measured) c.lines.push_back ({ "Taken by limiter", oneDecimal (r.lost) + " LU", {}, r.lost > 3.0f ? State::warning : State::good });

    if (processor.chain().hearOriginal && ! busy)
    {
        const float quieter = processor.originalStaysQuieterBy();
        c.title = "This is your original";
        c.text = quieter > 0.3f ? "It is " + oneDecimal (quieter) + " dB quieter than the master, because its peaks leave no more room." : juce::String ("At the same loudness as the master, so only the sound is different.");
    }
    else if (busy)       { c.title = "Working..."; c.text = "Listening to the whole song and setting the levels."; }
    else if (phase == Phase::waiting || phase == Phase::listening)
    {
        c.title = phase == Phase::waiting ? "Waiting for your DAW" : "Listening";
        c.text = "Play the song from start to end. When it stops, the level is set by itself.";
    }
    else if (measured)
    {
        const bool ok = loudnessOk && peakOk && shortOk;
        c.state = ok && r.lost <= 3.0f ? State::good : State::warning;
        c.title = ok ? "Ready for " + where : "Not quite there";
        if (! loudnessOk)       c.text = r.loudness < target ? "The song cannot get this loud. Choose a quieter destination." : "The song is louder than the target.";
        else if (! shortOk)     c.text = "Its loudest part is over the limit for ads. Turn that part down in the mix.";
        else if (r.lost > 3.0f) c.text = "It is pushed hard to get this loud. A quieter destination would sound more open.";
        else                    c.text = processor.canPlay() ? "Press Play or Hear Original to compare, then Save Master." : "Play it in your DAW and press Hear Original to compare. Then export as usual.";
    }
    else if (estimate)   { c.title = "Estimated for " + where; c.state = State::warning; c.text = "The settings changed since the song was heard. Listen again to be exact."; }
    else if (processor.song() != nullptr) { c.title = "Levels set by hand"; c.state = State::warning; c.text = "Press Set Level to land on the target again."; }
    else                 { c.title = "Start with your song"; c.text = "Loudness counts for the whole song, so the plugin has to hear all of it once."; }
    return c;
}

void ResultView::refresh()
{
    auto now = content();
    if (now.signature() != shown.signature()) { shown = std::move (now); repaint(); }
}

void ResultView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();
    auto top = area.removeFromTop (66);
    g.setColour (shown.loudness == "--" ? colour::textDim : colour::text);
    g.setFont (font (52.0f, true));
    g.drawText (shown.loudness, top.removeFromTop (46), juce::Justification::centred);
    g.setColour (colour::textDim);
    g.setFont (font (14.0f));
    g.drawText (shown.scope, top, juce::Justification::centred);

    const auto stateColour = [] (State s) { return s == State::good ? good : s == State::warning ? colour::warning : colour::textDim; };
    auto box = area.removeFromBottom (98);
    for (const auto& l : shown.lines)
    {
        auto row = area.removeFromTop (25);
        const auto dot = row.removeFromLeft (20).toFloat().withSizeKeepingCentre (9.0f, 9.0f);
        g.setColour (stateColour (l.state).withAlpha (l.state == State::waiting ? 0.35f : 1.0f));
        g.fillEllipse (dot);
        g.setFont (font (15.0f));
        g.setColour (colour::textDim);
        g.drawText (l.label, row.removeFromLeft (112), juce::Justification::centredLeft);
        g.setColour (colour::textDim.withAlpha (0.75f));
        g.setFont (font (13.0f));
        g.drawText (l.wanted, row.removeFromRight (58), juce::Justification::centredRight);
        g.setFont (font (15.0f, true));
        g.setColour (colour::text);
        g.drawText (l.value, row, juce::Justification::centredRight);
    }

    const auto c = stateColour (shown.state);
    g.setColour (c.withAlpha (shown.state == State::waiting ? 0.10f : 0.16f));
    g.fillRoundedRectangle (box.toFloat(), 6.0f);
    g.setColour (c.withAlpha (0.8f));
    g.drawRoundedRectangle (box.toFloat().reduced (0.5f), 6.0f, 1.2f);
    auto inside = box.reduced (12, 8);
    g.setColour (shown.state == State::waiting ? colour::text : c);
    g.setFont (font (19.0f, true));
    g.drawFittedText (shown.title, inside.removeFromTop (26), juce::Justification::centredLeft, 1, 0.8f);
    g.setColour (colour::text.withAlpha (0.85f));
    g.setFont (font (14.0f));
    g.drawFittedText (shown.text, inside, juce::Justification::topLeft, 3, 0.95f);
}

// ----------------------------------------------------------------- ToneCurve

void ToneCurve::refresh()
{
    auto values = processor.chain().values();
    if (values != drawn) { drawn = std::move (values); repaint(); }
}

void ToneCurve::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    constexpr float span = 12.0f;
    g.setGradientFill ({ colour::background.brighter (0.06f), 0.0f, area.getY(), colour::background.darker (0.3f), 0.0f, area.getBottom(), false });
    g.fillRoundedRectangle (area, 5.0f);
    const auto xFor = [&] (double hz) { return area.getX() + area.getWidth() * (float) (std::log (hz / 20.0) / std::log (1000.0)); };
    const auto yFor = [&] (double dB) { return area.getCentreY() - 0.5f * area.getHeight() * (float) juce::jlimit (-1.0, 1.0, dB / span); };
    g.setFont (font (12.0f));
    for (const int hz : { 50, 100, 200, 500, 1000, 2000, 5000, 10000 })
    {
        g.setColour (colour::line.withAlpha (0.5f));
        g.drawVerticalLine (juce::roundToInt (xFor (hz)), area.getY(), area.getBottom());
        g.setColour (colour::textDim.withAlpha (0.8f));
        g.drawText (hz >= 1000 ? juce::String (hz / 1000) + "k" : juce::String (hz), juce::Rectangle<float> (xFor (hz) + 3.0f, area.getBottom() - 16.0f, 40.0f, 14.0f), juce::Justification::centredLeft);
    }
    for (const int dB : { -6, 0, 6 })
    {
        g.setColour (colour::line.withAlpha (dB == 0 ? 0.9f : 0.5f));
        g.drawHorizontalLine (juce::roundToInt (yFor (dB)), area.getX(), area.getRight());
        g.setColour (colour::textDim.withAlpha (0.8f));
        if (dB != 0) g.drawText ((dB > 0 ? "+" : "") + juce::String (dB), juce::Rectangle<float> (area.getRight() - 34.0f, yFor (dB) - 15.0f, 30.0f, 14.0f), juce::Justification::centredRight);
    }
    juce::Path line;
    for (float x = 0.0f; x <= area.getWidth(); x += 2.0f)
    {
        const float y = yFor (processor.chain().tone().responseDb (20.0 * std::pow (1000.0, (double) (x / area.getWidth()))));
        if (x == 0.0f) line.startNewSubPath (area.getX(), y); else line.lineTo (area.getX() + x, y);
    }
    auto filled = line;
    filled.lineTo (area.getRight(), area.getCentreY());
    filled.lineTo (area.getX(), area.getCentreY());
    filled.closeSubPath();
    g.setColour (stageColour (toneStage).withAlpha (0.22f));
    g.fillPath (filled);
    g.setColour (stageColour (toneStage));
    g.strokePath (line, juce::PathStrokeType (2.0f));
    drawGlassEdge (g, area, 5.0f);
}

// ---------------------------------------------------------------- StagePlate

StagePlate::StagePlate (MasterProcessor& p, int s) : processor (p), stage (s), accent (stageColour (s))
{
    const auto knob = [this] (int ofStage, int index, const char* title, const char* help) { controls.push_back (std::make_unique<Knob> (processor.parameter (ofStage, index), title, accent, help)); };
    switch (stage)
    {
        case toneStage:
            curve = std::make_unique<ToneCurve> (p);
            addAndMakeVisible (*curve);
            match = std::make_unique<juce::TextButton> ("Match a Song...");
            match->setTooltip ("Pick a finished song that sounds the way yours should. Its balance of bass, body, presence and air is measured and brought over, nothing else.");
            match->onClick = [this]
            {
                chooser = std::make_unique<juce::FileChooser> ("Which song should it sound like?", processor.songFolder(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a;*.wma");
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe = juce::Component::SafePointer<StagePlate> (this)] (const juce::FileChooser& c)
                {
                    if (safe != nullptr && c.getResult() != juce::File()) safe->processor.matchTone (c.getResult());
                });
            };
            addAndMakeVisible (*match);
            knob (stage, ToneEq::lowCut, "Low Cut", "Removes rumble that eats up loudness and cannot be heard.");
            knob (stage, ToneEq::lowGain, "Low", "Weight of kick and bass.");
            knob (stage, ToneEq::lowFreq, "Low Freq", "How far up the low control reaches.");
            knob (stage, ToneEq::bodyGain, "Body", "Warmth when raised, less mud when lowered.");
            knob (stage, ToneEq::bodyFreq, "Body Freq", "Centre of the body control.");
            knob (stage, ToneEq::presenceGain, "Presence", "Brings voice and snare forward.");
            knob (stage, ToneEq::presenceFreq, "Pres. Freq", "Centre of the presence control.");
            knob (stage, ToneEq::airGain, "Air", "Shine at the very top.");
            knob (stage, ToneEq::airFreq, "Air Freq", "Where the air control starts.");
            break;
        case glueStage:
            knob (stage, Glue::threshold, "Threshold", "Louder than this is held together.");
            knob (stage, Glue::ratio, "Ratio", "How firmly.");
            knob (stage, Glue::amount, "Amount", "Scales everything the compressor does. 0 % is off.");
            knob (stage, Glue::attack, "Attack", "Slower lets the drums punch through.");
            knob (stage, Glue::release, "Release", "How fast it lets go.");
            knob (stage, Glue::lowCut, "Skip Bass", "The compressor does not react to anything below this.");
            break;
        case warmthStage:
            knob (stage, Warmth::amount, "Amount", "Adds harmonics. 0 % leaves the sound untouched.");
            controls.push_back (std::make_unique<ChoiceBar> (p.parameter (stage, Warmth::character), "Character", accent, "Tape rounds the peaks. Tube is fuller."));
            break;
        case widthStage:
            knob (stage, Width::width, "Width", "100 % is the mix as it came in.");
            knob (stage, Width::monoBelow, "Mono Bass", "Everything below this goes to the middle.");
            break;
        case loudnessStage:
            knob (inputStage, InputStage::trim, "Trim", "Brings the mix to the level the tools expect. Set by the measuring.");
            knob (stage, Limiter::push, "Push", "How far the song is brought up. Set by the measuring.");
            knob (stage, Limiter::release, "Release", "Fast is louder and denser, slow is smoother.");
            knob (stage, Limiter::target, "Target", "Loudness of the finished song.");
            knob (stage, Limiter::ceiling, "Ceiling", "No true peak goes above this.");
            break;
        default: break;
    }
    if (stage != loudnessStage) { power = std::make_unique<PowerButton> (p.parameter (stage, 0), accent, "Switches this stage on or off."); addAndMakeVisible (*power); }
    for (auto& c : controls) addAndMakeVisible (*c);
}

void StagePlate::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    auto title = area.removeFromTop (26);
    if (power != nullptr) power->setBounds (title.removeFromLeft (26));
    if (match != nullptr) match->setBounds (title.removeFromRight (124).withTrimmedBottom (3));
    if (curve != nullptr) { curve->setBounds (area.removeFromTop (area.getHeight() - 96).withTrimmedBottom (6)); }
    const int perRow = curve != nullptr ? (int) controls.size() : stage == warmthStage || stage == widthStage ? 1 : 3;
    const int rows = ((int) controls.size() + perRow - 1) / perRow, height = area.getHeight() / rows;
    for (int i = 0; i < (int) controls.size(); ++i)
    {
        const int width = area.getWidth() / perRow;
        const bool choice = dynamic_cast<ChoiceBar*> (controls[(std::size_t) i].get()) != nullptr;
        controls[(std::size_t) i]->setBounds (juce::Rectangle<int> (area.getX() + (i % perRow) * width, area.getY() + (i / perRow) * height, width, height).reduced (choice ? 0 : 1, choice ? 14 : 2));
    }
}

void StagePlate::refresh (float reductionDb, double frameSeconds)
{
    if (curve != nullptr) curve->refresh();
    if (match != nullptr)
    {
        match->setEnabled (processor.canMatch());
        match->setAlpha (processor.canMatch() ? 1.0f : 0.45f);
        if (const auto now = processor.matchedTo(); now != shownMatch) { shownMatch = now; repaint (0, 0, getWidth(), 34); }
    }
    if (stage != glueStage && stage != loudnessStage) return;
    reduction = std::max (reductionDb, reduction - (float) (12.0 * frameSeconds));
    if (const int now = juce::roundToInt (10.0f * reduction); now != drawnReduction) { drawnReduction = now; repaint (0, 0, getWidth(), 34); }
}

void StagePlate::paint (juce::Graphics& g)
{
    drawFaceplate (g, getLocalBounds().toFloat().reduced (1.0f), 8.0f, accent);
    g.setColour (accent);
    g.setFont (font (16.0f, true));
    g.drawText (juce::String (Chain::name (stage)).toUpperCase(), power != nullptr ? 40 : 14, 6, 120, 26, juce::Justification::centredLeft);
    if (shownMatch.isNotEmpty())
    {
        g.setColour (colour::textDim);
        g.setFont (font (13.5f));
        g.drawText ("Tone matched to " + shownMatch, 130, 6, getWidth() - 130 - 142, 24, juce::Justification::centredRight);
    }
    if (stage != glueStage && stage != loudnessStage) return;
    auto bar = juce::Rectangle<float> ((float) getWidth() - 116.0f, 14.0f, 56.0f, 9.0f);
    g.setColour (colour::background);
    g.fillRoundedRectangle (bar, 3.0f);
    g.setColour (accent);
    g.fillRoundedRectangle (bar.removeFromRight (bar.getWidth() * juce::jlimit (0.0f, 1.0f, reduction / 12.0f)), 3.0f);
    g.setColour (reduction > 0.05f ? colour::text : colour::textDim);
    g.setFont (font (13.5f));
    g.drawText (reduction > 0.05f ? "-" + juce::String (reduction, 1) + " dB" : juce::String ("0.0 dB"), getWidth() - 60, 8, 50, 22, juce::Justification::centredRight);
}

// ----------------------------------------------------------------- PathStrip

class PathStrip::Chip final : public juce::Component, public juce::SettableTooltipClient
{
public:
    Chip (PathStrip& s, int stageOfChip) : stage (stageOfChip), strip (s), accent (stageColour (stageOfChip))
    {
        const juce::String name (Chain::name (stage));
        setTitle (name + " in the path");
        setTooltip ("Drag to change the order.");
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        if (! Chain::hasRoute (stage)) return;
        auto& p = strip.processor;
        auto& route = p.parameter (stage, Chain::routeIndex (stage));
        attachment = std::make_unique<juce::ParameterAttachment> (route, [this] (float v) { for (int i = 0; i < buttons.size(); ++i) buttons[i]->setToggleState (i == (int) v, juce::dontSendNotification); });
        const char* const texts[] = { "LR", "M", "S" };
        const char* const helps[] = { "Works on the whole song.", "Works on the middle only: voice, kick, bass.", "Works on the sides only: wide instruments and rooms." };
        for (int i = 0; i < 3; ++i)
        {
            auto* const b = buttons.add (new juce::TextButton (texts[i]));
            b->setTitle (name + " " + juce::StringArray { "stereo", "mid", "side" }[i]);
            b->setTooltip (helps[i]);
            b->setColour (juce::TextButton::buttonOnColourId, accent);
            b->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 2 ? juce::Button::ConnectedOnRight : 0));
            b->onClick = [this, i] { attachment->setValueAsCompleteGesture ((float) i); };
            addAndMakeVisible (b);
        }
        attachment->sendInitialUpdate();
        mix = std::make_unique<ValueBar> (p.parameter (stage, Chain::mixIndex (stage)), "Mix", accent, "How much of this stage is heard. The rest is the sound as it came in, exactly in time.");
        addAndMakeVisible (*mix);
    }

    const int stage;

private:
    void resized() override
    {
        auto row = getLocalBounds().reduced (6, 5).removeFromBottom (22);
        if (mix == nullptr) return;
        const int widths[] = { 21, 17, 17 };
        for (int i = 0; i < 3; ++i) buttons[i]->setBounds (row.removeFromLeft (widths[i]));
        mix->setBounds (row.withTrimmedLeft (4));
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced (0.5f);
        const bool on = strip.processor.parameter (stage, 0).natural() >= 0.5f;
        g.setColour (strip.held == this ? colour::line : colour::raised);
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (accent.withAlpha (on ? 1.0f : 0.3f));
        g.fillRoundedRectangle (area.withHeight (3.0f).reduced (6.0f, 0.0f), 1.5f);
        g.setFont (font (14.5f, true));
        g.setColour (on ? colour::text : colour::textDim);
        g.drawText (Chain::name (stage), 9, 6, getWidth() - 40, 22, juce::Justification::centredLeft);
        g.setColour (colour::textDim.withAlpha (0.6f)); // Something to take hold of.
        for (int i = 0; i < 6; ++i) g.fillEllipse ((float) getWidth() - 17.0f + 5.0f * (float) (i % 2), 11.0f + 5.0f * (float) (i / 2), 2.4f, 2.4f);
        if (Chain::hasRoute (stage)) return;
        g.setFont (font (12.5f));
        g.setColour (colour::textDim);
        g.drawText ("whole song", 9, getHeight() - 27, getWidth() - 12, 22, juce::Justification::centredLeft);
    }

    void mouseDown (const juce::MouseEvent& e) override { grabbed = e.x; strip.held = this; toFront (false); repaint(); }
    void mouseDrag (const juce::MouseEvent& e) override { strip.drag (*this, e.getEventRelativeTo (&strip).x - grabbed); }
    void mouseUp (const juce::MouseEvent&) override     { strip.drop(); }

    PathStrip& strip;
    juce::Colour accent;
    juce::OwnedArray<juce::TextButton> buttons;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    std::unique_ptr<ValueBar> mix;
    int grabbed = 0;
};

PathStrip::PathStrip (MasterProcessor& p) : processor (p), shown (p.order())
{
    pathButton.setTooltip ("Ready-made signal paths. Your other settings stay.");
    pathButton.onClick = [this] { showPaths(); };
    addAndMakeVisible (pathButton);
    for (const int s : kUsualOrder) { chips.push_back (std::make_unique<Chip> (*this, s)); addAndMakeVisible (*chips.back()); }
}

PathStrip::~PathStrip() = default;

PathStrip::Chip& PathStrip::chipFor (int stage) const { return **std::find_if (chips.begin(), chips.end(), [stage] (const auto& c) { return c->stage == stage; }); }

juce::Rectangle<int> PathStrip::placeOf (int position) const
{
    constexpr int left = 72, right = 74, gap = 12;
    const int width = (getWidth() - left - right - 3 * gap) / kFreeStages;
    return { left + position * (width + gap), 0, width, getHeight() };
}

void PathStrip::resized()
{
    pathButton.setBounds (0, (getHeight() - 28) / 2, 58, 28);
    for (int i = 0; i < kFreeStages; ++i) if (auto& c = chipFor (shown[(std::size_t) i]); held != &c) c.setBounds (placeOf (i));
}

/// The others make room while a stage is held.
void PathStrip::drag (Chip& chip, int x)
{
    chip.setTopLeftPosition (juce::jlimit (placeOf (0).getX(), placeOf (kFreeStages - 1).getX(), x), 0);
    const auto from = std::find (shown.begin(), shown.end(), chip.stage);
    int nearest = 0;
    for (int i = 1; i < kFreeStages; ++i) if (std::abs (placeOf (i).getX() - chip.getX()) < std::abs (placeOf (nearest).getX() - chip.getX())) nearest = i;
    const auto to = shown.begin() + nearest;
    if (from < to) std::rotate (from, from + 1, to + 1); else std::rotate (to, from, from + 1);
    resized();
    repaint();
}

void PathStrip::drop()
{
    held = nullptr;
    resized();
    repaint();
    processor.setOrder (shown);
}

void PathStrip::showPaths()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    const auto& all = MasterProcessor::paths();
    for (int i = 0; i < (int) all.size(); ++i)
    {
        juce::PopupMenu::Item item (all[(std::size_t) i].name + ":  " + all[(std::size_t) i].note);
        item.itemID = i + 1;
        item.isTicked = i == 0 && processor.isUsualPath();
        menu.addItem (item);
        if (i == 0) menu.addSeparator();
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (pathButton), [safe = juce::Component::SafePointer<PathStrip> (this)] (int result)
    {
        if (safe == nullptr || result <= 0) return;
        safe->processor.choosePath (MasterProcessor::paths()[(std::size_t) result - 1]);
        safe->refresh();
    });
}

void PathStrip::refresh()
{
    if (held != nullptr) return;
    if (const auto now = processor.order(); now != shown) { shown = now; resized(); }
    repaint();
}

void PathStrip::paint (juce::Graphics& g)
{
    const float y = 0.5f * (float) getHeight(), end = (float) getWidth() - 70.0f;
    g.setColour (colour::line.brighter (0.2f));
    g.drawLine (58.0f, y, end, y, 1.6f);
    const auto arrow = [&] (float x) { juce::Path p; p.addTriangle (x - 4.0f, y - 5.0f, x - 4.0f, y + 5.0f, x + 4.0f, y); g.fillPath (p); };
    g.setColour (colour::textDim);
    for (int i = 0; i < kFreeStages; ++i) arrow ((float) placeOf (i).getX() - 6.0f);
    arrow (end - 3.0f);
    g.setColour (stageColour (loudnessStage));
    g.setFont (font (14.0f, true));
    g.drawText ("Loudness", getWidth() - 64, 0, 64, getHeight(), juce::Justification::centredRight);
}

// -------------------------------------------------------------- MasterEditor

MasterEditor::MasterEditor (MasterProcessor& p)
    : AudioProcessorEditor (p), processor (p), bypassAttachment (p.bypassParameter(), bypassButton), songView (p), resultView (p), path (p)
{
    setLookAndFeel (&look);
    addAndMakeVisible (content);

    simpleButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    advancedButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &simpleButton, &advancedButton, &original }) b->setColour (juce::TextButton::buttonOnColourId, colour::gold);
    simpleButton.setTooltip ("Song, destination, sound. That is all.");
    advancedButton.setTooltip ("Every stage with all its controls.");
    simpleButton.onClick   = [this] { showAdvanced (false); };
    advancedButton.onClick = [this] { showAdvanced (true); };
    bypassButton.setClickingTogglesState (true);
    bypassButton.setColour (juce::TextButton::buttonOnColourId, colour::warning);
    bypassButton.setTooltip ("The untouched input at its own level.");
    original.setClickingTogglesState (true);
    original.setTooltip ("Your mix, turned to the loudness of the master. Louder always seems better, so this is the fair way to compare.");
    original.onClick = [this] { processor.updateOriginalGain(); processor.chain().hearOriginal = original.getToggleState(); refresh (0.0); };
    original.setToggleState (processor.chain().hearOriginal, juce::dontSendNotification);
    restart.setTooltip ("Starts the live measuring again.");
    restart.onClick = [this] { processor.chain().outputLoudness.requestReset(); processor.chain().inputLoudness.requestReset(); };
    mainButton.setColour (juce::TextButton::buttonOnColourId, colour::gold);
    mainButton.setToggleState (true, juce::dontSendNotification);
    closeButton.setTooltip ("Forgets the song. The settings stay.");
    closeButton.onClick = [this] { processor.closeSong(); refresh (0.0); };
    quieter.setTitle ("Vocal quieter");
    louder.setTitle ("Vocal louder");
    quieter.setTooltip ("Turns the vocal down by half a decibel: the output gain of BG Vocal Lab. With several, all of them.");
    louder.setTooltip ("Turns the vocal up by half a decibel: the output gain of BG Vocal Lab. With several, all of them.");
    quieter.onClick = [this] { processor.nudgeVocals (-kVocalStep); };
    louder.onClick  = [this] { processor.nudgeVocals (kVocalStep); };
    vocalChanged.setTooltip ("The master was set for the song as it was before. Press here, then play the song again.");
    vocalChanged.setColour (juce::TextButton::buttonOnColourId, colour::warning);
    vocalChanged.setToggleState (true, juce::dontSendNotification);
    vocalChanged.onClick = [this] { processor.startListening(); refresh (0.0); };
    for (auto* b : { &quieter, &louder, &vocalChanged }) content.addChildComponent (b);
    dial.setTooltip ("How loud the last three seconds are, next to the target. Quiet parts may stay below it, loud ones may go over.");

    for (juce::Component* c : std::initializer_list<juce::Component*> { &simpleButton, &advancedButton, &bypassButton, &original, &restart, &mainButton, &secondButton, &closeButton, &songView, &resultView, &dial })
        content.addAndMakeVisible (c);

    for (const auto& d : destinations())
    {
        auto* const t = destinationTiles.add (new Tile (d.name, d.id == "custom" ? juce::String ("your numbers") : juce::String (juce::roundToInt (d.target)) + " LUFS", d.note, colour::gold));
        t->onClick = [this, id = d.id] { processor.chooseDestination (id); if (id == "custom") showAdvanced (true); refresh (0.0); };
        content.addAndMakeVisible (t);
    }
    for (const auto& s : styles())
    {
        auto* const t = styleTiles.add (new Tile (s.name, {}, s.note, colour::gold));
        t->onClick = [this, id = s.id] { processor.chooseStyle (id); refresh (0.0); };
        content.addAndMakeVisible (t);
    }
    strengthKnob.getProperties().set ("metal", true);
    strengthKnob.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    strengthKnob.setRange (0.0, 150.0, 1.0);
    strengthKnob.setDoubleClickReturnValue (true, 100.0);
    strengthKnob.setTextValueSuffix (" %");
    strengthKnob.setTitle ("Strength");
    strengthKnob.setColour (juce::Slider::rotarySliderFillColourId, colour::gold);
    strengthKnob.setTooltip ("How much of the style. 0 % leaves only the loudness.");
    strengthKnob.setValue (100.0 * processor.strength(), juce::dontSendNotification);
    strengthKnob.onValueChange = [this] { processor.setStrength (0.01f * (float) strengthKnob.getValue()); };
    content.addAndMakeVisible (strengthKnob);
    for (const int s : { toneStage, glueStage, warmthStage, widthStage, loudnessStage }) content.addChildComponent (plates.add (new StagePlate (p, s)));
    content.addChildComponent (path);

    content.setSize (kBaseWidth, kBaseHeight);
    layOut();
    showAdvanced (processor.advancedView);
    refresh (0.0);

    float scale = processor.interfaceScale;
    if (scale <= 0.0f)
    {
        scale = 1.0f;
        if (const auto* const display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            scale = std::min ({ 1.0f, 0.8f * (float) display->userBounds.getHeight() / (float) kBaseHeight, 0.8f * (float) display->userBounds.getWidth() / (float) kBaseWidth });
    }
    scale = juce::jlimit (0.65f, 2.0f, scale);
    setResizable (true, true);
    getConstrainer()->setFixedAspectRatio ((double) kBaseWidth / kBaseHeight);
    setResizeLimits (juce::roundToInt (0.65 * kBaseWidth), juce::roundToInt (0.65 * kBaseHeight), 2 * kBaseWidth, 2 * kBaseHeight);
    setSize (juce::roundToInt (scale * (float) kBaseWidth), juce::roundToInt (scale * (float) kBaseHeight));
    lastFrame = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (45);
}

MasterEditor::~MasterEditor()
{
    processor.chain().hearOriginal = false; // Nobody could switch it back without the window.
    setLookAndFeel (nullptr);
}

void MasterEditor::layOut()
{
    auto top = juce::Rectangle<int> (kBaseWidth, kTop).reduced (kMargin, 0);
    bypassButton.setBounds (top.removeFromRight (88).withSizeKeepingCentre (88, 30));
    simpleButton.setBounds (juce::Rectangle<int> (330, 0, 92, kTop).withSizeKeepingCentre (92, 30));
    advancedButton.setBounds (juce::Rectangle<int> (422, 0, 92, kTop).withSizeKeepingCentre (92, 30));

    quieter.setBounds (juce::Rectangle<int> (596, 0, 28, kTop).withSizeKeepingCentre (28, 30));
    louder.setBounds (juce::Rectangle<int> (690, 0, 28, kTop).withSizeKeepingCentre (28, 30));
    vocalChanged.setBounds (juce::Rectangle<int> (732, 0, 230, kTop).withSizeKeepingCentre (230, 30));

    auto song = songPlate().reduced (14, 0).withTrimmedTop (36).withTrimmedBottom (12);
    auto side = song.removeFromRight (132).withTrimmedLeft (10);
    mainButton.setBounds (side.removeFromTop (36));
    secondButton.setBounds (side.removeFromBottom (36));
    closeButton.setBounds (songPlate().removeFromTop (34).removeFromRight (106).withTrimmedRight (14).withSizeKeepingCentre (92, 22));
    songView.setBounds (song);

    const auto grid = [] (juce::Rectangle<int> area, auto& tiles, int columns)
    {
        const int rows = (tiles.size() + columns - 1) / columns;
        for (int i = 0; i < tiles.size(); ++i)
        {
            const int x = i % columns, y = i / columns;
            tiles[i]->setBounds (juce::Rectangle<int>::leftTopRightBottom (area.getX() + x * area.getWidth() / columns, area.getY() + y * area.getHeight() / rows,
                                                                           area.getX() + (x + 1) * area.getWidth() / columns, area.getY() + (y + 1) * area.getHeight() / rows).reduced (3));
        }
    };
    grid (wherePlate().reduced (11, 0).withTrimmedTop (36).withTrimmedBottom (9), destinationTiles, 6);
    auto style = stylePlate().reduced (11, 0).withTrimmedTop (36).withTrimmedBottom (9);
    strengthKnob.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 90, 22);
    strengthKnob.setBounds (style.removeFromRight (128).withTrimmedTop (18).withTrimmedBottom (26));
    grid (style, styleTiles, 5);

    auto lower = wherePlate().getUnion (stylePlate());
    path.setBounds (lower.removeFromTop (PathStrip::kHeight));
    lower.removeFromTop (8);
    plates[0]->setBounds (lower.removeFromTop (lower.getHeight() / 2 - 4));
    lower.removeFromTop (8);
    const int widths[] = { 246, 112, 106, 246 };
    for (int i = 0; i < 4; ++i) { plates[i + 1]->setBounds (lower.removeFromLeft (widths[i])); lower.removeFromLeft (7); }

    auto result = resultPlate().reduced (12);
    dial.setBounds (result.removeFromTop (164));
    result.removeFromTop (8);
    auto bottom = result.removeFromBottom (32);
    original.setBounds (bottom.removeFromLeft (bottom.getWidth() / 2 - 3));
    restart.setBounds (bottom.withTrimmedLeft (6));
    result.removeFromBottom (10);
    resultView.setBounds (result);
}

void MasterEditor::showAdvanced (bool advanced)
{
    processor.advancedView = advanced;
    simpleButton.setToggleState (! advanced, juce::dontSendNotification);
    advancedButton.setToggleState (advanced, juce::dontSendNotification);
    for (auto* t : destinationTiles) t->setVisible (! advanced);
    for (auto* t : styleTiles) t->setVisible (! advanced);
    strengthKnob.setVisible (! advanced);
    for (auto* plate : plates) plate->setVisible (advanced);
    path.setVisible (advanced);
    content.repaint();
}

void MasterEditor::updateButtons()
{
    const auto phase = processor.phase();
    const bool standalone = processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
    const auto set = [] (juce::TextButton& b, const juce::String& text, const juce::String& help, bool enabled, std::function<void()> action)
    {
        if (b.getButtonText() != text) { b.setButtonText (text); b.setTooltip (help); }
        b.setEnabled (enabled);
        b.setAlpha (enabled ? 1.0f : 0.45f);
        b.onClick = std::move (action);
    };
    const bool byHand = phase == Phase::ready && processor.song() != nullptr && ! processor.hasReport();
    if (phase == Phase::empty || phase == Phase::loading)
    {
        set (mainButton, "Open Song...", "Your finished mix as a file: WAV, AIFF, FLAC, MP3 or OGG.", phase == Phase::empty, [this] { browse(); });
        set (secondButton, "Listen", "Remembers the song while your DAW plays it, and sets the level when it ends.", phase == Phase::empty && ! standalone, [this] { processor.startListening(); });
    }
    else if (phase == Phase::waiting || phase == Phase::listening)
    {
        set (mainButton, "Done", "Ends the listening here.", phase == Phase::listening, [this] { processor.finishListening(); });
        set (secondButton, "Cancel", "", true, [this] { processor.closeSong(); });
    }
    else if (processor.canPlay())
    {
        if (byHand) set (mainButton, "Set Level", "Measures the song and lands on the target again.", true, [this] { processor.setLevel(); });
        else        set (mainButton, processor.isPlaying() ? "Stop" : "Play", "Plays the master of your song.", phase != Phase::working, [this] { processor.play (! processor.isPlaying()); });
        set (secondButton, "Save Master...", "Writes the finished master as a 24-bit WAV file.", phase == Phase::ready, [this] { save(); });
    }
    else
    {
        set (mainButton, "Set Level", "Measures the song and lands on the target again.", byHand, [this] { processor.setLevel(); });
        set (secondButton, "Listen Again", "Remembers the song anew, after you changed the mix.", phase == Phase::ready, [this] { processor.startListening(); });
    }
    secondButton.setVisible (! (standalone && phase == Phase::empty));
    closeButton.setVisible (processor.song() != nullptr && phase != Phase::saving);
}

void MasterEditor::refreshVocals()
{
    const auto v = processor.vocals();
    const auto key = processor.songKey();
    const auto phase = processor.phase();
    const auto show = [this] (juce::String& shown, const juce::String& now, juce::Rectangle<int> area) { if (now != shown) { shown = now; content.repaint (area); } };
    show (connected, v.count == 0 ? juce::String() : v.count == 1 ? juce::String ("Connected to 1 vocal") : "Connected to " + juce::String (v.count) + " vocals", { 0, 0, 300, kTop });
    show (vocalLabel, v.count == 0 ? juce::String() : v.count == 1 ? juce::String ("Vocal") : juce::String (v.count) + " vocals", kVocalLabel);
    show (vocalGain, v.count == 0 ? juce::String() : (v.gainDb > 0.04f ? "+" : "") + oneDecimal (v.gainDb) + " dB", kVocalGain);
    show (shownKey, key ? "Key: " + juce::String (key->text()) : processor.isKeyUnclear() ? juce::String ("No clear key") : juce::String(), songPlate());
    quieter.setVisible (v.count > 0);
    louder.setVisible (v.count > 0);
    vocalChanged.setVisible (processor.vocalHasChanged() && processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone && (phase == Phase::ready || phase == Phase::empty));
}

void MasterEditor::browse()
{
    chooser = std::make_unique<juce::FileChooser> ("Open your mix", processor.songFolder().isDirectory() ? processor.songFolder() : juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a;*.wma");
    using Flags = juce::FileBrowserComponent;
    chooser->launchAsync (Flags::openMode | Flags::canSelectFiles, [safe = juce::Component::SafePointer<MasterEditor> (this)] (const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->processor.openSong (c.getResult());
    });
}

void MasterEditor::save()
{
    chooser = std::make_unique<juce::FileChooser> ("Save the master", processor.songFolder().getChildFile (processor.suggestedFileName()), "*.wav");
    using Flags = juce::FileBrowserComponent;
    chooser->launchAsync (Flags::saveMode | Flags::canSelectFiles | Flags::warnAboutOverwriting, [safe = juce::Component::SafePointer<MasterEditor> (this)] (const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->processor.saveMaster (c.getResult().withFileExtension ("wav"));
    });
}

bool MasterEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    return files.size() == 1 && juce::File (files[0]).hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;m4a;wma");
}

void MasterEditor::filesDropped (const juce::StringArray& files, int, int)
{
    songView.hovering = false;
    processor.openSong (juce::File (files[0]));
}

void MasterEditor::timerCallback()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    refresh (juce::jlimit (0.001, 0.2, 0.001 * (now - lastFrame)));
    lastFrame = now;
}

void MasterEditor::refresh (double frameSeconds)
{
    auto& chain = processor.chain();
    for (std::size_t s = 0; s < readers.size(); ++s) readers[s].advance (chain.tracks[s], frameSeconds, [] (const MeterTrack::Step&) {});
    dial.update (chain.outputLoudness.shortTerm, processor.parameter (loudnessStage, Limiter::target).natural(), frameSeconds);
    songView.refresh();
    const int stages[] = { toneStage, glueStage, warmthStage, widthStage, loudnessStage };
    if (processor.advancedView) for (int i = 0; i < plates.size(); ++i) plates[i]->refresh (readers[(std::size_t) stages[i]].now().reductionDb, frameSeconds);

    if ((sinceSlowChecks += frameSeconds) < 0.1 && frameSeconds > 0.0) return;
    sinceSlowChecks = 0.0;
    if (original.getToggleState()) processor.updateOriginalGain();
    resultView.refresh();
    updateButtons();
    refreshVocals();
    if (processor.advancedView) path.refresh();
    if (const bool usual = processor.isUsualPath(); usual != shownUsual) { shownUsual = usual; content.repaint (stylePlate()); }
    if (processor.songName() != shownName) { shownName = processor.songName(); content.repaint (songPlate()); }
    const auto destination = processor.destinationId(), style = processor.styleId();
    for (int i = 0; i < destinationTiles.size(); ++i) destinationTiles[i]->setToggleState (destinations()[(std::size_t) i].id == destination, juce::dontSendNotification);
    for (int i = 0; i < styleTiles.size(); ++i) styleTiles[i]->setToggleState (styles()[(std::size_t) i].id == style, juce::dontSendNotification);
    if (! strengthKnob.isMouseButtonDown()) strengthKnob.setValue (100.0 * processor.strength(), juce::dontSendNotification);
}

void MasterEditor::paint (juce::Graphics& g) { g.fillAll (colour::background); }

void MasterEditor::resized()
{
    const float scale = (float) getWidth() / (float) kBaseWidth;
    content.setTransform (juce::AffineTransform::scale (scale));
    processor.interfaceScale = scale;
}

void MasterEditor::paintContent (juce::Graphics& g)
{
    drawMark (g, juce::Rectangle<float> (18.0f, 13.0f, 28.0f, 28.0f), colour::gold);
    drawName (g, "BG MASTER LAB", connected, kTop);
    g.setFont (font (14.0f));
    g.setColour (colour::textDim);
    g.drawText (vocalLabel, kVocalLabel, juce::Justification::centredRight);
    g.setColour (colour::text);
    g.drawText (vocalGain, kVocalGain, juce::Justification::centred);

    drawFaceplate (g, songPlate().toFloat(), 8.0f, colour::gold);
    drawStep (g, songPlate(), 1, processor.songName().isNotEmpty() ? processor.songName() : juce::String ("Your song"), shownKey.isEmpty() ? 500 : 430);
    g.setColour (processor.songKey() ? colour::gold : colour::textDim);
    g.setFont (font (15.0f, true));
    g.drawText (shownKey, songPlate().removeFromTop (38).withTrimmedRight (120).removeFromRight (120), juce::Justification::centredRight);
    drawFaceplate (g, resultPlate().toFloat(), 8.0f, colour::gold);
    if (processor.advancedView) return;
    drawFaceplate (g, wherePlate().toFloat(), 8.0f, colour::gold);
    drawStep (g, wherePlate(), 2, "Where is it going?");
    drawFaceplate (g, stylePlate().toFloat(), 8.0f, colour::gold);
    drawStep (g, stylePlate(), 3, "How should it sound?");
    if (! shownUsual)
    {
        g.setColour (colour::textDim);
        g.setFont (font (13.5f));
        g.drawText ("With your own signal path, see Advanced", stylePlate().removeFromTop (38).withTrimmedRight (16), juce::Justification::centredRight);
    }
    g.setColour (colour::textDim);
    g.setFont (font (14.0f));
    g.drawText ("Strength", strengthKnob.getBounds().withHeight (18).translated (0, -20), juce::Justification::centred);
}

} // namespace bgvl::ui
