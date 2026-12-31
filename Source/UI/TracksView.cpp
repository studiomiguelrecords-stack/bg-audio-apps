#include "TracksView.h"

namespace bgvl::ui
{
namespace
{
    constexpr int kEasyHeight = 184, kGap = 6, kAllWidth = 134, kBar = 20, kBarGap = 2;
    using T = TrackStrip;
    using G = GlobalFx;
    using Mode = PluginProcessor::EasyMode;

    juce::String utf8 (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }
    juce::Colour colourOf (ModuleType t) { return colour::forModule (t); }

    /// "-21.0" instead of "-21.0 dB". A strip is too narrow for the unit; the help text names it.
    void hideUnit (juce::Slider& slider, const ParamSpec& spec)
    {
        slider.textFromValueFunction = [&spec] (double v)
        {
            const auto text = SlotParameter::describe (spec, (float) v);
            return spec.unit == "%" ? text : text.upToFirstOccurrenceOf (" ", false, false);
        };
        slider.updateText();
    }
}

// --------------------------------------------------------------- One track

class TracksView::Strip final : public juce::Component
{
public:
    Strip (PluginProcessor& p, int number)
        : processor (p), track (number),
          role (p.trackParameter (number, T::role), {}, "What this track sings. Easy Mix uses it for the balance, the place and the effects."),
          faderAttachment (p.trackParameter (number, T::input), fader),
          inputValue (p.trackParameter (number, T::input), "Input", colour::gold, "Input volume of this track in dB, before all effects. Click the number to type."),
          muteAttachment (p.trackParameter (number, T::mute), mute),
          soloAttachment (p.trackParameter (number, T::solo), solo),
          styleAttachment (p.trackParameter (number, T::style), style), beatAttachment (p.trackParameter (number, T::beat), beat)
    {
        auto& input = p.trackParameter (number, T::input);
        fader.setSliderStyle (juce::Slider::LinearVertical);
        fader.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        fader.setColour (juce::Slider::trackColourId, colour::gold.withAlpha (0.75f));
        fader.setColour (juce::Slider::backgroundColourId, colour::background);
        fader.setColour (juce::Slider::thumbColourId, colour::text);
        fader.setDoubleClickReturnValue (true, 0.0);
        fader.setTitle (input.getName (64));
        fader.setTooltip ("Input volume of this track in dB, before all effects. Aim the loudest words at the marked zone.");
        hideUnit (inputValue, input.spec());

        level.setTarget (-14.0f, -6.0f);
        level.setTooltip ("Level after the input volume. Click to clear the peak.");

        const auto button = [] (juce::TextButton& b, juce::Colour on, const juce::String& title, const juce::String& help)
        {
            b.setClickingTogglesState (true);
            b.setColour (juce::TextButton::buttonOnColourId, on);
            b.setTitle (title);
            b.setTooltip (help);
        };
        button (mute, colour::signature, p.trackParameter (number, T::mute).getName (64), "Mute this track.");
        button (solo, colour::gold, p.trackParameter (number, T::solo).getName (64), "Hear only this track.");
        button (style, colour::textDim, p.trackParameter (number, T::style).getName (64),
                "On: the track goes through the chain of the chosen style. Meant for the lead, because tuning only works on one voice at a time. Off: it uses only the effects of this strip.");

        button (beat, juce::Colour (0xff56c8ff), p.trackParameter (number, T::beat).getName (64),
                "On: this is the beat, not a voice. It passes around all effects and only makes room for the lead.");

        const auto bar = [&] (T::Param which, const char* name, juce::Colour c, const char* help)
        {
            addAndMakeVisible (*bars.emplace_back (std::make_unique<ValueBar> (p.trackParameter (number, which), name, c, help)));
            hideUnit (*bars.back(), p.trackParameter (number, which).spec());
            if (which == T::body || which == T::presence || which == T::air || which == T::pan) bars.back()->getProperties().set ("centred", true);
        };
        const auto eq = colourOf (ModuleType::eq), space = colourOf (ModuleType::reverb);
        bar (T::lowCut,   "Low Cut", eq, "Takes away rumble below this frequency, in Hz.");
        bar (T::body,     "Body", eq, "Warmth and mud, around 280 Hz, in dB.");
        bar (T::presence, "Presence", eq, "Clearness of the words, around 3.5 kHz, in dB.");
        bar (T::air,      "Air", eq, "Shine above 10 kHz, in dB.");
        bar (T::comp,     "Comp", colourOf (ModuleType::smooth), "Brings quiet and loud words closer together.");
        bar (T::deEss,    "De-Ess", colourOf (ModuleType::deEsser), "Softens sharp s sounds.");
        bar (T::drive,    "Drive", colourOf (ModuleType::saturator), "Adds warmth, then dirt.");
        bar (T::reverb,   "Reverb", space, "How much of this track goes to the shared reverb, in dB.");
        bar (T::delay,    "Delay", space, "How much of this track goes to the shared delay, in dB.");
        bar (T::width,    "Width", space, "How much of this track goes to the shared doubler, in dB.");
        bar (T::pan,      "Pan", colour::text, "Left or right.");
        bar (T::level,    "Level", colour::gold, "Loudness in the mix in dB, after the effects.");

        main.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        main.setTitle ("Track " + juce::String (number + 1) + " Main");
        main.setTooltip ("On: a main voice. It leads the mix and goes through the chain of the chosen style. Off: it stands behind the main voices. Several can be on, as long as they do not sing at the same time.");
        main.onClick = [this] { processor.setMain (track, ! processor.isMain (track)); main.setToggleState (processor.isMain (track), juce::dontSendNotification); };

        for (juce::Component* c : std::initializer_list<juce::Component*> { &main, &role, &fader, &inputValue, &level, &mute, &solo, &style, &beat }) addAndMakeVisible (c);
    }

    void refresh (double frameSeconds)
    {
        level.update (processor.tracks().strip (track).meter, processor.getChannelCountOfBus (true, track), frameSeconds);
        main.setToggleState (processor.isMain (track), juce::dontSendNotification);
        const int now = ! processor.isTrackConnected (track) ? 0 : processor.wasTrackHeard (track) ? 2 : 1;
        if (now == state) return;
        state = now;
        setAlpha (state == 2 || track == 0 || source.isNotEmpty() ? 1.0f : 0.55f);
        setTooltipText();
        repaint();
    }

    /// The name of the track in the song, or nothing.
    void setSourceName (const juce::String& name)
    {
        if (name == source) return;
        source = name;
        setAlpha (state == 2 || track == 0 || source.isNotEmpty() ? 1.0f : 0.55f);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        drawFaceplate (g, area, 6.0f, colour::text);
        const auto lamp = juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ 13.0f, 13.5f });
        g.setColour (state == 2 ? colour::gold : colour::background);
        g.fillEllipse (lamp);
        g.setColour (state == 2 ? colour::text : colour::textDim);
        g.setFont (font (14.0f, true));
        g.drawText (source.isNotEmpty() ? source : "Track " + juce::String (track + 1), getLocalBounds().removeFromTop (27).withTrimmedLeft (22).withTrimmedRight (4), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (6, 0).withTrimmedBottom (6);
        area.removeFromTop (27);
        role.setBounds (area.removeFromTop (23));
        area.removeFromTop (4);
        auto last = area.removeFromBottom (22);
        beat.setBounds (last.removeFromRight (40));
        style.setBounds (last.withTrimmedRight (3));
        area.removeFromBottom (4);
        for (std::size_t i = bars.size(); i-- > 0;)
        {
            bars[i]->setBounds (area.removeFromBottom (kBar));
            area.removeFromBottom (kBarGap);
        }
        area.removeFromBottom (4);
        auto buttons = area.removeFromBottom (22);
        main.setBounds (buttons.removeFromLeft (43).withTrimmedRight (3));
        mute.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).withTrimmedRight (1));
        solo.setBounds (buttons.withTrimmedLeft (1));
        area.removeFromBottom (4);
        inputValue.setBounds (area.removeFromBottom (kBar));
        area.removeFromBottom (2);
        level.setBounds (area.removeFromRight (60));
        fader.setBounds (area);
    }

private:
    void setTooltipText()
    {
        setHelpText (state == 0 ? "Switched off in the host" : state == 1 ? "Nothing has arrived yet" : "In use");
    }

    PluginProcessor& processor;
    const int track;
    int state = -1; ///< 0 switched off by the host, 1 silent so far, 2 in use.
    ChoiceMenu role;
    juce::Slider fader;
    juce::SliderParameterAttachment faderAttachment;
    ValueBar inputValue;
    LevelView level;
    juce::String source;
    juce::TextButton main { "Main" }, mute { "M" }, solo { "S" }, style { "Style" }, beat { "Beat" };
    juce::ButtonParameterAttachment muteAttachment, soloAttachment, styleAttachment, beatAttachment;
    std::vector<std::unique_ptr<ValueBar>> bars;
};

// -------------------------------------------------------------- All tracks

class TracksView::AllTracks final : public juce::Component
{
public:
    explicit AllTracks (PluginProcessor& p) : onAttachment (p.globalParameter (G::on), on)
    {
        on.setClickingTogglesState (true);
        on.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        on.setTitle (p.globalParameter (G::on).getName (64));
        on.setTooltip ("Switches the effects of all tracks on or off together. The input volumes and the balance stay.");
        addAndMakeVisible (on);
        const auto bar = [&] (G::Param which, const char* name, juce::Colour c, const char* help)
        {
            addAndMakeVisible (*rows.emplace_back (std::make_unique<ValueBar> (p.globalParameter (which), name, c, help)));
        };
        const auto menu = [&] (G::Param which, const char* help) { addAndMakeVisible (*rows.emplace_back (std::make_unique<ChoiceMenu> (p.globalParameter (which), juce::String(), help))); };
        const auto space = colourOf (ModuleType::reverb);
        bar (G::eq,     "EQ", colourOf (ModuleType::eq), "More or less of what the EQ does on every track. 100 % is as set.");
        bar (G::comp,   "Comp", colourOf (ModuleType::smooth), "More or less compression on every track. 100 % is as set.");
        bar (G::deEss,  "De-Ess", colourOf (ModuleType::deEsser), "More or less de-essing on every track. 100 % is as set.");
        bar (G::drive,  "Drive", colourOf (ModuleType::saturator), "More or less drive on every track. 100 % is as set.");
        bar (G::reverb, "Reverb", space, "Loudness of the reverb that all tracks share.");
        bar (G::delay,  "Delay", space, "Loudness of the delay that all tracks share.");
        bar (G::width,  "Width", space, "Loudness of the doubler that all tracks share.");
        menu (G::reverbType, "The kind of room.");
        bar (G::reverbDecay, "Decay", space, "How long the reverb rings.");
        menu (G::delayNote, "Time between the echoes, in the tempo of the song.");
        bar (G::delayRepeats, "Repeats", space, "How many echoes follow the first one.");
        bar (G::duck, "Backs", colourOf (ModuleType::smooth), "How far the lead pushes everyone else and the shared effects down while it sings.");
        bar (G::beatDuck, "Beat", colourOf (ModuleType::smooth), "Side-chain on the beat: how far the lead pushes it down while it sings.");
    }

    void paint (juce::Graphics& g) override
    {
        drawFaceplate (g, getLocalBounds().toFloat(), 6.0f, colour::gold);
        g.setColour (colour::text);
        g.setFont (font (14.0f, true));
        g.drawText ("ALL TRACKS", getLocalBounds().removeFromTop (27), juce::Justification::centred);
        for (const auto& [y, name] : headings)
        {
            g.setColour (colour::textDim);
            g.setFont (font (12.5f, true));
            g.drawText (name, 8, y, getWidth() - 16, 17, juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (8, 0);
        area.removeFromTop (27);
        on.setBounds (area.removeFromTop (24));
        headings.clear();
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            if (const char* const name = i == 0 ? "FX AMOUNT" : i == 4 ? "FX GAIN" : i == 7 ? "REVERB" : i == 9 ? "DELAY" : i == 11 ? "SIDE-CHAIN" : nullptr)
            {
                area.removeFromTop (4);
                headings.emplace_back (area.removeFromTop (18).getY(), name);
            }
            rows[i]->setBounds (area.removeFromTop (21));
            area.removeFromTop (3);
        }
    }

private:
    juce::TextButton on { "FX on" };
    juce::ButtonParameterAttachment onAttachment;
    std::vector<std::unique_ptr<juce::Component>> rows;
    std::vector<std::pair<int, juce::String>> headings;
};

// ---------------------------------------------------------------- Easy Mix

class TracksView::EasyPanel final : public juce::Component
{
public:
    explicit EasyPanel (PluginProcessor& p) : processor (p)
    {
        const char* const modeNames[] { "Auto", "Presets", "Advanced" };
        const char* const help[] { "Listens to the song, finds out who sings what and mixes it.", "Pick a finished mix, or a preset for each part of it.", "Set every value that the mix is made from." };
        for (int i = 0; i < 3; ++i)
        {
            auto* const b = modes.add (new juce::TextButton (modeNames[i]));
            b->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 2 ? juce::Button::ConnectedOnRight : 0));
            b->setColour (juce::TextButton::buttonOnColourId, colour::gold);
            b->setTooltip (help[i]);
            b->onClick = [this, i] { auto now = processor.easyMix(); now.mode = i; processor.setEasyMix (now); show(); };
            addAndMakeVisible (b);
        }

        listen.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        listen.setTooltip ("Press it and play the loudest part of the song. Then every track gets its input volume, its place and its effects.");
        listen.onClick = [this] { if (processor.tracks().isListening()) finish(); else start(); };
        undo.setTooltip ("Puts all tracks back to how they were before Easy Mix.");
        undo.onClick = [this] { processor.undoEasyMix(); say ("Everything is back as it was."); show(); };
        again.setTooltip ("Mixes once more from what was heard. For after you changed a role or the style.");
        again.onClick = [this] { applyIn = 0.0; processor.applyEasyMix(); say ("Mixed again."); };
        chains.setTooltip ("The plugins that are already on your tracks, their settings, and what Easy Mix leaves out because of them.");
        chains.onClick = [this] { onChains(); };
        addAndMakeVisible (chains);
        addAndMakeVisible (listen);
        addAndMakeVisible (again);
        addAndMakeVisible (undo);

        for (std::size_t i = 0; i < easymix::mixes().size(); ++i)
        {
            const auto& mix = easymix::mixes()[i];
            auto* const b = tiles.add (new juce::TextButton (mix.name));
            b->setColour (juce::TextButton::buttonOnColourId, colour::gold);
            b->setTooltip (mix.help);
            b->onClick = [this, i]
            {
                const auto& m = easymix::mixes()[i];
                auto now = processor.easyMix();
                now.mix = (int) i; now.gain = m.gain; now.fx = m.fx; now.level = m.level;
                easymix::applyGain (now.inputs, m.gain);
                easymix::applyFx (now.inputs, m.fx);
                easymix::applyLevel (now.inputs, m.level);
                use (now, juce::String (m.name));
            };
            addChildComponent (b);
        }

        const auto menu = [this] (juce::ComboBox& box, const std::vector<easymix::Group>& groups, const char* title, const char* help2, auto store)
        {
            int id = 0;
            for (const auto& g : groups) box.addItem (g.name, ++id);
            box.setTitle (title);
            box.setTooltip (help2);
            box.setTextWhenNothingSelected ("Custom");
            box.onChange = [this, &box, &groups, store]
            {
                const int chosen = box.getSelectedId() - 1;
                if (chosen < 0) return;
                auto now = processor.easyMix();
                store (now, chosen);
                now.mix = -1;
                for (std::size_t i = 0; i < easymix::mixes().size(); ++i)
                    if (const auto& m = easymix::mixes()[i]; m.gain == now.gain && m.fx == now.fx && m.level == now.level) now.mix = (int) i;
                use (now, juce::String (groups[(std::size_t) chosen].name));
            };
            addChildComponent (box);
        };
        using Easy = PluginProcessor::EasyMix;
        menu (gain, easymix::gainPresets(), "Gain staging preset", "How loud everyone is compared with the lead, and how wide.", [] (Easy& e, int i) { e.gain = i; easymix::applyGain (e.inputs, i); });
        menu (fx, easymix::fxPresets(), "FX preset", "The sound: EQ, compression, de-essing and drive.", [] (Easy& e, int i) { e.fx = i; easymix::applyFx (e.inputs, i); });
        menu (fxGain, easymix::levelPresets(), "FX gain preset", "How much reverb, delay and width.", [] (Easy& e, int i) { e.level = i; easymix::applyLevel (e.inputs, i); });

        const char* const about[easymix::numInputs] {
            "Level that the loud words of every track are brought to by its input volume.", "Doubles compared with the lead.", "Harmonies compared with the lead.",
            "Ad-libs compared with the lead.", "Choir compared with the lead.", "How far the backing vocals go to the sides.",
            "Takes away rumble below this frequency. Backing vocals get a higher one.", "Warmth, for all tracks beside the style.", "Clearness of the words.", "Shine.",
            "How far a track that sounds muddy, dull or sharp is brought towards an ordinary voice.", "How much of the bottom backing vocals lose, to make room for the lead.",
            "Compression.", "Softens sharp s sounds.", "Warmth, then dirt.", "Reverb.", "Delay.", "Width from the doubler." };
        for (int i = 0; i < easymix::numInputs; ++i)
        {
            const auto& spec = easymix::inputSpecs()[(std::size_t) i];
            auto* const s = values.add (new InputBar (spec, i < easymix::lowCut ? colour::gold : i < easymix::reverb ? colourOf (ModuleType::eq) : colourOf (ModuleType::reverb), about[i]));
            s->onValueChange = [this, i, s]
            {
                auto now = processor.easyMix();
                const auto v = easymix::inputSpecs()[(std::size_t) i].clamp ((float) s->getValue());
                if (now.inputs[(std::size_t) i] == v) return;
                now.inputs[(std::size_t) i] = v;
                now.mix = -1;
                (i < easymix::lowCut ? now.gain : i < easymix::reverb ? now.fx : now.level) = -1;
                processor.setEasyMix (now);
                applyIn = 0.2; // Once the hand rests: every change plays a test voice through the chain.
            };
            addChildComponent (s);
        }
        show();
    }

    void refresh (double frameSeconds)
    {
        if (processor.tracks().isListening())
        {
            processor.watchReductions();
            // The song has stopped when nothing more is heard.
            const int moments = processor.tracks().momentsHeard();
            still = moments != lastMoments ? 0.0 : still + frameSeconds;
            lastMoments = moments;
            const double seconds = moments * kMomentSeconds;
            if (seconds >= 3.0 && still > 1.5) { finish(); return; }
            say (seconds < 0.1 ? juce::String ("Press play in your DAW, best at the loudest part.")
                               : "Listening: " + juce::String (juce::roundToInt (seconds)) + " s" + (seconds < 10.0 ? ". Ten seconds or more are best." : ". Press Mix now, or stop the song."));
        }
        if (applyIn > 0.0 && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown() && (applyIn -= frameSeconds) <= 0.0)
        {
            processor.applyEasyMix();
            say (withHint ("Your own mix is set."));
        }
        const bool hears = processor.tracks().isListening();
        listen.setToggleState (hears, juce::dontSendNotification);
        listen.setButtonText (hears ? "Mix now" : "Listen");
        again.setEnabled (! hears && knowsLevels());
        undo.setEnabled (processor.canUndoEasyMix());
        for (auto* b : { &again, &undo }) b->setAlpha (b->isEnabled() ? 1.0f : 0.4f);
        if ((sinceCheck += frameSeconds) > 0.25) { sinceCheck = 0.0; show(); }
    }

    void paint (juce::Graphics& g) override
    {
        drawFaceplate (g, getLocalBounds().toFloat(), 6.0f, colour::gold);
        g.setColour (colour::gold);
        g.setFont (font (18.0f, true));
        g.drawText ("EASY MIX", 16, 8, 100, 30, juce::Justification::centredLeft);
        g.setColour (colour::text);
        g.setFont (font (14.0f));
        g.drawFittedText (message, statusArea, juce::Justification::centredLeft, 2);

        const auto heading = [&] (const juce::String& text, juce::Rectangle<int> area)
        {
            g.setColour (colour::textDim);
            g.setFont (font (12.5f, true));
            g.drawText (text, area, juce::Justification::centredLeft);
        };
        const auto above = [] (const juce::Component& c) { return c.getBounds().translated (0, -20).withHeight (20); };
        if (shownMode == (int) Mode::automatic)
        {
            auto area = getLocalBounds().reduced (16, 0).withTrimmedTop (48).withTrimmedBottom (10);
            const auto now = processor.easyMix();
            const bool known = std::any_of (now.readings.begin(), now.readings.end(), [] (const auto& r) { return r.heard; });
            if (! known)
            {
                g.setColour (colour::textDim);
                g.setFont (font (15.0f));
                g.drawFittedText ("1.  Press Choose tracks above. Pick the vocals of this song, and which of them are main voices.\n"
                                  "2.  Press Listen and play the loudest part of the song.\n"
                                  "3.  Press Mix now. Input volumes, balance, places and effects are set for you. Anything can be changed afterwards.", area, juce::Justification::centredLeft, 4);
                return;
            }
            heading ("WHAT WAS HEARD", area.removeFromTop (18));
            const int width = area.getWidth() / kTracks;
            for (int t = 0; t < kTracks; ++t)
            {
                const auto& r = now.readings[(std::size_t) t];
                auto cell = area.removeFromLeft (width).withTrimmedRight (6).withTrimmedBottom (4).withTrimmedTop (4);
                g.setColour (colour::background.withAlpha (0.6f));
                g.fillRoundedRectangle (cell.toFloat(), 5.0f);
                cell = cell.reduced (8, 5);
                g.setColour (r.heard ? colour::text : colour::textDim.withAlpha (0.5f));
                g.setFont (font (14.0f, true));
                const auto line = cell.getHeight() / 4;
                g.drawText (names[(std::size_t) t].isNotEmpty() ? names[(std::size_t) t] : "Track " + juce::String (t + 1), cell.removeFromTop (line), juce::Justification::centredLeft);
                g.setFont (font (13.0f));
                if (! r.heard) { g.drawText ("silent", cell.removeFromTop (line), juce::Justification::centredLeft); continue; }
                const auto& p = processor.trackParameter (t, T::role);
                g.setColour (colour::gold);
                g.drawText (p.getCurrentValueAsText(), cell.removeFromTop (line), juce::Justification::centredLeft);
                g.setColour (colour::textDim);
                g.drawText ("came at " + juce::String (juce::roundToInt (r.peak)) + " dB", cell.removeFromTop (line), juce::Justification::centredLeft);
                const auto effects = processor.chainOf (t).plugins.size();
                g.drawText (juce::String (juce::roundToInt (r.seconds)) + " s sung" + (effects > 0 ? ", " + juce::String ((int) effects) + " FX" : juce::String()), cell.removeFromTop (line), juce::Justification::centredLeft);
            }
        }
        else if (shownMode == (int) Mode::presets)
        {
            heading ("GAIN STAGING", above (gain));
            heading ("FX", above (fx));
            heading ("FX GAIN", above (fxGain));
        }
        else
        {
            heading ("GAIN STAGING", above (*values[0]));
            heading ("FX", above (*values[easymix::lowCut]));
            heading ("FX GAIN", above (*values[easymix::reverb]));
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (16, 0);
        auto top = area.removeFromTop (46).withTrimmedTop (8);
        top.removeFromLeft (100);
        for (auto* b : modes) b->setBounds (top.removeFromLeft (82).withHeight (30));
        for (const auto& [button, width] : { std::pair { &undo, 56 }, std::pair { &again, 82 }, std::pair { &listen, 76 }, std::pair { &chains, 66 } })
        {
            button->setBounds (top.removeFromRight (width).withHeight (30));
            top.removeFromRight (6);
        }
        statusArea = top.withTrimmedLeft (16).withTrimmedRight (8).withHeight (34).translated (0, -2);

        auto body = area.withTrimmedTop (4).withTrimmedBottom (12);
        auto row = body.removeFromTop (54);
        for (int i = 0; i < tiles.size(); ++i) tiles[i]->setBounds (row.removeFromLeft (row.getWidth() / (tiles.size() - i)).reduced (3, 2));
        row = body.withTrimmedTop (24).withHeight (30);
        for (auto* b : { &gain, &fx, &fxGain }) b->setBounds (row.removeFromLeft (row.getWidth() / (b == &gain ? 3 : b == &fx ? 2 : 1)).reduced (3, 0));

        // Six columns of three: two for the gains, three for the effects, one for their level.
        auto grid = area.withTrimmedTop (24).withTrimmedBottom (12);
        const int width = grid.getWidth() / 6, height = grid.getHeight() / 3;
        for (int i = 0; i < values.size(); ++i)
            values[i]->setBounds (juce::Rectangle<int> (grid.getX() + i / 3 * width, grid.getY() + i % 3 * height, width, height).reduced (3, 4).withTrimmedTop (0));
    }

    void setNames (const std::array<juce::String, kTracks>& now)
    {
        if (now == names) return;
        names = now;
        repaint();
    }

    void say (const juce::String& text)
    {
        if (text == message) return;
        message = text;
        repaint();
    }

    std::function<void()> onChains;

private:
    /// A bar for a value that belongs to Easy Mix and not to the host.
    struct InputBar final : juce::Slider
    {
        InputBar (const ParamSpec& spec, juce::Colour accent, const juce::String& help) : Slider (LinearBar, TextBoxBelow), name (utf8 (spec.name))
        {
            getProperties().set ("captioned", true);
            setRange (spec.min, spec.max, 0.0);
            setTitle ("Easy Mix " + name);
            setTooltip (help);
            setColour (trackColourId, accent.withAlpha (0.30f));
            setColour (backgroundColourId, colour::background);
            setColour (textBoxOutlineColourId, juce::Colours::transparentBlack);
            textFromValueFunction = [&spec] (double v) { return SlotParameter::describe (spec, (float) v); };
            valueFromTextFunction = [&spec] (const juce::String& t) { return t.trim().equalsIgnoreCase (utf8 (spec.minLabel)) && ! spec.minLabel.empty() ? (double) spec.min : t.getDoubleValue(); };
            setDoubleClickReturnValue (true, spec.def);
            updateText();
        }
        void parentHierarchyChanged() override { lookAndFeelChanged(); }
        void paintOverChildren (juce::Graphics& g) override
        {
            g.setColour (colour::textDim);
            g.setFont (font (13.0f));
            g.drawText (name, getLocalBounds().withTrimmedLeft (8), juce::Justification::centredLeft);
        }
        juce::String name;
    };

    bool knowsLevels() const
    {
        const auto now = processor.easyMix();
        return std::any_of (now.readings.begin(), now.readings.end(), [] (const auto& r) { return r.heard; });
    }
    juce::String withHint (const juce::String& text) const { return knowsLevels() ? text : text + " Press Listen, so that the input volumes are set too."; }

    void use (const PluginProcessor::EasyMix& now, const juce::String& name)
    {
        applyIn = 0.0;
        processor.setEasyMix (now);
        processor.applyEasyMix();
        say (withHint (name + " is set."));
        show();
    }

    void start()
    {
        processor.startEasyListening();
        lastMoments = 0;
        still = 0.0;
    }

    void finish()
    {
        const int sang = processor.finishEasyListening();
        if (sang == 0) { say ("No voice was heard. Is the song playing, and do the tracks reach this plugin?"); show(); return; }
        if (auto now = processor.easyMix(); now.mode == (int) Mode::automatic)
        {
            now.inputs = easymix::defaults();
            now.mix = -1; now.gain = 0; now.fx = 0; now.level = 2;
            processor.setEasyMix (now);
        }
        processor.applyEasyMix();
        int around = 0;
        if (processor.easyMix().chains)
            for (int t = 0; t < kTracks; ++t) for (const auto& f : processor.chainOf (t).plugins) around += f.on && f.kind != chainreader::Kind::other;
        if (around > 0) say ("Mixed " + juce::String (sang) + (sang == 1 ? " track" : " tracks") + " around " + juce::String (around) + (around == 1 ? " plugin" : " plugins") + " of yours. Chains shows how.");
        else say ("Mixed " + juce::String (sang) + (sang == 1 ? " track." : " tracks.") + (shownMode == (int) Mode::automatic ? " If a role is wrong, change it on its strip and press Mix again." : ""));
        show();
        repaint();
    }

    void show()
    {
        const auto now = processor.easyMix();
        for (int i = 0; i < modes.size(); ++i) modes[i]->setToggleState (i == now.mode, juce::dontSendNotification);
        const bool presets = now.mode == (int) Mode::presets, advanced = now.mode == (int) Mode::advanced;
        for (int i = 0; i < tiles.size(); ++i) { tiles[i]->setVisible (presets); tiles[i]->setToggleState (i == now.mix, juce::dontSendNotification); }
        const auto select = [&] (juce::ComboBox& box, int index) { box.setVisible (presets); box.setSelectedId (index + 1, juce::dontSendNotification); };
        select (gain, now.gain); select (fx, now.fx); select (fxGain, now.level);
        for (int i = 0; i < values.size(); ++i)
        {
            values[i]->setVisible (advanced);
            if (! values[i]->isMouseButtonDown()) values[i]->setValue (now.inputs[(std::size_t) i], juce::dontSendNotification);
        }
        if (now.mode != shownMode) { shownMode = now.mode; repaint(); }
    }

    PluginProcessor& processor;
    juce::OwnedArray<juce::TextButton> modes, tiles;
    juce::TextButton listen { "Listen" }, again { "Mix again" }, undo { "Undo" }, chains { "Chains" };
    juce::ComboBox gain, fx, fxGain;
    juce::OwnedArray<InputBar> values;
    juce::Rectangle<int> statusArea;
    std::array<juce::String, kTracks> names;
    juce::String message;
    int shownMode = -1, lastMoments = 0;
    double still = 0.0, applyIn = 0.0, sinceCheck = 0.0;
};

// ------------------------------------------------------------ Choose tracks

class TracksView::Chooser final : public juce::Component
{
public:
    explicit Chooser (PluginProcessor& p) : processor (p)
    {
        list.setViewedComponent (&rows, false);
        list.setScrollBarsShown (true, false);
        send.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        send.setToggleState (true, juce::dontSendNotification);
        send.setTooltip ("Sends the marked tracks into the plugin. They are then heard only through it. One undo in the DAW takes it back.");
        send.onClick = [this] { finish(); };
        close.onClick = [this] { setVisible (false); };
        for (juce::Component* c : std::initializer_list<juce::Component*> { &list, &send, &close }) addAndMakeVisible (c);
    }

    std::function<void (const juce::String&)> onDone;

    void open()
    {
        tracks = processor.hostTracks().list();
        const bool connected = std::any_of (tracks.begin(), tracks.end(), [] (const auto& t) { return ! t.own && t.input >= 0; });
        const auto advice = HostTracks::suggest (tracks);
        const auto isIn = [] (const auto& ids, const juce::String& id) { return std::find (ids.begin(), ids.end(), id) != ids.end(); };
        rows.items.clear();
        for (const auto& t : tracks)
        {
            if (t.own && ! t.audio) continue; // Only the place where the others meet.
            auto& row = *rows.items.emplace_back (std::make_unique<Row> (t));
            row.picked = t.own || (connected ? t.input >= 0 : isIn (advice.ids, t.id));
            row.main = row.picked && (connected && t.input >= 0 ? processor.isMain (t.input) : isIn (advice.mains, t.id));
            row.beat = ! row.main && (connected && t.input >= 0 ? processor.isBeat (t.input) : isIn (advice.beats, t.id));
            if (row.beat && ! connected && processor.hostTracks().beatTrouble().isEmpty()) row.picked = true;
            row.onChange = [this] { update(); };
            rows.addAndMakeVisible (row);
        }
        update();
        resized();
        setVisible (true);
        toFront (false);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colour::background);
        drawFaceplate (g, getLocalBounds().toFloat(), 6.0f, colour::gold);
        g.setColour (colour::gold);
        g.setFont (font (18.0f, true));
        g.drawText ("TRACKS OF THIS SONG", 20, 10, 300, 30, juce::Justification::centredLeft);
        g.setFont (font (15.0f));
        g.setColour (colour::textDim);
        if (rows.items.empty())
        {
            g.drawFittedText (tracks.empty()
                ? "This program does not let a plugin connect tracks, so it takes a few clicks there.\n\n"
                  "FL Studio:  route each vocal's mixer track to the track with this plugin, with Sidechain to this track. Then open the plugin's wrapper settings, "
                  "go to Processing, and give Track 2 to Track 8 one of them each.\n\n"
                  "Other programs:  look for the plugin's extra or sidechain inputs. They are called Track 2 to Track 8.\n\n"
                  "REAPER does it by itself, when the plugin is on a track and not on the master.\n\n"
                  "The Main button on every strip works everywhere."
                : "There is no other track in this song that could be sent here yet.", getLocalBounds().reduced (20, 60), juce::Justification::topLeft, 14);
            return;
        }
        g.drawText ("Click a track to send it into the plugin. Main leads the mix. Beat is the music: it only makes room.", 20, 38, 760, 22, juce::Justification::centredLeft);
        g.setColour (count > room ? colour::signature : colour::text);
        g.drawText (juce::String (count) + " of " + juce::String (room) + (count > room ? ". That is too many." : " chosen"), getLocalBounds().removeFromBottom (50).withTrimmedLeft (20), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (16, 0);
        auto bottom = area.removeFromBottom (50).withSizeKeepingCentre (area.getWidth(), 32);
        send.setBounds (bottom.removeFromRight (130));
        bottom.removeFromRight (8);
        close.setBounds (bottom.removeFromRight (90));
        list.setBounds (area.withTrimmedTop (66));
        rows.setSize (list.getMaximumVisibleWidth(), (int) rows.items.size() * kRow);
        for (std::size_t i = 0; i < rows.items.size(); ++i) rows.items[i]->setBounds (0, (int) i * kRow, rows.getWidth(), kRow - 4);
    }

private:
    static constexpr int kRow = 38;

    struct Row final : juce::Button
    {
        explicit Row (const HostTracks::Track& t) : Button (t.name), track (t)
        {
            mainButton.setColour (juce::TextButton::buttonOnColourId, colour::gold);
            mainButton.setTitle (t.name + " Main");
            mainButton.onClick = [this] { main = ! main; if (main) { picked = true; beat = false; } onChange(); };
            beatButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff56c8ff));
            beatButton.setTitle (t.name + " Beat");
            beatButton.setVisible (! t.own);
            beatButton.onClick = [this] { beat = ! beat; if (beat) { picked = true; main = false; } onChange(); };
            addChildComponent (beatButton);
            beatButton.setVisible (! t.own);
            onClick = [this] { if (track.own) return; picked = ! picked; if (! picked) main = false; else if (HostTracks::isBeat (track.name)) beat = true; onChange(); };
            addAndMakeVisible (mainButton);
        }

        void resized() override { auto area = getLocalBounds(); mainButton.setBounds (area.removeFromRight (84).reduced (6, 4)); beatButton.setBounds (area.removeFromRight (76).reduced (3, 4)); }

        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            const auto area = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (picked ? colour::raised.interpolatedWith (colour::gold, 0.12f) : over ? colour::raised : colour::background.withAlpha (0.6f));
            g.fillRoundedRectangle (area, 5.0f);
            const auto box = juce::Rectangle<float> (16.0f, 16.0f).withCentre ({ 20.0f, area.getCentreY() });
            g.setColour (picked ? colour::gold : colour::line);
            if (picked) g.fillRoundedRectangle (box, 3.0f); else g.drawRoundedRectangle (box, 3.0f, 1.4f);
            if (picked)
            {
                juce::Path tick;
                tick.startNewSubPath (box.getX() + 3.5f, box.getCentreY());
                tick.lineTo (box.getX() + 7.0f, box.getBottom() - 4.0f);
                tick.lineTo (box.getRight() - 3.0f, box.getY() + 4.0f);
                g.setColour (colour::background);
                g.strokePath (tick, juce::PathStrokeType (2.0f));
            }
            g.setColour (picked ? colour::text : colour::textDim);
            g.setFont (font (15.5f, picked));
            g.drawText (track.name, 40, 0, getWidth() - 416, getHeight(), juce::Justification::centredLeft);
            g.setFont (font (13.5f));
            g.setColour (colour::textDim);
            const auto role = HostTracks::roleFromName (track.name);
            const char* const names[] { "Lead", "Double", "Harmony", "Ad-lib", "Choir" };
            const juce::String note = track.own ? "this plugin's own track" : track.input >= 0 ? "comes in now" : track.lab ? "has its own Vocal Lab" : track.away ? "already sent elsewhere" : ! track.audio ? "no recordings"
                                    : role ? juce::String (names[(int) *role]) + " by its name" : juce::String();
            g.drawText (note, getWidth() - 366, 0, 190, getHeight(), juce::Justification::centredRight);
        }

        const HostTracks::Track track;
        bool picked = false, main = false, beat = false;
        std::function<void()> onChange;
        juce::TextButton mainButton { "Main" }, beatButton { "Beat" };
    };
    struct Rows final : juce::Component { std::vector<std::unique_ptr<Row>> items; };

    void update()
    {
        count = 0;
        for (auto& r : rows.items) { count += r->picked; r->mainButton.setToggleState (r->main, juce::dontSendNotification); r->beatButton.setToggleState (r->picked && r->beat, juce::dontSendNotification); r->repaint(); }
        room = kTracks;
        send.setVisible (! rows.items.empty());
        send.setEnabled (count <= room);
        repaint();
    }

    void finish()
    {
        if (count > room) return;
        std::vector<juce::String> ids, mains, beats;
        for (const auto& r : rows.items)
        {
            if (r->picked) ids.push_back (r->track.id);
            if (r->main) mains.push_back (r->track.id);
            if (r->picked && r->beat) beats.push_back (r->track.id);
        }
        const bool ok = processor.useTracks (ids, mains, beats);
        setVisible (false);
        onDone (ok ? juce::String (count) + (count == 1 ? " track comes" : " tracks come") + " in. Press Listen to mix them." : juce::String ("The tracks could not be connected."));
    }

    PluginProcessor& processor;
    std::vector<HostTracks::Track> tracks;
    juce::Viewport list;
    Rows rows;
    juce::TextButton send { "Send tracks" }, close { "Close" };
    int count = 0, room = kTracks;
};

// ------------------------------------------------------------------ Chains

class TracksView::Chains final : public juce::Component
{
public:
    explicit Chains (PluginProcessor& p) : processor (p)
    {
        view.setViewedComponent (&page, false);
        view.setScrollBarsShown (true, false);
        use.setClickingTogglesState (true);
        use.setColour (juce::TextButton::buttonOnColourId, colour::gold);
        use.setTooltip ("On: Easy Mix does not repeat what these plugins already do. Off: it mixes as if they were not there.");
        use.onClick = [this]
        {
            auto now = processor.easyMix();
            now.chains = use.getToggleState();
            processor.setEasyMix (now);
            if (std::any_of (now.readings.begin(), now.readings.end(), [] (const auto& r) { return r.heard; })) processor.applyEasyMix();
            update();
        };
        close.onClick = [this] { setVisible (false); };
        for (juce::Component* c : std::initializer_list<juce::Component*> { &view, &use, &close }) addAndMakeVisible (c);
    }

    void open()
    {
        for (int t = 0; t < kTracks; ++t) processor.readChain (t);
        inReaper = ! processor.hostTracks().list().empty();
        update();
        setVisible (true);
        toFront (false);
    }

    void setNames (const std::array<juce::String, kTracks>& now) { if (names != now) { names = now; if (isVisible()) update(); } }

    void update()
    {
        const auto mix = processor.easyMix();
        use.setToggleState (mix.chains, juce::dontSendNotification);
        page.lines.clear();
        int y = 0;
        const auto line = [&] (int height, juce::String a, juce::String b, juce::String c, Look look) { page.lines.push_back ({ y, height, std::move (a), std::move (b), std::move (c), look }); y += height; };
        for (int t = 0; t < kTracks; ++t)
        {
            const auto& r = processor.chainOf (t);
            if (r.plugins.empty()) continue;
            line (30, names[(std::size_t) t].isNotEmpty() ? names[(std::size_t) t] : "Track " + juce::String (t + 1), processor.isMain (t) ? "Main" : processor.trackParameter (t, T::role).getCurrentValueAsText(), {}, Look::title);
            for (const auto& f : r.plugins) line (22, chainreader::nameOf (f.kind), utf8 (f.name), utf8 (f.summary), f.on && f.kind != chainreader::Kind::other ? Look::plugin : Look::off);
            const auto less = juce::String (chainreader::savings (r.work, processor.isMain (t)));
            if (mix.chains) line (24, "Easy Mix", less.isEmpty() ? juce::String ("adds everything as usual") : "holds back on: " + less, {}, Look::result);
            for (const auto& a : r.advice) line (22, "Tip", utf8 (a), {}, Look::advice);
            y += 10;
        }
        page.setSize (std::max (100, view.getMaximumVisibleWidth()), std::max (1, y));
        page.repaint();
        use.setVisible (! page.lines.empty());
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colour::background);
        drawFaceplate (g, getLocalBounds().toFloat(), 6.0f, colour::gold);
        g.setColour (colour::gold);
        g.setFont (font (18.0f, true));
        g.drawText ("PLUGINS ON YOUR TRACKS", 20, 10, 400, 30, juce::Justification::centredLeft);
        g.setFont (font (15.0f));
        g.setColour (colour::textDim);
        if (! page.lines.empty())
            g.drawText ("What was found before each input, and how it is set now.", 20, 38, 600, 22, juce::Justification::centredLeft);
        else
            g.drawFittedText (inReaper ? "There are no plugins on the tracks that come in here.\n\nWhen there are, their settings show up here and Easy Mix works around them."
                                       : "This program does not let a plugin see the other plugins of the song. REAPER does, when this plugin is on a track and not on the master.\n\n"
                                         "Here Easy Mix goes by what it hears: a voice that is already even gets less compression, and one that is already bright gets less air.",
                              getLocalBounds().reduced (20, 60), juce::Justification::topLeft, 10);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (16, 0);
        auto bottom = area.removeFromBottom (50).withSizeKeepingCentre (area.getWidth(), 32);
        close.setBounds (bottom.removeFromRight (90));
        use.setBounds (bottom.removeFromLeft (200));
        view.setBounds (area.withTrimmedTop (66));
        page.setSize (std::max (100, view.getMaximumVisibleWidth()), page.getHeight());
    }

private:
    enum class Look { title, plugin, off, result, advice };
    struct Line { int y, height; juce::String a, b, c; Look look; };

    struct Page final : juce::Component
    {
        std::vector<Line> lines;
        void paint (juce::Graphics& g) override
        {
            for (const auto& l : lines)
            {
                const juce::Rectangle<int> row (0, l.y, getWidth(), l.height);
                if (l.look == Look::title)
                {
                    g.setColour (colour::raised);
                    g.fillRoundedRectangle (row.toFloat().withTrimmedBottom (4.0f), 4.0f);
                    g.setColour (colour::text);
                    g.setFont (font (15.5f, true));
                    g.drawText (l.a, row.withTrimmedLeft (10).withTrimmedBottom (4).withWidth (400), juce::Justification::centredLeft);
                    g.setColour (l.b == "Main" ? colour::gold : colour::textDim);
                    g.setFont (font (13.5f));
                    g.drawText (l.b, row.withTrimmedRight (12).withTrimmedBottom (4), juce::Justification::centredRight);
                    continue;
                }
                const auto shade = l.look == Look::result ? colour::gold : l.look == Look::advice ? colour::signature.brighter (0.3f) : l.look == Look::off ? colour::textDim.withAlpha (0.55f) : colour::text;
                g.setFont (font (14.0f));
                g.setColour (l.look == Look::plugin ? colour::textDim : shade);
                g.drawText (l.a, row.withTrimmedLeft (10).withWidth (104), juce::Justification::centredLeft);
                g.setColour (shade);
                const bool wide = l.c.isEmpty();
                g.drawText (l.b, row.withTrimmedLeft (116).withWidth (wide ? getWidth() - 126 : 200), juce::Justification::centredLeft);
                if (! wide) g.drawText (l.c, row.withTrimmedLeft (324).withTrimmedRight (8), juce::Justification::centredLeft);
            }
        }
    };

    PluginProcessor& processor;
    juce::Viewport view;
    Page page;
    juce::TextButton use { "Work around them" }, close { "Back" };
    std::array<juce::String, kTracks> names;
    bool inReaper = false;
};

// ----------------------------------------------------------------- The view

TracksView::TracksView (PluginProcessor& p) : processor (p), easy (std::make_unique<EasyPanel> (p)), all (std::make_unique<AllTracks> (p)), chooser (std::make_unique<Chooser> (p)), chains (std::make_unique<Chains> (p))
{
    addAndMakeVisible (*easy);
    addAndMakeVisible (*all);
    for (int t = 0; t < kTracks; ++t) addAndMakeVisible (*strips.emplace_back (std::make_unique<Strip> (p, t)));
    addChildComponent (*chooser);
    addChildComponent (*chains);
    easy->onChains = [this] { chains->open(); };
    chooser->onDone = [this] (const juce::String& text) { sinceNames = 1.0; easy->say (text); };
}

TracksView::~TracksView() = default;

void TracksView::refresh (double frameSeconds)
{
    easy->refresh (frameSeconds);
    if (! isVisible()) return;
    for (auto& s : strips) s->refresh (frameSeconds);
    if ((sinceNames += frameSeconds) < 1.0) return;
    sinceNames = 0.0;

    switch (processor.offerTracks())
    {
        case PluginProcessor::Offer::nothing: break;
        case PluginProcessor::Offer::ask: showChooser(); break;
        case PluginProcessor::Offer::connected:
            easy->say ("Your vocal tracks were sent here. Main marks who leads. Change it with Choose tracks.");
            break;
    }
    std::array<juce::String, kTracks> names;
    for (const auto& t : processor.hostTracks().list()) if (t.input >= 0) names[(std::size_t) t.input] = t.name;
    for (int t = 0; t < kTracks; ++t) strips[(std::size_t) t]->setSourceName (names[(std::size_t) t]);
    easy->setNames (names);
    chains->setNames (names);

    // One track a second is plenty, and never noticed.
    if (! processor.tracks().isListening()) processor.readChain (nextChain);
    nextChain = (nextChain + 1) % kTracks;
    if (chains->isVisible()) chains->update();
}

void TracksView::showChooser() { chooser->open(); }

void TracksView::paint (juce::Graphics&) {}

void TracksView::resized()
{
    chooser->setBounds (getLocalBounds());
    chains->setBounds (getLocalBounds());
    auto area = getLocalBounds();
    easy->setBounds (area.removeFromTop (kEasyHeight));
    area.removeFromTop (kGap);
    all->setBounds (area.removeFromRight (kAllWidth));
    for (int t = 0; t < kTracks; ++t) strips[(std::size_t) t]->setBounds (area.removeFromLeft (area.getWidth() / (kTracks - t)).withTrimmedRight (kGap));
}

} // namespace bgvl::ui
