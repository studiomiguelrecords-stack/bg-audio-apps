// BG Vocal Lab and BG Master Lab in one song, from the side of the voice.

#include "Link/Link.h"
#include "Link/ReaperHost.h"
#include "Modules/Stages.h"
#include "Modules/Tune.h"
#include "UI/Editor.h"

#include "TestFramework.h"

#include <set>
#include <thread>

using namespace bgvl;
using link::Member;
using test::check;
using test::info;

namespace
{
    /// REAPER, as far as it matters here: it says which song a plugin is in.
    struct FakeHost final : HostObject
    {
        std::int32_t queryInterface (const char*, void** object) override { *object = this; return 0; }
        std::uint32_t addRef() override  { return 1; }
        std::uint32_t release() override { return 1; }
        void* getReaperApi (const char*) override { return nullptr; }
        void* getReaperParent (std::uint32_t what) override { return what == 3 ? song : nullptr; }
        void* song = nullptr;
    };

    SlotParameter& outputGain (PluginProcessor& p) { return p.parameter (p.modules().outputIndex(), OutputStage::gain); }

    juce::Button* button (juce::Component& parent, const juce::String& title)
    {
        for (auto* c : parent.getChildren())
        {
            if (auto* const b = dynamic_cast<juce::Button*> (c); b != nullptr && b->isVisible() && b->getTitle() == title) return b;
            if (auto* const inside = button (*c, title)) return inside;
        }
        return nullptr;
    }

    void byHand (SlotParameter& p, float value) { p.beginChangeGesture(); p.setNatural (value); p.endChangeGesture(); }
}

TEST_GROUP ("link")
{
    {
        Member voice (Member::Kind::voice);
        check (voice.partners() == 0 && ! voice.songKey(), "a voice on its own is not connected");
        {
            Member master (Member::Kind::master);
            check (voice.partners() == 1 && master.partners() == 1, "both see each other");
            master.publishKey (SongKey { 9, true });
            check (voice.songKey() == SongKey { 9, true }, "the key arrives: %s", voice.songKey()->text().c_str());

            const auto before = master.voices().front();
            voice.voiceChanged();
            voice.publishGain (-3.25f);
            const auto after = master.voices().front();
            check (after.id == before.id && after.changes == before.changes + 1 && std::abs (after.gainDb + 3.25f) < 0.006f, "a change and the gain arrive");

            master.nudgeVoices (0.5f);
            master.nudgeVoices (0.5f);
            master.nudgeVoices (-1.5f);
            const float by = voice.takeNudge(), again = voice.takeNudge();
            check (std::abs (by + 0.5f) < 1.0e-4f && again == 0.0f, "quick clicks add up to %.1f dB and count once", by);

            Member second (Member::Kind::master), another (Member::Kind::voice);
            second.publishKey (SongKey { 4, false });
            check (voice.songKey() == SongKey { 4, false } && master.partners() == 2, "with two masters the latest key counts");
            master.publishKey (SongKey { 9, true });
            check (voice.songKey() == SongKey { 4, false }, "saying the same key again is nothing new");
        }
        check (voice.partners() == 0 && ! voice.songKey(), "and nothing is left when the master is taken away");
    }
    {
        int a = 0, b = 0;
        Member voiceA (Member::Kind::voice), masterA (Member::Kind::master), voiceB (Member::Kind::voice), masterB (Member::Kind::master);
        voiceA.setSong (&a);
        masterA.setSong (&a);
        voiceB.setSong (&b);
        masterB.setSong (&b);
        masterA.publishKey (SongKey { 2, false });
        masterA.nudgeVoices (1.0f);
        check (voiceA.partners() == 1 && voiceB.partners() == 1 && voiceA.songKey() && ! voiceB.songKey() && voiceA.takeNudge() == 1.0f && voiceB.takeNudge() == 0.0f, "two songs open at once stay apart");
    }
    {
        std::vector<std::unique_ptr<Member>> many;
        for (int i = 0; i < 300; ++i) many.push_back (std::make_unique<Member> (Member::Kind::voice));
        many.back()->voiceChanged();
        many.back()->publishGain (1.0f);
        check (many.back()->partners() == 0 && many.back()->takeNudge() == 0.0f, "300 plugins at once: those without room just work alone");
        many.clear();
        Member voice (Member::Kind::voice), master (Member::Kind::master);
        check (voice.partners() == 1, "and the room is free again afterwards");
    }
    {
        // Plugins come and go on several threads while a master looks on.
        std::atomic<bool> stop { false };
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) threads.emplace_back ([&] { while (! stop) { Member v (Member::Kind::voice); v.voiceChanged(); v.takeNudge(); } });
        Member master (Member::Kind::master);
        bool sound = true;
        for (int i = 0; i < 20000; ++i)
        {
            const auto all = master.voices();
            std::set<std::uint32_t> ids;
            for (const auto& v : all) ids.insert (v.id);
            sound = sound && all.size() <= 4 && ids.size() == all.size();
            master.nudgeVoices (0.1f);
        }
        stop = true;
        for (auto& t : threads) t.join();
        check (sound && master.partners() == 0, "20000 looks while voices come and go on four threads");
    }
    {
        // Fast clicks in the master while the voice is picking them up.
        Member voice (Member::Kind::voice), master (Member::Kind::master);
        std::atomic<bool> stop { false };
        double got = 0.0;
        std::thread picker ([&] { while (! stop) got += voice.takeNudge(); });
        for (int i = 0; i < 20000; ++i) master.nudgeVoices (0.5f);
        stop = true;
        picker.join();
        got += voice.takeNudge();
        check (std::abs (got - 10000.0) < 0.5, "20000 fast volume clicks: %.1f of 10000 dB arrive", got);
    }
}

TEST_GROUP ("master-link")
{
    PluginProcessor p;
    p.loadPreset (presets::factoryChains().front());
    const int tune = p.modules().find ("tune.1");
    auto &key = p.parameter (tune, Tune::key), &scale = p.parameter (tune, Tune::scale);
    byHand (key, 0.0f);
    byHand (scale, 0.0f);
    p.syncWithMaster();
    check (! p.isLinked() && ! p.offeredKey(), "alone: not connected, nothing offered");

    auto master = std::make_unique<Member> (Member::Kind::master);
    const SongKey found { 9, true };
    master->publishKey (found);
    p.syncWithMaster();
    check (p.isLinked() && p.offeredKey() == found, "the key from the master is offered");
    check (key.natural() == 0.0f && scale.natural() == 0.0f, "but not set by itself");

    // The offer in the window.
    std::unique_ptr<juce::AudioProcessorEditor> window (p.createEditorAndMakeActive());
    auto& editor = dynamic_cast<ui::Editor&> (*window);
    editor.setSize (ui::Editor::kBaseWidth, ui::Editor::kBaseHeight);
    editor.showAdvanced (false);
    const auto shoot = [&] (const char* name)
    {
        editor.refresh (0.2);
        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile ("screenshots");
        folder.createDirectory();
        const auto file = folder.getChildFile (juce::String (name) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        check (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f), stream), "screenshot %s", name);
    };
    editor.refresh (0.2);
    check (button (editor, "Use the key from the master") == nullptr, "a style without tuning has no use for it, so the window does not ask");
    p.loadPreset (presets::factoryChains()[(std::size_t) presets::kRoles]);
    shoot ("link_offer");
    auto* const yes = button (editor, "Use the key from the master");
    check (yes != nullptr && button (editor, "Keep the present key") != nullptr, "the simple view asks");
    if (yes != nullptr) yes->onClick();
    check (key.natural() == 9.0f && scale.natural() == 2.0f && ! p.offeredKey(), "Yes sets A minor, and the question is gone");
    shoot ("link_used");
    check (button (editor, "Use the key from the master") == nullptr, "also from the window");

    byHand (scale, 3.0f);
    check (! p.offeredKey(), "A harmonic minor stays: it was chosen on purpose");
    byHand (key, 0.0f);
    byHand (scale, 1.0f);
    check (! p.offeredKey(), "C major stays: it has the same notes");
    byHand (scale, 2.0f);
    check (p.offeredKey() == found, "C minor does not fit, so A minor is offered");
    editor.refresh (0.2);
    if (auto* const no = button (editor, "Keep the present key")) no->onClick();
    check (! p.offeredKey() && key.natural() == 0.0f, "No keeps C minor");
    juce::MemoryBlock state;
    p.getStateInformation (state);
    {
        PluginProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        q.syncWithMaster();
        check (q.isLinked() && ! q.offeredKey(), "and that is remembered with the project");
    }
    master->publishKey (SongKey { 4, true });
    check (p.offeredKey() == SongKey { 4, true }, "another key is offered again");

    // Louder and quieter.
    p.syncWithMaster();
    const float gain = outputGain (p).natural();
    master->nudgeVoices (0.5f);
    master->nudgeVoices (0.5f);
    p.syncWithMaster();
    check (std::abs (outputGain (p).natural() - gain - 1.0f) < 1.0e-3f && std::abs (master->voices().front().gainDb - outputGain (p).natural()) < 0.01f, "two clicks: output gain from %.1f to %.1f dB", gain, outputGain (p).natural());
    master->nudgeVoices (100.0f);
    p.syncWithMaster();
    check (outputGain (p).natural() == outputGain (p).spec().max, "it stops at the end of the control");
    byHand (outputGain (p), 0.0f);

    // What counts as a change.
    const auto changes = [&] { return master->voices().front().changes; };
    const auto counts = [&] (const char* what, bool wanted, const std::function<void()>& act)
    {
        const auto before = changes();
        act();
        check ((changes() != before) == wanted, "%s %s", what, wanted ? "is a change" : "is none");
    };
    auto& eq = p.parameter (p.modules().find ("eq.1"), 3);
    counts ("a control moved by hand", true, [&] { byHand (eq, eq.natural() == eq.spec().max ? eq.spec().min : eq.spec().max); });
    counts ("a control touched but not moved", false, [&] { byHand (eq, eq.natural()); });
    counts ("automation", false, [&] { eq.setValueNotifyingHost (0.3f); });
    counts ("another style", true, [&] { p.loadPreset (presets::factoryChains()[4]); });
    counts ("another order", true, [&] { auto o = p.chainOrder(); std::swap (o[0], o[1]); p.setChainOrder (o); });
    counts ("saving", false, [&] { p.getStateInformation (state); });
    counts ("loading the same again", false, [&] { p.setStateInformation (state.getData(), (int) state.getSize()); });
    byHand (eq, eq.natural() > 0.0f ? eq.spec().min : eq.spec().max);
    counts ("undo in the host", true, [&] { p.setStateInformation (state.getData(), (int) state.getSize()); });
    counts ("opening the window", false, [&] { editor.showAdvanced (true); editor.refresh (0.2); editor.showTracks(); editor.refresh (0.2); });

    // Two songs in REAPER.
    int one = 0, two = 0;
    FakeHost host;
    host.song = &one;
    p.getVST3ClientExtensions()->setIHostApplication (reinterpret_cast<Steinberg::FUnknown*> (&host));
    p.syncWithMaster();
    check (! p.isLinked(), "a master in another song is not seen");
    master->setSong (&one);
    check (p.isLinked(), "one in the same song is");
    host.song = &two;
    p.syncWithMaster();
    check (! p.isLinked(), "and not after a move to another song");
    p.getVST3ClientExtensions()->setIHostApplication (nullptr);
    p.syncWithMaster();
    master.reset();

    // The other plugin as it is delivered: a second file in the same process.
    juce::String problem;
    const auto effects = p.catalog().open (BGVL_BUILT_MASTER_VST3, problem);
    check (effects.size() == 1, "the built BG Master Lab opens (%s)", effects.empty() ? problem.toRawUTF8() : effects.front().name.toRawUTF8());
    if (! effects.empty())
    {
        auto real = p.catalog().create (effects.front(), 48000.0, problem);
        p.syncWithMaster();
        check (real != nullptr && p.isLinked(), "it and this plugin find each other");
        real.reset();
        check (! p.isLinked(), "until it is removed");
    }
    editor.refresh (0.2);
    p.editorBeingDeleted (window.get());
    window.reset();
}
