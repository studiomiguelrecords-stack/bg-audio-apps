// The connection to REAPER, against a stand-in that keeps a small song in memory.
// The interface is declared with the VST3 headers, as REAPER declares it, so a
// wrong layout or id in the plugin shows up here.

#include "Plugin/PluginProcessor.h"

JUCE_BEGIN_IGNORE_WARNINGS_MSVC (4100)
#include <pluginterfaces/base/ftypes.h>
#include <pluginterfaces/base/funknown.h>
JUCE_END_IGNORE_WARNINGS_MSVC

#include "TestFramework.h"

#include <map>

using namespace bgvl;
using test::check;

namespace
{
    struct IReaperHostApplication : public Steinberg::FUnknown
    {
        virtual void* PLUGIN_API getReaperApi (const char* name) = 0;
        virtual void* PLUGIN_API getReaperParent (Steinberg::uint32 what) = 0;
        virtual void* PLUGIN_API reaperExtended (Steinberg::uint32 call, void*, void*, void*) = 0;
    };
    const Steinberg::TUID kInterface = INLINE_UID (0x79655E36, 0x77EE4267, 0xA573FEF7, 0x4912C27C);

    struct FakeFx { std::string name, original; bool open; std::map<int, int> pins; bool on = true; std::vector<std::pair<std::string, std::string>> settings {}; };

    struct FakeTrack
    {
        std::string name;
        int items = 1;
        std::vector<FakeFx> effects;
        bool midi = false;
        FakeTrack* parent = nullptr;
        std::map<std::string, double> values { { "B_MAINSEND", 1.0 }, { "I_NCHAN", 2.0 }, { "I_RECARM", 0.0 }, { "I_FXEN", 1.0 }, { "D_VOL", 1.0 }, { "D_PAN", 0.0 } };
        char guid[16] {};
    };
    struct FakeSend { FakeTrack* from; FakeTrack* to; std::map<std::string, double> values; };

    struct Song
    {
        std::vector<std::unique_ptr<FakeTrack>> tracks;
        std::vector<std::unique_ptr<FakeSend>> sends;
        FakeTrack master;
        FakeTrack* own = nullptr;
        int undoOpen = 0, undoPoints = 0, refresh = 0;

        FakeTrack* add (const char* name, FakeTrack* parent = nullptr)
        {
            auto& t = *tracks.emplace_back (std::make_unique<FakeTrack>());
            t.name = name;
            t.parent = parent;
            t.guid[0] = (char) tracks.size();
            return &t;
        }
        std::vector<FakeSend*> of (FakeTrack* t, int category)
        {
            std::vector<FakeSend*> v;
            for (auto& s : sends) if ((category < 0 ? s->to : s->from) == t) v.push_back (s.get());
            return v;
        }
        FakeSend* between (FakeTrack* from, FakeTrack* to)
        {
            for (auto& s : sends) if (s->from == from && s->to == to) return s.get();
            return nullptr;
        }
    };
    Song* song = nullptr;

    FakeTrack* T (void* t) { return static_cast<FakeTrack*> (t); }
    void copy (const std::string& s, char* to, int size) { juce::String (s).copyToUTF8 (to, (size_t) size); }

    /// The functions, with the signatures from REAPER's API documentation.
    void* function (const std::string& n)
    {
        #define IS(name, lambda) if (n == name) return reinterpret_cast<void*> (+lambda)
        IS ("CountTracks", [] (void*) { return (int) song->tracks.size(); });
        IS ("GetTrack", [] (void*, int i) -> void* { return song->tracks[(size_t) i].get(); });
        IS ("GetParentTrack", [] (void* t) -> void* { return T (t)->parent; });
        IS ("GetMasterTrack", [] (void*) -> void* { return &song->master; });
        IS ("GetTrackName", [] (void* t, char* to, int size) { copy (T (t)->name, to, size); return true; });
        IS ("GetTrackGUID", [] (void* t) -> void* { return T (t)->guid; });
        IS ("CountTrackMediaItems", [] (void* t) { return T (t)->items; });
        IS ("GetTrackMediaItem", [] (void* t, int) { return t; });
        IS ("GetActiveTake", [] (void* t) { return t; });
        IS ("TakeIsMIDI", [] (void* t) { return T (t)->midi; });
        IS ("GetMediaTrackInfo_Value", [] (void* t, const char* k) { return T (t)->values.at (k); });
        IS ("SetMediaTrackInfo_Value", [] (void* t, const char* k, double v) { T (t)->values.at (k) = v; return true; });
        IS ("GetTrackNumSends", [] (void* t, int c) { return (int) song->of (T (t), c).size(); });
        IS ("CreateTrackSend", [] (void* a, void* b) { song->sends.push_back (std::make_unique<FakeSend> (FakeSend { T (a), T (b), { { "D_VOL", 0.5 }, { "D_PAN", 0.0 }, { "I_SENDMODE", 3.0 }, { "I_SRCCHAN", 0.0 }, { "I_DSTCHAN", 0.0 } } })); return (int) song->of (T (a), 0).size() - 1; });
        IS ("RemoveTrackSend", [] (void* t, int c, int i) { auto* const s = song->of (T (t), c)[(size_t) i]; std::erase_if (song->sends, [s] (auto& x) { return x.get() == s; }); return true; });
        IS ("GetSetTrackSendInfo", [] (void* t, int c, int i, const char* k, void*) -> void* { auto* const s = song->of (T (t), c)[(size_t) i]; return std::string (k) == "P_SRCTRACK" ? s->from : s->to; });
        IS ("GetTrackSendInfo_Value", [] (void* t, int c, int i, const char* k) { return song->of (T (t), c)[(size_t) i]->values.at (k); });
        IS ("SetTrackSendInfo_Value", [] (void* t, int c, int i, const char* k, double v) { song->of (T (t), c)[(size_t) i]->values.at (k) = v; return true; });
        #define FX(t, i) T (t)->effects[(size_t) i]
        IS ("TrackFX_GetCount", [] (void* t) { return (int) T (t)->effects.size(); });
        IS ("TrackFX_GetFXName", [] (void* t, int i, char* to, int size) { copy (FX (t, i).name, to, size); return true; });
        IS ("TrackFX_GetNamedConfigParm", [] (void* t, int i, const char* k, char* to, int size)
        {
            const std::string key (k);
            if (key == "original_name") { copy (FX (t, i).original, to, size); return true; }
            if (key == "GainReduction_dB" && FX (t, i).original.find ("Comp") != std::string::npos) { copy ("-5.5", to, size); return true; }
            return false;
        });
        IS ("TrackFX_GetOpen", [] (void* t, int i) { return FX (t, i).open; });
        IS ("TrackFX_GetEnabled", [] (void* t, int i) { return FX (t, i).on; });
        IS ("TrackFX_GetOffline", [] (void*, int) { return false; });
        IS ("TrackFX_GetNumParams", [] (void* t, int i) { return (int) FX (t, i).settings.size(); });
        IS ("TrackFX_GetParamName", [] (void* t, int i, int p, char* to, int size) { copy (FX (t, i).settings[(size_t) p].first, to, size); return true; });
        IS ("TrackFX_GetFormattedParamValue", [] (void* t, int i, int p, char* to, int size) { copy (FX (t, i).settings[(size_t) p].second, to, size); return true; });
        IS ("TrackFX_SetPinMappings", [] (void* t, int i, int, int pin, int low, int) { FX (t, i).pins[pin] = low; return true; });
        #undef FX
        IS ("Undo_BeginBlock2", [] (void*) { ++song->undoOpen; });
        IS ("Undo_EndBlock2", [] (void*, const char*, int) { --song->undoOpen; ++song->undoPoints; });
        IS ("PreventUIRefresh", [] (int n2) { song->refresh += n2; });
        IS ("TrackList_AdjustWindows", [] (bool) {});
        #undef IS
        return nullptr;
    }

    struct FakeReaper final : IReaperHostApplication
    {
        Steinberg::tresult PLUGIN_API queryInterface (const Steinberg::TUID wanted, void** obj) override
        {
            if (! Steinberg::FUnknownPrivate::iidEqual (wanted, kInterface)) { *obj = nullptr; return Steinberg::kNoInterface; }
            ++references;
            *obj = this;
            return Steinberg::kResultOk;
        }
        Steinberg::uint32 PLUGIN_API addRef() override { return ++references; }
        Steinberg::uint32 PLUGIN_API release() override { return --references; }
        void* PLUGIN_API getReaperApi (const char* name) override { return name == missing ? nullptr : function (name); }
        void* PLUGIN_API getReaperParent (Steinberg::uint32 what) override { return what == 1 ? (void*) song->own : what == 3 ? (void*) song : nullptr; }
        void* PLUGIN_API reaperExtended (Steinberg::uint32, void*, void*, void*) override { return nullptr; }
        Steinberg::uint32 references = 1;
        std::string missing;
    };
}

TEST_GROUP ("reaper")
{
    Song s;
    song = &s;
    auto* const bus = s.add ("Vocal Bus");
    bus->items = 0;
    auto* const drums = s.add ("Drums");
    auto* const dub = s.add ("Dub L");
    auto* const lead = s.add ("Lead Vocal");
    auto* const mix = s.add ("Vocal Mix", bus);
    mix->items = 0;
    auto* const printed = s.add ("Vocal Print"); // The plugin's sound goes there.
    auto* const elsewhere = s.add ("Vox Parallel");
    elsewhere->values["B_MAINSEND"] = 0.0;
    auto* const midi = s.add ("Vocal Chops");
    midi->midi = true;
    s.own = mix;
    s.sends.push_back (std::make_unique<FakeSend> (FakeSend { mix, printed, { { "D_VOL", 1.0 }, { "D_PAN", 0.0 }, { "I_SENDMODE", 0.0 }, { "I_SRCCHAN", 0.0 }, { "I_DSTCHAN", 0.0 } } }));
    mix->effects = { { "VST3: BG Vocal Lab", "VST3: BG Vocal Lab", false, {} }, { "ReaEQ", "ReaEQ", true, {} }, { "My mixer", "VST3: BG Vocal Lab", true, {} } };

    FakeReaper host;
    {
        PluginProcessor p;
        p.getVST3ClientExtensions()->setIHostApplication (&host);
        const auto all = p.hostTracks().list();
        const auto has = [&] (const char* name) { return std::any_of (all.begin(), all.end(), [&] (const auto& t) { return t.name == name; }); };
        check (has ("Drums") && has ("Lead Vocal") && has ("Vocal Mix") && ! has ("Vocal Bus") && ! has ("Vocal Print"), "the song's tracks are listed, without the two that would feed back");

        check (p.offerTracks() == PluginProcessor::Offer::connected, "the vocals are connected by themselves");
        auto* const a = s.between (lead, mix);
        auto* const b = s.between (dub, mix);
        check (a != nullptr && b != nullptr && a->values["I_DSTCHAN"] == 0.0 && b->values["I_DSTCHAN"] == 2.0 && a->values["D_VOL"] == 1.0 && a->values["I_SENDMODE"] == 0.0, "lead on input 1, double on input 2, at full level after their faders");
        check (lead->values["B_MAINSEND"] == 0.0 && dub->values["B_MAINSEND"] == 0.0 && drums->values["B_MAINSEND"] == 1.0, "they no longer go to the master as well, and the drums still do");
        check (s.between (drums, mix) == nullptr && s.between (elsewhere, mix) == nullptr && s.between (midi, mix) == nullptr, "drums, a track already sent elsewhere and a MIDI track are left alone");
        bool wired = mix->values["I_NCHAN"] == 16.0;
        for (int pin = 0; pin < 16; ++pin) wired = wired && mix->effects[2].pins[pin] == 1 << pin;
        check (wired && mix->effects[0].pins.empty() && mix->effects[1].pins.empty(), "16 channels, and only the plugin whose window is open is wired, even under another name");
        check (s.undoPoints == 1 && s.undoOpen == 0 && s.refresh == 0, "it is one undo step");
        check (p.isMain (0) && ! p.isMain (1), "the lead is the main voice");

        const auto id = [&] (const char* name) { for (const auto& t : p.hostTracks().list()) if (t.name == name) return t.id; return juce::String(); };
        check (p.useTracks ({ id ("Dub L"), id ("Drums") }, { id ("Dub L") }), "another choice can be sent");
        check (s.between (lead, mix) == nullptr && lead->values["B_MAINSEND"] == 1.0, "a track taken out goes to the master again");
        check (s.between (dub, mix)->values["I_DSTCHAN"] == 2.0 && s.between (drums, mix)->values["I_DSTCHAN"] == 0.0 && p.isMain (1) && ! p.isMain (0), "one that stays keeps its input, and Main follows the track");

        // The dub is on input 2, the plugin's own track has another plugin in front of this one.
        dub->effects = { { "x", "VST: ReaComp (Cockos)", false, {}, true, { { "Threshold", "-20.0" }, { "Ratio", "4.0" } } }, { "x", "VST3: Pro-DS (FabFilter)", false, {}, false, { { "Range", "6.00 dB" } } } };
        const auto chain = p.hostTracks().chain (1);
        check (chain.size() == 2 && chain[0].name == "VST: ReaComp (Cockos)" && chain[0].on && ! chain[1].on && chain[0].controls[1] == "Ratio" && chain[0].text (0) == "-20.0", "the plugins of a track are read with their settings, and which of them are off");
        const auto now = p.hostTracks().reductions (1);
        check (now.size() == 2 && now[0] == 5.5f && now[1] < 0.0f, "and the compressor's meter");
        const auto first = p.hostTracks().chain (0);
        check (first.size() == 2 && first[1].name == "ReaEQ" && p.hostTracks().chain (5).empty(), "input 1 also passes what is above the plugin on its own track");

        s.own = &s.master;
        check (p.hostTracks().list().empty(), "on the master there is no list");
        s.own = mix;
    }
    check (host.references == 1, "the host's object is given back");
    {
        host.missing = "CreateTrackSend";
        PluginProcessor p;
        p.getVST3ClientExtensions()->setIHostApplication (&host);
        check (p.hostTracks().list().empty() && p.offerTracks() == PluginProcessor::Offer::nothing, "an old REAPER without one of the functions: nothing happens");
        p.getVST3ClientExtensions()->setIHostApplication (nullptr);
    }
    song = nullptr;
}

TEST_GROUP ("one-plugin")
{
    // One plugin, on the lead's own track. Nothing on the others.
    using All = MixAll::State;
    Song s;
    song = &s;
    auto* const lead = s.add ("Lead Vocal");
    auto* const dub = s.add ("Dub L");
    auto* const adlib = s.add ("Adlibs");
    auto* const beat = s.add ("Beat 140bpm");
    auto* const other = s.add ("Vox Choir"); // Has a Vocal Lab of its own.
    other->effects = { { "VST3: BG Vocal Lab", "VST3: BG Vocal Lab", false, {} } };
    s.own = lead;
    lead->effects = { { "VST3: BG Vocal Lab", "VST3: BG Vocal Lab", true, {} } };
    FakeReaper host;
    {
        PluginProcessor p;
        p.getVST3ClientExtensions()->setIHostApplication (&host);
        const auto input = [&] (FakeTrack* t) { const auto* const x = s.between (t, lead); return x == nullptr ? -1 : (int) x->values.at ("I_DSTCHAN") / 2; };
        const auto idle = [&] { return s.sends.empty() && dub->values["B_MAINSEND"] == 1.0 && beat->values["B_MAINSEND"] == 1.0 && adlib->values["B_MAINSEND"] == 1.0; };

        p.mixAll().start();
        check (p.mixAll().now() == All::waiting && input (dub) > 0 && input (adlib) > 0 && input (beat) > 0 && input (other) < 0, "one press brings in the double, the ad-libs and the beat, and leaves the track with its own plugin alone");
        check (p.isMain (0) && p.isBeat (input (beat)) && ! p.isMain (input (beat)) && ! p.isBeat (input (dub)) && (int) p.trackParameter (input (adlib), TrackStrip::role).natural() == 3, "the plugin's own voice leads, and the beat is the beat");
        check (beat->values["B_MAINSEND"] == 0.0 && s.undoPoints == 1, "nothing is heard twice, and it is one undo step");
        check (p.vocalSync().mode() == VocalSync::Mode::lead, "the others will follow its timing");
        p.mixAll().cancel();
        bool any = false;
        for (int t = 0; t < kTracks; ++t) any = any || p.isBeat (t);
        check (idle() && ! any, "cancel puts every track back");

        lead->effects.push_back ({ "ReaVerb", "ReaVerb", false, {} });
        p.mixAll().start();
        check (input (beat) < 0 && input (dub) > 0 && p.mixAll().text().contains ("effects after"), "with a reverb after the plugin the beat stays out, and it says why: %s", p.mixAll().text().toRawUTF8());
        p.mixAll().cancel();
        lead->effects.back().on = false;
        lead->values["D_VOL"] = 0.5;
        p.mixAll().start();
        check (input (beat) < 0 && p.mixAll().text().contains ("fader"), "the same when the fader is moved");
        p.mixAll().cancel();
        lead->values["D_VOL"] = 1.0;

        // What was chosen by hand stays.
        const auto id = [&] (const char* name) { for (const auto& t : p.hostTracks().list()) if (t.name == name) return t.id; return juce::String(); };
        p.useTracks ({ id ("Dub L") }, { id ("Lead Vocal") });
        p.mixAll().start();
        check (input (dub) > 0 && input (adlib) < 0 && input (beat) > 0, "voices chosen by hand stay the choice, and only the beat is added");
        p.mixAll().cancel();
        check (input (dub) > 0 && input (beat) < 0, "and cancel goes back to exactly that");
    }
    {
        for (auto* const t : { dub, adlib, beat }) t->name = "Track";
        s.sends.clear();
        for (auto* const t : { dub, adlib, beat }) t->values["B_MAINSEND"] = 1.0;
        PluginProcessor p;
        p.getVST3ClientExtensions()->setIHostApplication (&host);
        p.mixAll().start();
        check (s.sends.empty() && p.mixAll().text().contains ("Choose tracks"), "names that say nothing: it connects nothing and says so");
        p.mixAll().cancel();
        p.getVST3ClientExtensions()->setIHostApplication (nullptr);
    }
    const std::pair<const char*, bool> names[] { { "Beat", true }, { "BEAT 140", true }, { "Instrumental", true }, { "Минус", true }, { "Бийт", true }, { "Beatbox", false }, { "Lead Vocal", false }, { "Beat vox", false }, { "Kick", false } };
    int wrong = 0;
    for (const auto& [name, is] : names) wrong += HostTracks::isBeat (juce::String::fromUTF8 (name)) != is;
    check (wrong == 0, "%d names of a beat are read right", (int) std::size (names));
    song = nullptr;
}
