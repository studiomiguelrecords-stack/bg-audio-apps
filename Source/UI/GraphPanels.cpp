#include "ModulePanel.h"

#include "../Modules/Air.h"
#include "../Modules/Delay.h"
#include "../Modules/Doubler.h"
#include "../Modules/Saturator.h"

namespace bgvl::ui
{
namespace
{
    struct ControlInfo { const char* param; const char* title; const char* help; };

    /// A picture of what the module does right now, above its controls.
    class Picture : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Picture (PluginProcessor& p, int s) : processor (p), slot (s), accent (colour::forModule (p.modules()[s].info().type)) {}

        void push (const MeterTrack::Step& step)
        {
            level = std::max (gainToDb (step.detector), level - 0.6f);
            reduction = std::max (step.reductionDb, reduction - 0.3f);
        }

        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            g.setGradientFill ({ colour::background.brighter (0.10f), 0.0f, 0.0f, colour::background.darker (0.35f), 0.0f, area.getBottom(), false });
            g.fillRoundedRectangle (area, 6.0f);
            strength = processor.modules()[slot].isOn() ? 1.0f : 0.3f;
            draw (g, area.reduced (18.0f, 14.0f));
            drawGlassEdge (g, area, 6.0f);
        }

    protected:
        virtual void draw (juce::Graphics&, juce::Rectangle<float> plot) = 0;

        float value (int i) const { return processor.parameter (slot, i).natural(); }
        void note (juce::Graphics& g, juce::Rectangle<float> plot, const juce::String& text) const
        {
            g.setFont (font (14.0f));
            g.setColour (colour::textDim);
            g.drawText (text, plot, juce::Justification::topRight);
        }

        PluginProcessor& processor;
        const int slot;
        const juce::Colour accent;
        float level = kSilenceDb, reduction = 0.0f, strength = 1.0f;
    };

    /// In against out, with the voice as a dot that climbs the curve.
    class CurvePicture final : public Picture
    {
    public:
        using Picture::Picture;

    private:
        /// The same three shapes as in the engine, for a peak of `x`.
        float shaped (float x) const
        {
            const auto type = (Saturator::Type) (int) value (Saturator::type);
            const float amount = 0.01f * value (Saturator::drive), push = 0.35f + 7.0f * amount * amount + 1.4f * amount;
            const float bias = type == Saturator::Type::tube ? 0.45f * std::min (1.0f, 1.5f * amount) : 0.0f;
            const auto f = [type] (float v) { return type == Saturator::Type::clip ? v / std::pow (1.0f + v * v * v * v, 0.25f) : std::tanh (v); };
            const float match = 0.6f / (f (0.3f * push + bias) - f (bias - 0.3f * push)), wet = std::min (1.0f, 20.0f * amount) * 0.01f * value (Saturator::mix);
            return x + wet * (match * (f (x * push + bias) - f (bias)) - x);
        }

        void draw (juce::Graphics& g, juce::Rectangle<float> plot) override
        {
            // Left the curve, right what it makes of a wave.
            const auto side = std::min (plot.getHeight(), 0.4f * plot.getWidth());
            const auto square = plot.removeFromLeft (side).withSizeKeepingCentre (side, side);
            const auto at = [&] (float x, float y) { return juce::Point<float> (square.getCentreX() + 0.5f * side * x, square.getCentreY() - 0.5f * side * juce::jlimit (-1.0f, 1.0f, y)); };
            g.setColour (colour::line.withAlpha (0.6f));
            g.drawLine ({ at (-1, 0), at (1, 0) });
            g.drawLine ({ at (0, -1), at (0, 1) });
            const float dashes[] = { 3.0f, 4.0f };
            g.drawDashedLine ({ at (-1, -1), at (1, 1) }, dashes, 2);
            juce::Path curve;
            for (int i = 0; i <= 80; ++i) { const float x = -1.0f + (float) i / 40.0f; const auto p = at (x, shaped (x)); if (i == 0) curve.startNewSubPath (p); else curve.lineTo (p); }
            g.setColour (accent.withMultipliedAlpha (strength));
            g.strokePath (curve, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved));
            if (level > -50.0f)
            {
                const float x = std::min (1.0f, dbToGain (level));
                g.setColour (colour::gold);
                for (const float s : { x, -x }) g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (at (s, shaped (s))));
            }

            plot.removeFromLeft (30.0f);
            const float loud = juce::jlimit (0.25f, 0.9f, dbToGain (level));
            const auto wave = [&] (bool worked)
            {
                juce::Path p;
                for (int i = 0; i <= 240; ++i)
                {
                    const float t = (float) i / 240.0f, x = loud * std::sin (4.0f * juce::MathConstants<float>::pi * t), y = worked ? shaped (x) : x;
                    const juce::Point<float> point (plot.getX() + plot.getWidth() * t, plot.getCentreY() - 0.46f * plot.getHeight() * juce::jlimit (-1.0f, 1.0f, y));
                    if (i == 0) p.startNewSubPath (point); else p.lineTo (point);
                }
                return p;
            };
            g.setColour (colour::textDim.withAlpha (0.45f));
            g.strokePath (wave (false), juce::PathStrokeType (1.2f));
            g.setColour (accent.withMultipliedAlpha (strength));
            g.strokePath (wave (true), juce::PathStrokeType (2.4f));
            note (g, plot, "Grey: before. Colour: after.");
        }
    };

    /// The shelf, and how far it has stepped aside for an S.
    class AirPicture final : public Picture
    {
    public:
        using Picture::Picture;

    private:
        void draw (juce::Graphics& g, juce::Rectangle<float> plot) override
        {
            const double rate = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
            const float amount = value (Air::amount), left = std::max (0.0f, amount - reduction);
            const auto x = [&] (float hz) { return plot.getX() + plot.getWidth() * std::log (hz / 1000.0f) / std::log (20.0f); };
            const auto y = [&] (float db) { return plot.getBottom() - 26.0f - (plot.getHeight() - 40.0f) * db / 13.0f; };
            g.setFont (font (12.0f));
            for (const float hz : { 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f })
            {
                g.setColour (colour::line.withAlpha (0.45f));
                g.drawVerticalLine (juce::roundToInt (x (hz)), plot.getY(), plot.getBottom() - 18.0f);
                g.setColour (colour::textDim);
                g.drawText (juce::String (juce::roundToInt (hz / 1000.0f)) + " kHz", juce::Rectangle<float> (50.0f, 14.0f).withCentre ({ juce::jlimit (plot.getX() + 25.0f, plot.getRight() - 25.0f, x (hz)), plot.getBottom() - 6.0f }), juce::Justification::centred);
            }
            g.setColour (colour::line);
            g.drawHorizontalLine (juce::roundToInt (y (0.0f)), plot.getX(), plot.getRight());
            const auto shelf = [&] (float db)
            {
                const auto c = design::highShelf (2.0 * std::numbers::pi * value (Air::freq) / rate, 0.6, std::max (0.001f, db));
                juce::Path p;
                for (int i = 0; i <= 120; ++i)
                {
                    const float hz = 1000.0f * std::pow (20.0f, (float) i / 120.0f);
                    const juce::Point<float> at (x (hz), y ((float) (20.0 * std::log10 (std::max (1.0e-9, c.magnitude (2.0 * std::numbers::pi * std::min (hz / rate, 0.499)))))));
                    if (i == 0) p.startNewSubPath (at); else p.lineTo (at);
                }
                return p;
            };
            auto filled = shelf (left);
            filled.lineTo (plot.getRight(), y (0.0f));
            filled.lineTo (plot.getX(), y (0.0f));
            filled.closeSubPath();
            g.setColour (accent.withMultipliedAlpha (0.25f * strength));
            g.fillPath (filled);
            g.setColour (accent.withMultipliedAlpha (strength));
            g.strokePath (shelf (amount), juce::PathStrokeType (2.2f));
            note (g, plot, reduction > 0.3f ? "S Guard holds back " + juce::String (reduction, 1) + " dB" : juce::String ("Open"));
        }
    };

    /// The word and its repeats on the beat.
    class EchoPicture final : public Picture
    {
    public:
        EchoPicture (PluginProcessor& p, int s) : Picture (p, s), delay (*p.modules().as<Delay> (s)) {}

    private:
        void draw (juce::Graphics& g, juce::Rectangle<float> plot) override
        {
            const bool pingPong = value (Delay::type) > 0.5f, synced = value (Delay::sync) > 0.5f;
            const float gap = (float) delay.seconds(), again = 0.01f * value (Delay::feedback), mix = 0.01f * value (Delay::mix);
            const float seconds = std::max (1.0f, std::ceil (gap * 5.0f));
            const auto x = [&] (float t) { return plot.getX() + 24.0f + (plot.getWidth() - 36.0f) * t / seconds; };
            const float middle = plot.getCentreY() + 6.0f, tall = 0.5f * plot.getHeight() - 16.0f;
            g.setColour (colour::line);
            g.drawHorizontalLine (juce::roundToInt (middle), plot.getX(), plot.getRight());
            for (int i = 0; (float) i * gap < seconds && i < 40; ++i)
            {
                g.setColour (colour::line.withAlpha (0.4f));
                g.drawVerticalLine (juce::roundToInt (x ((float) i * gap)), plot.getY() + 18.0f, plot.getBottom());
            }
            const auto stroke = [&] (float t, float height, bool up, bool down, juce::Colour c)
            {
                g.setColour (c);
                if (up)   g.fillRoundedRectangle (x (t) - 4.0f, middle - height, 8.0f, height, 3.0f);
                if (down) g.fillRoundedRectangle (x (t) - 4.0f, middle, 8.0f, height, 3.0f);
            };
            stroke (0.0f, tall * juce::jlimit (0.15f, 1.0f, 1.0f + level / 48.0f), true, true, colour::gold);
            float loud = mix;
            for (int i = 1; i < 60 && (float) i * gap < seconds; ++i, loud *= again)
            {
                if (loud < 0.004f) break;
                const float height = tall * juce::jlimit (0.03f, 1.0f, 1.0f + 20.0f * std::log10 (loud) / 48.0f);
                stroke ((float) i * gap, height, ! pingPong || i % 2 == 1, ! pingPong || i % 2 == 0, accent.withMultipliedAlpha (strength * (1.0f - 0.7f * std::min (1.0f, reduction / 18.0f))));
            }
            g.setFont (font (12.0f));
            g.setColour (colour::textDim);
            g.drawText ("L", plot.withWidth (10.0f).withBottom (middle), juce::Justification::centred);
            g.drawText ("R", plot.withWidth (10.0f).withTop (middle), juce::Justification::centred);
            note (g, plot, juce::String (juce::roundToInt (1000.0f * gap)) + " ms" + (synced ? ", follows the song" : "") + (reduction > 0.5f ? ", ducked by " + juce::String (juce::roundToInt (reduction)) + " dB" : juce::String()));
        }
        Delay& delay;
    };

    /// The voices as they stand in front of the listener.
    class StagePicture final : public Picture
    {
    public:
        using Picture::Picture;

    private:
        void draw (juce::Graphics& g, juce::Rectangle<float> plot) override
        {
            const float mix = 0.01f * value (Doubler::mix), width = 0.01f * value (Doubler::width), late = value (Doubler::delay), cents = value (Doubler::detune);
            const bool four = value (Doubler::voices) > 0.5f;
            g.setColour (colour::line.withAlpha (0.5f));
            for (int i = 1; i <= 3; ++i)
            {
                const float r = plot.getHeight() * 0.32f * (float) i;
                juce::Path arc;
                arc.addCentredArc (plot.getCentreX(), plot.getBottom(), 2.3f * r, r, 0.0f, -1.45f, 1.45f, true);
                g.strokePath (arc, juce::PathStrokeType (1.0f));
            }
            const auto person = [&] (float side, float back, float size, juce::Colour c, const juce::String& label)
            {
                const juce::Point<float> at (plot.getCentreX() + side * 0.42f * plot.getWidth(), plot.getBottom() - 34.0f - back * (plot.getHeight() - 80.0f));
                g.setColour (c.withMultipliedAlpha (0.18f));
                g.fillEllipse (juce::Rectangle<float> (3.4f * size, 3.4f * size).withCentre (at));
                g.setColour (c);
                g.fillEllipse (juce::Rectangle<float> (1.5f * size, 1.5f * size).withCentre (at));
                g.setFont (font (12.5f));
                g.drawText (label, juce::Rectangle<float> (90.0f, 14.0f).withCentre ({ at.x, at.y + 1.7f * size + 9.0f }), juce::Justification::centred);
            };
            const auto c = accent.withMultipliedAlpha (strength * juce::jlimit (0.15f, 1.0f, 0.2f + mix));
            const float size = 7.0f + 9.0f * mix, back = 0.15f + 0.65f * late / 60.0f;
            const auto off = [] (float v) { return (v > 0.0f ? "+" : "") + juce::String (v, 1) + " ct"; };
            person (-width, back, size, c, off (cents));
            person (width, back + 0.05f, size, c, off (-0.93f * cents));
            if (four)
            {
                person (-0.55f * width, back + 0.22f, 0.8f * size, c, {});
                person (0.55f * width, back + 0.25f, 0.8f * size, c, {});
            }
            person (0.0f, 0.12f, 11.0f + 5.0f * juce::jlimit (0.0f, 1.0f, 1.0f + level / 40.0f), colour::gold, "Voice");
        }
    };

    constexpr ControlInfo kSaturatorControls[] = {
        { "type",   "Type",   "Tape: round and thick. Tube: warm, with even harmonics. Clip: clean body, hard edge." },
        { "drive",  "Drive",  "How hard it is pushed. The loudness stays where it was." },
        { "tone",   "Tone",   "Darker to the left, brighter to the right." },
        { "mix",    "Mix",    "Coloured voice against the clean one." },
        { "output", "Output", "Level after it." },
    };
    constexpr ControlInfo kAirControls[] = {
        { "amount", "Air",     "How much the top opens up." },
        { "freq",   "From",    "Where it begins. Higher is finer." },
        { "guard",  "S Guard", "Steps aside for every \"s\", so that only the voice gets brighter." },
    };
    constexpr ControlInfo kDelayControls[] = {
        { "note",     "Note",     "The time between two repeats, in notes of the song." },
        { "time",     "Time",     "The time between two repeats while Sync is off." },
        { "mix",      "Mix",      "How loud the echo is. The voice itself never changes." },
        { "feedback", "Repeats",  "How many come after the first one." },
        { "duck",     "Ducking",  "Turns the echo down while you sing. It answers in the pauses." },
        { "low_cut",  "Low Cut",  "Every repeat gets thinner from here down." },
        { "high_cut", "High Cut", "Every repeat gets darker from here up." },
    };
    constexpr ControlInfo kDoublerControls[] = {
        { "voices", "Voices", "Two copies, or four." },
        { "mix",    "Mix",    "How loud the copies are. The voice itself never changes." },
        { "detune", "Detune", "How far out of tune they are. A little is wide, a lot is a drunk choir." },
        { "delay",  "Delay",  "How late they come in." },
        { "width",  "Width",  "From the middle to the edges." },
    };

    class GraphPanel final : public ModulePanel
    {
    public:
        GraphPanel (PluginProcessor& p, int s, std::unique_ptr<Picture> pictureToUse, std::span<const ControlInfo> controls, const char* help)
            : processor (p), slot (s), picture (std::move (pictureToUse))
        {
            const auto accent = colour::forModule (p.modules()[s].info().type);
            picture->setTooltip (help);
            addAndMakeVisible (*picture);
            const auto& module = p.modules()[s].module();
            if (p.modules().as<Delay> (s) != nullptr)
            {
                type = std::make_unique<ChoiceBar> (p.parameter (s, Delay::type), "Type", accent, "Ping-Pong throws the repeats from side to side.");
                sync.setClickingTogglesState (true);
                sync.setColour (juce::TextButton::buttonOnColourId, accent);
                sync.setTooltip ("Follow the tempo of the song.");
                syncAttachment = std::make_unique<juce::ButtonParameterAttachment> (p.parameter (s, Delay::sync), sync);
                addAndMakeVisible (*type);
                addAndMakeVisible (sync);
            }
            for (const auto& c : controls)
            {
                auto& parameter = p.parameter (s, module.indexOf (c.param));
                if (parameter.spec().kind != ParamSpec::Kind::choice) row.push_back (std::make_unique<Knob> (parameter, c.title, accent, c.help));
                else if (parameter.spec().choices.size() > 4)         row.push_back (std::make_unique<ChoiceMenu> (parameter, c.title, c.help));
                else                                                  row.push_back (std::make_unique<ChoiceBar> (parameter, c.title, accent, c.help));
                addAndMakeVisible (*row.back());
            }
        }

        void push (const MeterTrack::Step& step) override { picture->push (step); }
        void update (double) override
        {
            picture->repaint();
            if (type == nullptr) return;
            const bool synced = processor.parameter (slot, Delay::sync).natural() > 0.5f; // Grey out the one that has no effect.
            row[0]->setAlpha (synced ? 1.0f : 0.35f);
            row[1]->setAlpha (synced ? 0.35f : 1.0f);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            auto controls = area.removeFromBottom (112);
            area.removeFromBottom (10);
            picture->setBounds (area);
            const auto widthOf = [] (juce::Component& c) { return dynamic_cast<Knob*> (&c) != nullptr ? 92 : dynamic_cast<ChoiceMenu*> (&c) != nullptr ? 84 : 190; };
            const int extra = type != nullptr ? 164 : 0;
            int total = extra;
            for (auto& c : row) total += widthOf (*c);
            const int gap = std::min (40, std::max (0, (controls.getWidth() - total) / (int) row.size()));
            controls = controls.withSizeKeepingCentre (std::min (controls.getWidth(), total + gap * ((int) row.size() - 1 + (extra > 0))), controls.getHeight());
            if (type != nullptr)
            {
                auto left = controls.removeFromLeft (extra);
                type->setBounds (left.removeFromTop (56));
                sync.setBounds (left.removeFromTop (34).withSizeKeepingCentre (80, 28));
                controls.removeFromLeft (gap);
            }
            for (auto& c : row)
            {
                auto place = controls.removeFromLeft (widthOf (*c));
                c->setBounds (dynamic_cast<ChoiceMenu*> (c.get()) != nullptr ? place.withHeight (50).translated (0, 20) : place);
                controls.removeFromLeft (gap);
            }
        }

    private:
        PluginProcessor& processor;
        const int slot;
        std::unique_ptr<Picture> picture;
        std::unique_ptr<ChoiceBar> type;
        juce::TextButton sync { "Sync" };
        std::unique_ptr<juce::ButtonParameterAttachment> syncAttachment;
        std::vector<std::unique_ptr<juce::Component>> row;
    };
} // namespace

std::unique_ptr<ModulePanel> createGraphPanel (PluginProcessor& p, int slot)
{
    switch (p.modules()[slot].info().type)
    {
        case ModuleType::saturator: return std::make_unique<GraphPanel> (p, slot, std::make_unique<CurvePicture> (p, slot), kSaturatorControls, "Left: level in against level out, the dots are your voice. Right: what happens to a wave.");
        case ModuleType::air:       return std::make_unique<GraphPanel> (p, slot, std::make_unique<AirPicture> (p, slot), kAirControls, "Line: what is set. Filled: what is left of it while an \"s\" passes.");
        case ModuleType::delay:     return std::make_unique<GraphPanel> (p, slot, std::make_unique<EchoPicture> (p, slot), kDelayControls, "The word in gold, then its repeats. Upwards is left, downwards is right.");
        case ModuleType::doubler:   return std::make_unique<GraphPanel> (p, slot, std::make_unique<StagePicture> (p, slot), kDoublerControls, "Where the copies stand. Further back is later.");
        default: return nullptr;
    }
}

} // namespace bgvl::ui
