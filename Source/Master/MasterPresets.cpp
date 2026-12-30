#include "MasterPresets.h"

namespace bgvl::master
{
namespace
{
    using T = ToneEq;

    /// Short notation for the table below.
    struct Recipe
    {
        const char *id, *name, *note;
        float lowCut;                             // Hz, 10 is off
        float low, lowHz, body, bodyHz, presence, presenceHz, air, airHz;
        float threshold, ratio, attack, release;  // Glue
        float warmth; int tube;
        float width, monoBelow;                   // %, Hz (20 is off)
        float limiterRelease;
    };

    // First settings, by the usual practice for each kind of music. They are not
    // taken from anybody's records and wait for the ear of whoever uses them.
    constexpr Recipe recipes[] = {
        //                                                                                       cut   low         body         presence      air            thr   ratio att rel  warm    width mono rel
        { "clean",    "Clean",         "Only the level. For a mix that already sounds right.",    10,  0.0f, 90,  0.0f, 300,  0.0f, 3000,  0.0f, 11000,   0, 1.5f, 30, 200,  0, 0, 100, 20, 150 },
        { "warm",     "Warm",          "Fuller and softer, with a touch of tube.",                20,  1.2f, 110, 0.5f, 250, -0.6f, 3500, -0.4f, 11000, -16, 1.8f, 30, 250, 45, 1, 100, 60, 160 },
        { "bright",   "Bright",        "Open top end and a clear voice.",                         25,  0.0f, 90, -0.8f, 300,  0.8f, 3500,  2.0f, 12000, -14, 1.5f, 30, 200, 12, 0, 105, 60, 140 },
        { "punchy",   "Punchy",        "Drums come forward, the rest holds together.",            28,  1.0f, 70, -1.0f, 320,  0.8f, 3000,  0.6f, 11000, -17, 2.5f, 45, 110, 25, 0, 100, 90,  80 },
        { "wide",     "Wide",          "Big sides, solid middle, bass in the centre.",            25,  0.4f, 80, -0.5f, 300,  0.0f, 3000,  1.2f, 11000, -14, 1.5f, 30, 200, 15, 0, 122, 130, 150 },
        { "deep",     "Deep Bass",     "More weight at the bottom without mud.",                  24,  2.2f, 65, -1.4f, 280,  0.3f, 3000,  0.5f, 11000, -15, 2.0f, 40, 180, 30, 0, 100, 110, 130 },
        { "trap",     "Trap & Drill",  "Heavy 808, sharp hats, voice on top.",                    24,  1.6f, 60, -1.4f, 300,  0.9f, 3500,  1.4f, 11000, -15, 2.0f, 40, 120, 40, 0, 108, 110,  70 },
        { "pop",      "Pop",           "Polished, even and bright.",                              28,  0.6f, 90, -0.8f, 300,  0.7f, 3500,  1.6f, 12000, -17, 2.0f, 30, 160, 22, 0, 108, 90, 110 },
        { "popfolk",  "Pop Folk",      "Voice in front, strong beat, shiny top.",                 28,  1.0f, 85, -1.0f, 320,  1.2f, 3200,  1.5f, 11000, -17, 2.2f, 30, 140, 28, 0, 108, 100, 100 },
        { "folklore", "Folklore",      "Natural voices and instruments with their dynamics.",     20,  0.3f, 110, 0.0f, 300,  0.3f, 3500,  0.7f, 12000, -12, 1.4f, 40, 300, 15, 1, 104, 20, 220 },
        { "rock",     "Rock",          "Thick guitars, firm drums, tape grit.",                   30,  0.8f, 95, -0.7f, 380,  0.8f, 2600,  0.6f, 10000, -17, 2.4f, 35, 150, 48, 0, 103, 80, 120 },
        { "club",     "House & Club",  "Tight mono bass and a steady groove.",                    28,  1.2f, 70, -1.2f, 300,  0.3f, 3000,  1.2f, 11000, -17, 2.4f, 40, 110, 25, 0, 110, 140,  90 },
        { "acoustic", "Acoustic",      "Gentle and airy. Hardly any compression.",                20,  0.0f, 110,-0.4f, 260,  0.3f, 4000,  1.0f, 12000, -11, 1.4f, 40, 350, 10, 1, 102, 20, 250 },
        { "lofi",     "Lo-Fi",         "Dark, soft and saturated.",                               32,  1.0f, 120, 0.8f, 350, -0.8f, 4000, -3.5f,  8000, -18, 2.2f, 15, 300, 85, 1,  92, 90, 200 },
        { "voice",    "Voice",         "Podcast, radio and video speech: clear and even.",        60, -0.6f, 150,-1.2f, 300,  1.5f, 3500,  0.8f, 10000, -20, 2.8f, 10, 180, 12, 0, 100, 20, 180 },
    };

    std::vector<Style> makeStyles()
    {
        std::vector<Style> all;
        for (const auto& r : recipes)
        {
            Style s { r.id, r.name, r.note, {} };
            const auto set = [&s] (int stage, int parameter, float value) { s.values.push_back ({ stage, parameter, value }); };
            set (toneStage, T::lowCut, r.lowCut);
            set (toneStage, T::lowGain, r.low);           set (toneStage, T::lowFreq, r.lowHz);
            set (toneStage, T::bodyGain, r.body);         set (toneStage, T::bodyFreq, r.bodyHz);
            set (toneStage, T::presenceGain, r.presence); set (toneStage, T::presenceFreq, r.presenceHz);
            set (toneStage, T::airGain, r.air);           set (toneStage, T::airFreq, r.airHz);
            const bool glued = r.threshold < 0.0f; // Clean leaves the dynamics alone.
            set (glueStage, Glue::on, glued ? 1.0f : 0.0f);
            if (glued) set (glueStage, Glue::threshold, r.threshold);
            set (glueStage, Glue::ratio, r.ratio);
            set (glueStage, Glue::attack, r.attack);
            set (glueStage, Glue::release, r.release);
            set (warmthStage, Warmth::amount, r.warmth);
            set (warmthStage, Warmth::character, (float) r.tube);
            set (widthStage, Width::width, r.width);
            set (widthStage, Width::monoBelow, r.monoBelow);
            set (loudnessStage, Limiter::release, r.limiterRelease);
            all.push_back (std::move (s));
        }
        return all;
    }

    /// The settings that say how much, with the value at which they do nothing.
    constexpr struct { int stage, parameter; float neutral; } scaled[] = {
        { toneStage, T::lowGain, 0.0f }, { toneStage, T::bodyGain, 0.0f }, { toneStage, T::presenceGain, 0.0f }, { toneStage, T::airGain, 0.0f },
        { glueStage, Glue::amount, 0.0f }, { warmthStage, Warmth::amount, 0.0f }, { widthStage, Width::width, 100.0f } };

    const Chain& example() { static const Chain c; return c; }
    float& at (std::vector<float>& values, int stage, int parameter) { return values[(std::size_t) Mastering::indexOf (stage, parameter)]; }
}

const std::vector<Destination>& destinations()
{
    static const juce::String observed = " The service publishes no number, so this is the commonly measured one.";
    static const std::vector<Destination> all {
        { "streaming",  "All Streaming",  -14.0f, -1.0f, 0.0f, "One master for every streaming service. The safe choice." },
        { "spotify",    "Spotify",        -14.0f, -1.0f, 0.0f, "Spotify turns songs to -14 LUFS and asks for true peaks under -1 dBTP." },
        { "youtube",    "YouTube",        -14.0f, -1.0f, 0.0f, "YouTube turns louder songs down to about -14 LUFS." + observed },
        { "applemusic", "Apple Music",    -16.0f, -1.0f, 0.0f, "Sound Check brings songs to about -16 LUFS." + observed },
        { "tidal",      "TIDAL",          -14.0f, -1.0f, 0.0f, "TIDAL turns louder songs down to about -14 LUFS." + observed },
        { "amazon",     "Amazon Music",   -14.0f, -2.0f, 0.0f, "About -14 LUFS, with more room for its encoder." + observed },
        { "deezer",     "Deezer",         -15.0f, -1.0f, 0.0f, "About -15 LUFS." + observed },
        { "soundcloud", "SoundCloud",     -14.0f, -1.0f, 0.0f, "About -14 LUFS. Reports about SoundCloud differ." + observed },
        { "social",     "Social Video",   -14.0f, -1.0f, 0.0f, "Short videos on social networks, about -14 LUFS." + observed },
        { "podcast",    "Podcast",        -16.0f, -1.0f, 0.0f, "Apple Podcasts asks for -16 LUFS, give or take 1, and true peaks under -1 dBTP." },
        { "ebu",        "EBU R128",       -23.0f, -1.0f, 0.0f, "Radio and television in Europe: -23 LUFS, true peaks under -1 dBTP." },
        { "ebushort",   "EBU R128 Ad",    -23.0f, -1.0f, -18.0f, "Commercials and trailers in Europe (R128 s1): -23 LUFS, and no 3 seconds above -18 LUFS." },
        { "atsc",       "US Broadcast",   -24.0f, -2.0f, 0.0f, "Television in the USA (ATSC A/85): -24 LUFS, true peaks under -2 dBTP." },
        { "cd",         "CD",             -10.0f, -0.3f, 0.0f, "There is no rule for CDs. A usual level for modern music." },
        { "loud",       "Loud Single",     -9.0f, -1.0f, 0.0f, "As loud as current releases. Streaming services will turn it down again." },
        { "club",       "Club & DJ",       -8.0f, -0.5f, 0.0f, "There is no rule for clubs. Loud enough to sit next to other tracks in a set." },
        { "dynamic",    "Dynamic",        -18.0f, -1.0f, 0.0f, "Keeps the most life. For acoustic music, jazz and listening at home." },
        { "custom",     "Custom",         -14.0f, -1.0f, 0.0f, "Your own numbers: set Target and Ceiling in the Advanced view." } };
    return all;
}

const std::vector<Style>& styles() { static const auto all = makeStyles(); return all; }

const Destination* findDestination (const juce::String& id)
{
    for (const auto& d : destinations()) if (d.id == id) return &d;
    return nullptr;
}

const Style* findStyle (const juce::String& id)
{
    for (const auto& s : styles()) if (s.id == id) return &s;
    return nullptr;
}

std::vector<float> withStyle (std::vector<float> values, const Style& style, float strength)
{
    for (int stage = toneStage; stage < numStages; ++stage)
    {
        const auto specs = example()[stage].specs();
        for (int p = 0; p < (int) specs.size(); ++p)
            if (stage == loudnessStage ? p == Limiter::release : ! Chain::hasRoute (stage) || p < Chain::routeIndex (stage)) at (values, stage, p) = specs[(std::size_t) p].def;
    }
    for (const auto& v : style.values) at (values, v.stage, v.parameter) = v.value;
    return withStrength (std::move (values), 1.0f, strength);
}

std::vector<float> withStrength (std::vector<float> values, float from, float to)
{
    for (const auto& s : scaled)
    {
        auto& v = at (values, s.stage, s.parameter);
        const float away = from > 0.01f ? (v - s.neutral) / from : 0.0f;
        v = example()[s.stage].specs()[(std::size_t) s.parameter].clamp (s.neutral + to * away);
    }
    return values;
}

} // namespace bgvl::master
