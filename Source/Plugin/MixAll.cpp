#include "MixAll.h"

#include "../Modules/Tune.h"
#include "PluginProcessor.h"

namespace bgvl
{
namespace
{
    constexpr double kEnough = 30.0; ///< Seconds. Timing needs the whole song, everything else does not.
    constexpr double kPatience = 60.0; ///< Seconds. If nobody but the lead has sung by then, there is no timing to fix.
    constexpr int kStopped = 5;      ///< Updates without new sound: the song has stopped.

    bool hasBacks (const PluginProcessor& p)
    {
        for (int t = 0; t < kTracks; ++t) if (p.isTrackConnected (t) && ! p.isMain (t) && ! p.isBeat (t) && p.wasTrackHeard (t)) return true;
        return false;
    }
    bool hasBeat (const PluginProcessor& p)
    {
        for (int t = 0; t < kTracks; ++t) if (p.isTrackConnected (t) && p.isBeat (t)) return true;
        return false;
    }

    /// Something may come in here. Before the first play nobody knows whether it does.
    bool mayHaveBacks (PluginProcessor& p)
    {
        if (const auto all = p.hostTracks().list(); ! all.empty()) // Here it is known.
            return std::any_of (all.begin(), all.end(), [&] (const auto& t) { return t.input >= 0 && ! p.isMain (t.input) && ! p.isBeat (t.input); });
        for (int t = 1; t < kTracks; ++t) if (p.isTrackConnected (t) && ! p.isMain (t) && ! p.isBeat (t)) return true;
        return false;
    }

    /// How a kind of music treats the voices around the lead.
    struct Taste { int gain, fx, level; float duck, beat; };
    Taste tasteOf (const juce::String& genre)
    {
        if (genre == "Rap")   return { 0, 2, 2, 2.5f, 2.0f };
        if (genre == "Pop")   return { 1, 1, 2, 3.0f, 2.0f };
        if (genre == "R&B")   return { 0, 3, 2, 2.0f, 1.5f };
        if (genre == "Rock")  return { 0, 4, 1, 2.0f, 1.5f };
        if (genre == "Latin") return { 0, 1, 2, 3.0f, 2.0f };
        if (genre == "Dance") return { 2, 1, 3, 4.0f, 3.0f };
        if (genre == "Asia")  return { 2, 1, 2, 3.0f, 2.0f };
        if (genre == "Folk")  return { 1, 0, 1, 1.5f, 1.0f };
        return { 0, 0, 2, 2.0f, 1.5f };
    }
}

MixAll::MixAll (PluginProcessor& p) : processor (p)
{
    const std::scoped_lock guard (room->lock);
    room->all.push_back (&p);
}

MixAll::~MixAll()
{
    const std::scoped_lock guard (room->lock);
    std::erase (room->all, &processor);
}

std::vector<PluginProcessor*> MixAll::others() const
{
    const std::scoped_lock guard (room->lock);
    std::vector<PluginProcessor*> found;
    for (auto* const p : room->all) if (p != &processor && p->song() == processor.song()) found.push_back (p);
    return found;
}

bool MixAll::stillOpen (const PluginProcessor* p) const
{
    const std::scoped_lock guard (room->lock);
    return std::find (room->all.begin(), room->all.end(), p) != room->all.end();
}

void MixAll::connectSong()
{
    wiredBefore.reset();
    note.clear();
    const auto all = processor.hostTracks().list();
    if (all.empty()) return; // This program does not let a plugin do it.
    const auto advice = HostTracks::suggest (all);
    const auto isIn = [] (const auto& list, const juce::String& id) { return std::find (list.begin(), list.end(), id) != list.end(); };

    Wiring before;
    for (const auto& t : all)
    {
        if (t.input < 0) continue;
        before.ids.push_back (t.id);
        if (processor.isMain (t.input)) before.mains.push_back (t.id);
        if (processor.isBeat (t.input)) before.beats.push_back (t.id);
    }
    auto wanted = before;
    // Voices that were already chosen by hand stay the choice.
    const bool chosen = std::any_of (all.begin(), all.end(), [&] (const auto& t) { return ! t.own && t.input >= 0 && ! processor.isBeat (t.input); });
    const bool ownVoice = std::any_of (all.begin(), all.end(), [] (const auto& t) { return t.own && t.audio; });
    if (! chosen)
    {
        if (advice.sure)
        {
            for (const auto& id : advice.ids) if (! isIn (wanted.ids, id)) wanted.ids.push_back (id);
            wanted.mains = advice.mains;
        }
        else if (! advice.ids.empty()) note = "Track names do not say what they are. Pick them in Tracks, Choose tracks.";
        // The plugin sits on a voice: that one leads, whatever the others are called.
        if (ownVoice) for (const auto& t : all) if (t.own && ! isIn (wanted.mains, t.id)) wanted.mains.push_back (t.id);
    }
    if (before.beats.empty() && ! advice.beats.empty())
    {
        if (const auto why = processor.hostTracks().beatTrouble(); why.isNotEmpty()) note = "The beat was left alone: " + why + ".";
        else for (const auto& id : advice.beats)
            if (! isIn (wanted.ids, id) && wanted.ids.size() < static_cast<std::size_t> (kTracks)) { wanted.ids.push_back (id); wanted.beats.push_back (id); }
    }
    if (wanted.ids.size() == before.ids.size()) return;
    if (processor.useTracks (wanted.ids, wanted.mains, wanted.beats)) wiredBefore = before;
}

void MixAll::disconnectSong()
{
    if (wiredBefore) processor.useTracks (wiredBefore->ids, wiredBefore->mains, wiredBefore->beats);
    wiredBefore.reset();
}

void MixAll::start()
{
    if (isBusy()) return;
    using Mode = VocalSync::Mode;
    joined.clear();
    steps = {};
    heard = 0.0;
    still = lastMoments = 0;
    std::vector<float> rolesBefore; // Connecting sets them by name.
    for (int t = 0; t < kTracks; ++t) rolesBefore.push_back (processor.trackParameter (t, TrackStrip::role).natural());
    { const PluginProcessor::Quiet quiet (processor); connectSong(); }

    // Who takes part: this one, and the others whose place in the song is known.
    const auto join = [this] (PluginProcessor& p, bool always)
    {
        auto& s = p.vocalSync();
        const int tune = p.modules().find ("tune.1");
        Joined j { &p, static_cast<int> (s.mode()), p.parameter (tune, Tune::key).natural(), p.parameter (tune, Tune::scale).natural(), s.isOn(), {}, p.voiceProfile().checked };
        for (int t = 0; t < kTracks; ++t) j.oldRoles.push_back (p.trackParameter (t, TrackStrip::role).natural());
        const bool back = p.presetId().endsWith (".adlib");
        if (! always && s.mode() == Mode::off && ! back) return;
        if (s.mode() == Mode::off) s.setMode (back ? Mode::follow : Mode::lead);
        joined.push_back (j);
    };
    join (processor, true);
    joined.front().oldRoles = rolesBefore;
    for (auto* const p : others()) if (! p->mixAll().isBusy()) join (*p, false);

    const auto known = processor.vocalSync().status();
    syncing = known.leads > 0 && (known.followers > 0 || std::any_of (joined.begin(), joined.end(), [] (const auto& j) { return mayHaveBacks (*j.plugin); }));
    if (! syncing) putBackModes();
    for (const auto& j : joined)
    {
        auto& p = *j.plugin;
        p.startEasyListening();
        if (! p.voiceProfile().checked) p.voiceCheck().start (false); // A check by hand stays the choice.
        if (hasBeat (p) && ! p.songKey()) p.beatKey().listen (p.getSampleRate());
    }
    if (syncing) processor.vocalSync().listen();
    state = State::waiting;
    says = syncing ? "Play the whole song from the start." : "Play the song, a part with vocals.";
    if (note.isNotEmpty()) says = note + " " + says;
}

void MixAll::putBackModes()
{
    for (const auto& j : joined) if (stillOpen (j.plugin)) j.plugin->vocalSync().setMode (static_cast<VocalSync::Mode> (j.oldMode));
}

bool MixAll::anyoneFollows() const
{
    return processor.vocalSync().status().followers > 0 || std::any_of (joined.begin(), joined.end(), [] (const auto& j) { return hasBacks (*j.plugin); });
}

void MixAll::cancel()
{
    if (! isBusy()) return;
    if (syncing) { processor.vocalSync().cancel(); putBackModes(); }
    for (const auto& j : joined)
    {
        if (! stillOpen (j.plugin)) continue;
        j.plugin->tracks().stopListening();
        j.plugin->voiceCheck().cancel();
        j.plugin->beatKey().cancel();
    }
    joined.clear();
    disconnectSong();
    state = State::idle;
    says.clear();
}

void MixAll::finish()
{
    if (state != State::hearing) return;
    using S = VocalSync::State;
    if (syncing && ! anyoneFollows())
    {
        processor.vocalSync().cancel();
        putBackModes();
        syncing = false;
    }
    if (syncing) if (const auto s = processor.vocalSync().status().state; s == S::hearing || s == S::waiting) processor.vocalSync().finish();
    for (const auto& j : joined)
    {
        if (! stillOpen (j.plugin)) continue;
        j.plugin->tracks().stopListening();
        j.plugin->voiceCheck().finish();
        j.plugin->beatKey().finish();
    }
    state = State::working;
    says = syncing ? "Finding the timing..." : "Mixing...";
}

void MixAll::fail (const juce::String& why)
{
    if (syncing) putBackModes();
    joined.clear();
    disconnectSong();
    state = State::failed;
    says = why;
}

void MixAll::update()
{
    if (! isBusy()) return;
    std::erase_if (joined, [this] (const auto& j) { return ! stillOpen (j.plugin); });

    if (state == State::working)
    {
        using S = VocalSync::State;
        if (syncing) for (const auto& j : joined) if (const auto s = j.plugin->vocalSync().status().state; s != S::idle) return;
        for (const auto& j : joined)
        {
            auto& p = *j.plugin;
            p.voiceCheck().update();
            if (p.beatKey().isBusy() || p.voiceCheck().now() == VoiceCheck::State::thinking) return;
            p.beatKey().takeNews();
        }
        apply();
        return;
    }
    const int moments = processor.tracks().momentsHeard();
    if (moments == 0) return;
    state = State::hearing;
    heard = kMomentSeconds * moments;
    still = moments == lastMoments ? still + 1 : 0;
    lastMoments = moments;
    says = "Listening: " + juce::String (juce::roundToInt (heard)) + " s. " + (syncing ? "Stop the song when it is over." : "Keep it playing.");
    if (still >= kStopped || (! syncing && heard >= kEnough) || (syncing && heard >= kPatience && ! anyoneFollows())) finish();
}

void MixAll::apply()
{
    const auto before = processor.capture();
    std::vector<std::unique_ptr<PluginProcessor::Quiet>> quiet;
    for (const auto& j : joined) quiet.push_back (std::make_unique<PluginProcessor::Quiet> (*j.plugin));
    int beats = 0, fitted = 0, sang = 0, tuned = 0, keyed = 0, ducked = 0, moved = 0;
    for (const auto& j : joined)
    {
        auto& p = *j.plugin;
        // --- 1. Levels, and who sings what.
        auto wanted = p.easyMix();
        wanted.mode = static_cast<int> (PluginProcessor::EasyMode::automatic);
        p.setEasyMix (wanted);
        const int voices = p.finishEasyListening();
        if (voices == 0) { p.voiceCheck().cancel(); continue; }
        sang += voices;
        fitted += p.voiceCheck().apply (false); // The input volumes set the level.

        // --- 2. Timing is ready by now.
        for (const auto& r : p.vocalSync().status().results) moved += r.moved;
        if (syncing) p.vocalSync().setOn (true);

        // --- 3. The key, where the style tunes.
        const int tune = p.modules().find ("tune.1");
        if (p.routing().laneOf (tune) != -2)
        {
            ++tuned;
            if (const auto k = p.offeredKey()) p.useKey (*k);
            if (p.songKey() || p.parameter (tune, Tune::scale).natural() > 0.5f) ++keyed;
        }

        // --- 4 and 5. Balance and effects around the chosen style.
        juce::String genre;
        for (const auto& preset : presets::factoryChains()) if (preset.id == p.presetId()) { genre = preset.genre; break; }
        const auto taste = tasteOf (genre);
        wanted = p.easyMix();
        wanted.inputs = easymix::defaults();
        easymix::applyGain (wanted.inputs, taste.gain);
        easymix::applyFx (wanted.inputs, taste.fx);
        easymix::applyLevel (wanted.inputs, taste.level);
        wanted.mix = -1; wanted.gain = taste.gain; wanted.fx = taste.fx; wanted.level = taste.level;
        p.setEasyMix (wanted);
        p.applyEasyMix();

        // --- 6. The lead pushes the others down while it sings.
        if (hasBacks (p))
        {
            ++ducked;
            auto& duck = p.globalParameter (GlobalFx::duck);
            duck.beginChangeGesture();
            duck.setNatural (taste.duck);
            duck.endChangeGesture();
        }
        if (hasBeat (p))
        {
            ++beats;
            auto& duck = p.globalParameter (GlobalFx::beatDuck);
            duck.beginChangeGesture();
            duck.setNatural (taste.beat);
            duck.endChangeGesture();
        }
    }
    if (sang == 0) { fail ("No voice was heard. Is the song playing, and is this plugin on the vocal?"); return; }

    const auto trouble = processor.vocalSync().status().problem;
    steps[levels] = steps[mix] = steps[effects] = Mark::set;
    steps[timing] = syncing && trouble.isEmpty() ? Mark::set : Mark::skipped;
    steps[key] = keyed > 0 ? Mark::set : Mark::skipped;
    steps[sideChain] = ducked + beats > 0 ? Mark::set : Mark::skipped;
    state = State::done;
    says = "Done. " + juce::String (sang) + (sang == 1 ? " vocal mixed" : " vocals mixed");
    if (steps[timing] == Mark::set) says << ", " << moved << (moved == 1 ? " phrase" : " phrases") << " moved in time";
    if (beats > 0) says << ", the beat makes room";
    if (fitted > 0) says << ", the chain fitted to the voice";
    says << ".";
    if (note.isNotEmpty()) says << " " << note;
    if (syncing && trouble.isNotEmpty()) says << " " << trouble;
    else if (tuned > keyed) says << " Set the key of the song below.";
    processor.wholeSongMixed (before);
}

void MixAll::undo()
{
    if (! canUndo()) return;
    const bool wired = wiredBefore.has_value();
    if (wired) disconnectSong(); // First: it sets roles as well.
    for (const auto& j : joined)
    {
        if (! stillOpen (j.plugin)) continue;
        auto& p = *j.plugin;
        const PluginProcessor::Quiet quiet (p);
        if (! j.wasChecked) p.voiceCheck().takeBack(); // First: Easy Mix knows the trim from before.
        p.undoEasyMix();
        for (int t = 0; t < kTracks; ++t) p.trackParameter (t, TrackStrip::role).setNatural (j.oldRoles[static_cast<std::size_t> (t)]);
        const int tune = p.modules().find ("tune.1");
        p.parameter (tune, Tune::key).setNatural (j.oldKey);
        p.parameter (tune, Tune::scale).setNatural (j.oldScale);
        if (j.oldMode != 0) p.vocalSync().setOn (syncing ? false : j.wasOn);
    }
    if (syncing) putBackModes();
    joined.clear();
    disconnectSong();
    steps = {};
    state = State::idle;
    says = "Everything is back as it was.";
}

} // namespace bgvl
