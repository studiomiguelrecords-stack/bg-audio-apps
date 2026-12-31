// Undo and redo, the two sides, Voice Check, the key from a beat file, favourites.
#include "Plugin/PluginProcessor.h"

#include "Signals.h"
#include "TestFramework.h"

using namespace bgvl;
using test::check;
using test::info;

namespace
{
    constexpr double kRate = 48000.0;

    struct Rig
    {
        PluginProcessor p;
        Rig() { p.setPlayConfigDetails (2, 2, kRate, 512); p.prepareToPlay (kRate, 512); }

        std::vector<float> play (const std::vector<float>& x)
        {
            const int channels = std::max (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
            std::vector<float> out;
            juce::MidiBuffer midi;
            for (std::size_t at = 0; at + 512 <= x.size(); at += 512)
            {
                juce::AudioBuffer<float> b (channels, 512);
                b.clear();
                for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, x.data() + at, 512);
                p.processBlock (b, midi);
                out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + 512);
            }
            return out;
        }
        std::vector<float> values() const { std::vector<float> v; for (auto* q : p.getParameters()) v.push_back (q->getValue()); return v; }
        SlotParameter& operator[] (const char* id) const { return *p.findParameter (id); }
        void turn (const char* id, float v) { auto& q = (*this)[id]; q.beginChangeGesture(); q.setNatural (v); q.endChangeGesture(); }
        void wait() { for (int i = 0; i < 5000 && (p.voiceCheck().isBusy() || p.beatKey().isBusy()); ++i) { p.syncWithMaster(); juce::Thread::sleep (2); } p.syncWithMaster(); }
        void listen (const std::vector<float>& x) { p.voiceCheck().start(); play (x); p.syncWithMaster(); p.voiceCheck().finish(); wait(); }
    };

    int style (const juce::String& id)
    {
        const auto& all = presets::factoryChains();
        for (std::size_t i = 0; i < all.size(); ++i) if (all[i].id == id) return (int) i;
        return -1;
    }

    /// Words of a pulse train, boxy at 450 Hz when asked, with pauses full of room noise and an "s".
    std::vector<float> singer (double boxDb, double room, double peak, double harshDb = 0.0)
    {
        std::mt19937 rng (5);
        std::uniform_real_distribution<double> u (0.0, 1.0);
        std::vector<float> out;
        const auto soft = SvfCoeffs::from (design::lowPass (2.0 * sig::kPi * 600.0 / kRate, 0.6)), cut = SvfCoeffs::from (design::highPass (2.0 * sig::kPi * 90.0 / kRate, 0.7)),
                   a = SvfCoeffs::from (design::bell (2.0 * sig::kPi * 1000.0 / kRate, 0.9, -4.0)), b = SvfCoeffs::from (design::bell (2.0 * sig::kPi * 4000.0 / kRate, 0.7, 7.0)),
                   box = SvfCoeffs::from (design::bell (2.0 * sig::kPi * 450.0 / kRate, 2.0, boxDb)), harsh = SvfCoeffs::from (design::bell (2.0 * sig::kPi * 3200.0 / kRate, 3.0, harshDb)), hiss = SvfCoeffs::from (design::highPass (2.0 * sig::kPi * 6500.0 / kRate, 1.0));
        while (out.size() < 12 * 48000)
        {
            const int n = (int) ((0.25 + 0.25 * u (rng)) * kRate);
            SvfState s[7];
            double phase = 0.0;
            const double hz = 105.0 + 90.0 * u (rng), glide = (u (rng) - 0.5) * 60.0;
            std::vector<float> word;
            for (int i = 0; i < n; ++i)
            {
                phase += (hz + glide * i / n) / kRate;
                double x = 0.0;
                if (phase >= 1.0) { phase -= 1.0; x = 1.0; }
                double y = s[1].process (s[0].process (x, soft) + 0.02 * x, cut);
                y = s[3].process (s[2].process (y, a), b);
                y = s[5].process (s[4].process (y, box), harsh);
                word.push_back ((float) (y * std::pow (std::sin (sig::kPi * i / n), 0.3)));
            }
            sig::scaleToPeak (word, 0.7 + 0.3 * u (rng));
            out.insert (out.end(), word.begin(), word.end());
            SvfState h[2];
            std::vector<float> ess;
            for (int i = 0; i < 4800; ++i) ess.push_back ((float) h[1].process (h[0].process (u (rng) - 0.5, hiss), hiss));
            sig::scaleToPeak (ess, 0.25);
            out.insert (out.end(), ess.begin(), ess.end());
            if (u (rng) < 0.5) out.insert (out.end(), 12000, 0.0f);
        }
        sig::scaleToPeak (out, peak);
        for (auto& x : out) x += (float) (room * 1.732 * 2.0 * (u (rng) - 0.5));
        return out;
    }
}

TEST_GROUP ("undo")
{
    Rig r;
    auto& p = r.p;
    check (! p.canUndo() && ! p.canRedo(), "a new instance has nothing to undo");
    const auto start = r.values();

    r.turn ("fet.1.threshold", -31.0f);
    p.loadPreset (presets::factoryChains()[(std::size_t) style ("raw_street.lead")]);
    const auto routed = p.routing();
    auto next = routed;
    std::reverse (next.main.begin(), next.main.end());
    p.setRouting (next);
    p.amountGesture (routed.main.front(), true);
    p.setAmount (routed.main.front(), 0.5f);
    p.amountGesture (routed.main.front(), false);
    int lane = -1;
    for (const auto& t : presets::laneTemplates()) if (lane < 0 && p.canAddLane (t)) lane = p.addLane (t);
    p.useKey ({ 9, true });
    const auto end = r.values();
    const auto lastRouting = p.routing();
    info ("last step: %s", p.undoLabel().toRawUTF8());
    int steps = 0;
    while (p.canUndo()) { info ("%s", p.undoLabel().toRawUTF8()); p.undo(); ++steps; }
    check (lane >= 0 && steps == 6, "a knob, a preset, the order, an amount, a lane and the key are %d steps", steps);
    check (r.values() == start && p.presetId() == "clean.lead" && ! p.isPresetEdited(), "undoing all of them brings back every value exactly");
    while (p.canRedo()) p.redo();
    check (r.values() == end && p.routing() == lastRouting, "and redoing them brings every value back again");

    p.undo();
    check (p.canRedo(), "one step back leaves a way forward");
    r.turn ("fet.1.release", 77.0f);
    check (! p.canRedo(), "a new change ends the way forward");

    // Automation is not a step, and undo leaves it where it is.
    r["delay.1.mix"].setNatural (33.0f);
    r.turn ("fet.1.attack", 5.0f);
    r["delay.1.mix"].setNatural (44.0f);
    p.undo();
    check (r["delay.1.mix"].natural() == 44.0f, "undo does not touch what automation moved");

    r.turn ("fet.1.release", 100.0f);
    r["bypass"].beginChangeGesture(); r["bypass"].setNatural (1.0f); r["bypass"].endChangeGesture();
    p.undo();
    check (r["bypass"].natural() == 1.0f, "the bypass is not a step");
    r["bypass"].setNatural (0.0f);

    for (int i = 0; i < 300; ++i) p.useKey ({ i % 12, false });
    int many = 0;
    while (p.canUndo()) { p.undo(); ++many; }
    check (many >= 1 && many <= 100, "quick repeats join, and there are never more than 100 steps (%d)", many);

    juce::MemoryBlock data;
    p.getStateInformation (data);
    r.turn ("fet.1.ratio", 3.0f);
    p.setStateInformation (data.getData(), (int) data.getSize());
    check (! p.canUndo(), "opening a project starts anew");

    // While sound runs.
    const auto x = sig::phrase (kRate, 1.0);
    bool fine = true;
    for (int i = 0; i < 40; ++i)
    {
        p.loadPreset (presets::factoryChains()[(std::size_t) (i * 7)]);
        for (const float v : r.play (std::vector<float> (x.begin() + i * 1024, x.begin() + i * 1024 + 1024))) fine = fine && std::isfinite (v) && std::abs (v) <= 1.0f;
        if (i % 2) p.undo();
        r.play (std::vector<float> (1024));
    }
    check (fine, "undo while playing: the sound stays clean");
}

TEST_GROUP ("two-sides")
{
    Rig r;
    auto& p = r.p;
    r.turn ("fet.1.threshold", -20.0f);
    const auto a = r.values();
    p.switchSide();
    check (p.side() == 1 && r.values() == a, "B starts as a copy of A");
    p.loadPreset (presets::factoryChains()[(std::size_t) style ("raw_street.hook")]);
    const auto b = r.values();
    p.switchSide();
    check (p.side() == 0 && r.values() == a && p.presetId() == "clean.lead", "back on A everything is A again");
    p.switchSide();
    check (r.values() == b && p.presetId() == "raw_street.hook", "and B is still B");
    p.undo();
    check (p.side() == 0 && r.values() == a, "switching can be undone");
    p.redo();
    p.copySide();
    p.switchSide();
    check (r.values() == b, "Copy makes both the same");
}

TEST_GROUP ("voice-check")
{
    { // Without it nothing changes, to the last bit.
        Rig one;
        auto& p = one.p;
        const auto x = sig::phrase (kRate, 2.0);
        const auto y = one.play (x);
        Rig two;
        two["voice.on"].setNatural (0.0f);
        check (y == two.play (x) && ! p.voiceProfile().checked, "with the default settings the sound is the same as without the new part, bit for bit");
        const auto xml = p.captureSession().toXml()->toString();
        check (! xml.contains ("<voice"), "and nothing is written into the project about it");
    }
    Rig r;
    auto& p = r.p;
    p.loadPreset (presets::factoryChains()[(std::size_t) style ("raw_street.lead")]);
    const auto before = r.values();
    r.listen (singer (9.0, 0.002, 0.1, 11.0));
    auto& c = p.voiceCheck();
    for (const auto& i : c.items()) info ("%s: %s", i.title.toRawUTF8(), i.detail.toRawUTF8());
    using Kind = VoiceCheck::Kind;
    const auto has = [&] (Kind k) { return std::count_if (c.items().begin(), c.items().end(), [k] (const auto& i) { return i.kind == k; }); };
    check (c.now() == VoiceCheck::State::done && has (Kind::level) == 1 && has (Kind::tone) >= 1 && has (Kind::harsh) == 1 && has (Kind::ess) == 1 && has (Kind::noise) == 1, "a quiet, boxy, harsh voice in a noisy room: every point is found");
    check (std::abs (r["input.trim"].natural() - 11.0f) < 1.5f && r["voice.fix1.gain"].natural() < -1.0f && r["voice.smooth"].natural() >= 30.0f, "trim %+.1f dB, fix %.1f dB at %.0f Hz, Smooth %.0f %%", r["input.trim"].natural(), r["voice.fix1.gain"].natural(), r["voice.fix1.freq"].natural(), r["voice.smooth"].natural());
    check (! p.isPresetEdited(), "the style does not count as changed by hand");
    const float ess = *p.voiceProfile().essFreq, gate = *p.voiceProfile().gate;

    int same = 0, all = 0;
    for (std::size_t i = 0; i < presets::factoryChains().size(); i += 21)
    {
        p.loadPreset (presets::factoryChains()[i]);
        ++all;
        same += r["deess.1.freq"].natural() == ess && r["cleanup.1.threshold"].natural() == gate && r["voice.fix1.gain"].natural() < -1.0f && ! p.isPresetEdited();
    }
    check (same == all, "%d of %d styles take the voice over when they are chosen", same, all);
    p.loadPreset (presets::factoryChains()[(std::size_t) style ("raw_street.lead")]);

    juce::MemoryBlock data;
    p.getStateInformation (data);
    Rig again;
    again.p.setStateInformation (data.getData(), (int) data.getSize());
    check (again.values() == r.values() && again.p.voiceProfile() == p.voiceProfile() && ! again.p.isPresetEdited(), "the project remembers all of it");

    const auto fitted = r.values();
    for (std::size_t i = 0; i < c.items().size(); ++i) { c.setOn (i, false); }
    check (r.values() == before && ! p.isPresetEdited(), "every point switched off: every value is back exactly");
    for (std::size_t i = 0; i < c.items().size(); ++i) c.setOn (i, true);
    check (r.values() == fitted, "and on again");

    // A module turned down stays turned down.
    const int slot = p.modules().find ("deess.1");
    p.setAmount (slot, 0.5f);
    for (std::size_t i = 0; i < c.items().size(); ++i) if (c.items()[i].kind == Kind::ess) c.setOn (i, false);
    check (std::abs (p.amount (slot) - 0.5f) < 1.0e-4f, "a module at 50 %% stays at 50 %%");

    Rig u;
    const auto clean = u.values();
    u.listen (singer (9.0, 0.002, 0.1));
    check (u.p.canUndo() && u.values() != clean, "one check");
    u.p.undo();
    check (! u.p.canUndo() && u.values() == clean && ! u.p.voiceProfile().checked, "is one step back");

    Rig good;
    good.listen (singer (0.0, 0.0001, 0.355));
    for (const auto& i : good.p.voiceCheck().items()) info ("%s: %s", i.title.toRawUTF8(), i.detail.toRawUTF8());
    check (good["voice.fix1.gain"].natural() == 0.0f && good["voice.smooth"].natural() == 0.0f && good["input.trim"].natural() == 0.0f && ! good.p.voiceProfile().gate, "a good recording at the right level is left alone: %s", good.p.voiceCheck().text().toRawUTF8());

    Rig none;
    none.listen (std::vector<float> (48000 * 4));
    check (none.p.voiceCheck().now() == VoiceCheck::State::failed && ! none.p.canUndo(), "silence: %s", none.p.voiceCheck().text().toRawUTF8());

    { // Closing the plugin at the worst moment.
        for (int i = 0; i < 20; ++i)
        {
            Rig q;
            q.p.voiceCheck().start();
            q.play (singer (0.0, 0.001, 0.3));
            q.p.voiceCheck().finish();
        }
        check (true, "closed twenty times while it was thinking");
    }
}

TEST_GROUP ("comparing")
{
    Rig r;
    auto& p = r.p;
    p.loadPreset (presets::factoryChains()[(std::size_t) style ("raw_street.lead")]);
    const auto x = singer (0.0, 0.0001, 0.2);
    const std::vector<float> first (x.begin(), x.begin() + 6 * 48000), second (x.begin() + 6 * 48000, x.end());
    const auto wet = r.play (first);
    p.setComparing (true);
    const auto raw = r.play (second);
    const auto late = (std::size_t) p.getLatencySamples();
    double g = 0.0, xx = 0.0, e = 0.0;
    for (std::size_t i = 48000; i < raw.size(); ++i) { g += raw[i] * (double) second[i - late]; xx += (double) second[i - late] * second[i - late]; }
    g /= xx;
    for (std::size_t i = 48000; i < raw.size(); ++i) e = std::max (e, std::abs (raw[i] - g * second[i - late]));
    check (g > 1.05 && e < 1.0e-5, "Compare plays the untouched voice, %.1f dB louder and otherwise unchanged", 20.0 * std::log10 (g));
    juce::MemoryBlock data;
    p.getStateInformation (data);
    p.setNonRealtime (true);
    Rig other;
    other.p.setStateInformation (data.getData(), (int) data.getSize());
    other.p.setNonRealtime (true);
    r.p.prepareToPlay (kRate, 512);
    check (r.play (first) == other.play (first) && ! other.p.isComparing(), "it never gets into an export or a project");
}

TEST_GROUP ("beat-key")
{
    const auto folder = juce::File::createTempFile ("beat");
    folder.createDirectory();
    const auto write = [&] (const juce::String& name, const std::vector<std::vector<int>>& chords)
    {
        const auto file = folder.getChildFile (name);
        juce::AudioBuffer<float> b (2, 48000 * 24);
        b.clear();
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / kRate;
            double y = 0.0;
            for (const int note : chords[(std::size_t) (t / 2.0) % chords.size()]) for (int h = 1; h <= 4; ++h) y += 0.05 / h * std::sin (2.0 * sig::kPi * 440.0 * std::exp2 ((note - 69) / 12.0) * h * t);
            for (int ch = 0; ch < 2; ++ch) b.setSample (ch, i, (float) (y * std::exp (-1.2 * std::fmod (t, 0.5))));
        }
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (kRate).withNumChannels (2).withBitsPerSample (16))) writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        return file;
    };
    Rig r;
    auto& p = r.p;
    // A minor: Am F Dm E(m)
    p.openBeat (write ("beat.wav", { { 45, 57, 60, 64 }, { 41, 57, 60, 65 }, { 38, 57, 62, 65 }, { 40, 55, 59, 64 } }));
    r.wait();
    check (r["tune.1.key"].natural() == 9.0f && r["tune.1.scale"].natural() == 2.0f, "%s", p.beatKey().text().toRawUTF8());
    check (! p.offeredKey(), "it is not offered as well");
    p.undo();
    check (r["tune.1.scale"].natural() != 2.0f, "and it is one step back");
    const auto text = folder.getChildFile ("beat.mp3");
    text.replaceWithText ("not a song");
    const float key = r["tune.1.key"].natural();
    p.openBeat (text);
    r.wait();
    check (r["tune.1.key"].natural() == key, "a broken file changes nothing: %s", p.beatKey().text().toRawUTF8());
    folder.deleteRecursively();
}

TEST_GROUP ("favourites")
{
    const auto old = presets::folder(), folder = juce::File::createTempFile ("favourites");
    presets::setFolder (folder);
    check (presets::favourites().isEmpty(), "none at first");
    presets::setFavourite ("raw_street", true);
    presets::setFavourite ("clean", true);
    presets::setFavourite ("raw_street", true);
    check (presets::favourites().size() == 2, "two kept, none twice");
    presets::setFavourite ("clean", false);
    check (presets::favourites() == juce::StringArray ("raw_street"), "and one taken away");
    folder.deleteRecursively();
    presets::setFolder (old);
}

// The plugin people have now beside the new one: the same project, the same voice.
// Runs when BGVL_OLD_VST3 names a build of an earlier version.
TEST_GROUP ("old-version")
{
    const auto path = juce::SystemStats::getEnvironmentVariable ("BGVL_OLD_VST3", {});
    if (path.isEmpty()) { info ("skipped: BGVL_OLD_VST3 is not set"); return; }
    PluginProcessor source;
    juce::String problem;
    const auto load = [&] (const juce::String& file)
    {
        const auto found = source.catalog().open (file, problem);
        auto one = found.empty() ? nullptr : source.catalog().create (found.front(), kRate, problem);
        if (one != nullptr) { one->setRateAndBufferSizeDetails (kRate, 512); one->prepareToPlay (kRate, 512); }
        return one;
    };
    auto voice = singer (3.0, 0.0005, 0.4);
    voice.resize (3 * 48000);
    int same = 0, all = 0, loud = 0;
    juce::String oldVersion, newVersion;
    for (std::size_t i = 0; i < presets::factoryChains().size(); i += 37)
    {
        source.loadPreset (presets::factoryChains()[i]);
        source.setQuality (i % 2 ? Quality::live : Quality::mix);
        juce::MemoryBlock inner, asked, project;
        source.getStateInformation (inner);
        juce::XmlElement wrapped ("VST3PluginState");
        wrapped.createNewChildElement ("IComponent")->addTextElement (inner.toBase64Encoding());
        juce::AudioProcessor::copyXmlToBinary (wrapped, asked);

        auto old = load (path), now = load (BGVL_BUILT_VST3);
        if (old == nullptr || now == nullptr) { check (false, "loading failed: %s", problem.toRawUTF8()); return; }
        oldVersion = old->getPluginDescription().version;
        newVersion = now->getPluginDescription().version;
        old->setStateInformation (asked.getData(), (int) asked.getSize());
        old->getStateInformation (project); // Saved by the old one, opened by both.
        old->setStateInformation (project.getData(), (int) project.getSize());
        now->setStateInformation (project.getData(), (int) project.getSize());
        const auto play = [&] (juce::AudioPluginInstance& p)
        {
            std::vector<float> out;
            juce::MidiBuffer midi;
            for (std::size_t at = 0; at + 512 <= voice.size(); at += 512)
            {
                juce::AudioBuffer<float> b (std::max (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), 512);
                b.clear();
                for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, voice.data() + at, 512);
                p.processBlock (b, midi);
                for (int ch = 0; ch < 2; ++ch) out.insert (out.end(), b.getReadPointer (ch), b.getReadPointer (ch) + 512);
            }
            return out;
        };
        const auto a = play (*old), b = play (*now);
        ++all;
        same += a == b && old->getLatencySamples() == now->getLatencySamples();
        loud += sig::rmsDb (a.data() + a.size() / 2, a.size() / 2) > -40.0;
    }
    check (oldVersion != newVersion, "version %s beside version %s", oldVersion.toRawUTF8(), newVersion.toRawUTF8());
    check (same == all && loud == all, "%d of %d projects sound the same to the last bit", same, all);
}
