#include "ModulePanel.h"

#include "../Modules/DeEsser.h"
#include "../Modules/Reverb.h"
#include "../Modules/Tune.h"

namespace bgvl::ui
{
namespace
{
    struct ControlInfo { const char* param; const char* title; const char* help; };

    constexpr ControlInfo kCleanupControls[] = {
        { "low_cut",   "Low Cut",   "Removes rumble below this frequency." },
        { "threshold", "Threshold", "Room noise below this level is turned down between words." },
        { "range",     "Range",     "The most that pauses are turned down." },
        { "hold",      "Hold",      "How long it waits after a word before turning down." },
        { "release",   "Release",   "How gradually it turns down. Longer protects word endings." },
        { "breath",    "Breaths",   "Turns breaths down by up to this much. Consonants are left alone." },
    };
    constexpr ControlInfo kFetControls[] = {
        { "threshold", "Threshold", "Level where compression starts. Lower means more compression." },
        { "ratio",     "Ratio",     "How firmly peaks are held. 4:1 stays natural, 20:1 is a wall." },
        { "attack",    "Attack",    "Fast catches every consonant. Slow lets the front of each word through." },
        { "release",   "Release",   "How fast it lets go after a peak. Sustained notes let go more slowly on their own." },
        { "drive",     "Drive",     "Harmonic colour. Changes the tone, not the loudness." },
        { "detector_low_cut", "Detector Cut", "Stops low notes and plosives from triggering compression. The sound itself is not filtered." },
        { "makeup",    "Makeup",    "Brings the level back up after compression." },
    };
    constexpr ControlInfo kDeEsserControls[] = {
        { "freq",      "Frequency", "Where the harshness begins. Listen helps to find it." },
        { "threshold", "Threshold", "How much of the voice an \"s\" may take over before it is reduced. Works the same for quiet and loud singing." },
        { "range",     "Range",     "The most an \"s\" is turned down." },
        { "mode",      "Mode",      "Split turns down only the highs. Wide turns down the whole voice for a moment." },
    };

    constexpr ControlInfo kSmoothControls[] = {
        { "mode",      "Mode",      "Opto: lets go by itself, the longer it worked the slower. Clean: does exactly what Attack and Release say." },
        { "threshold", "Threshold", "Level where compression starts. Lower means more compression." },
        { "ratio",     "Ratio",     "How firmly it holds. 2:1 to 4:1 is hard to hear, and that is the idea." },
        { "attack",    "Attack",    "Clean mode only. How soon it reacts." },
        { "release",   "Release",   "Clean mode only. How soon it lets go." },
        { "mix",       "Mix",       "Compressed voice against the one that came in. Half and half keeps the punch." },
        { "makeup",    "Makeup",    "Brings the level back up after compression." },
    };

    /// Panel for every module that has a threshold.
    class DynamicsPanel final : public ModulePanel
    {
    public:
        DynamicsPanel (PluginProcessor& p, int slot, std::span<const ControlInfo> controls,
                       const juce::String& heardLabel, const juce::String& viewHelp, float lowestDb, float reductionSpanDb)
            : module (p.modules()[slot].module()),
              view (p.parameter (slot, module.indexOf ("threshold")), colour::forModule (p.modules()[slot].info().type),
                    heardLabel, lowestDb, 0.0f, reductionSpanDb),
              deEsser (p.modules().as<DeEsser> (slot))
        {
            meter.setTooltip ("How much is being taken away right now, in dB.");
            addAndMakeVisible (meter);
            const auto accent = colour::forModule (p.modules()[slot].info().type);
            view.setTooltip (viewHelp);
            addAndMakeVisible (view);

            for (const auto& c : controls)
            {
                auto& parameter = p.parameter (slot, module.indexOf (c.param));
                if (parameter.spec().kind == ParamSpec::Kind::choice)
                    row.push_back (std::make_unique<ChoiceBar> (parameter, c.title, accent, c.help));
                else
                    row.push_back (std::make_unique<Knob> (parameter, c.title, accent, c.help));
                addAndMakeVisible (*row.back());
            }

            if (deEsser != nullptr)
            {
                listen.setColour (juce::TextButton::buttonOnColourId, colour::warning);
                listen.setTooltip ("Hear only what the detector hears. Switches off when you leave this panel.");
                listen.setClickingTogglesState (true);
                listen.onClick = [this] { deEsser->listen = listen.getToggleState(); };
                addAndMakeVisible (listen);
            }
        }

        ~DynamicsPanel() override { if (deEsser != nullptr) deEsser->listen = false; }

        void push (const MeterTrack::Step& step) override { view.push (step); meter.push (step.reductionDb); }
        void update (double frameSeconds) override        { view.update (frameSeconds); meter.update (frameSeconds); }

        void resized() override
        {
            auto area = getLocalBounds();
            auto controls = area.removeFromBottom (122);
            area.removeFromBottom (14);
            meter.setBounds (area.removeFromRight (262).withSizeKeepingCentre (250, 168));
            area.removeFromRight (6);
            view.setBounds (area);

            // Knobs share the width; option buttons take what their labels need.
            const auto widthOf = [] (juce::Component& c) { return dynamic_cast<ChoiceBar*> (&c) != nullptr ? 176 : 92; };
            const int listenWidth = deEsser != nullptr ? 100 : 0;
            int total = listenWidth;
            for (auto& c : row) total += widthOf (*c);
            const int gap = std::max (0, (controls.getWidth() - total) / (int) (row.size() + (deEsser != nullptr ? 1 : 0)));
            controls.removeFromLeft (gap / 2);
            for (auto& c : row)
            {
                c->setBounds (controls.removeFromLeft (widthOf (*c)));
                controls.removeFromLeft (gap);
            }
            if (deEsser != nullptr)
                listen.setBounds (controls.removeFromLeft (listenWidth).withTrimmedTop (20).withSizeKeepingCentre (listenWidth, 30));
        }

    private:
        Module& module;
        DynamicsView view;
        NeedleMeter meter;
        DeEsser* deEsser;
        std::vector<std::unique_ptr<juce::Component>> row;
        juce::TextButton listen { "Listen" };
    };

    /// Laid out like a studio rack unit: big controls left, lit meter in the
    /// middle, ratio buttons right.
    class CompressorPanel final : public ModulePanel
    {
    public:
        CompressorPanel (PluginProcessor& p, int slot)
            : module (p.modules()[slot].module()),
              view (p.parameter (slot, module.indexOf ("threshold")), colour::forModule (ModuleType::fet), "Peak level", -60.0f, 0.0f, 18.0f),
              ratio (p.parameter (slot, module.indexOf ("ratio")), "RATIO", colour::gold, "How firmly peaks are held. 4:1 stays natural, 20:1 is a wall.", true)
        {
            view.setTooltip ("Grey: the voice. Colour: gain reduction. Drag the line to compress more or less.");
            meter.setTooltip ("How much is being taken away right now, in dB. 3 to 7 dB on loud words is a good start for a lead.");
            addAndMakeVisible (view);
            addAndMakeVisible (meter);
            addAndMakeVisible (ratio);
            for (const auto& c : kFetControls)
            {
                if (std::string_view (c.param) == "ratio") continue;
                knobs.push_back (std::make_unique<Knob> (p.parameter (slot, module.indexOf (c.param)), c.title, colour::gold, c.help, true));
                addAndMakeVisible (*knobs.back());
            }
        }

        void push (const MeterTrack::Step& step) override { view.push (step); meter.push (step.reductionDb); }
        void update (double frameSeconds) override        { view.update (frameSeconds); meter.update (frameSeconds); }

        void resized() override
        {
            auto area = getLocalBounds();
            view.setBounds (area.removeFromBottom (136));
            area.removeFromBottom (10);
            ratio.setBounds (area.removeFromRight (92).reduced (6, 12));
            auto rightKnobs = area.removeFromRight (124), leftKnobs = area.removeFromLeft (236);
            meter.setBounds (area.withSizeKeepingCentre (std::min (330, area.getWidth() - 16), 212));

            // Order in the list: threshold, attack, release, drive, detector, makeup.
            const int half = area.getHeight() / 2;
            auto upper = leftKnobs.removeFromTop (half);
            knobs[0]->setBounds (upper.removeFromLeft (118).reduced (3));
            knobs[1]->setBounds (upper.reduced (3));
            knobs[3]->setBounds (leftKnobs.removeFromLeft (118).reduced (3));
            knobs[2]->setBounds (leftKnobs.reduced (3));
            knobs[5]->setBounds (rightKnobs.removeFromTop (half).reduced (3));
            knobs[4]->setBounds (rightKnobs.reduced (3));
        }

    private:
        Module& module;
        DynamicsView view;
        NeedleMeter meter;
        ChoiceBar ratio;
        std::vector<std::unique_ptr<Knob>> knobs;
    };

    constexpr ControlInfo kReverbControls[] = {
        { "mix",       "Mix",       "How loud the space is. The voice itself never changes." },
        { "pre_delay", "Pre-Delay", "Silence between a word and its space. More keeps the voice in front." },
        { "decay",     "Decay",     "How long the space rings. Let it end before the next line starts." },
        { "size",      "Size",      "Small and tight, or wide and slow." },
        { "duck",      "Ducking",   "Turns the space down while you sing and lets it bloom in the pauses." },
        { "damping",   "Damping",   "Highs above this die away sooner. Lower is darker and softer." },
        { "low_cut",   "Low Cut",   "Keeps low end out of the space. This is what stops mud." },
        { "high_cut",  "High Cut",  "Keeps hiss and harsh highs out of the space." },
        { "width",     "Width",     "From a point in the middle to the whole stereo field." },
    };

    /// Draws the space over time: the word, the gap, the walls and the tail.
    /// Drag sideways for the decay, up and down for the mix.
    class SpaceView final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        SpaceView (PluginProcessor& p, int s) : processor (p), slot (s)
        {
            setTooltip ("The word, then its space. Drag sideways for the decay, up and down for the mix.");
            setMouseCursor (juce::MouseCursor::UpDownLeftRightResizeCursor);
        }

        void push (const MeterTrack::Step& step)
        {
            level = std::max (gainToDb (step.detector), level - 0.6f);
            ducked += 0.2f * (step.reductionDb - ducked);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            for (const auto i : { Reverb::decay, Reverb::mix }) param (i).beginChangeGesture();
            startDecay = param (Reverb::decay).getValue();
            startMix = param (Reverb::mix).getValue();
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            const auto set = [this] (Reverb::Param i, float v) { param (i).setNatural (param (i).spec().fromNormalised (v)); };
            set (Reverb::decay, startDecay + (float) e.getDistanceFromDragStartX() / 500.0f);
            set (Reverb::mix, startMix - (float) e.getDistanceFromDragStartY() / 250.0f);
        }
        void mouseUp (const juce::MouseEvent&) override { for (const auto i : { Reverb::decay, Reverb::mix }) param (i).endChangeGesture(); }

        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            g.setGradientFill ({ colour::background.brighter (0.10f), 0.0f, 0.0f, colour::background.darker (0.35f), 0.0f, area.getBottom(), false });
            g.fillRoundedRectangle (area, 6.0f);

            const auto value = [this] (Reverb::Param i) { return param (i).natural(); };
            const float decay = value (Reverb::decay), pre = 0.001f * value (Reverb::preDelay), mix = 0.01f * value (Reverb::mix);
            const float seconds = decay < 0.8f ? 1.0f : decay < 1.7f ? 2.0f : decay < 3.5f ? 4.0f : decay < 7.0f ? 8.0f : 12.0f;
            const auto plot = area.reduced (18.0f, 14.0f).withTrimmedBottom (14.0f);
            const auto x = [&] (float t) { return plot.getX() + 26.0f + (plot.getWidth() - 26.0f) * t / seconds; };
            const auto accent = colour::forModule (ModuleType::reverb);

            g.setFont (font (12.0f));
            for (int i = 0; i <= 4; ++i)
            {
                const float t = seconds * (float) i / 4.0f;
                g.setColour (colour::line.withAlpha (0.45f));
                g.drawVerticalLine (juce::roundToInt (x (t)), plot.getY(), plot.getBottom());
                g.setColour (colour::textDim);
                g.drawText (juce::String (t, seconds < 3.0f ? 2 : 1) + " s", juce::Rectangle<float> (60.0f, 14.0f).withCentre ({ std::min (x (t), plot.getRight() - 16.0f), plot.getBottom() + 11.0f }), juce::Justification::centred);
            }

            // Height is loudness in dB over 60 dB, so the tail falls in a straight line.
            const float top = plot.getHeight() * (mix <= 0.0f ? 0.0f : juce::jlimit (0.08f, 0.96f, 1.0f + 20.0f * std::log10 (mix) / 48.0f));
            const float brightness = juce::jlimit (0.0f, 1.0f, std::log (value (Reverb::damping) / 1000.0f) / std::log (16.0f));
            const auto tailColour = accent.interpolatedWith (juce::Colour (0xffffffff), 0.35f * brightness).withMultipliedAlpha (processor.modules()[slot].isOn() ? 1.0f : 0.3f);
            juce::Path tail;
            tail.startNewSubPath (x (pre), plot.getBottom());
            tail.lineTo (x (pre) + 2.0f, plot.getBottom() - top);
            tail.lineTo (x (std::min (seconds, pre + decay)), plot.getBottom());
            tail.closeSubPath();
            g.setGradientFill ({ tailColour.withMultipliedAlpha (0.65f), x (pre), plot.getY(), tailColour.withMultipliedAlpha (0.10f), x (pre + decay), plot.getBottom(), false });
            g.fillPath (tail);

            // Reflections get denser with time, taller where the space is loud.
            juce::Random random (3);
            const float size = 0.01f * value (Reverb::size);
            g.setColour (tailColour.withMultipliedAlpha (0.75f));
            for (float t = pre, gap = 0.012f + 0.05f * size; t < std::min (seconds, pre + decay); t += gap * (0.6f + 0.8f * random.nextFloat()) * seconds * 0.35f)
            {
                const float h = top * (1.0f - (t - pre) / decay) * (0.70f + 0.30f * random.nextFloat());
                g.fillRect (x (t), plot.getBottom() - h, 1.5f, h);
                gap = std::max (0.006f, gap * 0.95f);
            }

            // The word itself, moving with the voice.
            const float voice = juce::jlimit (0.0f, 1.0f, 1.0f + level / 48.0f);
            g.setColour (colour::gold.withAlpha (0.25f));
            g.fillRoundedRectangle (x (0.0f) - 22.0f, plot.getY(), 16.0f, plot.getHeight(), 3.0f);
            g.setColour (colour::gold);
            g.fillRoundedRectangle (x (0.0f) - 22.0f, plot.getBottom() - voice * plot.getHeight(), 16.0f, voice * plot.getHeight(), 3.0f);

            g.setFont (font (14.0f));
            g.setColour (colour::textDim);
            const auto note = param (Reverb::type).spec().choices[(std::size_t) value (Reverb::type)] + ", " + SlotParameter::describe (param (Reverb::decay).spec(), decay).toStdString()
                              + (ducked > 0.2f ? ", ducked by " + juce::String (ducked, 1).toStdString() + " dB" : "");
            g.drawText (note, plot.reduced (8.0f, 2.0f), juce::Justification::topRight);
            drawGlassEdge (g, area, 6.0f);
        }

    private:
        SlotParameter& param (Reverb::Param i) const { return processor.parameter (slot, i); }

        PluginProcessor& processor;
        const int slot;
        float level = kSilenceDb, ducked = 0.0f, startDecay = 0.0f, startMix = 0.0f;
    };

    class ReverbPanel final : public ModulePanel
    {
    public:
        ReverbPanel (PluginProcessor& p, int slot)
            : view (p, slot), type (p.parameter (slot, Reverb::type), "Space", colour::forModule (ModuleType::reverb), "Plate: smooth and dense, the classic for vocals. Room: short and real. Hall: big and slow.")
        {
            addAndMakeVisible (view);
            addAndMakeVisible (type);
            for (const auto& c : kReverbControls)
            {
                knobs.push_back (std::make_unique<Knob> (p.parameter (slot, p.modules()[slot].module().indexOf (c.param)), c.title, colour::forModule (ModuleType::reverb), c.help));
                addAndMakeVisible (*knobs.back());
            }
        }

        void push (const MeterTrack::Step& step) override { view.push (step); }
        void update (double) override                     { view.repaint(); }

        void resized() override
        {
            auto area = getLocalBounds();
            auto lower = area.removeFromBottom (108);
            area.removeFromBottom (4);
            auto upper = area.removeFromBottom (108);
            area.removeFromBottom (10);
            view.setBounds (area);

            type.setBounds (upper.removeFromLeft (210).withTrimmedBottom (24));
            const auto place = [this] (juce::Rectangle<int> row, std::size_t from, std::size_t to)
            {
                for (std::size_t i = from; i < to; ++i)
                    knobs[i]->setBounds (row.removeFromLeft (row.getWidth() / (int) (to - i)).withSizeKeepingCentre (96, row.getHeight()));
            };
            place (upper, 0, 5);
            lower.removeFromLeft (210);
            place (lower.withTrimmedRight (lower.getWidth() / 5), 5, 9);
        }

    private:
        SpaceView view;
        ChoiceBar type;
        std::vector<std::unique_ptr<Knob>> knobs;
    };

    constexpr ControlInfo kTuneControls[] = {
        { "speed",     "Retune Speed", "How fast a note is pulled into place. Instant is the hard robotic sound, 50 ms and more is natural." },
        { "flex",      "Flex",         "Leaves slides and bends alone and only catches what is already close to a note." },
        { "humanize",  "Humanize",     "Holds long notes more loosely, so that they keep their vibrato." },
        { "transpose", "Transpose",    "Moves the whole voice up or down. 12 is an octave." },
        { "formant",   "Formant",      "Deeper or smaller voice without changing the notes." },
        { "mix",       "Mix",          "Tuned voice against the voice as it was sung. In between they sound like two takes." },
    };

    /// The melody of the last seconds: as sung, and as it comes out.
    class MelodyView final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        MelodyView (PluginProcessor& p, int s) : processor (p), slot (s), tune (*p.modules().as<Tune> (s))
        {
            setTooltip ("Pale: the note you sing. Green: the note that comes out. Bright rows are the notes of your key.");
        }

        void update (double frameSeconds)
        {
            const int keyNote = juce::roundToInt (value (Tune::key)), scaleIndex = juce::roundToInt (value (Tune::scale));
            const bool newRows = keyNote != shownKey || scaleIndex != shownScale;
            shownKey = keyNote;
            shownScale = scaleIndex;

            for (waited += frameSeconds; waited >= kMomentSeconds; waited -= kMomentSeconds)
            {
                const Moment moment { tune.heardNote, processor.modules()[slot].isOn() ? tune.sungNote.load() : tune.heardNote.load() };
                newest = (newest + 1) % kMoments;
                history[newest] = moment;
                still = moment.heard > 0.0f ? 0 : std::min (still + 1, kMoments + 1);
                if (moment.heard > 0.0f)
                {
                    if (middle == 0.0f) middle = moment.heard;
                    const float outside = moment.heard - middle; // Follow the voice only when it leaves the middle of the picture.
                    if (std::abs (outside) > 4.0f) middle += 0.12f * (outside - std::copysign (4.0f, outside));
                }
            }
            if (newRows || still <= kMoments) repaint(); // An empty picture need not scroll.
        }

        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            juce::Path outline;
            outline.addRoundedRectangle (area, 6.0f);
            const juce::Graphics::ScopedSaveState saved (g);
            g.reduceClipRegion (outline);
            g.setGradientFill ({ colour::background.brighter (0.06f), 0.0f, 0.0f, colour::background.darker (0.35f), 0.0f, area.getBottom(), false });
            g.fillRect (area);

            const auto accent = colour::forModule (ModuleType::tune);
            const float centre = middle > 0.0f ? middle : 60.0f, row = area.getHeight() / kRows;
            const auto y = [&] (float note) { return area.getCentreY() - (note - centre) * row; };
            constexpr float keys = 46.0f, readout = 118.0f;
            const auto plot = area.withTrimmedLeft (keys).withTrimmedRight (readout);

            // The notes, as on a piano roll. Rows outside the key stay dark.
            for (int n = juce::roundToInt (centre) - 9; n <= juce::roundToInt (centre) + 9; ++n)
            {
                const bool allowed = Tune::isAllowed (n, shownKey, shownScale), root = (n - shownKey) % 12 == 0 && shownScale > 0;
                const auto lane = juce::Rectangle<float> (area.getX(), y ((float) n) - 0.5f * row, area.getWidth(), row).reduced (0.0f, 0.7f);
                if (allowed)
                {
                    g.setColour (juce::Colours::white.withAlpha (root ? 0.085f : 0.045f));
                    g.fillRect (lane.withRight (plot.getRight()));
                }
                const bool black = noteName ((float) n).endsWithChar ('#');
                g.setColour (black ? juce::Colour (0xff1c1a1f) : juce::Colour (0xffcfc9bd).withMultipliedAlpha (allowed ? 1.0f : 0.35f));
                g.fillRect (lane.withWidth (black ? 28.0f : 38.0f));
                g.setColour (black ? colour::text.withAlpha (allowed ? 0.9f : 0.3f) : juce::Colour (0xff1c1a1f));
                g.setFont (font (std::min (12.0f, row + 1.0f), allowed));
                g.drawText (noteName ((float) n), lane.withTrimmedLeft (5.0f).withWidth (24.0f), juce::Justification::centredLeft);
            }

            const auto draw = [&] (float Moment::* which, juce::Colour c, float thickness)
            {
                juce::Path line;
                float last = 0.0f;
                for (std::size_t i = 0; i < kMoments; ++i)
                {
                    const float note = history[(newest + 1 + i) % kMoments].*which;
                    const juce::Point<float> at (plot.getX() + plot.getWidth() * (float) i / (float) (kMoments - 1), y (note));
                    if (note > 0.0f) { if (last > 0.0f && std::abs (note - last) < 4.0f) line.lineTo (at); else line.startNewSubPath (at); }
                    last = note;
                }
                g.setColour (c);
                g.strokePath (line, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            };
            {
                const juce::Graphics::ScopedSaveState inPlot (g);
                g.reduceClipRegion (plot.toNearestInt());
                draw (&Moment::sung, accent.withAlpha (0.22f), 9.0f);
                draw (&Moment::sung, accent, 3.2f);
                draw (&Moment::heard, colour::text.withAlpha (0.75f), 1.5f);
            }

            // The note of this moment in large.
            auto side = area.withLeft (plot.getRight());
            g.setColour (colour::background.withAlpha (0.55f));
            g.fillRect (side);
            const auto& now = history[newest];
            const bool singing = now.heard > 0.0f;
            side = side.withSizeKeepingCentre (side.getWidth(), 104.0f);
            g.setColour (singing ? accent : colour::textDim.withAlpha (0.4f));
            g.setFont (font (58.0f, true));
            g.drawText (singing ? noteName (now.sung) : juce::String ("-"), side.removeFromTop (62.0f), juce::Justification::centred);
            g.setFont (font (14.0f));
            g.setColour (colour::textDim);
            g.drawText (singing ? "sung " + noteName (now.heard) + " " + centsOff (now.heard) : juce::String ("Sing"), side.removeFromTop (20.0f), juce::Justification::centred);
            g.drawText (shownScale == 0 ? juce::String ("no key set") : juce::String (param (Tune::key).spec().choices[(std::size_t) shownKey]) + " " + juce::String (param (Tune::scale).spec().choices[(std::size_t) shownScale]),
                        side.removeFromTop (20.0f), juce::Justification::centred);
            drawGlassEdge (g, area, 6.0f);
        }

    private:
        static juce::String centsOff (float note)
        {
            const int cents = juce::roundToInt (100.0f * (note - std::round (note)));
            return (cents > 0 ? "+" : "") + juce::String (cents) + " ct";
        }
        SlotParameter& param (Tune::Param i) const { return processor.parameter (slot, i); }
        float value (Tune::Param i) const { return param (i).natural(); }

        struct Moment { float heard = 0.0f, sung = 0.0f; };
        static constexpr std::size_t kMoments = 300;
        static constexpr double kMomentSeconds = 1.0 / 60.0;
        static constexpr float kRows = 15.0f;

        PluginProcessor& processor;
        const int slot;
        Tune& tune;
        std::array<Moment, kMoments> history {};
        std::size_t newest = 0, still = kMoments + 1;
        int shownKey = 0, shownScale = 0;
        float middle = 0.0f;
        double waited = 0.0;
    };

    class TunePanel final : public ModulePanel
    {
    public:
        TunePanel (PluginProcessor& p, int slot)
            : view (p, slot), key (p.parameter (slot, Tune::key), "Key", "The key of the song. Look for it in the name of the beat, or ask who made it."),
              scale (p.parameter (slot, Tune::scale), "Scale", "Chromatic only fixes the nearest note. With the right key and scale, wrong notes are fixed too.")
        {
            addAndMakeVisible (view);
            addAndMakeVisible (key);
            addAndMakeVisible (scale);
            for (const auto& c : kTuneControls)
            {
                knobs.push_back (std::make_unique<Knob> (p.parameter (slot, p.modules()[slot].module().indexOf (c.param)), c.title, colour::forModule (ModuleType::tune), c.help));
                addAndMakeVisible (*knobs.back());
            }
        }

        void update (double frameSeconds) override { view.update (frameSeconds); }

        void resized() override
        {
            auto area = getLocalBounds();
            auto row = area.removeFromBottom (122);
            area.removeFromBottom (12);
            view.setBounds (area);
            auto menus = row.removeFromLeft (176).withTrimmedBottom (6);
            key.setBounds (menus.removeFromTop (menus.getHeight() / 2).reduced (0, 2));
            scale.setBounds (menus.reduced (0, 2));
            row.removeFromLeft (14);
            for (std::size_t i = 0; i < knobs.size(); ++i)
                knobs[i]->setBounds (row.removeFromLeft (row.getWidth() / (int) (knobs.size() - i)).withSizeKeepingCentre (100, row.getHeight()));
        }

    private:
        MelodyView view;
        ChoiceMenu key, scale;
        std::vector<std::unique_ptr<Knob>> knobs;
    };

    /// Another maker's plugin. Its own window does the work.
    class HostedPanel final : public ModulePanel
    {
    public:
        HostedPanel (PluginProcessor& p, int s) : processor (p), slot (s)
        {
            open.setColour (juce::TextButton::buttonOnColourId, colour::gold);
            open.setToggleState (true, juce::dontSendNotification);
            open.onClick = [this] { if (onOpenWindow) onOpenWindow(); };
            addAndMakeVisible (open);
        }

        void update (double) override
        {
            const bool ready = processor.hosted (slot) != nullptr;
            if (open.isVisible() != ready) { open.setVisible (ready); repaint(); }
        }

        void resized() override { open.setBounds (getLocalBounds().withSizeKeepingCentre (230, 44).translated (0, 34)); }

        void paint (juce::Graphics& g) override
        {
            auto area = getLocalBounds();
            g.setColour (colour::text);
            g.setFont (font (32.0f, true));
            g.drawFittedText (processor.hostedName (slot), area.removeFromTop (area.getHeight() / 2 - 24).removeFromBottom (44), juce::Justification::centred, 1, 0.7f);
            const auto problem = processor.hostedProblem (slot);
            g.setFont (font (16.0f));
            g.setColour (problem.isEmpty() ? colour::textDim : colour::warning);
            g.drawFittedText (problem.isEmpty() ? juce::String ("Your own plugin, running inside the chain. Its settings are saved with the project.") : problem,
                              area.removeFromTop (24).reduced (60, 0), juce::Justification::centred, 2);
        }

    private:
        PluginProcessor& processor;
        const int slot;
        juce::TextButton open { "Open its window" };
    };
} // namespace

std::unique_ptr<ModulePanel> ModulePanel::create (PluginProcessor& p, int slot)
{
    switch (p.modules()[slot].info().type)
    {
        case ModuleType::eq: return createEqPanel (p, slot);
        case ModuleType::cleanup:
            return std::make_unique<DynamicsPanel> (p, slot, kCleanupControls, "Voice level",
                "Grey: the voice. Colour: how much is taken away. Drag the line so that it sits below the quietest word.", -80.0f, 24.0f);
        case ModuleType::fet:    return std::make_unique<CompressorPanel> (p, slot);
        case ModuleType::reverb: return std::make_unique<ReverbPanel> (p, slot);
        case ModuleType::tune:   return std::make_unique<TunePanel> (p, slot);
        case ModuleType::hosted: return std::make_unique<HostedPanel> (p, slot);
        case ModuleType::deEsser:
            return std::make_unique<DynamicsPanel> (p, slot, kDeEsserControls, "How much of the voice is \"s\"",
                "Grey rises when an \"s\" takes over. Drag the line so that only the harsh ones cross it.", -36.0f, 18.0f);
        case ModuleType::smooth:
            return std::make_unique<DynamicsPanel> (p, slot, kSmoothControls, "Average level",
                "Grey: the voice. Colour: gain reduction. Drag the line to compress more or less.", -60.0f, 18.0f);
        case ModuleType::saturator:
        case ModuleType::air:
        case ModuleType::delay:
        case ModuleType::doubler: return createGraphPanel (p, slot);
        case ModuleType::lane:
        case ModuleType::input:
        case ModuleType::output: break;
    }
    return nullptr;
}

} // namespace bgvl::ui
