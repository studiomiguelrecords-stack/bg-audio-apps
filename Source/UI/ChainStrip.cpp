#include "ChainStrip.h"

#include "../Modules/Delay.h"
#include "../Modules/ParametricEq.h"
#include "../Modules/Reverb.h"
#include "../Modules/Stages.h"
#include "../Modules/Tune.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kMaxPitch = 126, kGap = 14, kNarrow = 84, kAddWidth = 28, kTop = 12;
    constexpr int kLaneHead = 206, kLaneStrip = 356, kLanePitch = 112, kLaneAdd = 24;

    juce::Colour laneColour (int lane)
    {
        static constexpr juce::uint32 colours[] = { 0xffffc94d, 0xff6fd7ff, 0xffff8fc7, 0xffa9dc6c };
        return juce::Colour (colours[lane]);
    }
}

class ChainStrip::Tile final : public juce::Component
{
public:
    Tile (ChainStrip& owner, PluginProcessor& p, int slotIndex)
        : slot (slotIndex), strip (owner), processor (p), info (p.modules()[slotIndex].info()),
          accent (colour::forModule (info.type)),
          power (p.parameter (slotIndex, Slot::kSwitchParam), accent, "Switch " + juce::String (info.name) + " on or off. The latency stays the same."),
          eq (p.modules().as<ParametricEq> (slotIndex)), tune (p.modules().as<Tune> (slotIndex))
    {
        setName (info.name);
        removeButton.setTooltip (info.type == ModuleType::hosted ? "Remove your plugin from the chain." : "Remove from the chain. The settings are kept.");
        removeButton.onClick = [this]
        {
            // Removing deletes this tile, so let the click finish first.
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ChainStrip> (&strip), s = slot] { if (safe != nullptr) safe->remove (s); });
        };
        addAndMakeVisible (power);
        addChildComponent (removeButton);
    }

    const int slot;

    void update (float reductionDb, double frameSeconds)
    {
        shownReduction = std::max (reductionDb, shownReduction - (float) (30.0 * frameSeconds));
        const bool hovered = isMouseOver (true) && ! isDragged;
        if (removeButton.isVisible() != hovered) removeButton.setVisible (hovered);
        if (! isShowing()) return;

        // Everything the picture depends on. Most tiles stand still most of the time.
        std::size_t now = std::hash<int>() (juce::roundToInt (10.0f * shownReduction)) ^ (std::size_t) (isMouseOver (true) ? 1 : 0);
        const auto mix = [&now] (float v) { now = now * 31 + std::hash<float>() (v); };
        for (int i = 0; i < (int) processor.modules()[slot].module().specs().size(); ++i) mix (processor.parameter (slot, i).natural());
        if (eq != nullptr) for (int b = 0; b < ParametricEq::kNumBands; ++b) mix (std::round (10.0f * eq->dynamicOffsetDb (b)));
        if (tune != nullptr)
        {
            shownNote = tune->sungNote;
            mix (std::round (shownNote));
            mix (std::round (10.0f * (tune->heardNote - shownNote)));
        }
        if (info.type == ModuleType::hosted) mix (processor.hosted (slot) != nullptr ? 1.0f : 0.0f);
        if (now != std::exchange (drawn, now)) repaint();
    }

    bool isDragged = false;

private:
    bool isSmall() const { return getHeight() < 50; } ///< On a parallel lane.

    void resized() override
    {
        if (isSmall()) { power.setBounds (2, (getHeight() - 22) / 2, 22, 22); removeButton.setBounds (getWidth() - 18, (getHeight() - 16) / 2, 16, 16); return; }
        power.setBounds (3, 6, 24, 24);
        removeButton.setBounds (getWidth() - 20, 5, 17, 17);
    }

    void paint (juce::Graphics& g) override
    {
        const bool isSelected = strip.selected == slot, on = processor.modules()[slot].isOn();
        auto area = getLocalBounds().toFloat();
        const auto title = info.type == ModuleType::hosted ? processor.hostedName (slot) : juce::String (info.name);
        if (isSmall())
        {
            g.setColour (isSelected ? colour::raised.brighter (0.10f).interpolatedWith (accent, 0.22f) : isMouseOver (true) ? colour::raised.brighter (0.08f) : colour::raised);
            g.fillRoundedRectangle (area, 5.0f);
            g.setColour (accent.withAlpha (isSelected ? 1.0f : on ? 0.55f : 0.2f));
            g.drawRoundedRectangle (area.reduced (0.6f), 5.0f, isSelected ? 1.5f : 1.0f);
            const float work = juce::jlimit (0.0f, 1.0f, shownReduction / 16.0f);
            if (on && work > 0.01f) { g.setColour (accent); g.fillRect (area.getX() + 6.0f, area.getBottom() - 3.5f, (area.getWidth() - 12.0f) * work, 2.0f); }
            g.setColour (on ? colour::text : colour::textDim.withAlpha (0.7f));
            g.setFont (font (13.5f, true));
            g.drawFittedText (title, getLocalBounds().withTrimmedLeft (24).withTrimmedRight (removeButton.isVisible() ? 20 : 5), juce::Justification::centredLeft, 1, 0.7f);
            return;
        }

        juce::Path shape; // The selected tile opens into the panel below.
        shape.addRoundedRectangle (area.getX(), area.getY(), area.getWidth(), area.getHeight(), 6.0f, 6.0f, true, true, ! isSelected, ! isSelected);
        g.setColour (isSelected ? colour::panel.brighter (0.13f).interpolatedWith (accent, 0.14f) : isMouseOver (true) ? colour::raised.brighter (0.06f) : colour::raised);
        g.fillPath (shape);
        g.setColour (accent.withAlpha (on ? 1.0f : 0.25f));
        g.fillRoundedRectangle (area.removeFromTop (3.0f).reduced (5.0f, 0.0f), 1.5f);

        g.setColour (on ? colour::text : colour::textDim.withAlpha (0.7f));
        g.setFont (font (14.5f, true));
        const bool narrow = getWidth() < kNarrow;
        if (narrow) g.setFont (font (13.0f, true));
        g.drawFittedText (title, narrow ? juce::Rectangle<int> (4, 28, getWidth() - 8, 28) : juce::Rectangle<int> (28, 6, getWidth() - 31, 24),
                          narrow ? juce::Justification::centred : juce::Justification::centredLeft, narrow ? 2 : 1, 0.75f);

        const auto body = juce::Rectangle<float> (10.0f, 38.0f, (float) getWidth() - 20.0f, 34.0f).withTrimmedTop (narrow ? 22.0f : 0.0f);
        if (info.type == ModuleType::hosted)
        {
            const bool missing = processor.hosted (slot) == nullptr;
            g.setColour (missing ? colour::warning : colour::textDim);
            g.setFont (font (13.0f));
            g.drawFittedText (missing ? "Missing" : narrow ? "Yours" : "Your plugin", body.toNearestInt(), juce::Justification::centredLeft, 1, 0.7f);
            return;
        }
        if (info.type == ModuleType::reverb)
        {
            paintTail (g, body, on);
            return;
        }
        if (tune != nullptr) { paintNote (g, body, on); return; }
        if (info.type == ModuleType::delay) { paintEchoes (g, body, on); return; }
        if (info.type == ModuleType::doubler || info.type == ModuleType::saturator || info.type == ModuleType::air)
        {
            const int main = info.type == ModuleType::saturator ? processor.modules()[slot].module().indexOf ("drive") : 1;
            const auto& p = processor.parameter (slot, main);
            g.setColour (on ? accent : colour::textDim.withAlpha (0.7f));
            g.setFont (font (narrow ? 13.0f : 14.0f));
            g.drawFittedText (SlotParameter::describe (p.spec(), p.natural()), body.toNearestInt().withHeight (17), juce::Justification::centredLeft, 1, 0.7f);
            if (narrow) return;
            const auto bar = body.withTop (body.getBottom() - 6.0f);
            g.setColour (colour::line);
            g.fillRoundedRectangle (bar, 2.0f);
            g.setColour (accent.withAlpha (on ? 1.0f : 0.3f));
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * p.spec().toNormalised (p.natural())), 2.0f);
            return;
        }
        if (eq != nullptr) paintCurve (g, body, on); else paintReduction (g, body, on);
    }

    void paintReduction (juce::Graphics& g, juce::Rectangle<float> area, bool on) const
    {
        const float db = on ? shownReduction : 0.0f;
        g.setColour (db > 0.05f ? accent : colour::textDim.withAlpha (0.7f));
        g.setFont (font (14.0f));
        if (area.getHeight() > 20.0f)
            g.drawText (db > 0.05f ? "-" + juce::String (db, 1) + " dB" : juce::String ("0.0 dB"), area.removeFromTop (17.0f), juce::Justification::centredLeft);

        const int stitches = getWidth() < kNarrow ? 8 : 16;
        const auto bar = area.removeFromBottom (8.0f);
        const float w = bar.getWidth() / (float) stitches;
        for (int i = 0; i < stitches; ++i)
        {
            g.setColour (db > 0.05f + (float) (i * 16 / stitches) ? accent : colour::line); // One stitch per dB.
            g.fillRect (bar.getX() + w * (float) i, bar.getY(), w - 1.5f, bar.getHeight());
        }
    }

    /// The note that comes out, and how far off it was sung.
    void paintNote (juce::Graphics& g, juce::Rectangle<float> area, bool on) const
    {
        const bool singing = on && shownNote > 0.0f;
        g.setColour (singing ? accent : colour::textDim.withAlpha (0.7f));
        g.setFont (font (area.getHeight() > 20.0f ? 17.0f : 13.0f, true));
        if (area.getHeight() > 20.0f) g.drawText (singing ? noteName (shownNote) : juce::String ("-"), area.removeFromTop (19.0f), juce::Justification::centredLeft);
        const auto scale = area.removeFromBottom (8.0f);
        g.setColour (colour::line);
        g.fillRoundedRectangle (scale.withSizeKeepingCentre (scale.getWidth(), 3.0f), 1.5f);
        g.fillRect (juce::Rectangle<float> (2.0f, 8.0f).withCentre (scale.getCentre()));
        if (! singing) return;
        const float off = juce::jlimit (-1.0f, 1.0f, tune->heardNote - shownNote);
        g.setColour (accent);
        g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ scale.getCentreX() + 0.5f * off * (scale.getWidth() - 7.0f), scale.getCentreY() }));
    }

    /// The repeats of a delay, each lower than the one before.
    void paintEchoes (juce::Graphics& g, juce::Rectangle<float> area, bool on) const
    {
        const float again = 0.01f * processor.parameter (slot, Delay::feedback).natural(), mix = 0.01f * processor.parameter (slot, Delay::mix).natural();
        float height = area.getHeight() * std::pow (mix, 0.35f);
        g.setColour (accent.withAlpha (on ? 1.0f : 0.3f));
        for (float x = area.getX(); x < area.getRight() - 4.0f && height > 1.5f; x += area.getWidth() / 7.0f, height *= std::pow (again, 0.6f))
            g.fillRoundedRectangle (x, area.getBottom() - height, 4.0f, height, 2.0f);
        g.setColour (colour::line);
        g.fillRect (area.getX(), area.getBottom() - 1.0f, area.getWidth(), 1.0f);
    }

    /// The tail of a reverb: falls slowly for a long one.
    void paintTail (juce::Graphics& g, juce::Rectangle<float> area, bool on) const
    {
        const float decay = processor.parameter (slot, Reverb::decay).natural(), mix = 0.01f * processor.parameter (slot, Reverb::mix).natural();
        juce::Path tail;
        tail.startNewSubPath (area.getBottomLeft());
        tail.lineTo (area.getX(), area.getBottom() - area.getHeight() * std::pow (mix, 0.35f));
        tail.quadraticTo (area.getX() + 0.12f * area.getWidth() * std::sqrt (decay), area.getBottom() - 1.0f, area.getX() + area.getWidth() * std::min (1.0f, 0.42f * std::sqrt (decay)), area.getBottom());
        tail.closeSubPath();
        g.setColour (accent.withAlpha (on ? 0.35f : 0.12f));
        g.fillPath (tail);
        g.setColour (accent.withAlpha (on ? 1.0f : 0.3f));
        g.strokePath (tail, juce::PathStrokeType (1.6f));
    }

    void paintCurve (juce::Graphics& g, juce::Rectangle<float> area, bool on) const
    {
        constexpr std::size_t points = 44;
        static const auto frequencies = []
        {
            std::array<float, points> f;
            for (std::size_t i = 0; i < points; ++i) f[i] = 30.0f * std::pow (600.0f, (float) i / (float) (points - 1));
            return f;
        }();
        const double rate = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
        std::array<float, points> total {}, band;
        const auto value = [this] (int b, ParametricEq::BandParam p) { return processor.parameter (slot, ParametricEq::bandParam (b, p)).natural(); };
        for (int b = 0; b < ParametricEq::kNumBands; ++b)
        {
            const auto type = (ParametricEq::BandType) (int) value (b, ParametricEq::type);
            const float gain = value (b, ParametricEq::gain) + eq->dynamicOffsetDb (b);
            if (value (b, ParametricEq::bandOn) < 0.5f || (ParametricEq::usesGain (type) && gain == 0.0f)) continue;
            ParametricEq::bandResponseDb ({ type, value (b, ParametricEq::freq), gain, value (b, ParametricEq::q) }, rate, frequencies, band);
            for (std::size_t i = 0; i < points; ++i) total[i] += band[i];
        }
        juce::Path curve;
        for (std::size_t i = 0; i < points; ++i)
        {
            const juce::Point<float> p (area.getX() + area.getWidth() * (float) i / (float) (points - 1),
                                        area.getCentreY() - juce::jlimit (-1.0f, 1.0f, total[i] / 12.0f) * 0.5f * area.getHeight());
            if (i == 0) curve.startNewSubPath (p); else curve.lineTo (p);
        }
        g.setColour (colour::line);
        g.drawHorizontalLine (juce::roundToInt (area.getCentreY()), area.getX(), area.getRight());
        g.setColour (accent.withAlpha (on ? 1.0f : 0.3f));
        g.strokePath (curve, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grab = e.getPosition();
        if (strip.onSelect) strip.onSelect (slot);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! isDragged && e.getDistanceFromDragStart() < 5) return;
        if (! isDragged) { isDragged = true; removeButton.setVisible (false); toFront (false); }
        const auto at = e.getEventRelativeTo (&strip).getPosition() - grab;
        setTopLeftPosition (juce::jlimit (0, strip.getWidth() - getWidth(), at.x), juce::jlimit (0, std::max (0, strip.getHeight() - getHeight()), at.y));
        strip.drag (*this, getBounds().getCentre());
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (! std::exchange (isDragged, false)) return;
        strip.drop();
    }

    struct RemoveButton final : juce::Button
    {
        RemoveButton() : Button ("Remove") {}
        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            const auto area = getLocalBounds().toFloat();
            g.setColour (over ? colour::signature : colour::line);
            g.fillEllipse (area);
            g.setColour (over ? colour::background : colour::text);
            const auto cross = area.reduced (area.getWidth() * 0.33f);
            g.drawLine ({ cross.getTopLeft(), cross.getBottomRight() }, 1.6f);
            g.drawLine ({ cross.getTopRight(), cross.getBottomLeft() }, 1.6f);
        }
    };

    ChainStrip& strip;
    PluginProcessor& processor;
    const SlotInfo& info;
    const juce::Colour accent;
    PowerButton power;
    RemoveButton removeButton;
    ParametricEq* eq;
    Tune* tune;
    float shownReduction = 0.0f, shownNote = 0.0f;
    std::size_t drawn = 0;
    juce::Point<int> grab;
};

/// Everything about a parallel lane except its modules: what it is, where it
/// starts, and how it comes back.
class ChainStrip::LaneRow final : public juce::Component
{
public:
    LaneRow (ChainStrip& owner, int laneIndex) : strip (owner), processor (owner.processor), lane (laneIndex), accent (laneColour (laneIndex))
    {
        setInterceptsMouseClicks (false, true);
        from.setTooltip ("Where this lane takes its copy of the voice.");
        from.onClick = [this] { chooseStart(); };
        add.setTooltip ("Add a module to this lane.");
        add.setTitle ("Add to lane " + juce::String (lane + 1));
        add.onClick = [this] { strip.showAddMenu (lane, add); };
        close.setTooltip ("Remove the lane. The settings of its modules are kept.");
        close.setTitle ("Remove lane " + juce::String (lane + 1));
        close.onClick = [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ChainStrip> (&strip), l = lane] { if (safe != nullptr) safe->processor.removeLane (l); }); };
        for (auto* b : { &from, &add, &close }) addAndMakeVisible (*b);

        const auto bar = [this] (int index, const char* title, const char* help)
        {
            auto* const s = bars.add (new ValueBar (processor.laneParameter (lane, index), title, accent, help));
            if (index == LaneStrip::pan) s->getProperties().set ("centred", true);
            addAndMakeVisible (s);
        };
        bar (LaneStrip::send,  "Send",  "How loud the voice goes into this lane. Matters when a compressor or saturation sits on it.");
        bar (LaneStrip::level, "Level", "How loud this lane comes back.");
        bar (LaneStrip::pan,   "Pan",   "Left or right.");

        const auto button = [this] (int index, const juce::String& text, juce::Colour c, const char* help)
        {
            auto* const b = switches.add (new juce::TextButton (text));
            b->setClickingTogglesState (true);
            b->setColour (juce::TextButton::buttonOnColourId, c);
            b->setTooltip (help);
            b->setTitle (processor.laneParameter (lane, index).getName (64));
            switchAttachments.add (new juce::ButtonParameterAttachment (processor.laneParameter (lane, index), *b));
            addAndMakeVisible (b);
        };
        button (LaneStrip::mute,   "M", colour::signature, "Mute this lane.");
        button (LaneStrip::solo,   "S", colour::gold, "Hear only this lane, and others with S on.");
        button (LaneStrip::invert, juce::String::fromUTF8 ("\xc3\x98"), colour::text, "Flips the phase. Try it when a lane makes the voice thinner.");
    }

    void refresh()
    {
        const auto name = processor.laneName (lane);
        const auto tap = strip.shown.lanes[(std::size_t) lane].tap;
        const auto start = tap == Routing::kFromInput ? juce::String ("from Input")
                         : "after " + (processor.modules()[tap].info().type == ModuleType::hosted ? processor.hostedName (tap) : juce::String (processor.modules()[tap].info().name));
        if (name != shownName) { shownName = name; repaint(); }
        from.setButtonText (start);
    }

    void placeAdd (int x, bool visible) { add.setBounds (x, (getHeight() - 22) / 2, 22, 22); add.setVisible (visible); }

private:
    void chooseStart()
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel (&getLookAndFeel());
        const int tap = strip.shown.lanes[(std::size_t) lane].tap;
        menu.addItem (1, "From the input", true, tap == Routing::kFromInput);
        for (const int slot : strip.shown.main)
        {
            const auto& info = processor.modules()[slot].info();
            menu.addItem (slot + 2, "After " + (info.type == ModuleType::hosted ? processor.hostedName (slot) : juce::String (info.name)), true, tap == slot);
        }
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (from), [safe = juce::Component::SafePointer<LaneRow> (this)] (int result)
        {
            if (safe == nullptr || result <= 0) return;
            auto next = safe->processor.routing();
            next.lanes[(std::size_t) safe->lane].tap = result == 1 ? Routing::kFromInput : result - 2;
            safe->processor.setRouting (next);
            safe->strip.syncWithEngine();
        });
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (0, 5);
        area.removeFromLeft (22 + 54);
        from.setBounds (area.removeFromLeft (kLaneHead - 76 - 8).reduced (0, 1));
        close.setBounds (area.removeFromRight (22).withSizeKeepingCentre (22, 22));
        area.removeFromRight (6);
        for (int i = switches.size(); --i >= 0;) { switches[i]->setBounds (area.removeFromRight (24).withSizeKeepingCentre (24, 24)); area.removeFromRight (3); }
        area.removeFromRight (3);
        for (const auto& [index, width] : { std::pair { 2, 74 }, std::pair { 1, 98 }, std::pair { 0, 84 } }) { bars[index]->setBounds (area.removeFromRight (width).reduced (0, 2)); area.removeFromRight (4); }
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced (0.0f, 2.0f).withTrimmedLeft (16.0f);
        g.setColour (colour::panel.interpolatedWith (accent, 0.05f));
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (accent);
        g.fillRoundedRectangle (area.withWidth (3.0f), 1.5f);
        g.setFont (font (14.5f, true));
        g.drawFittedText (shownName, juce::Rectangle<int> (24, 0, 52, getHeight()), juce::Justification::centredLeft, 1, 0.7f);
    }

    ChainStrip& strip;
    PluginProcessor& processor;
    const int lane;
    const juce::Colour accent;
    juce::String shownName;
    juce::TextButton from, add { "+" }, close { "x" };
    juce::OwnedArray<ValueBar> bars;
    juce::OwnedArray<juce::TextButton> switches;
    juce::OwnedArray<juce::ButtonParameterAttachment> switchAttachments;
};

ChainStrip::ChainStrip (PluginProcessor& p) : processor (p)
{
    addButton.setTooltip ("Add a module to the chain.");
    addButton.onClick = [this] { showAddMenu (-1, addButton); };
    addAndMakeVisible (addButton);
    newLane.setTooltip ("A second path beside the main one: echo, space, width, or the same voice crushed underneath.");
    newLane.onClick = [this] { showLaneMenu(); };
    addAndMakeVisible (newLane);
    syncWithEngine();
}

ChainStrip::~ChainStrip() = default;

std::vector<int> ChainStrip::shownOrder (int lane) const
{
    std::vector<int> order;
    for (const auto& t : on (lane)) order.push_back (t->slot);
    return order;
}

int ChainStrip::neededHeight() const
{
    const int active = (int) std::count_if (shown.lanes.begin(), shown.lanes.end(), [] (const auto& l) { return l.active; });
    return kMainHeight + kGutter + kLaneHeight * active + (active < ModulePool::kLanes ? kFooter : kFullFooter);
}

void ChainStrip::syncWithEngine()
{
    const auto now = processor.routing();
    bool same = now == shown;
    for (int lane = -1; lane < ModulePool::kLanes; ++lane) same = same && now.on (lane) == shownOrder (lane);
    if (same) return;

    // Reuse tiles that stay, so that they glide to their new place.
    std::map<int, std::unique_ptr<Tile>> old;
    for (auto& row : tiles) { for (auto& t : row) { const int slot = t->slot; old[slot] = std::move (t); } row.clear(); }
    const int before = neededHeight();
    shown = now;
    for (int lane = 0; lane < ModulePool::kLanes; ++lane)
    {
        auto& row = rows[(std::size_t) lane];
        const bool active = now.lanes[(std::size_t) lane].active;
        if (active == (row != nullptr)) continue;
        row = active ? std::make_unique<LaneRow> (*this, lane) : nullptr;
        if (active) { addAndMakeVisible (*row); row->toBack(); }
    }
    if (neededHeight() != before && onHeightChanged) onHeightChanged();

    std::vector<Tile*> fresh;
    for (int lane = -1; lane < ModulePool::kLanes; ++lane)
        for (const int slot : now.on (lane))
        {
            if (auto existing = old.find (slot); existing != old.end()) { on (lane).push_back (std::move (existing->second)); old.erase (existing); continue; }
            on (lane).push_back (std::make_unique<Tile> (*this, processor, slot));
            fresh.push_back (on (lane).back().get());
            addAndMakeVisible (*fresh.back());
        }
    held = nullptr;
    addButton.setVisible (hasRoom());
    newLane.setVisible (! std::all_of (now.lanes.begin(), now.lanes.end(), [] (const auto& l) { return l.active; }));
    for (int lane = -1; lane < ModulePool::kLanes; ++lane)
        for (int i = 0; i < (int) on (lane).size(); ++i)
            if (auto* const t = on (lane)[(std::size_t) i].get(); std::find (fresh.begin(), fresh.end(), t) != fresh.end()) t->setBounds (boundsForPosition (lane, i));
    placeTiles (true);
    for (auto& row : rows) if (row != nullptr) row->refresh();
    repaint();
}

void ChainStrip::setSelected (int slot) { selected = slot; repaint(); }

void ChainStrip::update (int slot, float reductionDb, double frameSeconds)
{
    for (auto& row : tiles) for (auto& t : row) if (t->slot == slot) t->update (reductionDb, frameSeconds);
}

juce::Rectangle<int> ChainStrip::rowFor (int lane) const
{
    if (lane < 0) return { 0, 0, getWidth(), kMainHeight };
    if (! shown.lanes[(std::size_t) lane].active) return {};
    int y = kMainHeight + kGutter;
    for (int i = 0; i < lane; ++i) y += shown.lanes[(std::size_t) i].active ? kLaneHeight : 0;
    return { 0, y, getWidth(), kLaneHeight };
}

int ChainStrip::pitch (int lane) const
{
    const int count = std::max (1, (int) on (lane).size());
    return lane < 0 ? std::min (kMaxPitch, (getWidth() - kAddWidth) / count) : std::min (kLanePitch, (getWidth() - kLaneHead - kLaneStrip - kLaneAdd) / count);
}

bool ChainStrip::hasRoom() const
{
    for (int i = 0; i < processor.modules().size(); ++i) if (processor.modules()[i].info().movable && shown.laneOf (i) == -2) return true;
    return false;
}

juce::Rectangle<int> ChainStrip::boundsForPosition (int lane, int position) const
{
    const auto row = rowFor (lane);
    const int p = pitch (lane);
    if (lane >= 0) return { kLaneHead + position * p, row.getY() + 5, p - 5, row.getHeight() - 10 };
    return { position * p, kTop, p - (p < kMaxPitch - 20 ? kGap / 2 + 1 : kGap), kMainHeight - kTop };
}

void ChainStrip::placeTiles (bool animated)
{
    auto& animator = juce::Desktop::getInstance().getAnimator();
    for (int lane = -1; lane < ModulePool::kLanes; ++lane)
    {
        if (lane >= 0 && rows[(std::size_t) lane] == nullptr) continue;
        for (int i = 0; i < (int) on (lane).size(); ++i)
        {
            auto* const t = on (lane)[(std::size_t) i].get();
            if (t == held) continue;
            if (animated && isShowing()) animator.animateComponent (t, boundsForPosition (lane, i), 1.0f, 130, false, 1.0, 0.0);
            else                         t->setBounds (boundsForPosition (lane, i));
        }
        const auto end = boundsForPosition (lane, (int) on (lane).size());
        if (lane < 0) { addButton.setBounds (end.getX(), end.getCentreY() - kAddWidth / 2, kAddWidth, kAddWidth); continue; }
        rows[(std::size_t) lane]->setBounds (rowFor (lane));
        rows[(std::size_t) lane]->placeAdd (end.getX(), hasRoom());
    }
    newLane.setBounds (getLocalBounds().removeFromBottom (kFooter).withWidth (124).withTrimmedLeft (16).withTrimmedBottom (4).withTrimmedTop (1));
}

void ChainStrip::resized() { placeTiles (false); }

void ChainStrip::paint (juce::Graphics& g)
{
    // The signal path. Arrows point the way through the gaps.
    const float y = (float) boundsForPosition (-1, 0).getCentreY(), gap = (float) (pitch (-1) - boundsForPosition (-1, 0).getWidth());
    g.setColour (colour::line);
    g.fillRect (0.0f, y - 1.0f, (float) getWidth(), 2.0f);
    g.setColour (colour::textDim);
    for (int i = 1; i < (int) on (-1).size(); ++i)
    {
        const float x = (float) boundsForPosition (-1, i).getX() - 0.5f * gap;
        juce::Path arrow;
        arrow.addTriangle (x - 3.0f, y - 4.5f, x - 3.0f, y + 4.5f, x + 4.0f, y);
        g.fillPath (arrow);
    }

    // One wire per lane, from the place it starts at down to its row.
    const auto order = shownOrder();
    int wires[1 + 64] {};
    for (int lane = 0; lane < ModulePool::kLanes; ++lane)
    {
        const auto& l = shown.lanes[(std::size_t) lane];
        if (! l.active) continue;
        const auto at = std::find (order.begin(), order.end(), l.tap);
        const int position = at == order.end() ? 0 : (int) std::distance (order.begin(), at) + 1;
        const int beside = std::exchange (wires[position], wires[position] + 1); // Several from one place lie side by side.
        const float start = position == 0 ? 1.5f + 3.0f * (float) beside : (float) boundsForPosition (-1, position).getX() - gap + 2.5f + 3.0f * (float) beside;
        const float across = (float) kMainHeight + 3.0f + 2.8f * (float) lane, down = 2.0f + 3.5f * (float) lane, end = (float) rowFor (lane).getCentreY();
        juce::Path wire;
        wire.startNewSubPath (start, y);
        wire.lineTo (start, across);
        wire.lineTo (down, across);
        wire.lineTo (down, end);
        wire.lineTo (17.0f, end);
        g.setColour (laneColour (lane).withAlpha (processor.laneParameter (lane, LaneStrip::mute).natural() > 0.5f ? 0.3f : 0.9f));
        g.strokePath (wire.createPathWithRoundedCorners (4.0f), juce::PathStrokeType (1.6f));
        g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ start, y }));
    }
    if (newLane.isVisible())
    {
        g.setColour (colour::textDim.withAlpha (0.8f));
        g.setFont (font (13.0f));
        g.drawText (rows[0] == nullptr && rows[1] == nullptr && rows[2] == nullptr && rows[3] == nullptr ? "Echo, space, width or weight beside the voice instead of on it."
                                                                                                         : "Drag modules between the lanes. All lanes come together before the output.",
                    getLocalBounds().removeFromBottom (kFooter).withTrimmedLeft (136), juce::Justification::centredLeft);
    }
}

void ChainStrip::drag (Tile& tile, juce::Point<int> centre)
{
    held = &tile;
    int from = -1, to = -1;
    for (int lane = -1; lane < ModulePool::kLanes; ++lane)
    {
        if (std::any_of (on (lane).begin(), on (lane).end(), [&] (const auto& t) { return t.get() == &tile; })) from = lane;
        if (lane >= 0 && rowFor (lane).contains (juce::jlimit (0, std::max (0, getWidth() - 1), centre.x), centre.y)) to = lane;
    }
    auto& source = on (from);
    auto at = std::find_if (source.begin(), source.end(), [&] (const auto& t) { return t.get() == &tile; });
    const int current = (int) std::distance (source.begin(), at);
    if (to != from)
    {
        auto moving = std::move (*at);
        source.erase (at);
        on (to).push_back (std::move (moving));
        const auto place = boundsForPosition (to, 0);
        tile.setBounds (tile.getBounds().withSizeKeepingCentre (place.getWidth(), place.getHeight()));
    }
    auto& row = on (to);
    const int start = to < 0 ? 0 : kLaneHead, last = (int) row.size() - 1;
    const int target = juce::jlimit (0, last, (centre.x - start) / std::max (1, pitch (to)));
    const int position = to != from ? last : current;
    if (target > position)      std::rotate (row.begin() + position, row.begin() + position + 1, row.begin() + target + 1);
    else if (target < position) std::rotate (row.begin() + target, row.begin() + position, row.begin() + position + 1);
    if (to != from || target != position) placeTiles (true);
}

void ChainStrip::drop()
{
    held = nullptr;
    auto next = processor.routing().withMain (shownOrder());
    for (int lane = 0; lane < ModulePool::kLanes; ++lane) if (next.lanes[(std::size_t) lane].active) next.lanes[(std::size_t) lane].modules = shownOrder (lane);
    placeTiles (true);
    if (next != processor.routing()) processor.setRouting (next);
    syncWithEngine();
}

void ChainStrip::remove (int slot)
{
    const auto now = processor.routing();
    const int lane = now.laneOf (slot);
    if (lane == -2) return;
    const auto& order = now.on (lane);
    const auto position = (std::size_t) std::distance (order.begin(), std::find (order.begin(), order.end(), slot));
    if (processor.modules()[slot].info().type == ModuleType::hosted) processor.removeHosted (slot);
    else                                                             processor.setRouting (now.without (slot));
    syncWithEngine();
    if (slot != selected || ! onSelect) return;
    auto left = processor.routing().on (lane);
    if (left.empty()) left = processor.chainOrder();
    onSelect (left.empty() ? -1 : left[std::min (position, left.size() - 1)]);
}

void ChainStrip::showAddMenu (int lane, juce::Component& button)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    for (int i = 0; i < processor.modules().size(); ++i)
        if (const auto& info = processor.modules()[i].info(); info.movable && info.type != ModuleType::hosted && shown.laneOf (i) == -2)
            menu.addItem (i + 1, info.name);
    if (menu.getNumItems() > 0) menu.addSeparator();
    menu.addSubMenu ("Your plugins", picker.buildMenu());

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (button),
                        [safe = juce::Component::SafePointer<ChainStrip> (this), lane] (int result)
                        {
                            if (safe == nullptr || result <= 0) return;
                            const auto now = safe->processor.routing();
                            const auto& order = now.on (lane);
                            const auto after = std::find (order.begin(), order.end(), safe->selected);
                            const auto place = after == order.end() ? order.size() : (std::size_t) std::distance (order.begin(), after) + 1;
                            if (result >= PluginPicker::kBrowseId)
                            {
                                if (safe->onAddPlugin) safe->onAddPlugin (safe->picker.pathFor (result), lane);
                                return;
                            }
                            const int slot = result - 1;
                            safe->processor.setRouting (now.with (slot, lane, place));
                            safe->syncWithEngine();
                            if (safe->onSelect) safe->onSelect (slot);
                        });
}

void ChainStrip::showLaneMenu()
{
    const auto& templates = presets::laneTemplates();
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    for (std::size_t i = 0; i < templates.size(); ++i) menu.addItem ((int) i + 1, templates[i].name, processor.canAddLane (templates[i]));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (newLane), [safe = juce::Component::SafePointer<ChainStrip> (this)] (int result)
    {
        if (safe == nullptr || result <= 0) return;
        const int lane = safe->processor.addLane (presets::laneTemplates()[(std::size_t) result - 1]);
        safe->syncWithEngine();
        if (lane >= 0 && ! safe->shown.on (lane).empty() && safe->onSelect) safe->onSelect (safe->shown.on (lane).front());
    });
}

} // namespace bgvl::ui
