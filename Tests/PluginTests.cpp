#include "Plugin/PluginProcessor.h"
#include "Modules/DeEsser.h"
#include "Modules/Delay.h"
#include "Modules/ParametricEq.h"
#include "Modules/Reverb.h"
#include "UI/Editor.h"

#include "TrackSignals.h"
#include "TestFramework.h"

#include <fstream>
#include <set>
#include <thread>

#if JUCE_WINDOWS
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#endif

using namespace bgvl;
using sig::Buffer;
using test::check;
using test::info;

namespace
{
    using Audio = juce::AudioBuffer<float>;
    using Stereo = std::array<Buffer, 2>;

    /// What a plugin host does before playback.
    void prepare (PluginProcessor& p, double rate, int blockSize)
    {
        p.setRateAndBufferSizeDetails (rate, blockSize);
        p.prepareToPlay (rate, blockSize);
    }

    void layOut (PluginProcessor& p, int inputs, int outputs)
    {
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (juce::AudioChannelSet::canonicalChannelSet (inputs));
        while (layout.inputBuses.size() < p.getBusCount (true)) layout.inputBuses.add (juce::AudioChannelSet::disabled());
        layout.outputBuses.add (juce::AudioChannelSet::canonicalChannelSet (outputs));
        if (! p.setBusesLayout (layout)) check (false, "layout %d in, %d out refused", inputs, outputs);
    }

    /// Runs `input` through the plugin. The callback may act between blocks.
    Audio render (PluginProcessor& p, const Buffer& left, const Buffer& right, int blockSize, const std::function<void (int)>& between = {})
    {
        const int channels = std::max (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), length = (int) left.size();
        Audio whole (channels, length);
        whole.clear();
        whole.copyFrom (0, 0, left.data(), length);
        if (p.getTotalNumInputChannels() > 1) whole.copyFrom (1, 0, right.data(), length);
        juce::MidiBuffer midi;
        for (int at = 0; at < length; at += blockSize)
        {
            if (between) between (at);
            Audio block (whole.getArrayOfWritePointers(), channels, at, std::min (blockSize, length - at));
            p.processBlock (block, midi);
        }
        return whole;
    }

    /// Every buffer goes to an input of its own. Returns the output.
    Stereo renderTracks (PluginProcessor& p, const std::vector<Buffer>& tracks, int blockSize = 512)
    {
        const int length = (int) tracks.front().size(), channels = std::max (p.getTotalNumInputChannels(), 2);
        Stereo out { Buffer (tracks.front().size()), Buffer (tracks.front().size()) };
        juce::MidiBuffer midi;
        for (int at = 0; at < length; at += blockSize)
        {
            const int n = std::min (blockSize, length - at);
            Audio block (channels, n);
            block.clear();
            for (std::size_t t = 0; t < tracks.size(); ++t)
                for (int ch = 0; ch < p.getChannelCountOfBus (true, (int) t); ++ch) block.copyFrom (p.getChannelIndexInProcessBlockBuffer (true, (int) t, ch), 0, tracks[t].data() + at, n);
            p.processBlock (block, midi);
            for (int ch = 0; ch < 2; ++ch) std::copy_n (block.getReadPointer (std::min (ch, p.getTotalNumOutputChannels() - 1)), n, out[(std::size_t) ch].begin() + at);
        }
        return out;
    }

    bool identical (const Audio& a, const Audio& b)
    {
        if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples()) return false;
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            if (! std::equal (a.getReadPointer (ch), a.getReadPointer (ch) + a.getNumSamples(), b.getReadPointer (ch))) return false;
        return true;
    }

    std::vector<SlotParameter*> allParameters (PluginProcessor& p)
    {
        std::vector<SlotParameter*> all;
        for (auto* base : p.getParameters()) if (auto* s = dynamic_cast<SlotParameter*> (base)) all.push_back (s);
        return all;
    }

    std::vector<int> movableSlots (PluginProcessor& p)
    {
        std::vector<int> v;
        for (int i = 0; i < p.modules().size(); ++i) if (p.modules()[i].info().movable) v.push_back (i);
        return v;
    }

    void randomise (PluginProcessor& p, std::mt19937& rng)
    {
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        for (auto* q : allParameters (p)) if (q->getParameterID() != "bypass") q->setValueNotifyingHost (u (rng));
        auto slots = movableSlots (p);
        std::shuffle (slots.begin(), slots.end(), rng);
        Routing r;
        auto next = slots.begin();
        const auto take = [&] (std::size_t n) { std::vector<int> v (next, next + (std::ptrdiff_t) std::min<std::size_t> (n, (std::size_t) (slots.end() - next))); next += (std::ptrdiff_t) v.size(); return v; };
        r.main = take (1 + rng() % 9);
        for (auto& lane : r.lanes) if (rng() % 2) lane = { true, take (rng() % 4), rng() % 3 ? r.main[rng() % r.main.size()] : Routing::kFromInput };
        p.setRouting (r);
        p.setQuality (rng() % 2 ? Quality::mix : Quality::live);
    }

    /// Delivers pending asynchronous calls, as a host's message loop would.
    void pumpMessages()
    {
       #if JUCE_WINDOWS
        for (int i = 0; i < 20; ++i)
        {
            MSG m;
            while (PeekMessageW (&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage (&m); DispatchMessageW (&m); }
            juce::Thread::sleep (2);
        }
       #endif
    }

    /// First match in the tree below `parent`, or null.
    juce::Component* findComponent (juce::Component& parent, const std::function<bool (juce::Component&)>& matches)
    {
        for (auto* c : parent.getChildren())
        {
            if (matches (*c)) return c;
            if (auto* const inside = findComponent (*c, matches)) return inside;
        }
        return nullptr;
    }

    /// Closes a window in the order a host wrapper does.
    void closeEditor (PluginProcessor& p, std::unique_ptr<juce::AudioProcessorEditor>& editor)
    {
        p.editorBeingDeleted (editor.get());
        editor.reset();
    }

    /// A session saved by milestone 1. Projects made with it exist, so this file
    /// must keep loading exactly and must never be regenerated.
    const juce::File oldSession { juce::String (BGVL_TEST_DIR) + "/session_schema_1.xml" };

    const juce::File contractFile { juce::String (BGVL_TEST_DIR) + "/parameter_contract.txt" };

    juce::StringArray currentContract (PluginProcessor& p)
    {
        juce::StringArray lines;
        for (auto* q : allParameters (p))
        {
            const auto& s = q->spec();
            juce::StringArray choices;
            for (const auto& c : s.choices) choices.add (c);
            lines.add (q->getParameterID() + " | " + juce::String (s.min) + " .. " + juce::String (s.max)
                       + (s.scale == ParamSpec::Scale::logarithmic ? " log" : " lin") + (choices.isEmpty() ? juce::String() : " | " + choices.joinIntoString (", ")));
        }
        return lines;
    }
}

TEST_GROUP ("parameters")
{
    PluginProcessor p;
    const auto all = allParameters (p);
    check (all.size() == (std::size_t) p.getParameters().size(), "%d host parameters, all bound to the engine", (int) all.size());

    if (juce::SystemStats::getEnvironmentVariable ("BGVL_WRITE_CONTRACT", {}).isNotEmpty())
        contractFile.replaceWithText (currentContract (p).joinIntoString ("\n") + "\n", false, false, "\n");

    juce::StringArray saved;
    saved.addLines (contractFile.loadFileAsString());
    saved.removeEmptyStrings();
    const auto now = currentContract (p);
    int broken = 0, unlisted = 0;
    for (const auto& line : saved) if (! now.contains (line)) { ++broken; info ("changed or missing: %s", line.toRawUTF8()); }
    for (const auto& line : now) if (! saved.contains (line)) { ++unlisted; info ("not in the contract file yet: %s", line.toRawUTF8()); }
    check (! saved.isEmpty() && broken == 0 && unlisted == 0, "IDs, ranges and choices match the saved contract (%d entries)", saved.size());

    std::set<int> hostIds;
    for (auto* q : all) hostIds.insert (q->getParameterID().hashCode() & 0x7fffffff);
    check (hostIds.size() == all.size(), "no two parameters share a VST3 ID");

    std::set<juce::String> names;
    int clumsy = 0;
    for (auto* q : all)
    {
        const auto words = juce::StringArray::fromTokens (q->getName (128), " ", {});
        for (int i = 1; i < words.size(); ++i) clumsy += words[i] == words[i - 1];
        names.insert (q->getName (128));
    }
    check (names.size() == all.size() && clumsy == 0, "every name in the host's automation list is unique and has no doubled words");

    int badRoundTrip = 0, badText = 0;
    for (auto* q : all)
        for (int i = 0; i <= 20; ++i)
        {
            const float n = (float) i / 20.0f, v = q->spec().fromNormalised (n);
            const float back = q->spec().fromNormalised (q->spec().toNormalised (v));
            if (std::abs (back - v) > 1.0e-4f * std::max (1.0f, std::abs (v))) ++badRoundTrip;
            // Reading a shown text back must land within the shown precision.
            const float typed = q->spec().fromNormalised (q->getValueForText (SlotParameter::describe (q->spec(), v)));
            const float precision = q->spec().unit == "Hz" && v >= 1000.0f ? (v < 10000.0f ? 5.1f : 51.0f) : 0.51f * std::pow (10.0f, (float) -q->spec().decimals);
            if (std::abs (typed - v) > precision) { ++badText; info ("%s: %g shown as \"%s\" reads back as %g", q->getParameterID().toRawUTF8(), v, SlotParameter::describe (q->spec(), v).toRawUTF8(), typed); }
        }
    check (badRoundTrip == 0 && badText == 0, "values survive host scaling and typing (%d checked)", (int) all.size() * 21);
}

TEST_GROUP ("session")
{
    std::mt19937 rng (21);
    const double rate = 48000.0;
    const Buffer l = sig::phrase (rate, 1.0), r = sig::noise (0.1, 1.0, rate);

    int sameValues = 0, sameChain = 0, sameAudio = 0;
    constexpr int kTrials = 25;
    for (int trial = 0; trial < kTrials; ++trial)
    {
        PluginProcessor a;
        randomise (a, rng);
        juce::MemoryBlock data;
        a.getStateInformation (data);

        PluginProcessor b;
        randomise (b, rng); // Loading must replace everything, not add to it.
        b.setStateInformation (data.getData(), (int) data.getSize());

        const auto pa = allParameters (a), pb = allParameters (b);
        bool same = true;
        for (std::size_t i = 0; i < pa.size(); ++i) same = same && pa[i]->natural() == pb[i]->natural();
        sameValues += same;
        sameChain += a.routing() == b.routing() && a.quality() == b.quality();

        prepare (a, rate, 256);
        prepare (b, rate, 256);
        sameAudio += a.getLatencySamples() == b.getLatencySamples() && identical (render (a, l, r, 256), render (b, l, r, 256));
    }
    check (sameValues == kTrials, "%d of %d random sessions: every value identical after save and load", sameValues, kTrials);
    check (sameChain == kTrials, "%d of %d: module order, parallel lanes and mode identical", sameChain, kTrials);
    check (sameAudio == kTrials, "%d of %d: rendered audio bit-identical", sameAudio, kTrials);

    if (! oldSession.existsAsFile() && juce::SystemStats::getEnvironmentVariable ("BGVL_WRITE_CONTRACT", {}).isNotEmpty())
    {
        PluginProcessor p;
        std::mt19937 fixed (1);
        randomise (p, fixed);
        p.captureSession().toXml()->writeTo (oldSession);
    }
    if (const auto xml = juce::parseXML (oldSession); xml != nullptr)
    {
        PluginProcessor p;
        juce::MemoryBlock data;
        juce::AudioProcessor::copyXmlToBinary (*xml, data);
        p.setStateInformation (data.getData(), (int) data.getSize());

        int values = 0, wrong = 0;
        for (const auto* e : xml->getChildByName ("params")->getChildIterator())
        {
            const auto* const q = p.findParameter (e->getStringAttribute ("id"));
            ++values;
            if (q == nullptr || std::abs (q->natural() - e->getStringAttribute ("v").getFloatValue()) > 1.0e-5f * std::max (1.0f, std::abs (q->natural()))) ++wrong;
        }
        std::vector<int> order;
        for (const auto* e : xml->getChildByName ("chain")->getChildIterator()) order.push_back (p.modules().find (e->getStringAttribute ("slot").toStdString()));
        check (values >= 151 && wrong == 0 && ! p.advancedView && p.chainOrder() == order && p.routing() == Routing { order, {} } && (p.quality() == Quality::live) == (xml->getStringAttribute ("mode") == "live"),
               "the stored milestone 1 session loads exactly and opens in the simple view: %d values, %d modules in order", values, (int) order.size());
    }
    else check (false, "the stored milestone 1 session is missing");

    const auto load = [] (PluginProcessor& p, const char* xml)
    {
        juce::MemoryBlock data;
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (juce::String (xml)), data);
        p.setStateInformation (data.getData(), (int) data.getSize());
    };
    {
        PluginProcessor p;
        load (p, R"(<BGVOCALLAB schema="1" mode="live"><chain><module kind="internal" slot="fet.2"/><module kind="hosted" slot="something"/>
                    <module kind="internal" slot="future.9"/><module kind="internal" slot="fet.2"/><module kind="internal" slot="output"/><module slot="eq.1"/></chain>
                    <params><p id="fet.2.threshold" v="-33.25"/><p id="fet.2.not_yet" v="1"/><p id="fet.2.attack" v="nan"/><p id="fet.2.release" v="1e9"/></params></BGVOCALLAB>)");
        const std::vector<int> expected { p.modules().find ("fet.2"), p.modules().find ("eq.1") };
        check (p.chainOrder() == expected && p.quality() == Quality::live, "a session from another version: known modules load, unknown, repeated and fixed ones are skipped");
        check (p.findParameter ("fet.2.threshold")->natural() == -33.25f && p.findParameter ("fet.2.attack")->natural() == 0.4f && p.findParameter ("fet.2.release")->natural() == 1100.0f,
               "missing or broken values fall back to defaults, wild ones are limited");
        check (p.findParameter ("eq.2.b7.gain")->natural() == 0.0f, "values absent from the session use parameter defaults, not the starting patch");
    }
    {
        PluginProcessor p;
        const auto before = p.captureSession().toXml()->toString();
        const char junk[] = "this is not a session at all, just some bytes";
        p.setStateInformation (junk, sizeof junk);
        p.setStateInformation (nullptr, 0);
        load (p, "<SOMEONE_ELSE><chain/></SOMEONE_ELSE>");
        juce::MemoryBlock cut;
        p.getStateInformation (cut);
        cut.setSize (cut.getSize() / 3);
        p.setStateInformation (cut.getData(), (int) cut.getSize());
        check (p.captureSession().toXml()->toString() == before, "damaged or foreign data leaves the current settings alone");
    }
    {
        PluginProcessor p;
        juce::MemoryBlock data;
        p.getStateInformation (data);
        info ("a saved session takes %.1f KB", (double) data.getSize() / 1024.0);
    }
}

TEST_GROUP ("host")
{
    for (const auto& [in, out] : { std::pair { 1, 1 }, std::pair { 1, 2 }, std::pair { 2, 2 } })
        for (const double rate : { 44100.0, 96000.0 })
        {
            PluginProcessor p;
            layOut (p, in, out);
            prepare (p, rate, 512);
            p.bypassParameter().setValueNotifyingHost (1.0f);
            prepare (p, rate, 512);
            const Buffer l = sig::noise (0.8, 0.3, rate, 1), r = sig::noise (0.8, 0.3, rate, 2);
            const auto y = render (p, l, r, 441);
            const int latency = p.getLatencySamples();
            double d = 0.0;
            for (int ch = 0; ch < out; ++ch)
            {
                const Buffer shown (y.getReadPointer (ch), y.getReadPointer (ch) + y.getNumSamples());
                d = std::max (d, sig::maxDifference (in > 1 && ch > 0 ? r : l, shown, latency));
            }
            check (d == 0.0, "%d in, %d out, %6.0f Hz: host bypass is the input %d samples later, bit for bit", in, out, rate, latency);
        }

    PluginProcessor p;
    juce::AudioProcessor::BusesLayout bad;
    bad.inputBuses.add (juce::AudioChannelSet::stereo());
    while (bad.inputBuses.size() < kTracks) bad.inputBuses.add (juce::AudioChannelSet::disabled());
    bad.outputBuses.add (juce::AudioChannelSet::mono());
    check (! p.checkBusesLayoutSupported (bad), "stereo in, mono out is refused");

    {
        // Automation at the playback position and loaded sessions arrive between
        // prepare and the first block. They must hold from the first sample.
        const auto change = [] (PluginProcessor& q)
        {
            q.findParameter ("output.gain")->setNatural (-12.0f);
            q.findParameter ("fet.1.makeup")->setNatural (9.0f);
            q.findParameter ("eq.1.b3.gain")->setNatural (-8.0f);
            q.setChainOrder ({ q.modules().find ("fet.1"), q.modules().find ("eq.1") });
            q.setQuality (Quality::live);
        };
        const Buffer v = sig::phrase (48000.0, 0.5);
        PluginProcessor early, late;
        change (early);
        prepare (early, 48000.0, 256);
        prepare (late, 48000.0, 256);
        change (late);
        const auto expected = render (early, v, v, 256);
        check (identical (expected, render (late, v, v, 256)), "settings that arrive after prepare hold from the first sample");
        late.reset();
        check (identical (expected, render (late, v, v, 256)), "after a reset the plugin starts clean, bit for bit like a new one");
    }

    // What the starting patch does to a voice at the level it is built for.
    prepare (p, 48000.0, 512);
    Buffer voice = sig::phrase (48000.0, 4.0);
    sig::scaleToPeak (voice, 0.355); // -9 dBFS
    float reduction = 0.0f, essing = 0.0f;
    MeterReader fetReader, esserReader;
    auto& modules = p.modules();
    const auto y = render (p, voice, voice, 512, [&] (int)
    {
        fetReader.advance (modules[modules.find ("fet.1")].track, 512.0 / 48000.0, [&] (const MeterTrack::Step& s) { reduction = std::max (reduction, s.reductionDb); });
        esserReader.advance (modules[modules.find ("deess.1")].track, 512.0 / 48000.0, [&] (const MeterTrack::Step& s) { essing = std::max (essing, s.reductionDb); });
    });
    const double change = sig::rmsDb (y.getReadPointer (0), voice.size()) - sig::rmsDb (voice.data(), voice.size());
    info ("starting patch on a synthetic voice peaking at -9 dBFS: level %+.1f dB, compressor up to %.1f dB, de-esser up to %.1f dB, output peak %.1f dBFS",
          change, reduction, essing, sig::db (sig::peakOf (y.getReadPointer (0), voice.size())));
    check (reduction > 2.0f && reduction < 9.0f && std::abs (change) < 4.0, "the starting patch works but does not crush or jump in level");
}

namespace
{
    /// Loudness with the ear's weighting, so that thin and full sounds compare fairly.
    double loudnessDb (const float* x, std::size_t n, double rate)
    {
        SvfState a, b;
        const auto low  = SvfCoeffs::from (design::highPass (2 * sig::kPi * 60.0 / rate, 0.5));
        const auto high = SvfCoeffs::from (design::highShelf (2 * sig::kPi * 1700.0 / rate, 0.707, 4.0));
        double sum = 0.0;
        for (std::size_t i = 0; i < n; ++i)
        {
            const double y = b.process (a.process (x[i], low), high);
            if (i > n / 8) sum += y * y;
        }
        return 10.0 * std::log10 (sum / (double) (n - n / 8) + 1.0e-20);
    }

    const juce::File& scratchPresets()
    {
        static const auto f = juce::File::getCurrentWorkingDirectory().getChildFile ("test_presets");
        return f;
    }
}

TEST_GROUP ("tracks")
{
    using T = TrackStrip;
    using Set = juce::AudioChannelSet;
    const double rate = 48000.0;
    const Buffer voice = sig::phrase (rate, 2.0), other = sig::vowel (220.0, 0.2, 2.0, rate);
    {
        PluginProcessor p;
        check (p.getBusCount (true) == kTracks && p.getTotalNumInputChannels() == 16 && p.getTotalNumOutputChannels() == 2, "%d stereo inputs, one stereo output", p.getBusCount (true));
        int right = 0, wrong = 0;
        const auto offer = [&] (Set main, Set extra, Set out, bool expected)
        {
            juce::AudioProcessor::BusesLayout l;
            l.inputBuses.add (main);
            for (int t = 1; t < kTracks; ++t) l.inputBuses.add (t % 2 ? extra : Set::stereo());
            l.outputBuses.add (out);
            (p.checkBusesLayoutSupported (l) == expected ? right : wrong)++;
        };
        for (const auto& extra : { Set::mono(), Set::stereo(), Set::disabled() }) { offer (Set::stereo(), extra, Set::stereo(), true); offer (Set::mono(), extra, Set::stereo(), true); offer (Set::mono(), extra, Set::mono(), true); }
        offer (Set::stereo(), Set::create5point1(), Set::stereo(), false);
        offer (Set::disabled(), Set::stereo(), Set::stereo(), false);
        check (wrong == 0, "mono, stereo and switched off extra inputs work, surround does not (%d layouts)", right);
    }
    {
        // Whoever does not use the new inputs hears no difference.
        PluginProcessor with, without;
        layOut (without, 2, 2);
        prepare (with, rate, 512); prepare (without, rate, 512);
        check (renderTracks (with, { voice }) == renderTracks (without, { voice }), "silent extra inputs: bit-identical to a plugin without them");
    }
    {
        double worst = 0.0;
        for (int t = 1; t < kTracks; ++t)
        {
            PluginProcessor p;
            prepare (p, rate, 512);
            std::vector<Buffer> in ((std::size_t) t + 1, Buffer (other.size()));
            in.back() = other;
            const auto before = renderTracks (p, in);
            p.trackParameter (t, T::input).setNatural (-9.0f);
            const auto after = renderTracks (p, in);
            const auto level = [] (const Buffer& x) { return sig::rmsDb (x.data() + 48000, 40000); };
            worst = std::max ({ worst, std::abs (level (after[0]) - level (before[0]) + 9.0), std::abs (level (before[0]) - level (other)) });
            if (t == kTracks - 1) check (p.wasTrackHeard (t) && ! p.wasTrackHeard (1), "the plugin notices which inputs are used");
        }
        check (worst < 0.05, "tracks 2 to 8 each arrive on their own input and follow their own input volume within %.3f dB", worst);
    }
    {
        PluginProcessor p;
        prepare (p, rate, 512);
        p.trackParameter (1, T::input).setNatural (-20.0f);
        p.bypassParameter().setNatural (1.0f);
        const int latency = p.getLatencySamples();
        const auto y = renderTracks (p, { voice, other });
        Buffer sum = voice;
        for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += other[i];
        check (sig::maxDifference (sum, y[0], latency, 24000) == 0.0, "Bypass: the untouched sum of all tracks, %d samples late", latency);
    }
    {
        PluginProcessor p;
        juce::AudioProcessor::BusesLayout l;
        l.inputBuses.add (Set::mono());
        for (int t = 1; t < kTracks; ++t) l.inputBuses.add (t == 1 ? Set::disabled() : t == 2 ? Set::mono() : Set::stereo());
        l.outputBuses.add (Set::stereo());
        check (p.setBusesLayout (l), "mono lead, input 2 off, mono input 3");
        prepare (p, rate, 512);
        const Buffer quiet (other.size());
        const auto y = renderTracks (p, { quiet, quiet, other, quiet });
        check (std::abs (sig::rmsDb (y[0].data() + 48000, 40000) - sig::rmsDb (other.data() + 48000, 40000)) < 0.05 && y[0] == y[1], "the mono track arrives on both sides");
        check (! p.isTrackConnected (1) && p.isTrackConnected (2), "and input 2 is known to be off");
    }
    {
        PluginProcessor a, b;
        std::mt19937 rng (12);
        randomise (a, rng);
        auto easy = a.easyMix();
        easy.mode = 2; easy.mix = -1; easy.gain = 3; easy.fx = -1; easy.level = 4;
        easy.inputs[easymix::doubles] = -4.25f;
        easy.readings[3] = { true, -20.5f, -10.25f, 12.0f, -3.0f, -15.0f, -21.0f, 8.5f };
        a.setEasyMix (easy);
        a.tracksView = true;
        juce::MemoryBlock data;
        a.getStateInformation (data);
        b.setStateInformation (data.getData(), (int) data.getSize());
        int wrong = 0;
        for (int t = 0; t < kTracks; ++t) for (int i = 0; i < T::numParams; ++i) wrong += a.trackParameter (t, i).natural() != b.trackParameter (t, i).natural();
        for (int i = 0; i < GlobalFx::numParams; ++i) wrong += a.globalParameter (i).natural() != b.globalParameter (i).natural();
        const auto got = b.easyMix();
        check (wrong == 0 && b.tracksView, "a session keeps all track and global settings, and the view");
        check (got.mode == 2 && got.mix == -1 && got.gain == 3 && got.fx == -1 && got.level == 4 && got.inputs == easy.inputs && got.readings[3].heard && got.readings[3].peak == -10.25f && ! got.readings[2].heard, "and what Easy Mix was asked for and heard");

        const float input = b.trackParameter (4, T::input).natural();
        b.loadPreset (presets::factoryChains()[6]);
        check (b.trackParameter (4, T::input).natural() == input, "another style leaves the tracks alone");
        const auto old = juce::parseXML (oldSession);
        juce::MemoryBlock saved;
        juce::AudioProcessor::copyXmlToBinary (*old, saved);
        b.setStateInformation (saved.getData(), (int) saved.getSize());
        int changed = 0;
        for (int t = 0; t < kTracks; ++t) for (int i = 0; i < T::numParams; ++i) changed += b.trackParameter (t, i).natural() != b.trackParameter (t, i).spec().def;
        for (int i = 0; i < GlobalFx::numParams; ++i) changed += b.globalParameter (i).natural() != b.globalParameter (i).spec().def;
        check (changed == 0, "a project from before the tracks existed opens with all of them neutral");
    }
}

namespace
{
    /// A song in a host that connects tracks, without the host.
    struct FakeSong final : HostTracks
    {
        std::vector<Track> tracks;
        int connections = 0;

        static std::unique_ptr<FakeSong> with (std::initializer_list<const char*> names)
        {
            auto s = std::make_unique<FakeSong>();
            for (const auto* n : names) s->tracks.push_back ({ "id" + juce::String (s->tracks.size()), juce::String::fromUTF8 (n), -1, true, false, false });
            s->tracks.push_back ({ "own", "Vocal Mix", -1, false, true, false });
            return s;
        }
        std::vector<Track> list() override { return tracks; }
        bool connect (const std::vector<juce::String>& ids, const std::function<void()>& after) override
        {
            ++connections;
            const auto wanted = [&] (const juce::String& id) { return std::find (ids.begin(), ids.end(), id) != ids.end(); };
            std::array<bool, kTracks> taken {};
            for (auto& t : tracks) if (t.input >= 0) { if (wanted (t.id)) taken[(std::size_t) t.input] = true; else t.input = -1; }
            for (const auto& id : ids)
                for (auto& t : tracks)
                    if (t.id == id && t.input < 0)
                    {
                        const auto place = std::find (taken.begin(), taken.end(), false);
                        if (place == taken.end()) return false;
                        *place = true;
                        t.input = (int) (place - taken.begin());
                    }
            after();
            return true;
        }
    };
}

TEST_GROUP ("song-tracks")
{
    using T = TrackStrip;
    {
        const std::pair<const char*, int> names[] { { "Lead Vocal", 0 }, { "lead_vox 2", 0 }, { "LV", 0 }, { "Водещ глас", 0 }, { "Main Vox", 0 }, { "Dub L", 1 }, { "Double 2", 1 }, { "Дубъл", 1 }, { "Harmony high", 2 }, { "BGV 1", 2 }, { "Backs", 2 },
            { "Бек вокал", 2 }, { "Ad libs", 3 }, { "Adlib_01", 3 }, { "АДЛИБИ", 3 }, { "Choir", 4 }, { "Хор", 4 }, { "Vox 3", -1 }, { "Lead Synth", -1 }, { "Kick", -1 }, { "Playback", -1 }, { "Backing Track Beat", -1 }, { "Audio 7", -1 } };
        int wrong = 0;
        for (const auto& [name, role] : names)
        {
            const auto got = HostTracks::roleFromName (juce::String::fromUTF8 (name));
            if ((got ? (int) *got : -1) != role) { ++wrong; info ("%s is read as %d", name, got ? (int) *got : -1); }
        }
        check (wrong == 0, "%d track names in English and Bulgarian are understood", (int) std::size (names));
    }
    {
        PluginProcessor p;
        auto song = FakeSong::with ({ "Drums", "Dub L", "Lead Vocal", "808 Bass", "Dub R", "Adlibs", "Harmony" });
        auto& s = *song;
        p.setHostTracks (std::move (song));
        check (p.offerTracks() == PluginProcessor::Offer::connected && s.tracks[2].input == 0 && s.tracks[0].input == -1 && s.tracks[3].input == -1 && s.tracks[1].input > 0 && s.tracks[6].input > 0, "an empty mix track takes in the five vocals by itself, the lead first, and leaves drums and bass alone");
        const auto role = [&] (int song2) { return (int) p.trackParameter (s.tracks[(std::size_t) song2].input, T::role).natural(); };
        check (p.isMain (0) && ! p.isMain (1) && role (1) == 1 && role (5) == 3 && role (6) == 2, "the names decide who is main, double, ad-lib and harmony");
        check (p.offerTracks() == PluginProcessor::Offer::nothing && s.connections == 1, "it happens only once");
        for (auto& t : s.tracks) t.input = -1;
        juce::MemoryBlock data;
        p.getStateInformation (data);
        PluginProcessor q;
        q.setStateInformation (data.getData(), (int) data.getSize());
        auto again = FakeSong::with ({ "Lead Vocal" });
        q.setHostTracks (std::move (again));
        check (q.offerTracks() == PluginProcessor::Offer::nothing, "and not again after the project was opened, even if it was undone");
    }
    {
        PluginProcessor p;
        auto song = FakeSong::with ({ "Audio 1", "Audio 2" });
        auto& s = *song;
        p.setHostTracks (std::move (song));
        check (p.offerTracks() == PluginProcessor::Offer::ask && s.connections == 0, "names that say nothing: it asks and changes nothing");

        PluginProcessor q;
        auto own = FakeSong::with ({ "Lead Vocal", "Dub" });
        auto& o = *own;
        o.tracks.back().audio = true;
        q.setHostTracks (std::move (own));
        check (q.offerTracks() == PluginProcessor::Offer::ask && o.connections == 0, "on a track with a voice of its own it asks too");

        PluginProcessor r;
        auto many = FakeSong::with ({ "Vox 1", "Vox 2", "Vox 3", "Vox 4", "Vox 5", "Vox 6", "Vox 7", "Vox 8", "Vox 9", "Lead" });
        auto& m = *many;
        r.setHostTracks (std::move (many));
        const auto advice = HostTracks::suggest (m.list());
        check (r.offerTracks() == PluginProcessor::Offer::ask && advice.ids.size() == 8 && advice.ids.front() == "id9", "more than eight vocals: it asks which ones, and never leaves out the lead");
        PluginProcessor none;
        check (none.offerTracks() == PluginProcessor::Offer::nothing && none.hostTracks().list().empty(), "a program that gives no list: nothing happens");
    }
    {
        // The user's choice of the main voice wins over what Easy Mix hears.
        const auto song = sig::song (8.0);
        PluginProcessor p;
        prepare (p, sig::kSongRate, 512);
        p.setMain (0, false);
        p.setMain (2, true);
        p.startEasyListening();
        renderTracks (p, song);
        p.finishEasyListening();
        p.applyEasyMix();
        check (p.isMain (2) && ! p.isMain (0) && p.trackParameter (0, T::pan).natural() != 0.0f && p.trackParameter (2, T::pan).natural() == 0.0f, "track 3 as the main voice: in the middle and through the style, track 1 goes to the side");
        const auto alone = [&] (int t)
        {
            for (int k = 0; k < 6; ++k) p.trackParameter (k, T::solo).setNatural (k == t ? 1.0f : 0.0f);
            p.reset();
            return sig::loudness (renderTracks (p, song)[0]);
        };
        const float back = alone (0) - alone (2);
        check (back < -7.0f && back > -14.0f, "and the former lead is now %.1f dB behind it", -back);
        juce::MemoryBlock data;
        p.getStateInformation (data);
        PluginProcessor q;
        q.setStateInformation (data.getData(), (int) data.getSize());
        check (q.isMain (2) && ! q.isMain (0) && q.captureSession().mainsChosen, "the choice is saved with the project");
    }
}

TEST_GROUP ("chains")
{
    using T = TrackStrip;
    /// Plugins on the tracks, with the compressor's meter moving.
    struct Treated final : HostTracks
    {
        std::vector<Track> list() override { return {}; }
        bool connect (const std::vector<juce::String>&, const std::function<void()>&) override { return false; }
        std::vector<chainreader::Plugin> chain (int input) override
        {
            if (! there || input > 1) return {};
            const auto make = [] (const char* name, std::vector<std::pair<std::string, std::string>> s)
            {
                chainreader::Plugin p;
                p.name = name;
                for (auto& x : s) p.controls.push_back (x.first);
                p.text = [s] (int i) { return s[(std::size_t) i].second; };
                return p;
            };
            return { make ("VST3: Auto-Tune Pro (Antares)", { { "Key", "A" } }), make ("VST3: Pro-C 2 (FabFilter)", { { "Threshold", "0.00 dB" }, { "Ratio", "4.00:1" } }), make ("VST3: Pro-DS (FabFilter)", { { "Range", "6.00 dB" } }) };
        }
        std::vector<float> reductions (int input) override { return there && input < 2 ? std::vector<float> { -1.0f, 6.0f, 2.0f } : std::vector<float>(); }
        bool there = true;
    };
    const auto song = sig::song (8.0);
    const auto run = [&] (PluginProcessor& p, bool there, bool use)
    {
        auto host = std::make_unique<Treated>();
        host->there = there;
        p.setHostTracks (std::move (host));
        prepare (p, sig::kSongRate, 512);
        for (const auto& preset : presets::factoryChains()) if (preset.name.contains ("Trap")) { p.loadPreset (preset); break; }
        auto e = p.easyMix();
        e.chains = use;
        p.setEasyMix (e);
        p.startEasyListening();
        for (int i = 0; i < 20; ++i) p.watchReductions();
        renderTracks (p, song);
        p.finishEasyListening();
        p.applyEasyMix();
    };
    const auto moduleOf = [] (PluginProcessor& p, ModuleType type) { for (const int slot : p.routing().main) if (p.modules()[slot].info().type == type) return slot; return -1; };
    PluginProcessor plain, around, ignoring;
    run (plain, false, true); run (around, true, true); run (ignoring, true, false);
    const auto v = [] (PluginProcessor& p, int t, T::Param q) { return p.trackParameter (t, q).natural(); };
    check (around.chainOf (0).plugins.size() == 3 && around.chainOf (0).plugins[1].measured && std::abs (around.chainOf (0).compression - 6.0f) < 0.01f, "the compressor's own meter is used: %.1f dB", around.chainOf (0).compression);
    check (v (around, 1, T::deEss) == 0.0f && v (plain, 1, T::deEss) > 5.0f && v (around, 1, T::comp) < 0.3f * v (plain, 1, T::comp), "the treated double gets less: compression %.0f %% instead of %.0f %%", v (around, 1, T::comp), v (plain, 1, T::comp));
    check (v (around, 2, T::comp) == v (plain, 2, T::comp), "the untreated one the same as always");
    check (v (ignoring, 1, T::comp) == v (plain, 1, T::comp) && v (ignoring, 1, T::deEss) == v (plain, 1, T::deEss), "switched off, the chains change nothing");
    if (const int tune = moduleOf (plain, ModuleType::tune); check (tune >= 0, "the style has a tuner"))
        check (around.amount (tune) == 0.0f && plain.amount (tune) == 1.0f && ignoring.amount (tune) == 1.0f, "the lead already has Auto-Tune, so the style does not tune it again");
    if (const int ess = moduleOf (plain, ModuleType::deEsser); ess >= 0) check (around.amount (ess) == 0.0f && plain.amount (ess) == 1.0f, "nor soften its s again");
    const int tune = moduleOf (around, ModuleType::tune);
    around.applyEasyMix();
    check (tune < 0 || around.amount (tune) == 0.0f, "mixing again does not add up");
    around.undoEasyMix();
    check (tune < 0 || around.amount (tune) == 1.0f, "Undo brings the style's tuner back");
    juce::MemoryBlock data;
    ignoring.getStateInformation (data);
    PluginProcessor q;
    q.setStateInformation (data.getData(), (int) data.getSize());
    check (! q.easyMix().chains && plain.easyMix().chains, "the choice is saved with the project");
}

TEST_GROUP ("easymix")
{
    using T = TrackStrip;
    const auto song = sig::song (8.0);
    PluginProcessor p;
    prepare (p, sig::kSongRate, 512);
    p.startEasyListening();
    renderTracks (p, song);
    const int sang = p.finishEasyListening();
    check (sang == 6, "%d of 6 tracks heard in eight seconds", sang);
    juce::StringArray roles;
    for (int t = 0; t < 6; ++t) roles.add (p.trackParameter (t, T::role).getCurrentValueAsText());
    check (roles.joinIntoString (" ") == "Lead Double Double Harmony Harmony Ad-lib", "roles: %s", roles.joinIntoString (", ").toRawUTF8());

    p.findParameter ("input.trim")->setNatural (4.0f);
    const auto before = p.captureSession().toXml()->toString();
    const auto start = juce::Time::getMillisecondCounterHiRes();
    p.applyEasyMix();
    const double took = juce::Time::getMillisecondCounterHiRes() - start;
    check (took < 400.0, "setting the mix takes %.0f ms", took);
    float low = 100.0f, high = -100.0f;
    const auto readings = p.easyMix().readings;
    for (int t = 0; t < 5; ++t) { const float x = readings[(std::size_t) t].peak + p.trackParameter (t, T::input).natural(); low = std::min (low, x); high = std::max (high, x); }
    check (std::abs (low + 9.0f) < 0.2f && std::abs (high + 9.0f) < 0.2f && p.findParameter ("input.trim")->natural() == 0.0f, "loud words of the first five tracks now arrive between %.1f and %.1f dBFS", low, high);
    bool untouched = true;
    for (const int t : { 6, 7 }) for (int i = 0; i < T::numParams; ++i) untouched = untouched && p.trackParameter (t, i).natural() == p.trackParameter (t, i).spec().def;
    check (untouched, "inputs without a voice stay as they were");
    check (p.canUndoEasyMix(), "it can be undone");
    p.undoEasyMix();
    check (p.captureSession().toXml()->toString() == before && ! p.canUndoEasyMix(), "Undo brings back every value exactly");

    // The balance that leaves the plugin, for every style.
    auto easy = p.easyMix();
    easy.mode = 1;
    p.setEasyMix (easy);
    const float share = 8.0f * std::log10 (2.0f);
    float worst = 0.0f;
    for (std::size_t style = 0; style < presets::factoryChains().size(); style += presets::kRoles * (style < 27 ? 1 : 23)) // All of the first ones, and a few of every kind.
    {
        const auto& preset = presets::factoryChains()[style];
        p.loadPreset (preset);
        for (int t = 0; t < 6; ++t) p.trackParameter (t, T::solo).setNatural (0.0f);
        p.applyEasyMix();
        const auto alone = [&] (int t)
        {
            for (int k = 0; k < 6; ++k) p.trackParameter (k, T::solo).setNatural (k == t ? 1.0f : 0.0f);
            p.reset();
            return sig::loudness (renderTracks (p, song)[0]);
        };
        const float lead = alone (0), backs = alone (1) - lead, wanted = easy.inputs[easymix::doubles] - share;
        worst = std::max (worst, std::abs (backs - wanted));
        info ("%-14s lead %.1f dB, a double %.1f dB below it (wanted %.1f)", juce::String (preset.name).toRawUTF8(), lead, -backs, -wanted);
    }
    check (worst < 3.0f, "in all styles the balance is right within %.1f dB", worst);

    {
        // Without listening it still sets everything but the input volumes.
        PluginProcessor q;
        prepare (q, sig::kSongRate, 512);
        renderTracks (q, { song[0], song[1] });
        auto e = q.easyMix();
        easymix::applyFx (e.inputs, 2);
        q.setEasyMix (e);
        q.applyEasyMix();
        check (q.trackParameter (1, T::comp).natural() > 50.0f && q.trackParameter (1, T::input).natural() == 0.0f && q.trackParameter (2, T::comp).natural() == 0.0f, "a preset without listening: effects set on the tracks in use, input volumes untouched");
        q.startEasyListening();
        renderTracks (q, { Buffer (48000), Buffer (48000) });
        check (q.finishEasyListening() == 0 && q.captureSession().easyMix.inputs == e.inputs, "listening to silence changes nothing");
    }
}

TEST_GROUP ("presets")
{
    const double rate = 48000.0;
    const auto& chains = presets::factoryChains();
    PluginProcessor p;
    p.setQuality (Quality::live);
    prepare (p, rate, 512);

    std::set<juce::String> ids;
    int unknown = 0, outside = 0;
    for (const auto& preset : chains)
    {
        ids.insert (preset.id);
        for (const auto& v : preset.session.values)
        {
            const auto* const q = p.findParameter (v.id);
            if (q == nullptr) { ++unknown; info ("%s: no parameter %s", preset.id.toRawUTF8(), v.id.toRawUTF8()); }
            else if (std::abs (q->spec().clamp (v.value) - v.value) > 1.0e-4f) { ++outside; info ("%s: %s = %g is out of range", preset.id.toRawUTF8(), v.id.toRawUTF8(), v.value); }
        }
        const auto known = [&] (const std::vector<juce::String>& ids) { for (const auto& slot : ids) if (p.modules().find (slot.toStdString()) < 0) ++unknown; };
        known (preset.session.chain);
        for (const auto& lane : preset.session.lanes)
        {
            known (lane.chain);
            if (lane.active && std::find (preset.session.chain.begin(), preset.session.chain.end(), lane.tap) == preset.session.chain.end()) ++unknown;
        }
    }
    int singles = 0;
    for (int slot = 0; slot < p.modules().size(); ++slot)
    {
        const auto& list = presets::factoryModules (p.modules()[slot].info().type);
        singles += (int) list.size();
        for (const auto& preset : list)
            for (const auto& v : preset.values)
            {
                const auto* const q = p.findParameter (juce::String (p.modules()[slot].info().id) + "." + v.id);
                if (q == nullptr) { ++unknown; info ("%s: no parameter %s", preset.name.toRawUTF8(), v.id.toRawUTF8()); }
                else if (std::abs (q->spec().clamp (v.value) - v.value) > 1.0e-4f) { ++outside; info ("%s: %s = %g is out of range", preset.name.toRawUTF8(), v.id.toRawUTF8(), v.value); }
            }
    }
    check (chains.size() == 630 && ids.size() == 630 && unknown == 0 && outside == 0, "%d chain presets and %d module presets: every value exists and is in range", (int) chains.size(), singles);

    // Every chain on the same voice, at the level the presets are made for.
    Buffer voice = sig::phrase (rate, 5.0);
    sig::scaleToPeak (voice, 0.355);
    const double before = loudnessDb (voice.data(), voice.size(), rate);
    const bool print = juce::SystemStats::getEnvironmentVariable ("BGVL_PRINT_LEVELS", {}).isNotEmpty();
    std::vector<Buffer> results;
    double loudest = 0.0, worst = 0.0;
    for (std::size_t i = 0; i < chains.size(); ++i)
    {
        p.loadPreset (chains[i]);
        prepare (p, rate, 512);
        const auto y = render (p, voice, voice, 512);
        if (i % 3 == 0) results.emplace_back (y.getReadPointer (0), y.getReadPointer (0) + y.getNumSamples()); // Leads only: 630 against each other takes minutes.
        const double level = loudnessDb (y.getReadPointer (0), voice.size(), rate) - before, target = i % 3 == 2 ? 0.0 : 3.0;
        worst = std::max (worst, std::abs (level - target));
        loudest = std::max (loudest, (double) y.getMagnitude (0, y.getNumSamples()));
        if (print) info ("LEVEL %s %.2f peak %.1f", chains[i].id.toRawUTF8(), target - level, sig::db (y.getMagnitude (0, y.getNumSamples())));
    }
    check (worst < 0.6, "all leads and hooks end up equally loud, ad-libs 3 dB behind: within %.2f dB", worst);
    check (loudest <= 0.8914, "none goes over the ceiling: highest peak %.1f dBFS", sig::db (loudest));

    // Two presets that sound alike are one too many.
    double closest = 100.0;
    juce::String pair;
    for (std::size_t a = 0; a < results.size(); ++a)
        for (std::size_t b = a + 1; b < results.size(); ++b)
        {
            double dot = 0.0, aa = 0.0, bb = 0.0;
            for (std::size_t n = 24000; n < voice.size(); ++n) { dot += results[a][n] * results[b][n]; aa += results[a][n] * results[a][n]; bb += results[b][n] * results[b][n]; }
            const double difference = 10.0 * std::log10 (1.0 - dot * dot / (aa * bb) + 1.0e-12);
            if (difference < -22.0) info ("too alike: %s and %s, %.1f dB", chains[3 * a].id.toRawUTF8(), chains[3 * b].id.toRawUTF8(), difference);
            if (closest == 100.0 || difference < closest) { closest = difference; pair = chains[3 * a].id + " and " + chains[3 * b].id; }
        }
    check (closest > -22.0, "the two most similar (%s) still differ by %.1f dB of their level", pair.toRawUTF8(), closest);

    // What belongs to the voice and the project stays.
    p.findParameter ("input.trim")->setNatural (5.5f);
    p.findParameter ("output.gain")->setNatural (-3.0f);
    p.findParameter ("output.ceiling")->setNatural (-2.0f);
    p.loadPreset (chains[7]);
    check (p.findParameter ("input.trim")->natural() == 5.5f && p.findParameter ("output.gain")->natural() == -3.0f && p.findParameter ("output.ceiling")->natural() == -2.0f
               && p.quality() == Quality::live && p.presetName() == chains[7].name && ! p.isPresetEdited(),
           "loading a preset leaves the input trim, the output and the mode alone");

    // Amounts.
    const int eq = p.modules().find ("eq.1"), fet = p.modules().find ("fet.1");
    auto& gain = *p.findParameter ("eq.1.b3.gain");
    const float designed = gain.natural(), threshold = p.findParameter ("fet.1.threshold")->natural();
    p.setAmount (eq, 0.5f);
    const float half = gain.natural();
    p.setAmount (eq, 0.0f);
    const float none = gain.natural();
    p.setAmount (eq, 1.0f);
    check (std::abs (half - 0.5f * designed) < 1.0e-4f && none == 0.0f && gain.natural() == designed && ! p.isPresetEdited(),
           "Amount of EQ at 50, 0 and back to 100 %%: gain %.2f, %.2f, %.2f dB", half, none, gain.natural());
    p.setAmount (fet, 0.4f);
    check (p.amount (fet) == 0.4f && ! p.isPresetEdited() && std::abs (p.findParameter ("fet.1.threshold")->natural() - 0.4f * threshold) < 1.0e-3f, "turning a module down is not editing the preset");

    juce::MemoryBlock data;
    p.getStateInformation (data);
    PluginProcessor other;
    other.setStateInformation (data.getData(), (int) data.getSize());
    other.setAmount (fet, 1.0f);
    check (other.presetId() == chains[7].id && std::abs (other.findParameter ("fet.1.threshold")->natural() - threshold) < 1.0e-3f && ! other.isPresetEdited(),
           "the preset and the amounts survive saving: 100 %% brings back the designed threshold");

    p.findParameter ("fet.1.release")->setNatural (777.0f);
    check (p.amount (fet) == 1.0f && p.isPresetEdited(), "after an edit by hand the module counts as 100 %% again and the preset shows as edited");

    // Turning Tune up makes it harder, turning it down blends in the voice as it was sung.
    {
        const int tune = p.modules().find ("tune.1");
        p.loadPreset (chains[3]);
        p.findParameter ("tune.1.key")->setNatural (4.0f);
        const float speed = p.findParameter ("tune.1.speed")->natural();
        p.setAmount (tune, 1.5f);
        const bool hardest = p.findParameter ("tune.1.speed")->natural() == 0.0f && p.findParameter ("tune.1.mix")->natural() == 100.0f;
        p.setAmount (tune, 0.5f);
        const bool halfway = p.findParameter ("tune.1.speed")->natural() == speed && p.findParameter ("tune.1.mix")->natural() == 50.0f;
        p.findParameter ("tune.1.key")->setNatural (7.0f);
        const bool keptAmount = p.amount (tune) == 0.5f && ! p.isPresetEdited();
        p.setAmount (tune, 1.0f);
        p.loadModulePreset (tune, presets::factoryModules (ModuleType::tune)[4]);
        int tuned = 0;
        for (const auto& c : chains) tuned += std::find (c.session.chain.begin(), c.session.chain.end(), juce::String ("tune.1")) != c.session.chain.end();
        check (speed > 0.0f && hardest && halfway && keptAmount && p.findParameter ("tune.1.key")->natural() == 7.0f && ! p.isModulePresetEdited (tune),
               "Amount of Tune: 150 %% is instant, 50 %% is half the mix; the key survives amounts and presets (%d of 30 sounds are tuned)", tuned);
        p.loadPreset (chains[7]);
        p.setAmount (fet, 1.0f);
    }

    // Presets for one module.
    const int reverb = p.modules().find ("reverb.1");
    const auto& spaces = presets::factoryModules (ModuleType::reverb);
    p.loadModulePreset (reverb, spaces[3]);
    const bool loaded = p.modulePresetName (reverb) == spaces[3].name && ! p.isModulePresetEdited (reverb) && p.findParameter ("reverb.1.decay")->natural() == 3.0f;
    p.findParameter ("reverb.1.decay")->setNatural (1.0f);
    check (loaded && p.isModulePresetEdited (reverb), "a module preset loads, and an edit is noticed");

    // The user's own.
    scratchPresets().deleteRecursively();
    presets::setFolder (scratchPresets());
    const bool saved = presets::saveChain (juce::String::fromUTF8 ("\xd0\x9c\xd0\xbe\xd1\x8f\xd1\x82 \xd0\xb3\xd0\xbb\xd0\xb0\xd1\x81"), p.captureSession())
                    && presets::saveModule (ModuleType::reverb, p.captureModule (reverb, "My/Room"));
    const auto mine = presets::userChains();
    const auto myRooms = presets::userModules (ModuleType::reverb);
    PluginProcessor fresh;
    bool same = saved && mine.size() == 1 && myRooms.size() == 1;
    if (same)
    {
        fresh.loadPreset (mine.front());
        for (auto* q : allParameters (p))
            if (const auto id = q->getParameterID(); ! id.startsWith ("input") && ! id.startsWith ("output") && id != "bypass" && id != "tune.1.key" && id != "tune.1.scale")
                same = same && fresh.findParameter (id)->natural() == q->natural();
        same = same && fresh.routing() == p.routing() && fresh.findParameter ("input.trim")->natural() == 0.0f && fresh.findParameter ("tune.1.key")->natural() == 0.0f;
        fresh.loadModulePreset (reverb, myRooms.front());
        same = same && std::abs (fresh.findParameter ("reverb.1.decay")->natural() - 1.0f) < 1.0e-4f;
    }
    check (same, "the user's own presets save and load exactly, also with Cyrillic names, and leave the key alone");
    scratchPresets().deleteRecursively();

    // Lanes ready to use, on an empty beginning.
    {
        PluginProcessor q;
        q.setQuality (Quality::live);
        q.loadPreset (chains[0]);
        prepare (q, rate, 512);
        const auto lanes = [&] { const auto r = q.routing(); return std::count_if (r.lanes.begin(), r.lanes.end(), [] (const auto& l) { return l.active; }); };
        const auto render1 = [&] { prepare (q, rate, 512); return render (q, voice, voice, 512); };
        const auto plain = render1();
        const bool untouched = lanes() == 0 && ! q.isPresetEdited();
        int heard = 0, named = 0;
        for (const auto& t : presets::laneTemplates())
        {
            const int lane = q.addLane (t);
            if (lane < 0) { info ("%s did not fit", t.name.toRawUTF8()); continue; }
            named += t.chain.empty() || q.laneName (lane) == t.name;
            const auto with = render1();
            double difference = 0.0, all = 0.0;
            for (int i = 0; i < with.getNumSamples(); ++i) { const double d = with.getSample (0, i) - plain.getSample (0, i); difference += d * d; all += plain.getSample (0, i) * plain.getSample (0, i); }
            const double added = 10.0 * std::log10 (difference / all + 1.0e-12);
            heard += added > -26.0 && added < -3.0;
            info ("lane \"%s\" adds %.1f dB against the voice", t.name.toRawUTF8(), added);
            q.removeLane (lane);
        }
        const int count = (int) presets::laneTemplates().size();
        check (untouched && heard == count && named == count && lanes() == 0 && identical (plain, render1()), "%d ready-made lanes: each is heard under the voice and leaves nothing behind when removed", count);

        q.addLane (presets::laneTemplates()[0]);
        const bool once = ! q.canAddLane (presets::laneTemplates()[0]);
        const bool edited = q.isPresetEdited();
        q.loadPreset (chains[4 * 3 + 1]);
        check (once && edited && lanes() == 3 && ! q.isPresetEdited(), "a lane needs its modules for itself, counts as an edit, and a style brings its own lanes");
        q.laneParameter (2, 3).setNatural (1.0f);
        const bool muted = ! q.isPresetEdited();
        q.laneParameter (2, 1).setNatural (-30.0f);
        check (muted && q.isPresetEdited(), "muting a lane is not an edit, a new level is");
    }

    // The echo follows the song.
    {
        struct Head final : juce::AudioPlayHead
        {
            juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setBpm (bpm); return i; }
            double bpm = 90.0;
        } head;
        PluginProcessor q;
        q.setPlayHead (&head);
        prepare (q, rate, 512);
        render (q, Buffer (512), Buffer (512), 512);
        auto* const delay = q.modules().as<Delay> (q.modules().find ("delay.1"));
        const double slow = delay->seconds();
        head.bpm = 180.0;
        render (q, Buffer (512), Buffer (512), 512);
        check (std::abs (slow - 60.0 / 90.0) < 1.0e-6 && std::abs (delay->seconds() - 60.0 / 180.0) < 1.0e-6, "a quarter note is %.0f ms at 90 BPM and %.0f ms at 180, as the host says", 1000.0 * slow, 1000.0 * delay->seconds());
        q.setPlayHead (nullptr);
    }
}

TEST_GROUP ("hosting")
{
    // This plugin's own VST3 stands in for another maker's.
    const double rate = 48000.0;
    juce::String problem;
    PluginProcessor p;
    prepare (p, rate, 256);
    const auto found = p.catalog().open (BGVL_BUILT_VST3, problem);
    check (found.size() == 1, "a VST3 file opens and lists its effects (%s)", found.empty() ? problem.toRawUTF8() : found.front().name.toRawUTF8());
    if (found.empty()) return;

    const int alone = p.getLatencySamples();
    const int slot = p.addHosted (found.front(), p.modules().find ("eq.1"), problem);
    check (slot >= 0 && p.hosted (slot) != nullptr && p.chainOrder()[2] == slot, "it loads into the chain, right after the selected module");
    if (slot < 0) { info ("%s", problem.toRawUTF8()); return; }
    check (p.getLatencySamples() == alone + p.hosted (slot)->latencySamples() && p.hosted (slot)->latencySamples() > 0,
           "its latency of %d samples is added to ours: %d reported", p.hosted (slot)->latencySamples(), p.getLatencySamples());

    // Make it audible: a quieter output inside the hosted instance.
    auto& inner = p.hosted (slot)->instance();
    for (auto* q : inner.getParameters()) if (q->getName (64) == "Output Gain") q->setValueNotifyingHost (0.25f);
    Buffer voice = sig::phrase (rate, 1.5);
    sig::scaleToPeak (voice, 0.355);
    render (p, voice, voice, 256);
    const auto y = render (p, voice, voice, 256);
    p.modules()[slot].module().set (0, 0.0f);
    render (p, voice, voice, 256);
    const auto off = render (p, voice, voice, 256);
    const double change = sig::rmsDb (off.getReadPointer (0), voice.size()) - sig::rmsDb (y.getReadPointer (0), voice.size());
    check (change > 3.0, "it really processes the voice: switching it off changes the level by %.1f dB", change);
    p.modules()[slot].module().set (0, 1.0f);

    juce::MemoryBlock data;
    p.getStateInformation (data);
    PluginProcessor q;
    q.setStateInformation (data.getData(), (int) data.getSize());
    prepare (p, rate, 256);
    prepare (q, rate, 256);
    check (q.hosted (slot) != nullptr && q.chainOrder() == p.chainOrder() && q.getLatencySamples() == p.getLatencySamples()
               && identical (render (p, voice, voice, 256), render (q, voice, voice, 256)),
           "a saved project brings it back with its settings: rendered audio bit-identical");

    {
        // The user's plugin on a lane of its own, through saving and a new style.
        PluginProcessor s;
        prepare (s, rate, 256);
        s.loadPreset (presets::factoryChains()[0]);
        const int lane = s.addLane (presets::laneTemplates().back());
        const int guest = s.addHosted (found.front(), -1, problem, lane);
        s.laneParameter (lane, 1).setNatural (-7.0f);
        juce::MemoryBlock kept;
        s.getStateInformation (kept);
        PluginProcessor t;
        t.setStateInformation (kept.getData(), (int) kept.getSize());
        prepare (s, rate, 256);
        prepare (t, rate, 256);
        const bool restored = t.routing() == s.routing() && t.routing().laneOf (guest) == lane && t.hosted (guest) != nullptr && identical (render (s, voice, voice, 256), render (t, voice, voice, 256));
        t.loadPreset (presets::factoryChains()[4]);
        const bool stays = t.routing().laneOf (guest) == lane && ! t.isPresetEdited();
        t.removeLane (lane);
        check (guest >= 0 && restored && stays && t.hosted (guest) == nullptr, "on a parallel lane: saved bit for bit, stays there when the style changes, leaves with its lane");
    }

    q.loadPreset (presets::factoryChains()[13]);
    const auto order = q.chainOrder();
    check (q.hosted (slot) != nullptr && std::find (order.begin(), order.end(), slot) != order.end(), "it stays in the chain when a factory preset is loaded");

    // A project from a computer that has the plugin, opened on one that does not.
    auto xml = p.captureSession().toXml();
    auto* const plugin = xml->getChildByName ("chain")->getChildByAttribute ("kind", "hosted")->getChildByName ("PLUGIN");
    plugin->setAttribute ("file", "C:/nowhere/Missing Effect.vst3");
    plugin->setAttribute ("name", "Missing Effect");
    juce::MemoryBlock foreign;
    juce::AudioProcessor::copyXmlToBinary (*xml, foreign);
    PluginProcessor r;
    r.setStateInformation (foreign.getData(), (int) foreign.getSize());
    prepare (r, rate, 256);
    const auto quiet = render (r, voice, voice, 256);
    const auto again = r.captureSession();
    check (r.hosted (slot) == nullptr && r.hostedProblem (slot).contains ("Missing Effect") && quiet.getMagnitude (0, quiet.getNumSamples()) > 0.05f
               && again.hosted.size() == 1 && again.hosted.front().state == p.captureSession().hosted.front().state,
           "a missing plugin: the rest plays on, the reason is shown, its settings are kept for later");

    // Moving, removing and loading while audio runs on another thread.
    std::atomic<bool> stop { false }, finite { true };
    std::thread audio ([&]
    {
        juce::MidiBuffer midi;
        for (std::size_t i = 0; ! stop; i = (i + 256) % (voice.size() - 256))
        {
            Audio block (2, 256);
            for (int ch = 0; ch < 2; ++ch) block.copyFrom (ch, 0, voice.data() + i, 256);
            q.processBlock (block, midi);
            if (! std::isfinite (block.getMagnitude (0, 256))) finite = false;
            juce::Thread::sleep (1);
        }
    });
    int loads = 0;
    std::mt19937 rng (4);
    const auto end = juce::Time::getMillisecondCounter() + 4000;
    while (juce::Time::getMillisecondCounter() < end)
    {
        auto now = q.chainOrder();
        if (rng() % 3 == 0) { std::shuffle (now.begin(), now.end(), rng); q.setChainOrder (now); }
        else if (rng() % 2) loads += q.addHosted (found.front(), now.empty() ? -1 : now.front(), problem) >= 0;
        else for (const int s : now) if (q.modules()[s].info().type == ModuleType::hosted) { q.removeHosted (s); break; }
        pumpMessages();
    }
    stop = true;
    audio.join();
    check (finite && loads > 5, "%d plugins loaded, moved and removed while audio played: output stays finite", loads);

    std::vector<int> all;
    while (loads < 1000 && q.addHosted (found.front(), -1, problem) >= 0) ++loads;
    check (problem.contains ("places"), "a full rack says so: %s", problem.toRawUTF8());
}

TEST_GROUP ("installed")
{
    // Not part of the automatic run: tries plugins that are installed on this
    // computer. Name the files in BGVL_TRY, separated by semicolons.
    const auto files = juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("BGVL_TRY", {}), ";", {});
    for (const auto& path : files)
    {
        PluginProcessor p;
        prepare (p, 48000.0, 512);
        juce::String problem;
        const auto found = p.catalog().open (path, problem);
        const auto name = juce::File (path).getFileNameWithoutExtension();
        if (found.empty()) { info ("%s: %s", name.toRawUTF8(), problem.toRawUTF8()); check (problem.isNotEmpty(), "refused with a reason"); continue; }

        const auto start = juce::Time::getMillisecondCounterHiRes();
        const int slot = p.addHosted (found.front(), -1, problem);
        const double took = juce::Time::getMillisecondCounterHiRes() - start;
        if (! check (slot >= 0, "%s loads in %.0f ms %s", name.toRawUTF8(), took, problem.toRawUTF8())) continue;

        Buffer voice = sig::phrase (48000.0, 1.0);
        sig::scaleToPeak (voice, 0.355);
        render (p, voice, voice, 512);
        const auto y = render (p, voice, voice, 512, [] (int) { pumpMessages(); });
        const float peak = y.getMagnitude (0, y.getNumSamples());
        juce::MemoryBlock data;
        p.getStateInformation (data);
        PluginProcessor q;
        q.setStateInformation (data.getData(), (int) data.getSize());
        auto* const view = p.hosted (slot)->instance().hasEditor() ? p.hosted (slot)->instance().createEditorAndMakeActive() : nullptr;
        check (std::isfinite (peak) && peak > 0.001f && q.hosted (slot) != nullptr, "  latency %d, output peak %.1f dBFS, saved %.0f KB and restored, window %d x %d", p.hosted (slot)->latencySamples(),
               sig::db (peak), (double) data.getSize() / 1024.0, view != nullptr ? view->getWidth() : 0, view != nullptr ? view->getHeight() : 0);
        delete view;
    }
}

TEST_GROUP ("editor")
{
    const double rate = 48000.0;
    const auto shots = juce::File::getCurrentWorkingDirectory().getChildFile ("screenshots");
    shots.createDirectory();

    PluginProcessor p;
    prepare (p, rate, 800);
    std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditorAndMakeActive());
    auto* const editor = dynamic_cast<ui::Editor*> (base.get());
    check (editor != nullptr, "the window opens");
    if (editor == nullptr) return;
    editor->setSize (ui::Editor::kBaseWidth, ui::Editor::kBaseHeight);

    Buffer voice = sig::phrase (rate, 6.4);
    sig::scaleToPeak (voice, 0.42);
    const auto play = [&] { render (p, voice, voice, 800, [&] (int) { editor->refresh (800.0 / rate); }); };
    const auto strip = [&] () -> ui::ChainStrip& { return editor->chainStrip(); };
    const auto shoot = [&] (const char* name, float scale)
    {
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        const auto file = shots.getChildFile (juce::String (name) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        const bool ok = stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream);
        check (ok && image.getWidth() > 0, "screenshot %s (%d x %d)", name, image.getWidth(), image.getHeight());
    };

    const auto ownMovable = [&] { auto v = movableSlots (p); std::erase_if (v, [&] (int s) { return p.modules()[s].info().type == ModuleType::hosted; }); return v; };

    // Tracks and Easy Mix, in a window of its own.
    {
        PluginProcessor q;
        prepare (q, rate, 512);
        std::unique_ptr<juce::AudioProcessorEditor> window (q.createEditorAndMakeActive());
        auto& ed = dynamic_cast<ui::Editor&> (*window);
        ed.setSize (ui::Editor::kBaseWidth, ui::Editor::kBaseHeight);
        const auto snap = [&] (const char* name)
        {
            const auto image = ed.createComponentSnapshot (ed.getLocalBounds(), true, 1.5f);
            const auto file = shots.getChildFile (juce::String (name) + ".png");
            file.deleteFile();
            juce::FileOutputStream stream (file);
            check (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream), "screenshot %s", name);
        };
        const auto click = [&] (juce::Component& in, const juce::String& name)
        {
            auto* const b = dynamic_cast<juce::TextButton*> (findComponent (in, [&] (juce::Component& c) { auto* const t = dynamic_cast<juce::TextButton*> (&c); return t != nullptr && t->isVisible() && t->getButtonText() == name; }));
            if (b == nullptr) { check (false, "button %s is there", name.toRawUTF8()); return; }
            if (b->getClickingTogglesState()) b->setToggleState (! b->getToggleState(), juce::sendNotificationSync); else b->onClick();
        };
        click (ed, "Tracks");
        auto& view = ed.tracksView();
        check (view.isVisible() && ! ed.simpleView().isVisible() && ! ed.chainStrip().isVisible() && q.tracksView, "Tracks opens the view with all inputs");
        ed.refresh (0.02);
        snap ("tracks-first");
        const auto song = sig::song (8.0);
        const auto run = [&]
        {
            for (std::size_t at = 0; at + 4800 <= song[0].size(); at += 4800)
            {
                std::vector<Buffer> piece;
                for (const auto& t : song) piece.emplace_back (t.begin() + (std::ptrdiff_t) at, t.begin() + (std::ptrdiff_t) at + 4800);
                renderTracks (q, piece);
                ed.refresh (0.1);
            }
        };
        click (view, "Listen");
        run();
        snap ("tracks-listening");
        check (q.tracks().isListening() && q.trackParameter (1, TrackStrip::level).natural() == 0.0f, "Listen waits for the end of the part");
        for (int i = 0; i < 20; ++i) ed.refresh (0.1);
        check (! q.tracks().isListening() && q.trackParameter (1, TrackStrip::input).natural() > 5.0f, "when the song stops, the mix is set by itself: track 2 %+.1f dB", q.trackParameter (1, TrackStrip::input).natural());
        run();
        snap ("tracks-auto");
        click (view, "Presets");
        click (view, "Trap");
        check (q.easyMix().mix == 2 && q.trackParameter (1, TrackStrip::comp).natural() > 60.0f, "one click on a mix sets all tracks");
        run();
        snap ("tracks-presets");
        auto* const box = dynamic_cast<juce::ComboBox*> (findComponent (view, [] (juce::Component& c) { return c.getTitle() == "FX gain preset"; }));
        const float wet = q.trackParameter (1, TrackStrip::reverb).natural();
        box->setSelectedId (1, juce::sendNotificationSync);
        check (q.trackParameter (1, TrackStrip::reverb).natural() == -60.0f && wet > -60.0f && q.trackParameter (1, TrackStrip::comp).natural() > 60.0f && q.easyMix().mix == -1, "FX gain Dry takes the reverb away and nothing else");
        click (view, "Advanced");
        auto* const slider = dynamic_cast<juce::Slider*> (findComponent (view, [] (juce::Component& c) { return c.getTitle() == "Easy Mix Doubles"; }));
        const float level = q.trackParameter (1, TrackStrip::level).natural();
        slider->setValue (slider->getValue() - 6.0, juce::sendNotificationSync);
        for (int i = 0; i < 5; ++i) ed.refresh (0.1);
        check (std::abs (q.trackParameter (1, TrackStrip::level).natural() - level + 6.0f) < 0.05f && q.easyMix().gain == -1, "Advanced: doubles 6 dB down moves track 2 by %+.1f dB", q.trackParameter (1, TrackStrip::level).natural() - level);
        run();
        snap ("tracks-advanced");
        q.trackParameter (4, TrackStrip::role).setNatural (4.0f);
        click (view, "Mix again");
        check (std::abs (q.trackParameter (4, TrackStrip::pan).natural()) < 1.0f && q.trackParameter (3, TrackStrip::pan).natural() < 0.0f, "Mix again follows a role that was corrected");
        click (view, "Undo");
        check (q.trackParameter (1, TrackStrip::input).natural() == 0.0f && q.trackParameter (1, TrackStrip::level).natural() == 0.0f, "Undo goes back to before Easy Mix");
        click (view, "M");
        check (q.trackParameter (0, TrackStrip::mute).natural() == 1.0f, "M mutes the track it belongs to");
        // Choosing the tracks of the song.
        snap ("tracks-main");
        click (view, "Main");
        check (! q.isMain (0), "Main on a strip switches it off for that track");
        click (ed, "Choose tracks");
        snap ("choose-by-hand");
        click (view, "Close");
        auto fake = FakeSong::with ({ "Drums", "Lead Vocal", "Dub L", "Dub R", "808", "Harmony", "Ad-libs", "Synth", "Audio 9" });
        auto& listed = *fake;
        q.setHostTracks (std::move (fake));
        click (ed, "Choose tracks");
        snap ("choose");
        auto* const row = dynamic_cast<juce::Button*> (findComponent (view, [] (juce::Component& c) { return dynamic_cast<juce::Button*> (&c) != nullptr && c.getName() == "Dub R"; }));
        auto* const lead = dynamic_cast<juce::Button*> (findComponent (view, [] (juce::Component& c) { return c.getTitle() == "Lead Vocal Main"; }));
        auto* const harmony = dynamic_cast<juce::Button*> (findComponent (view, [] (juce::Component& c) { return c.getTitle() == "Harmony Main"; }));
        check (row != nullptr && lead != nullptr && harmony != nullptr && lead->getToggleState() && ! harmony->getToggleState(), "the list shows the tracks, with the lead marked as main");
        if (row != nullptr && lead != nullptr && harmony != nullptr)
        {
            row->onClick(); lead->onClick(); harmony->onClick();
            click (view, "Send tracks");
            check (listed.tracks[3].input == -1 && listed.tracks[5].input == 0 && listed.tracks[1].input > 0 && q.isMain (0) && ! q.isMain (listed.tracks[1].input), "a track taken out stays out, and the harmony is now the main voice");
        }
        for (int i = 0; i < 12; ++i) ed.refresh (0.1);
        snap ("tracks-named");
        // The plugins on the tracks.
        click (view, "Chains");
        snap ("chains-none");
        click (view, "Back");
        struct Song final : HostTracks
        {
            std::vector<Track> list() override { return { { "a", "Lead Vocal", 0, true, false, false }, { "b", "Dub L", 1, true, false, false }, { "c", "Vocal Mix", -1, false, true, false } }; }
            bool connect (const std::vector<juce::String>&, const std::function<void()>&) override { return true; }
            std::vector<chainreader::Plugin> chain (int input) override
            {
                if (input > 1) return {};
                using S = std::vector<std::pair<std::string, std::string>>;
                std::vector<chainreader::Plugin> list;
                const auto put = [&list] (const char* name, S s, bool on = true)
                {
                    auto& p = list.emplace_back();
                    p.name = name; p.on = on;
                    for (auto& x : s) p.controls.push_back (x.first);
                    p.text = [s] (int i) { return s[(std::size_t) i].second; };
                };
                const S eq { { "Band 1 Used", "Used" }, { "Band 1 Frequency", "100.00 Hz" }, { "Band 1 Gain", "0.00 dB" }, { "Band 1 Shape", "Low Cut" }, { "Band 2 Used", "Used" }, { "Band 2 Frequency", "10000 Hz" }, { "Band 2 Gain", "+4.00 dB" }, { "Band 2 Shape", "High Shelf" } };
                put ("VST3: Pro-Q 3 (FabFilter)", eq);
                put ("VST3: Pro-C 2 (FabFilter)", { { "Threshold", "-24.00 dB" }, { "Ratio", "4.00:1" } });
                if (input == 0) put ("VST3: Auto-Tune Pro (Antares)", { { "Key", "A" }, { "Scale", "Minor" }, { "Retune Speed", "20" } });
                put ("VST3: Pro-DS (FabFilter)", { { "Range", "6.00 dB" } }, input == 0);
                if (input == 1) put ("VST3: Mystery Box (Nobody)", {});
                return list;
            }
        };
        q.setHostTracks (std::make_unique<Song>());
        for (int i = 0; i < 12; ++i) ed.refresh (0.1);
        click (view, "Chains");
        snap ("chains");
        click (view, "Work around them");
        check (! q.easyMix().chains, "Work around them switches the use of the chains off");
        click (view, "Work around them");
        click (view, "Back");
        for (int i = 0; i < 12; ++i) ed.refresh (0.1);
        click (view, "Auto");
        snap ("tracks-auto-chains");
        click (ed, "Simple");
        check (! view.isVisible() && ed.simpleView().isVisible() && ! q.tracksView, "and back to the simple view");
        closeEditor (q, window);
    }

    // The view everyone starts with.
    {
        auto& simple = editor->simpleView();
        const auto button = [&] (const juce::String& name) { return dynamic_cast<juce::Button*> (findComponent (*editor, [&] (juce::Component& c) { auto* const b = dynamic_cast<juce::Button*> (&c); return b != nullptr && b->isVisible() && (b->getName() == name || b->getButtonText() == name); })); };
        check (simple.isVisible() && ! strip().isVisible() && p.presetId() == "clean.lead", "a new instance opens in the simple view with the first preset loaded");
        play();
        shoot ("simple", 1.5f);

        int reached = 0;
        for (std::size_t i = 0; i < presets::factoryChains().size(); i += presets::kRoles)
            for (int r = 0; r < presets::kRoles; ++r)
            {
                button (presets::factoryChains()[i].name)->onClick();
                button (presets::roleNames[r])->onClick();
                reached += p.presetId() == presets::factoryChains()[i + (std::size_t) r].id && ! p.isPresetEdited();
            }
        check (reached == 630, "%d of 630 sounds reached with one click on a style and one on a role", reached);
        button ("Lead")->onClick();
        simple.stepStyle (1);
        const bool wrapped = p.presetId() == presets::factoryChains()[0].id;
        simple.stepStyle (-1);
        simple.stepStyle (-1);
        check (wrapped && p.presetId() == presets::factoryChains()[presets::factoryChains().size() - 6].id, "the arrows step through the styles, also around the ends");
        button ("Heavy Trap")->onClick();
        play();

        auto* const slider = dynamic_cast<juce::Slider*> (findComponent (simple, [] (juce::Component& c) { return c.getTitle() == "Amount of FET Comp 1"; }));
        const float designed = p.findParameter ("fet.1.threshold")->natural();
        if (slider != nullptr) slider->setValue (50.0, juce::sendNotificationSync);
        check (slider != nullptr && std::abs (p.findParameter ("fet.1.threshold")->natural() - 0.5f * designed) < 1.0e-3f, "the compressor's knob at 50 %% halves its threshold: %.1f to %.1f dB", designed, p.findParameter ("fet.1.threshold")->natural());
        if (slider != nullptr) slider->setValue (100.0, juce::sendNotificationSync);
        check (p.findParameter ("fet.1.threshold")->natural() == designed && ! p.isPresetEdited(), "and 100 %% brings the preset back exactly");

        // Auto Level on a voice that is far too quiet, and on silence.
        const Buffer loud = std::exchange (voice, sig::phrase (rate, 6.4));
        sig::scaleToPeak (voice, 0.05);
        const auto check1 = [&]
        {
            editor->startVoiceCheck();
            play(); play();
            p.syncWithMaster();
            p.voiceCheck().finish();
            for (int i = 0; i < 2000 && p.voiceCheck().isBusy(); ++i) { p.syncWithMaster(); juce::Thread::sleep (2); }
        };
        check1();
        const float trim = p.findParameter ("input.trim")->natural();
        check (std::abs (trim - 17.0f) < 3.0f, "Voice Check on a voice peaking at -26 dBFS sets the trim to %+.1f dB, so the loudest words reach the zone", trim);
        for (int i = 0; i < 3; ++i) editor->refresh (0.1);
        shoot ("voice_check", 1.5f);
        check (editor->voiceCard().isVisible() && ! p.voiceCheck().items().empty(), "and the card says what was done");
        editor->startVoiceCheck();
        play();
        editor->refresh (0.1);
        shoot ("voice_check_listening", 1.5f);
        editor->startVoiceCheck(); // The second press ends it.
        for (int i = 0; i < 2000 && p.voiceCheck().isBusy(); ++i) { p.syncWithMaster(); juce::Thread::sleep (2); }
        const auto topButton = [&] (const juce::String& title) { return dynamic_cast<juce::Button*> (findComponent (*editor, [&] (juce::Component& c) { return c.getTitle() == title; })); };
        const float set = p.findParameter ("input.trim")->natural();
        p.findParameter ("input.trim")->beginChangeGesture(); p.findParameter ("input.trim")->setNatural (3.0f); p.findParameter ("input.trim")->endChangeGesture();
        topButton ("Undo last change")->onClick();
        check (p.findParameter ("input.trim")->natural() == set, "the arrow in the top bar takes the last change back");
        topButton ("Redo change")->onClick();
        check (p.findParameter ("input.trim")->natural() == 3.0f, "and the other one brings it again");
        topButton ("Undo last change")->onClick();
        button ("Compare")->onClick();
        const bool raw = p.isComparing();
        button ("Compare")->onClick();
        button ("B")->onClick();
        const bool onB = p.side() == 1;
        button ("A")->onClick();
        check (raw && ! p.isComparing() && onB && p.side() == 0, "Compare, A and B work from the top bar");
        editor->fileDragEnter ({ "C:/beat.wav" }, 10, 10);
        shoot ("drop_beat", 1.0f);
        editor->fileDragExit ({});
        check (editor->isInterestedInFileDrag ({ "C:/beat.wav" }) && ! editor->isInterestedInFileDrag ({ "C:/text.txt" }) && ! editor->isInterestedInFileDrag ({ "C:/a.wav", "C:/b.wav" }), "one song file may be dropped, nothing else");
        editor->voiceCard().setVisible (true);
        std::fill (voice.begin(), voice.end(), 0.0f);
        check1();
        editor->voiceCard().setVisible (false);
        check (p.voiceCheck().now() == VoiceCheck::State::failed && p.findParameter ("input.trim")->natural() == set, "on silence it changes nothing (state %d, trim %.2f, was %.2f)", (int) p.voiceCheck().now(), p.findParameter ("input.trim")->natural(), set);
        p.voiceCheck().takeBack();
        p.findParameter ("input.trim")->setNatural (0.0f);
        voice = loud;
        play();
        shoot ("simple_heavy_trap", 1.5f);

        // The key of the song: shown when the style is tuned, never touched by a preset.
        const auto keyBox = [&] { return dynamic_cast<juce::ComboBox*> (findComponent (simple, [] (juce::Component& c) { return c.getTitle() == "Tune Key" && c.getParentComponent()->isVisible(); })); };
        if (auto* const box = keyBox()) box->setSelectedItemIndex (9, juce::sendNotificationSync);
        shoot ("simple_tuned", 1.5f);
        const bool keySet = p.findParameter ("tune.1.key")->natural() == 9.0f && ! p.isPresetEdited();
        button ("Clean Start")->onClick();
        const bool hidden = keyBox() == nullptr;
        button ("Midnight Melody")->onClick();
        check (keySet && hidden && keyBox() != nullptr && p.findParameter ("tune.1.key")->natural() == 9.0f && ! p.isPresetEdited(),
               "the key menu appears with tuned styles, sets the key, and the key stays when the style changes");
        button ("Clean Start")->onClick();
        button ("Advanced")->onClick();
        check (! simple.isVisible() && strip().isVisible(), "the switch opens the detailed view");
    }

    for (const char* id : { "cleanup.1", "eq.1", "fet.1", "deess.1", "eq.2", "reverb.1" })
    {
        editor->selectSlot (p.modules().find (id));
        play();
        shoot (id, 1.5f);
    }

    {
        const auto before = p.chainOrder();
        const int tune = p.modules().find ("tune.1");
        auto with = before;
        with.insert (with.begin() + 1, tune);
        p.setChainOrder (with);
        p.findParameter ("tune.1.scale")->setNatural (2.0f);
        p.findParameter ("tune.1.speed")->setNatural (0.0f);
        pumpMessages();
        editor->selectSlot (tune);
        play();
        shoot ("tune.1", 1.5f);
        p.setChainOrder (before);
        pumpMessages();
    }

    // Drag tiles with real mouse events, the way a user would.
    const auto tileNamed = [&] (const char* name) -> juce::Component*
    {
        for (auto* c : strip().getChildren()) if (c->getName() == name) return c;
        return nullptr;
    };
    // Presses at `start`, moves to `end` and lets go. The component stands still.
    const auto dragInside = [&] (juce::Component& c, juce::Point<float> start, juce::Point<float> end)
    {
        const auto now = juce::Time::getCurrentTime();
        const auto event = [&] (juce::Point<float> at, bool moved)
        {
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                     0.5f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, start, now, 1, moved);
        };
        c.mouseDown (event (start, false));
        for (int i = 1; i <= 10; ++i) c.mouseDrag (event (start + (end - start) * ((float) i / 10.0f), true));
        c.mouseUp (event (end, true));
        pumpMessages();
    };
    const auto drag = [&] (juce::Component& tile, int dx, int steps)
    {
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const juce::Point<float> start (50.0f, 60.0f);
        const auto origin = tile.getPosition();
        const auto now = juce::Time::getCurrentTime();
        const auto event = [&] (juce::Point<float> inTile, bool moved)
        {
            return juce::MouseEvent (source, inTile, juce::ModifierKeys::leftButtonModifier, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, &tile, &tile, now, start, now, 1, moved);
        };
        tile.mouseDown (event (start, false));
        for (int i = 1; i <= steps; ++i)
        {
            const juce::Point<float> inStrip = (origin.toFloat() + start).translated ((float) (dx * i) / (float) steps, 0.0f);
            tile.mouseDrag (event (inStrip - tile.getPosition().toFloat(), true));
        }
        tile.mouseUp (event (start, true));
        pumpMessages();
    };

    // The entries of the menu that is open now, and picking one the way a screen reader does.
    const auto menuEntries = []
    {
        juce::StringArray entries;
        if (auto* const menu = juce::Component::getCurrentlyModalComponent())
            for (auto* item : menu->getChildren())
                if (auto* const handler = item->getAccessibilityHandler(); handler != nullptr && handler->getTitle().isNotEmpty()) entries.add (handler->getTitle());
        return entries;
    };
    const auto pickFromMenu = [] (const juce::String& entry)
    {
        bool picked = false;
        if (auto* const menu = juce::Component::getCurrentlyModalComponent())
            for (auto* item : menu->getChildren())
                if (auto* const handler = item->getAccessibilityHandler(); ! picked && handler != nullptr && handler->getTitle() == entry)
                    picked = handler->getActions().invoke (juce::AccessibilityActionType::press);
        pumpMessages();
        return picked && juce::Component::getCurrentlyModalComponent() == nullptr;
    };
    auto& plus = dynamic_cast<juce::Button&> (*findComponent (strip(), [] (juce::Component& c) { return dynamic_cast<juce::TextButton*> (&c) != nullptr; }));

    const auto ids = [&] (const std::vector<int>& order)
    {
        juce::StringArray names;
        for (const int s : order) names.add (p.modules()[s].info().id);
        return names.joinIntoString (" ");
    };

    if (auto* fet = tileNamed ("FET Comp 1")) drag (*fet, -130, 12);
    check (ids (p.chainOrder()) == "cleanup.1 fet.1 eq.1 deess.1 eq.2 reverb.1" && strip().shownOrder() == p.chainOrder(),
           "dragging the compressor one place left: %s", ids (p.chainOrder()).toRawUTF8());
    if (auto* cleanup = tileNamed ("Cleanup")) drag (*cleanup, 700, 30);
    check (ids (p.chainOrder()) == "fet.1 eq.1 deess.1 eq.2 reverb.1 cleanup.1" && strip().shownOrder() == p.chainOrder(),
           "dragging Cleanup to the end: %s", ids (p.chainOrder()).toRawUTF8());

    std::mt19937 rng (5);
    int agree = 0;
    for (int i = 0; i < 60; ++i)
    {
        const auto order = strip().shownOrder();
        const int slot = order[rng() % order.size()];
        if (auto* tile = tileNamed (p.modules()[slot].info().name.c_str())) drag (*tile, (int) (rng() % 1200) - 600, 5);
        agree += strip().shownOrder() == p.chainOrder() && p.chainOrder().size() == 6;
    }
    check (agree == 60, "%d of 60 random drags: tiles on screen and engine agree", agree);

    {
        editor->selectSlot (p.modules().find ("eq.1"));
        auto* const graph = findComponent (*editor, [] (juce::Component& c) { return c.getName() == "EQ graph"; });
        auto& freq = *p.findParameter ("eq.1.b3.freq");
        auto& gain = *p.findParameter ("eq.1.b3.gain");
        const float w = (float) graph->getWidth(), h = (float) (graph->getHeight() - ui::kEqControlsHeight), perDb = (0.5f * h - 14.0f) / 18.0f;
        const juce::Point<float> node (w * std::log (freq.natural() / 20.0f) / std::log (1000.0f), 0.5f * h - gain.natural() * perDb);
        dragInside (*graph, node, { w * std::log (3000.0f / 20.0f) / std::log (1000.0f), 0.5f * h - 6.0f * perDb });
        check (std::abs (freq.natural() / 3000.0f - 1.0f) < 0.01f && std::abs (gain.natural() - 6.0f) < 0.1f,
               "dragging EQ band 3 to 3 kHz, +6 dB sets %.0f Hz, %+.1f dB", freq.natural(), gain.natural());
        dragInside (*graph, { w * std::log (3000.0f / 20.0f) / std::log (1000.0f), 0.5f * h - 6.0f * perDb }, { -500.0f, 5000.0f });
        check (freq.natural() == freq.spec().min && gain.natural() == gain.spec().min, "dragging it far outside stops at %.0f Hz, %.0f dB", freq.natural(), gain.natural());
        dragInside (*graph, { 0.93f * w, 0.1f * h }, { 0.5f * w, 0.5f * h });
        check (freq.natural() == freq.spec().min, "dragging the empty background moves nothing");

        editor->selectSlot (p.modules().find ("fet.1"));
        auto* const view = findComponent (*editor, [] (juce::Component& c) { return dynamic_cast<ui::DynamicsView*> (&c) != nullptr; });
        auto& threshold = *p.findParameter ("fet.1.threshold");
        const auto lineAt = [&] (float db) { return juce::Point<float> (300.0f, (float) view->getHeight() * db / -60.0f); };
        dragInside (*view, lineAt (threshold.natural()), lineAt (-30.0f));
        check (std::abs (threshold.natural() + 30.0f) < 0.2f, "dragging the threshold line to -30 dB sets %.1f dB", threshold.natural());

        auto* const cross = findComponent (*tileNamed ("FET Comp 1"), [] (juce::Component& c) { return c.getName() == "Remove"; });
        dynamic_cast<juce::Button&> (*cross).onClick();
        pumpMessages();
        const auto order = p.chainOrder();
        check (order.size() == 5 && std::find (order.begin(), order.end(), p.modules().find ("fet.1")) == order.end() && strip().shownOrder() == order
                   && threshold.natural() < -29.0f, "removing the compressor: it leaves the chain and the screen, its settings stay");

        // The menu behind "+" offers what is not in the chain. The pick lands right after the open module.
        const int eq1 = p.modules().find ("eq.1"), fet1 = p.modules().find ("fet.1");
        editor->selectSlot (eq1);
        juce::StringArray missing;
        for (const int slot : ownMovable()) if (std::find (order.begin(), order.end(), slot) == order.end()) missing.add (p.modules()[slot].info().name);
        missing.add ("Your plugins");
        plus.onClick();
        const auto offered = menuEntries();
        check (offered == missing && offered.size() > 5, "the + menu offers: %s", offered.joinIntoString (", ").toRawUTF8());
        const bool picked = pickFromMenu ("FET Comp 1");
        auto expected = order;
        expected.insert (std::find (expected.begin(), expected.end(), eq1) + 1, fet1);
        check (picked && p.chainOrder() == expected && strip().shownOrder() == expected && threshold.natural() < -29.0f,
               "picking the compressor: it returns right after the open module with its settings");

        // Right-click on an EQ point: the filter type.
        editor->selectSlot (eq1);
        auto* const again = findComponent (*editor, [] (juce::Component& c) { return c.getName() == "EQ graph"; });
        freq.setNatural (1000.0f);
        gain.setNatural (0.0f);
        auto& type = *p.findParameter ("eq.1.b3.type");
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<float> middle ((float) again->getWidth() * std::log (1000.0f / 20.0f) / std::log (1000.0f), 0.5f * (float) (again->getHeight() - ui::kEqControlsHeight));
        again->mouseDown ({ juce::Desktop::getInstance().getMainMouseSource(), middle, juce::ModifierKeys::rightButtonModifier, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f,
                            again, again, now, middle, now, 1, false });
        const auto types = menuEntries();
        const int wanted = ((int) type.natural() + 1) % (int) type.spec().choices.size();
        const bool pickedType = pickFromMenu (type.spec().choices[(std::size_t) wanted]);
        check (types.size() == (int) type.spec().choices.size() + 1 && pickedType && (int) type.natural() == wanted,
               "right-click on an EQ point offers %s and sets %s", types.joinIntoString (", ").toRawUTF8(), type.spec().choices[(std::size_t) type.natural()].c_str());
    }

    // Parallel lanes: made from the menu, filled by dragging, wired to another place.
    {
        p.loadPreset (presets::factoryChains()[0]);
        pumpMessages();
        const auto lanes = [&] { const auto r = p.routing(); return std::count_if (r.lanes.begin(), r.lanes.end(), [] (const auto& l) { return l.active; }); };
        const auto named = [&] (const juce::String& text) { return dynamic_cast<juce::Button*> (findComponent (strip(), [&] (juce::Component& c) { auto* const b = dynamic_cast<juce::Button*> (&c); return b != nullptr && b->isVisible() && (b->getButtonText() == text || b->getTitle() == text); })); };
        const int before = strip().neededHeight();
        for (const char* t : { "Echo", "Width", "Crush", "Space" }) { named ("+ Parallel lane")->onClick(); pickFromMenu (t); }
        play();
        check (lanes() == 4 && named ("+ Parallel lane") == nullptr && strip().neededHeight() == before + 4 * ui::ChainStrip::kLaneHeight - ui::ChainStrip::kFooter + ui::ChainStrip::kFullFooter, "four lanes from the menu, then the button goes away");
        for (int i = 0; i < 4; ++i) play();
        shoot ("lanes", 1.5f);
        for (const char* id : { "delay.1", "double.1", "smooth.1", "sat.1", "reverb.2" }) { editor->selectSlot (p.modules().find (id)); play(); shoot (id, 1.5f); }

        // A module from the main lane into the crushed one, and back.
        const auto dragTo = [&] (juce::Component& tile, juce::Point<int> target)
        {
            const auto start = juce::Point<float> (40.0f, 14.0f);
            const auto now = juce::Time::getCurrentTime();
            const auto origin = tile.getPosition().toFloat() + start;
            const auto goal = target.toFloat();
            const auto event = [&] (juce::Point<float> at, bool moved) { return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, &tile, &tile, now, start, now, 1, moved); };
            tile.mouseDown (event (start, false));
            for (int i = 1; i <= 12; ++i) tile.mouseDrag (event (origin + (goal - origin) * ((float) i / 12.0f) - tile.getPosition().toFloat(), true));
            tile.mouseUp (event (start, true));
            pumpMessages();
        };
        const int eq2 = p.modules().find ("eq.2"), esser = p.modules().find ("deess.1"), deep = ui::ChainStrip::kMainHeight + ui::ChainStrip::kGutter + 2 * ui::ChainStrip::kLaneHeight + 14;
        const bool tapped = p.routing().lanes[2].tap == eq2;
        dragTo (*tileNamed ("EQ 2"), { 230, deep });
        const auto after = p.routing();
        check (tapped && after.laneOf (eq2) == 2 && after.lanes[2].modules.front() == eq2 && after.lanes[0].tap == esser && strip().shownOrder (2) == after.lanes[2].modules && strip().shownOrder() == after.main,
               "dragging EQ 2 into the third lane: it plays there, and the lanes that started after it start one earlier");
        dragTo (*tileNamed ("EQ 2"), { 60, 60 });
        check (p.routing().main.front() == eq2 && p.routing().laneOf (eq2) == -1 && strip().shownOrder() == p.chainOrder(), "and back to the front of the main lane");

        std::mt19937 dice (9);
        int agreed = 0;
        for (int i = 0; i < 80; ++i)
        {
            const auto now = p.routing();
            std::vector<int> all = now.main;
            for (const auto& l : now.lanes) all.insert (all.end(), l.modules.begin(), l.modules.end());
            dragTo (*tileNamed (p.modules()[all[dice() % all.size()]].info().name.c_str()), { (int) (dice() % 860), (int) (dice() % (unsigned) strip().getHeight()) });
            const auto r = p.routing();
            bool same = r.main == strip().shownOrder();
            std::size_t count = r.main.size();
            for (int l = 0; l < 4; ++l) { same = same && r.on (l) == strip().shownOrder (l); count += r.on (l).size(); }
            agreed += same && count == all.size();
        }
        check (agreed == 80, "%d of 80 random drags across lanes: screen and engine agree, nothing gets lost", agreed);

        p.loadPreset (presets::factoryChains()[4 * 3 + 1]);
        pumpMessages();
        named ("after De-Esser 1")->onClick();
        const auto starts = menuEntries();
        pickFromMenu ("From the input");
        const bool rewired = p.routing().lanes[2].tap == Routing::kFromInput && named ("from Input") != nullptr;
        named ("Lane 1 Mute")->setToggleState (true, juce::sendNotificationSync);
        const bool muted = p.laneParameter (0, 3).natural() == 1.0f;
        named ("Remove lane 1")->onClick();
        pumpMessages();
        check (starts.size() == (int) p.chainOrder().size() + 1 && rewired && muted && ! p.routing().lanes[0].active && p.routing().lanes[1].active, "a lane can start anywhere (%s), be muted and removed", starts.joinIntoString (", ").toRawUTF8());
        play();
        shoot ("lanes_heavy_trap", 1.5f);

        p.loadPreset (presets::factoryChains()[0]);
        pumpMessages();
        named ("+ Parallel lane")->onClick();
        pickFromMenu ("Empty lane");
        named ("Add to lane 1")->onClick();
        pickFromMenu ("Air");
        check (p.routing().lanes[0].modules == std::vector<int> { p.modules().find ("air.1") }, "+ on a lane adds to that lane");
        play();
        shoot ("air.1", 1.5f);
        p.removeLane (0);
        pumpMessages();
    }

    // Typing a value, through a real window that stands outside the screen.
    {
        editor->selectSlot (p.modules().find ("fet.1"));
        editor->setTopLeftPosition (-8000, -8000);
        editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
        editor->setVisible (true);
        pumpMessages();

        auto& peer = *editor->getPeer();
        auto& threshold = *p.findParameter ("fet.1.threshold");
        auto* const slider = findComponent (*editor, [] (juce::Component& c) { return dynamic_cast<juce::Slider*> (&c) != nullptr && c.getTitle() == "Threshold"; });
        auto* const value = findComponent (*slider, [] (juce::Component& c) { return dynamic_cast<juce::Label*> (&c) != nullptr; });
        const auto type = [&] (int clicks, const juce::String& text)
        {
            const auto at = editor->getLocalPoint (value, value->getLocalBounds().getCentre().toFloat());
            for (int i = 0; i < clicks; ++i)
                for (const auto button : { juce::ModifierKeys::leftButtonModifier, juce::ModifierKeys::noModifiers })
                    peer.handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, at, button, 0.5f, 0.0f, juce::Time::currentTimeMillis());
            pumpMessages();
            const bool opened = dynamic_cast<juce::Label&> (*value).isBeingEdited();
            for (const auto c : text) peer.handleKeyPress (juce::KeyPress ((int) c, {}, c));
            peer.handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey));
            pumpMessages();
            juce::Thread::sleep (600); // Keep the next clicks from counting as part of these.
            return opened;
        };
        const bool openedByOne = type (1, "-24.5");
        const float afterOne = threshold.natural();
        const bool openedByTwo = type (2, "-12");
        const float afterTwo = threshold.natural();
        check (openedByOne && std::abs (afterOne + 24.5f) < 0.05f, "one click on a value, then typing -24.5: field %s, value %.1f dB", openedByOne ? "opens" : "stays closed", afterOne);
        check (openedByTwo && std::abs (afterTwo + 12.0f) < 0.05f, "a double-click, then typing -12: field %s, value %.1f dB", openedByTwo ? "opens" : "stays closed", afterTwo);

        // Names of presets and the user's own plugins, in the same window.
        auto* const nextPreset = findComponent (*editor, [] (juce::Component& c) { auto* const b = dynamic_cast<juce::Button*> (&c); return b != nullptr && b->getTitle() == "Next preset" && b->isVisible(); });
        const auto first = presets::factoryModules (ModuleType::fet)[0].name;
        dynamic_cast<juce::Button&> (*nextPreset).onClick();
        const int fet1 = p.modules().find ("fet.1");
        check (p.modulePresetName (fet1) == first && ! p.isModulePresetEdited (fet1), "the preset row above the compressor loads \"%s\"", first.toRawUTF8());

        const int windowsBefore = juce::TopLevelWindow::getNumTopLevelWindows();
        const int slot = editor->addPluginFile (BGVL_BUILT_VST3);
        pumpMessages();
        const bool opened = juce::TopLevelWindow::getNumTopLevelWindows() == windowsBefore + 1;
        check (slot >= 0 && p.hosted (slot) != nullptr && strip().shownOrder() == p.chainOrder() && opened, "adding a VST3 file: it stands in the chain and its own window opens");
        if (slot >= 0)
        {
            play();
            shoot ("hosted", 1.0f);
            editor->showAdvanced (false);
            play();
            shoot ("simple_hosted", 1.0f);
            editor->showAdvanced (true);
            p.removeHosted (slot);
            editor->refresh (0.2);
            pumpMessages();
            check (juce::TopLevelWindow::getNumTopLevelWindows() == windowsBefore && strip().shownOrder() == p.chainOrder(), "removing it closes its window as well");
        }
        editor->removeFromDesktop();
    }

    // Changes from outside must appear on screen.
    p.setChainOrder ({ p.modules().find ("fet.2"), p.modules().find ("eq.1") });
    pumpMessages();
    check (strip().shownOrder() == p.chainOrder(), "a chain loaded by the host shows up in the window");
    p.setChainOrder (movableSlots (p));
    pumpMessages();
    editor->selectSlot (p.modules().find ("eq.1"));
    play();
    shoot ("full_chain", 1.0f);
    const bool hiddenWhenFull = ! plus.isVisible();
    p.setChainOrder ({});
    pumpMessages();
    play();
    shoot ("empty_chain", 1.0f);
    plus.onClick();
    check (hiddenWhenFull && menuEntries().size() == (int) ownMovable().size() + 1 && pickFromMenu ("Cleanup")
               && p.chainOrder() == std::vector<int> { p.modules().find ("cleanup.1") } && strip().shownOrder() == p.chainOrder(),
           "+ is hidden when the chain is full and fills an empty chain");

    // Listen is a tool, not a setting: leaving the panel must end it.
    p.setChainOrder ({ p.modules().find ("deess.1"), p.modules().find ("eq.1") });
    pumpMessages();
    editor->selectSlot (p.modules().find ("deess.1"));
    auto* const esser = p.modules().as<DeEsser> (p.modules().find ("deess.1"));
    esser->listen = true;
    editor->selectSlot (p.modules().find ("eq.1"));
    const bool endedBySwitching = ! esser->listen;
    editor->selectSlot (p.modules().find ("deess.1"));
    esser->listen = true;
    closeEditor (p, base);
    check (endedBySwitching && ! esser->listen, "Listen ends when the panel or the window closes");

    // Opening and closing again and again while audio runs.
    for (int i = 0; i < 20; ++i)
    {
        std::unique_ptr<juce::AudioProcessorEditor> again (p.createEditorAndMakeActive());
        again->setSize (720 + i * 60, 460 + i * 38);
        dynamic_cast<ui::Editor&> (*again).refresh (0.02);
        pumpMessages();
        closeEditor (p, again);
    }
    check (true, "opened, resized and closed 20 more times");
}

TEST_GROUP ("host-threads")
{
    // Some hosts save, load and automate from other threads while audio runs.
    // A beat goes around the ceiling on purpose, so with one only broken sound counts.
    for (const bool beat : { false, true })
    {
        PluginProcessor p;
        prepare (p, 48000.0, 256);
        std::atomic<bool> stop { false }, finite { true };
        std::atomic<float> loudest { 0.0f };
        std::atomic<int> blocks { 0 };
        std::thread audio ([&]
        {
            const Buffer v = sig::phrase (48000.0, 1.0);
            juce::MidiBuffer midi;
            for (std::size_t i = 0; ! stop; i = (i + 256) % (v.size() - 256))
            {
                Audio block (2, 256);
                block.copyFrom (0, 0, v.data() + i, 256);
                block.copyFrom (1, 0, v.data() + i, 256);
                p.processBlock (block, midi);
                for (int ch = 0; ch < 2; ++ch) for (int n = 0; n < 256; ++n) if (! std::isfinite (block.getSample (ch, n))) finite = false; // Asking for the peak can miss it.
                loudest = std::max (loudest.load(), block.getMagnitude (0, 256));
                ++blocks;
            }
        });
        std::thread saver ([&] { while (! stop) { juce::MemoryBlock m; p.getStateInformation (m); } });
        std::mt19937 rng (2);
        std::vector<juce::MemoryBlock> sessions (6);
        for (std::size_t n = 0; n < sessions.size(); ++n)
        {
            PluginProcessor other;
            randomise (other, rng);
            for (int t = 0; t < kTracks; ++t) other.setBeat (t, beat && n % 2 == 0);
            other.getStateInformation (sessions[n]);
        }
        int loads = 0;
        const auto end = juce::Time::getMillisecondCounter() + 3000;
        while (juce::Time::getMillisecondCounter() < end)
        {
            const auto& s = sessions[rng() % sessions.size()];
            p.setStateInformation (s.getData(), (int) s.getSize());
            ++loads;
            juce::Thread::sleep (3);
        }
        stop = true;
        audio.join();
        saver.join();
        check (finite && blocks > 100 && (beat || loudest <= 1.001f), "%s: %d sessions loaded while %d blocks played and another thread kept saving: output stays finite, loudest %.3f", beat ? "with a beat" : "voices only, under the ceiling", loads, blocks.load(), loudest.load());
    }
}

namespace
{
    /// In debug builds, JUCE reports misuse and leaks here.
    struct AssertionLog final : juce::Logger
    {
        void logMessage (const juce::String& message) override
        {
            const bool isAssertion = message.containsIgnoreCase ("assertion");
            if (isAssertion) check (false, "%s", message.toRawUTF8()); else info ("%s", message.toRawUTF8());
        }
    };

    void reportCrash (void*)
    {
        std::printf ("  FAIL  crashed at:\n%s\n", juce::SystemStats::getStackBacktrace().toRawUTF8());
        std::fflush (stdout);
    }
}

int main (int argc, char** argv)
{
    juce::Logger::setCurrentLogger (new AssertionLog()); // Lives until the very end, to catch leaks reported at exit.
    juce::SystemStats::setApplicationCrashHandler (reportCrash);
    const juce::ScopedJuceInitialiser_GUI gui;
    return test::main (argc, argv);
}
