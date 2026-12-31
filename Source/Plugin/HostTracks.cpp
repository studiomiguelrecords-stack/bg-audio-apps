#include "HostTracks.h"

#include "../Link/ReaperHost.h"

#include <set>

namespace bgvl
{

// ------------------------------------------------------------------- Names

namespace
{
    /// Lower case words, split at everything that is not a letter: "Lead-Vox_2"
    /// gives "lead" and "vox". JUCE's own functions know only Latin letters.
    juce::StringArray wordsOf (const juce::String& name)
    {
        juce::String spaced;
        for (auto c : name)
        {
            if (c >= 0x410 && c <= 0x42F) c += 0x20; // Cyrillic capitals.
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0xC0;
            spaced += juce::String::charToString (letter ? c < 0x80 ? juce::CharacterFunctions::toLowerCase (c) : c : (juce::juce_wchar) ' ');
        }
        auto words = juce::StringArray::fromTokens (spaced, " ", {});
        words.removeEmptyStrings();
        return words;
    }

    /// Long keys count anywhere in a word, short ones only as a whole word.
    bool says (const juce::StringArray& words, std::initializer_list<const char*> keys)
    {
        for (const auto* const k : keys)
        {
            const auto key = juce::String::fromUTF8 (k);
            for (const auto& w : words) if (key.length() >= 4 ? w.contains (key) : w == key) return true;
        }
        return false;
    }
}

bool HostTracks::isVocal (const juce::String& name)
{
    const auto w = wordsOf (name);
    return says (w, { "vocal", "voc", "vocs", "vox", "voice", "singer", "вокал", "глас", "гласове", "пеене" });
}

bool HostTracks::isInstrument (const juce::String& name)
{
    return ! isVocal (name) && says (wordsOf (name), { "drum", "kick", "snare", "hihat", "hat", "hats", "clap", "perc", "bass", "beat", "instr", "guitar", "gtr", "piano", "keys", "synth", "pad", "pads",
        "pluck", "bell", "string", "brass", "loop", "sample", "melody", "click", "metronome", "playback", "минус", "барабан", "бийт", "бас", "китара", "пиано", "инструм", "синт" });
}

bool HostTracks::isBeat (const juce::String& name)
{
    if (says (wordsOf (name), { "beatbox", "бийтбокс" })) return false; // That is a mouth.
    return ! isVocal (name) && says (wordsOf (name), { "beat", "instrumental", "instr", "playback", "karaoke", "минус", "бийт", "бит", "инструментал", "плейбек" });
}

std::optional<Role> HostTracks::roleFromName (const juce::String& name)
{
    if (isInstrument (name)) return {};
    const auto w = wordsOf (name);
    const auto joined = juce::StringArray (w.joinIntoString ({}));
    if (says (joined, { "adlib", "адлиб" })) return Role::adlib;
    if (says (w, { "choir", "gang", "crowd", "хор", "хорове" })) return Role::choir;
    if (says (w, { "dub", "dubs", "double", "dbl", "дубъл", "дубли", "дуб" })) return Role::dub;
    if (says (w, { "harm", "harmony", "terza", "хармон", "терц", "back", "backs", "bgv", "bgvs", "bv", "bvs", "backing", "бек", "беквокал" })) return Role::harmony;
    if (says (w, { "lead", "main", "ld", "lv", "лийд", "водещ", "главен", "основен" })) return Role::lead;
    return {};
}

int HostTracks::freeInputs (const std::vector<Track>& all)
{
    return kTracks - static_cast<int> (std::any_of (all.begin(), all.end(), [] (const auto& t) { return t.own && t.audio; }));
}

HostTracks::Suggestion HostTracks::suggest (const std::vector<Track>& all)
{
    const auto choose = [&all] (auto&& wanted)
    {
        std::vector<const Track*> v;
        for (const auto& t : all) if (! t.own && t.audio && ! t.away && ! t.lab && wanted (t)) v.push_back (&t);
        return v;
    };
    Suggestion s;
    auto chosen = choose ([] (const Track& t) { return ! isInstrument (t.name) && (isVocal (t.name) || roleFromName (t.name)); });
    s.sure = ! chosen.empty();
    if (chosen.empty()) chosen = choose ([] (const Track& t) { return ! isInstrument (t.name); });

    // Leads first, or a long list of doubles could push one out.
    std::stable_partition (chosen.begin(), chosen.end(), [] (const Track* t) { return roleFromName (t->name) == Role::lead; });
    const auto room = static_cast<std::size_t> (freeInputs (all));
    if (chosen.size() > room) { chosen.resize (room); s.sure = false; } // Which ones is for the user to say.
    for (const auto* t : chosen)
    {
        s.ids.push_back (t->id);
        if (roleFromName (t->name) == Role::lead) s.mains.push_back (t->id);
    }

    // Without a name that says so: the plugin's own voice, or the first one without another role.
    if (s.mains.empty())
    {
        const auto own = std::find_if (all.begin(), all.end(), [] (const auto& t) { return t.own && t.audio; });
        const auto plain = std::find_if (chosen.begin(), chosen.end(), [] (const Track* t) { return ! roleFromName (t->name); });
        if (own != all.end())           s.mains.push_back (own->id);
        else if (plain != chosen.end()) s.mains.push_back ((*plain)->id);
        else if (! chosen.empty())      s.mains.push_back (chosen.front()->id);
    }

    // The music: by its name, a folder that holds all of it before what is inside, or the only other track.
    std::vector<const Track*> beats;
    for (const auto& t : all) if (! t.own && ! t.away && ! t.lab && isBeat (t.name)) beats.push_back (&t);
    if (! beats.empty() && ! beats.front()->audio) beats.resize (1);
    std::erase_if (beats, [&] (const Track* t) { return ! t->audio && t != beats.front(); });
    if (beats.empty() && s.sure)
        if (const auto rest = choose ([] (const Track& t) { return ! isVocal (t.name) && ! roleFromName (t.name); }); rest.size() == 1) beats = rest;
    const auto left = room - std::min (room, s.ids.size());
    if (beats.size() > left) beats.resize (left);
    for (const auto* t : beats) if (std::find (s.ids.begin(), s.ids.end(), t->id) == s.ids.end()) s.beats.push_back (t->id);
    return s;
}

// ------------------------------------------------------------------ REAPER

namespace
{
    using Song = void*;
    using Handle = void*;
    constexpr int kReceives = -1, kSends = 0;
}

struct ReaperTracks::Api
{
    HostObject* host = nullptr;
    bool complete = true;

    template <typename F> void find (F*& f, const char* name)
    {
        f = reinterpret_cast<F*> (host->getReaperApi (name));
        complete = complete && f != nullptr;
    }

    int    (*CountTracks) (Song) = nullptr;
    Handle (*GetTrack) (Song, int) = nullptr;
    Handle (*GetParentTrack) (Handle) = nullptr;
    Handle (*GetMasterTrack) (Song) = nullptr;
    bool   (*GetTrackName) (Handle, char*, int) = nullptr;
    void*  (*GetTrackGUID) (Handle) = nullptr;
    int    (*CountTrackMediaItems) (Handle) = nullptr;
    Handle (*GetTrackMediaItem) (Handle, int) = nullptr;
    Handle (*GetActiveTake) (Handle) = nullptr;
    bool   (*TakeIsMIDI) (Handle) = nullptr;
    double (*GetMediaTrackInfo_Value) (Handle, const char*) = nullptr;
    bool   (*SetMediaTrackInfo_Value) (Handle, const char*, double) = nullptr;
    int    (*GetTrackNumSends) (Handle, int) = nullptr;
    int    (*CreateTrackSend) (Handle, Handle) = nullptr;
    bool   (*RemoveTrackSend) (Handle, int, int) = nullptr;
    void*  (*GetSetTrackSendInfo) (Handle, int, int, const char*, void*) = nullptr;
    double (*GetTrackSendInfo_Value) (Handle, int, int, const char*) = nullptr;
    bool   (*SetTrackSendInfo_Value) (Handle, int, int, const char*, double) = nullptr;
    int    (*TrackFX_GetCount) (Handle) = nullptr;
    bool   (*TrackFX_GetFXName) (Handle, int, char*, int) = nullptr;
    bool   (*TrackFX_GetNamedConfigParm) (Handle, int, const char*, char*, int) = nullptr;
    bool   (*TrackFX_GetOpen) (Handle, int) = nullptr;
    bool   (*TrackFX_GetEnabled) (Handle, int) = nullptr;
    bool   (*TrackFX_GetOffline) (Handle, int) = nullptr;
    int    (*TrackFX_GetNumParams) (Handle, int) = nullptr;
    bool   (*TrackFX_GetParamName) (Handle, int, int, char*, int) = nullptr;
    bool   (*TrackFX_GetFormattedParamValue) (Handle, int, int, char*, int) = nullptr;
    bool   (*TrackFX_SetPinMappings) (Handle, int, int, int, int, int) = nullptr;
    void   (*Undo_BeginBlock2) (Song) = nullptr;
    void   (*Undo_EndBlock2) (Song, const char*, int) = nullptr;
    void   (*PreventUIRefresh) (int) = nullptr;
    void   (*TrackList_AdjustWindows) (bool) = nullptr;

    explicit Api (HostObject* h) : host (h)
    {
       #define BGVL_FIND(name) find (name, #name)
        BGVL_FIND (CountTracks);             BGVL_FIND (GetTrack);                BGVL_FIND (GetParentTrack);
        BGVL_FIND (GetMasterTrack);          BGVL_FIND (GetTrackName);            BGVL_FIND (GetTrackGUID);
        BGVL_FIND (CountTrackMediaItems);    BGVL_FIND (GetTrackMediaItem);       BGVL_FIND (GetActiveTake);
        BGVL_FIND (TakeIsMIDI);              BGVL_FIND (GetMediaTrackInfo_Value); BGVL_FIND (SetMediaTrackInfo_Value);
        BGVL_FIND (GetTrackNumSends);        BGVL_FIND (CreateTrackSend);         BGVL_FIND (RemoveTrackSend);
        BGVL_FIND (GetSetTrackSendInfo);     BGVL_FIND (GetTrackSendInfo_Value);  BGVL_FIND (SetTrackSendInfo_Value);
        BGVL_FIND (TrackFX_GetCount);        BGVL_FIND (TrackFX_GetFXName);       BGVL_FIND (TrackFX_SetPinMappings);
        BGVL_FIND (Undo_BeginBlock2);        BGVL_FIND (Undo_EndBlock2);          BGVL_FIND (PreventUIRefresh);
        BGVL_FIND (TrackList_AdjustWindows); BGVL_FIND (TrackFX_GetNamedConfigParm); BGVL_FIND (TrackFX_GetOpen);
        BGVL_FIND (TrackFX_GetEnabled);      BGVL_FIND (TrackFX_GetOffline);      BGVL_FIND (TrackFX_GetNumParams);
        BGVL_FIND (TrackFX_GetParamName);    BGVL_FIND (TrackFX_GetFormattedParamValue);
       #undef BGVL_FIND
    }
    ~Api() { host->release(); }

    Song song() const { return host->getReaperParent (3); }

    /// The track this plugin sits on. Null on the master and on single items.
    Handle own() const
    {
        const auto track = complete ? host->getReaperParent (1) : nullptr;
        return track == nullptr || track == GetMasterTrack (song()) ? nullptr : track;
    }

    juce::String idOf (Handle track) const
    {
        const auto* const guid = GetTrackGUID (track);
        return guid != nullptr ? juce::String::toHexString (guid, 16, 0) : juce::String();
    }

    bool hasRecordings (Handle track) const
    {
        for (int i = 0; i < CountTrackMediaItems (track); ++i)
            if (const auto take = GetActiveTake (GetTrackMediaItem (track, i)); take != nullptr && ! TakeIsMIDI (take)) return true;
        return false;
    }

    /// Everything the plugin's sound flows into. A send from there would be a loop.
    std::set<Handle> after (Handle start) const
    {
        std::set<Handle> seen;
        std::vector<Handle> next { start };
        while (! next.empty())
        {
            const auto t = next.back();
            next.pop_back();
            if (t == nullptr || ! seen.insert (t).second) continue;
            if (GetMediaTrackInfo_Value (t, "B_MAINSEND") > 0.5) next.push_back (GetParentTrack (t));
            for (int i = 0; i < GetTrackNumSends (t, kSends); ++i) next.push_back (GetSetTrackSendInfo (t, kSends, i, "P_DESTTRACK", nullptr));
        }
        return seen;
    }

    /// Input that a receive arrives on, or -1 when it does not reach the plugin.
    int inputOf (Handle track, int receive) const
    {
        const int channel = (static_cast<int> (GetTrackSendInfo_Value (track, kReceives, receive, "I_DSTCHAN")) & 1023) / 2;
        return GetTrackSendInfo_Value (track, kReceives, receive, "I_SRCCHAN") >= 0 && channel < kTracks ? channel : -1;
    }

    std::string config (Handle track, int fx, const char* key) const
    {
        char text[256] {};
        return TrackFX_GetNamedConfigParm (track, fx, key, text, sizeof text) ? text : "";
    }

    std::string nameOf (Handle track, int fx) const
    {
        if (auto name = config (track, fx, "original_name"); ! name.empty()) return name;
        char name[256] {};
        TrackFX_GetFXName (track, fx, name, sizeof name);
        return name;
    }

    /// This plugin's place on its track, or -1. With several copies it is the
    /// one whose window is open, as that is where things are asked for.
    int ownPlace (Handle track) const
    {
        int chosen = -1;
        for (int fx = 0; fx < TrackFX_GetCount (track); ++fx)
            if (nameOf (track, fx).find ("BG Vocal Lab") != std::string::npos && (chosen < 0 || (TrackFX_GetOpen (track, fx) && ! TrackFX_GetOpen (track, chosen)))) chosen = fx;
        return chosen;
    }

    /// REAPER leaves the pins of a plugin alone when its track gets more channels.
    /// A second copy further down the track must not get the inputs too.
    void wirePins (Handle track) const
    {
        const int chosen = ownPlace (track);
        for (int pin = 0; chosen >= 0 && pin < 2 * kTracks; ++pin) TrackFX_SetPinMappings (track, chosen, 0, pin, 1 << pin, 0);
    }

    struct Effect { Handle track; int fx; bool on; };

    /// Opens containers, however deep.
    void collect (std::vector<Effect>& list, Handle track, int fx, bool on, int depth = 0) const
    {
        on = on && TrackFX_GetEnabled (track, fx) && ! TrackFX_GetOffline (track, fx);
        const auto inside = config (track, fx, "container_count");
        if (inside.empty()) { list.push_back ({ track, fx, on }); return; }
        for (int i = 0; depth < 4 && i < std::atoi (inside.c_str()); ++i)
            if (const auto id = config (track, fx, ("container_item." + std::to_string (i)).c_str()); ! id.empty()) collect (list, track, std::atoi (id.c_str()), on, depth + 1);
    }

    /// All effects before one input: those of the track that is sent there, and
    /// for the first input also those above this plugin on its own track.
    std::vector<Effect> effectsBefore (int input) const
    {
        std::vector<Effect> list;
        const auto track = own();
        if (track == nullptr) return list;
        for (int r = 0; r < GetTrackNumSends (track, kReceives); ++r)
        {
            if (inputOf (track, r) != input) continue;
            const auto source = static_cast<Handle> (GetSetTrackSendInfo (track, kReceives, r, "P_SRCTRACK", nullptr));
            if (static_cast<int> (GetTrackSendInfo_Value (track, kReceives, r, "I_SENDMODE")) != 1) // 1 is before the effects.
                for (int fx = 0; fx < TrackFX_GetCount (source); ++fx) collect (list, source, fx, GetMediaTrackInfo_Value (source, "I_FXEN") > 0.5);
            break;
        }
        if (input == 0) for (int fx = 0; fx < ownPlace (track); ++fx) collect (list, track, fx, true);
        return list;
    }
};

ReaperTracks::ReaperTracks() = default;
ReaperTracks::~ReaperTracks() = default;

void ReaperTracks::setIHostApplication (Steinberg::FUnknown* application)
{
    api.reset();
    if (auto* const host = HostObject::from (application)) api = std::make_unique<Api> (host);
}

const void* ReaperTracks::song() const { return api != nullptr ? api->song() : nullptr; }

std::vector<HostTracks::Track> ReaperTracks::list()
{
    std::vector<Track> all;
    const auto own = api != nullptr ? api->own() : nullptr;
    if (own == nullptr) return all;
    const auto behind = api->after (own);

    for (int i = 0; i < api->CountTracks (api->song()); ++i)
    {
        const auto track = api->GetTrack (api->song(), i);
        if (track != own && behind.contains (track)) continue;
        Track t;
        t.id = api->idOf (track);
        t.own = track == own;
        char name[512] {};
        if (api->GetTrackName (track, name, sizeof name)) t.name = juce::String::fromUTF8 (name);
        t.audio = api->hasRecordings (track) || (t.own && api->GetMediaTrackInfo_Value (track, "I_RECARM") > 0.5);
        if (t.own && t.audio) t.input = 0;
        for (int r = 0; ! t.own && r < api->GetTrackNumSends (own, kReceives); ++r)
            if (t.input < 0 && api->GetSetTrackSendInfo (own, kReceives, r, "P_SRCTRACK", nullptr) == track) t.input = api->inputOf (own, r);
        for (int fx = 0; ! t.own && fx < api->TrackFX_GetCount (track); ++fx) t.lab = t.lab || api->nameOf (track, fx).find ("BG Vocal Lab") != std::string::npos;
        t.away = t.input < 0 && api->GetMediaTrackInfo_Value (track, "B_MAINSEND") < 0.5;
        all.push_back (t);
    }
    return all;
}

bool ReaperTracks::connect (const std::vector<juce::String>& ids, const std::function<void()>& after)
{
    const auto own = api != nullptr ? api->own() : nullptr;
    if (own == nullptr) return false;
    const auto now = list();
    const auto wanted = [&ids] (const juce::String& id) { return std::find (ids.begin(), ids.end(), id) != ids.end(); };
    const auto handle = [this] (const juce::String& id) -> Handle
    {
        for (int i = 0; i < api->CountTracks (api->song()); ++i) if (const auto t = api->GetTrack (api->song(), i); api->idOf (t) == id) return t;
        return nullptr;
    };

    std::array<bool, kTracks> taken {};
    int added = 0;
    for (const auto& t : now)
    {
        if (t.input >= 0 && (t.own || wanted (t.id))) taken[static_cast<std::size_t> (t.input)] = true;
        else if (! t.own && wanted (t.id)) ++added;
    }
    if (added > std::count (taken.begin(), taken.end(), false)) return false;

    api->Undo_BeginBlock2 (api->song());
    api->PreventUIRefresh (1);
    for (const auto& t : now)
    {
        if (t.own || t.input < 0 || wanted (t.id)) continue;
        const auto track = handle (t.id);
        for (int r = api->GetTrackNumSends (own, kReceives); --r >= 0;)
            if (api->GetSetTrackSendInfo (own, kReceives, r, "P_SRCTRACK", nullptr) == track) api->RemoveTrackSend (own, kReceives, r);
        api->SetMediaTrackInfo_Value (track, "B_MAINSEND", 1.0); // Or nobody would hear it any more.
    }

    if (api->GetMediaTrackInfo_Value (own, "I_NCHAN") < 2 * kTracks) api->SetMediaTrackInfo_Value (own, "I_NCHAN", 2 * kTracks);
    api->wirePins (own);
    for (const auto& id : ids)
    {
        const auto known = std::find_if (now.begin(), now.end(), [&id] (const auto& t) { return t.id == id; });
        if (known == now.end() || known->own || known->input >= 0) continue;
        const auto place = std::find (taken.begin(), taken.end(), false);
        const auto track = handle (id);
        const int send = api->CreateTrackSend (track, own);
        if (send < 0) continue;
        *place = true;
        api->SetTrackSendInfo_Value (track, kSends, send, "D_VOL", 1.0);
        api->SetTrackSendInfo_Value (track, kSends, send, "D_PAN", 0.0);
        api->SetTrackSendInfo_Value (track, kSends, send, "I_SENDMODE", 0.0); // After its fader and effects.
        api->SetTrackSendInfo_Value (track, kSends, send, "I_SRCCHAN", 0.0);
        api->SetTrackSendInfo_Value (track, kSends, send, "I_DSTCHAN", 2.0 * static_cast<double> (place - taken.begin()));
        api->SetMediaTrackInfo_Value (track, "B_MAINSEND", 0.0); // Heard only through the plugin from now on.
    }
    after();
    api->PreventUIRefresh (-1);
    api->TrackList_AdjustWindows (false);
    api->Undo_EndBlock2 (api->song(), "BG Vocal Lab: choose tracks", -1);
    return true;
}

std::vector<chainreader::Plugin> ReaperTracks::chain (int input)
{
    std::vector<chainreader::Plugin> list;
    if (api == nullptr) return list;
    for (const auto& e : api->effectsBefore (input))
    {
        auto& p = list.emplace_back();
        p.name = api->nameOf (e.track, e.fx);
        p.on = e.on;
        // Some plugins end in a thousand MIDI controls that nobody turns.
        for (int i = 0; i < std::min (900, api->TrackFX_GetNumParams (e.track, e.fx)); ++i)
        {
            char name[128] {};
            api->TrackFX_GetParamName (e.track, e.fx, i, name, sizeof name);
            p.controls.emplace_back (name);
        }
        p.text = [a = api.get(), e] (int i) -> std::string
        {
            char text[128] {};
            return a->TrackFX_GetFormattedParamValue (e.track, e.fx, i, text, sizeof text) ? text : "";
        };
        p.config = [a = api.get(), e] (const char* key) { return a->config (e.track, e.fx, key); };
    }
    return list;
}

juce::String ReaperTracks::beatTrouble()
{
    const auto own = api != nullptr ? api->own() : nullptr;
    if (own == nullptr) return "not possible here";
    const auto works = [this] (Handle track, int fx) { return api->TrackFX_GetEnabled (track, fx) && ! api->TrackFX_GetOffline (track, fx); };
    const auto even = [this] (Handle track) { return std::abs (api->GetMediaTrackInfo_Value (track, "D_VOL") - 1.0) < 0.01 && std::abs (api->GetMediaTrackInfo_Value (track, "D_PAN")) < 0.01; };
    if (api->GetMediaTrackInfo_Value (own, "I_FXEN") > 0.5)
        for (int fx = api->ownPlace (own) + 1; fx < api->TrackFX_GetCount (own); ++fx) if (works (own, fx)) return "there are effects after this plugin";
    if (! even (own)) return "this track's fader or pan is moved";
    const auto master = api->GetMasterTrack (api->song());
    for (auto up = api->GetParentTrack (own); up != nullptr && up != master; up = api->GetParentTrack (up))
    {
        for (int fx = 0; fx < api->TrackFX_GetCount (up); ++fx) if (works (up, fx)) return "there are effects on this track's folder";
        if (! even (up)) return "the fader of this track's folder is moved";
    }
    return {};
}

std::vector<float> ReaperTracks::reductions (int input)
{
    std::vector<float> list;
    if (api == nullptr) return list;
    for (const auto& e : api->effectsBefore (input))
    {
        const auto text = e.on ? api->config (e.track, e.fx, "GainReduction_dB") : std::string();
        list.push_back (text.empty() ? -1.0f : std::abs (juce::String (text).getFloatValue()));
    }
    return list;
}

} // namespace bgvl
