#include "../Modules/ParametricEq.h"
#include "ModulePanel.h"

#include <juce_dsp/juce_dsp.h>

namespace bgvl::ui
{
namespace
{
    using Eq = ParametricEq;
    constexpr float kMinHz = 20.0f, kMaxHz = 20000.0f, kGainSpan = 18.0f;
    constexpr int kPoints = 360;
    constexpr int kBoxHeight = kEqControlsHeight - 10, kBoxWidth = 690;

    /// Every band has its own colour, on the graph and on its controls.
    juce::Colour bandColour (int band)
    {
        static constexpr juce::uint32 colours[] = { 0xffc6e648, 0xff4fa8ff, 0xffe858d8, 0xff9a7bff, 0xff3fd6a4, 0xffff9d4a, 0xff55d6e8, 0xffff6464 };
        return juce::Colour (colours[band % 8]);
    }
    using Curve = std::array<float, kPoints>;

    const Curve& pointFrequencies()
    {
        static const Curve f = []
        {
            Curve c;
            for (int i = 0; i < kPoints; ++i)
                c[(std::size_t) i] = kMinHz * std::pow (kMaxHz / kMinHz, (float) i / (float) (kPoints - 1));
            return c;
        }();
        return f;
    }

    /// Smoothed spectrum of one point in the signal path, on the same points as
    /// the response curves. Tilted by 3 dB per octave so a balanced voice looks level.
    class Spectrum
    {
    public:
        static constexpr float kFloorDb = -96.0f;

        Spectrum()
        {
            for (int i = 0; i < kSize; ++i)
                window[(std::size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) kSize);
            shown.fill (kFloorDb);
        }

        void update (const ScopeBuffer& source, double sampleRate, double frameSeconds)
        {
            const bool running = source.position() != lastPosition;
            lastPosition = source.position();
            Curve now;
            now.fill (kFloorDb);

            if (running && sampleRate > 0.0)
            {
                source.copyLatest (work.data(), kSize);
                for (int i = 0; i < kSize; ++i) work[(std::size_t) i] *= window[(std::size_t) i];
                fft.performFrequencyOnlyForwardTransform (work.data(), true);

                const auto& f = pointFrequencies();
                const float binsPerHz = (float) (kSize / sampleRate);
                for (std::size_t i = 0; i < now.size(); ++i)
                {
                    // Strongest bin within a twelfth of an octave, interpolated where bins are sparse.
                    const float low = f[i] * 0.9715f * binsPerHz, high = f[i] * 1.0293f * binsPerHz;
                    float m = 0.0f;
                    if (high - low < 1.5f)
                    {
                        const float at = f[i] * binsPerHz;
                        const int b = juce::jlimit (0, kSize / 2 - 1, (int) at);
                        m = juce::jmap (at - (float) b, work[(std::size_t) b], work[(std::size_t) b + 1]);
                    }
                    else
                        for (int b = (int) low; b <= std::min ((int) high, kSize / 2); ++b) m = std::max (m, work[(std::size_t) b]);

                    now[i] = gainToDb (m * 4.0f / (float) kSize) + 3.0f * std::log2 (f[i] / 1000.0f);
                }
            }

            const float rise = 1.0f - std::exp ((float) (-frameSeconds / 0.030)), fall = (float) (36.0 * frameSeconds);
            for (std::size_t i = 0; i < now.size(); ++i)
                shown[i] = now[i] > shown[i] ? shown[i] + rise * (now[i] - shown[i]) : std::max ({ now[i], shown[i] - fall, kFloorDb });
        }

        const Curve& points() const { return shown; }

    private:
        static constexpr int kSize = 4096;
        juce::dsp::FFT fft { 12 };
        std::array<float, kSize> window {};
        std::array<float, 2 * kSize> work {};
        Curve shown {};
        std::uint32_t lastPosition = 0;
    };

    /// Response curve, spectrum and one draggable node per band.
    class EqGraph final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        EqGraph (PluginProcessor& p, int eqSlot) : processor (p), slot (eqSlot), eq (*p.modules().as<Eq> (eqSlot))
        {
            setName ("EQ graph");
            setTooltip ("Double-click anywhere to add a point, then drag it. Wheel: width. Double-click a point: reset. Right-click: filter type.");
        }

        std::function<void (int band)> onSelect;

        void select (int band) { selected = band; repaint(); }

        void update (double frameSeconds)
        {
            before.update (eq.inputScope, processor.getSampleRate(), frameSeconds);
            after.update (eq.outputScope, processor.getSampleRate(), frameSeconds);
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat();
            g.setGradientFill ({ colour::background.brighter (0.10f), 0.0f, 0.0f, colour::background.darker (0.35f), 0.0f, area.getBottom(), false });
            g.fillRoundedRectangle (area, 6.0f);
            drawGrid (g);

            const juce::Graphics::ScopedSaveState clip (g);
            g.reduceClipRegion (getLocalBounds());

            auto shape = pathFor (after.points(), [this] (float db) { return yForSpectrum (db); });
            shape.lineTo ((float) getWidth(), (float) getHeight());
            shape.lineTo (0.0f, (float) getHeight());
            shape.closeSubPath();
            g.saveState();
            g.reduceClipRegion (0, 0, getWidth(), (int) gainHeight()); // Below are the floating controls.
            g.setGradientFill ({ colour::textDim.withAlpha (0.30f), 0.0f, 0.2f * area.getHeight(), colour::textDim.withAlpha (0.06f), 0.0f, area.getBottom(), false });
            g.fillPath (shape);
            g.setColour (colour::textDim.withAlpha (0.45f));
            g.strokePath (pathFor (before.points(), [this] (float db) { return yForSpectrum (db); }), juce::PathStrokeType (1.0f));
            g.restoreState();

            drawResponse (g);
            for (int b = 0; b < Eq::kNumBands; ++b) if (b != selected) drawNode (g, b);
            drawNode (g, selected);
            drawGlassEdge (g, area, 6.0f);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            held = nodeAt (e.position);
            if (held < 0) return;
            selected = held;
            if (onSelect) onSelect (held);
            if (e.mods.isPopupMenu()) { const int band = std::exchange (held, -1); showTypeMenu (band); return; }

            grab = nodePosition (held) - e.position;
            param (held, Eq::freq).beginChangeGesture();
            param (held, Eq::gain).beginChangeGesture();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (held < 0 || (! moving && e.getDistanceFromDragStart() < 3)) return;
            moving = true;
            const auto target = e.position + grab;
            param (held, Eq::freq).setNatural (hzForX (target.x));
            if (Eq::usesGain (typeOf (held))) param (held, Eq::gain).setNatural (gainForY (target.y));
            if (param (held, Eq::bandOn).natural() < 0.5f) setOnce (held, Eq::bandOn, 1.0f); // Moving a band means wanting it.
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (held >= 0)
            {
                param (held, Eq::freq).endChangeGesture();
                param (held, Eq::gain).endChangeGesture();
            }
            held = -1;
            moving = false;
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const int band = nodeAt (e.position);
            if (band < 0) { addPointAt (e.position); return; }
            if (Eq::usesGain (typeOf (band)))
            {
                param (band, Eq::gain).setNatural (0.0f); // The press before this opened the gesture.
                setOnce (band, Eq::dynRange, 0.0f);
            }
            else
                setOnce (band, Eq::bandOn, param (band, Eq::bandOn).natural() < 0.5f ? 1.0f : 0.0f);
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            setMouseCursor (nodeAt (e.position) >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
        {
            const int band = held >= 0 ? held : nodeAt (e.position);
            if (band < 0) return;
            const auto& q = param (band, Eq::q);
            const float step = 0.12f * wheel.deltaY * (wheel.isReversed ? -1.0f : 1.0f);
            setOnce (band, Eq::q, q.spec().fromNormalised (q.getValue() + step));
        }

    private:
        SlotParameter& param (int band, Eq::BandParam p) const { return processor.parameter (slot, Eq::bandParam (band, p)); }
        Eq::BandType typeOf (int band) const { return (Eq::BandType) (int) param (band, Eq::type).natural(); }

        bool isIdle (int band) const
        {
            if (! Eq::usesGain (typeOf (band))) return param (band, Eq::bandOn).natural() < 0.5f;
            return param (band, Eq::bandOn).natural() < 0.5f || (param (band, Eq::gain).natural() == 0.0f && param (band, Eq::dynRange).natural() == 0.0f);
        }

        /// Puts the nearest unused bell where the user double-clicked.
        void addPointAt (juce::Point<float> p)
        {
            int best = -1;
            for (int b = 0; b < Eq::kNumBands; ++b)
                if (typeOf (b) == Eq::BandType::bell && isIdle (b) && b != selected
                    && (best < 0 || std::abs (nodePosition (b).x - p.x) < std::abs (nodePosition (best).x - p.x))) best = b;
            if (best < 0 && typeOf (selected) == Eq::BandType::bell && isIdle (selected)) best = selected;
            if (best < 0) return;
            const PluginProcessor::Edit edit (processor, "New EQ point");
            setOnce (best, Eq::freq, hzForX (p.x));
            setOnce (best, Eq::gain, gainForY (p.y));
            setOnce (best, Eq::bandOn, 1.0f);
            if (onSelect) onSelect (best);
        }

        void setOnce (int band, Eq::BandParam which, float value)
        {
            auto& p = param (band, which);
            p.beginChangeGesture();
            p.setNatural (value);
            p.endChangeGesture();
        }

        void showTypeMenu (int band)
        {
            juce::PopupMenu menu;
            menu.setLookAndFeel (&getLookAndFeel());
            const auto& choices = param (band, Eq::type).spec().choices;
            for (std::size_t i = 0; i < choices.size(); ++i)
                menu.addItem ((int) i + 1, choices[i], true, (int) typeOf (band) == (int) i);
            menu.addSeparator();
            menu.addItem (100, "Band On", true, param (band, Eq::bandOn).natural() >= 0.5f);
            menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(),
                                [safe = juce::Component::SafePointer<EqGraph> (this), band] (int result)
                                {
                                    if (safe == nullptr || result == 0) return;
                                    if (result == 100) safe->setOnce (band, Eq::bandOn, safe->param (band, Eq::bandOn).natural() < 0.5f ? 1.0f : 0.0f);
                                    else               safe->setOnce (band, Eq::type, (float) (result - 1));
                                    if (safe->onSelect) safe->onSelect (band);
                                });
        }

        // --- Geometry
        float xForHz (float hz) const   { return (float) getWidth() * std::log (hz / kMinHz) / std::log (kMaxHz / kMinHz); }
        float hzForX (float x) const    { return kMinHz * std::pow (kMaxHz / kMinHz, x / (float) getWidth()); }
        float gainHeight() const        { return (float) (getHeight() - kEqControlsHeight); } ///< Above the floating controls.
        float yForGain (float db) const { return 0.5f * gainHeight() - db * pixelsPerDb(); }
        float gainForY (float y) const  { return (0.5f * gainHeight() - y) / pixelsPerDb(); }
        float pixelsPerDb() const       { return (0.5f * gainHeight() - 14.0f) / kGainSpan; }
        float yForSpectrum (float db) const { return juce::jmap (db, -84.0f, 0.0f, (float) getHeight(), 0.0f); }

        juce::Point<float> nodePosition (int band) const
        {
            const float gain = Eq::usesGain (typeOf (band)) ? param (band, Eq::gain).natural() : 0.0f;
            return { xForHz (param (band, Eq::freq).natural()), yForGain (gain) };
        }

        int nodeAt (juce::Point<float> p) const
        {
            int best = -1;
            float distance = 16.0f;
            for (int b = 0; b < Eq::kNumBands; ++b)
            {
                const float d = nodePosition (b).getDistanceFrom (p) - (b == selected ? 2.0f : 0.0f); // Prefer the selected one.
                if (d < distance) { distance = d; best = b; }
            }
            return best;
        }

        template <typename ToY>
        juce::Path pathFor (const Curve& values, ToY toY) const
        {
            juce::Path path;
            for (int i = 0; i < kPoints; ++i)
            {
                const juce::Point<float> p ((float) getWidth() * (float) i / (float) (kPoints - 1), toY (values[(std::size_t) i]));
                if (i == 0) path.startNewSubPath (p); else path.lineTo (p);
            }
            return path;
        }

        // --- Drawing
        void drawGrid (juce::Graphics& g) const
        {
            g.setFont (font (12.0f));
            for (const float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
            {
                const float x = xForHz (hz);
                g.setColour (colour::line.withAlpha (0.45f));
                g.drawVerticalLine (juce::roundToInt (x), 0.0f, gainHeight());
                g.setColour (colour::textDim.withAlpha (0.8f));
                g.drawText (hz < 1000.0f ? juce::String ((int) hz) : juce::String ((int) hz / 1000) + "k",
                            juce::Rectangle<float> (x + 4.0f, gainHeight() - 17.0f, 40.0f, 14.0f), juce::Justification::centredLeft);
            }
            for (const int db : { -12, -6, 0, 6, 12 })
            {
                const float y = yForGain ((float) db);
                g.setColour (colour::line.withAlpha (db == 0 ? 1.0f : 0.45f));
                g.drawHorizontalLine (juce::roundToInt (y), 0.0f, (float) getWidth());
                g.setColour (colour::textDim.withAlpha (0.8f));
                g.drawText ((db > 0 ? "+" : "") + juce::String (db), juce::Rectangle<float> (5.0f, y - 15.0f, 30.0f, 14.0f), juce::Justification::centredLeft);
            }
        }

        void drawResponse (juce::Graphics& g)
        {
            const double rate = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
            Curve total {};
            for (int b = 0; b < Eq::kNumBands; ++b)
            {
                auto& cached = curves[(std::size_t) b];
                const bool audible = param (b, Eq::bandOn).natural() >= 0.5f;
                Eq::BandSettings s { typeOf (b), param (b, Eq::freq).natural(), param (b, Eq::gain).natural(), param (b, Eq::q).natural() };
                s.gainDb += eq.dynamicOffsetDb (b); // Moves with the sound when the band is dynamic.
                if (! audible) { cached.valid = false; continue; }

                if (! cached.valid || cached.rate != rate || cached.settings.type != s.type || cached.settings.freq != s.freq
                    || cached.settings.gainDb != s.gainDb || cached.settings.q != s.q)
                {
                    Eq::bandResponseDb (s, rate, pointFrequencies(), cached.db);
                    cached.settings = s;
                    cached.rate = rate;
                    cached.valid = true;
                }
                for (std::size_t i = 0; i < total.size(); ++i) total[i] += cached.db[i];
            }

            const auto toY = [this] (float db) { return yForGain (juce::jlimit (-60.0f, 60.0f, db)); };
            const bool on = processor.parameter (slot, Eq::onParam).natural() >= 0.5f;
            for (int b = 0; b < Eq::kNumBands; ++b)
            {
                const auto& own = curves[(std::size_t) b];
                if (! own.valid || (Eq::usesGain (own.settings.type) && own.settings.gainDb == 0.0f)) continue;
                const auto line = pathFor (own.db, toY);
                auto shape = line;
                shape.lineTo ((float) getWidth(), yForGain (0.0f));
                shape.lineTo (0.0f, yForGain (0.0f));
                shape.closeSubPath();
                const auto c = bandColour (b).withMultipliedAlpha (on ? 1.0f : 0.35f);
                g.setColour (c.withMultipliedAlpha (b == selected ? 0.40f : 0.22f));
                g.fillPath (shape);
                g.setColour (c.withMultipliedAlpha (0.85f));
                g.strokePath (line, juce::PathStrokeType (b == selected ? 1.6f : 1.0f));
            }
            const auto sum = pathFor (total, toY);
            g.setColour (juce::Colours::black.withAlpha (0.35f));
            g.strokePath (sum, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved));
            g.setColour (colour::gold.withAlpha (on ? 1.0f : 0.35f));
            g.strokePath (sum, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved));
        }

        void drawNode (juce::Graphics& g, int band) const
        {
            const auto p = nodePosition (band);
            const bool on = param (band, Eq::bandOn).natural() >= 0.5f, isSelected = band == selected;
            const bool idle = isIdle (band);
            const float r = isSelected ? 10.5f : idle ? 5.0f : 7.5f;
            const auto c = on ? bandColour (band) : colour::textDim;

            if (const float range = param (band, Eq::dynRange).natural(); on && range != 0.0f && Eq::usesGain (typeOf (band)))
            {
                // Where the band may move, and where it is right now.
                const float gain = param (band, Eq::gain).natural();
                const float end = yForGain (gain + range), now = yForGain (gain + eq.dynamicOffsetDb (band));
                g.setColour (c.withAlpha (0.55f));
                g.drawLine (p.x, p.y, p.x, end, 1.5f);
                g.drawLine (p.x - 6.0f, end, p.x + 6.0f, end, 1.5f);
                g.setColour (colour::text);
                g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ p.x, now }));
            }

            const auto circle = juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (p);
            g.setColour (juce::Colours::black.withAlpha (0.4f));
            g.fillEllipse (circle.expanded (2.0f));
            g.setColour (c.withAlpha (idle && ! isSelected ? 0.55f : 1.0f));
            g.fillEllipse (circle);
            if (! isSelected) return;
            g.setColour (colour::text);
            g.drawEllipse (circle, 2.4f);
        }

        struct CachedCurve { Curve db {}; Eq::BandSettings settings; double rate = 0.0; bool valid = false; };

        PluginProcessor& processor;
        const int slot;
        Eq& eq;
        Spectrum before, after;
        std::array<CachedCurve, Eq::kNumBands> curves;
        int  selected = 2, held = -1;
        bool moving = false;
        juce::Point<float> grab;
    };

    class EqPanel final : public ModulePanel
    {
    public:
        EqPanel (PluginProcessor& p, int eqSlot) : processor (p), slot (eqSlot), graph (p, eqSlot)
        {
            graph.onSelect = [this] (int b) { selectBand (b); };
            addAndMakeVisible (graph);
            addAndMakeVisible (plate);

            for (auto* b : { &previous, &next }) addAndMakeVisible (*b);
            previous.setTooltip ("Previous band.");
            next.setTooltip ("Next band.");
            previous.onClick = [this] { selectBand ((selected + Eq::kNumBands - 1) % Eq::kNumBands); };
            next.onClick     = [this] { selectBand ((selected + 1) % Eq::kNumBands); };
            selectBand (firstBusyBand());
        }

        void update (double frameSeconds) override
        {
            graph.update (frameSeconds);
            if (shownType != currentType()) selectBand (selected); // Changed by a menu, the host or a loaded project.
        }

        void resized() override
        {
            graph.setBounds (getLocalBounds());
            plate.setBounds (box().expanded (3));
            auto area = box().reduced (14, 8);
            auto left = area.removeFromLeft (142);
            left.removeFromTop (8);
            auto top = left.removeFromTop (28);
            if (power != nullptr) power->setBounds (top.removeFromLeft (28));
            next.setBounds (top.removeFromRight (28));
            previous.setBounds (top.removeFromRight (28));
            left.removeFromTop (12);
            typeBox.setBounds (left.removeFromTop (30));

            area.removeFromLeft (16);
            const int width = 92, gap = std::max (0, (area.getWidth() - 5 * width) / 4);
            for (auto& k : knobs)
            {
                if (k != nullptr) k->setBounds (area.removeFromLeft (width));
                else              area.removeFromLeft (width);
                area.removeFromLeft (gap);
            }
        }

    private:
        SlotParameter& param (Eq::BandParam p) const { return processor.parameter (slot, Eq::bandParam (selected, p)); }
        Eq::BandType currentType() const { return (Eq::BandType) (int) param (Eq::type).natural(); }

        int firstBusyBand() const
        {
            for (int b = 0; b < Eq::kNumBands; ++b)
                if (processor.parameter (slot, Eq::bandParam (b, Eq::gain)).natural() != 0.0f) return b;
            return 2;
        }

        juce::Rectangle<int> box() const
        {
            return getLocalBounds().removeFromBottom (kEqControlsHeight).withTrimmedBottom (10).withSizeKeepingCentre (kBoxWidth, kBoxHeight);
        }

        /// The controls float over the graph on their own piece of metal.
        struct Plate final : juce::Component
        {
            Plate() { setInterceptsMouseClicks (true, false); }
            void paint (juce::Graphics& g) override
            {
                drawFaceplate (g, getLocalBounds().toFloat().reduced (3.0f), 14.0f, tint);
                g.setColour (tint.withAlpha (0.8f));
                g.fillRoundedRectangle (juce::Rectangle<float> (46.0f, 3.0f).withCentre ({ 0.5f * (float) getWidth(), 6.0f }), 1.5f);
                g.setColour (tint);
                g.setFont (font (14.0f, true));
                g.drawText (label, 48, 19, 50, 20, juce::Justification::centredLeft);
            }
            juce::Colour tint;
            juce::String label;
        };

        void selectBand (int band)
        {
            selected = band;
            shownType = currentType();
            graph.select (band);
            const auto accent = bandColour (band);
            plate.tint = accent;
            plate.label = "Band " + juce::String (band + 1);
            plate.repaint();
            power = std::make_unique<PowerButton> (param (Eq::bandOn), accent, "Switch this band on or off.");
            addAndMakeVisible (*power);

            typeAttachment.reset(); // Before the list changes, so that nothing is written back.
            typeBox.clear (juce::dontSendNotification);
            const auto& types = param (Eq::type).spec().choices;
            for (std::size_t i = 0; i < types.size(); ++i) typeBox.addItem (types[i], (int) i + 1);
            typeBox.setTooltip ("Filter type of this band.");
            typeAttachment = std::make_unique<juce::ComboBoxParameterAttachment> (param (Eq::type), typeBox);
            addAndMakeVisible (typeBox);

            // Only controls that do something for this filter type.
            const bool hasGain = Eq::usesGain (shownType);
            const auto make = [&] (Eq::BandParam p, const char* title, const char* help) -> std::unique_ptr<Knob>
            {
                auto k = std::make_unique<Knob> (param (p), title, accent, help);
                addAndMakeVisible (*k);
                return k;
            };
            for (auto& k : knobs) k.reset();
            knobs[0] = make (Eq::freq, "Frequency", "Centre or corner frequency of this band.");
            if (hasGain) knobs[1] = make (Eq::gain, "Gain", "Boost or cut that is always there.");
            knobs[2] = make (Eq::q, "Q", "Width. Higher is narrower.");
            if (hasGain)
            {
                knobs[3] = make (Eq::dynRange, "Dynamic", "Extra gain that comes in only when this range gets loud. Negative tames harsh moments, zero switches it off.");
                knobs[4] = make (Eq::dynThreshold, "Dyn Threshold", "Level inside the band where the dynamic part begins.");
            }
            resized();
        }

        PluginProcessor& processor;
        const int slot;
        int selected = 2;
        Eq::BandType shownType = Eq::BandType::bell;

        EqGraph graph;
        Plate plate;
        juce::TextButton previous { "<" }, next { ">" };
        std::unique_ptr<PowerButton> power;
        juce::ComboBox typeBox;
        std::unique_ptr<juce::ComboBoxParameterAttachment> typeAttachment;
        std::array<std::unique_ptr<Knob>, 5> knobs;
    };
} // namespace

std::unique_ptr<ModulePanel> createEqPanel (PluginProcessor& p, int slot) { return std::make_unique<EqPanel> (p, slot); }

} // namespace bgvl::ui
