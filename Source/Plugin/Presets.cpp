#include "Presets.h"

namespace bgvl::presets
{
namespace
{
    // ---------------------------------------------------------- Whole chains
    //
    // Every number assumes a voice whose loudest words peak around -9 dBFS after
    // the input trim. All are PRELIMINARY: designed from general vocal mixing
    // practice and measurements on synthetic voices, not yet approved by ear.

    struct Bell { float freq = 0.0f, gain = 0.0f, q = 1.1f; };
    struct Fet  { float threshold = 0.0f; int ratio = 0; float attack = 0.5f, release = 110.0f, drive = 0.0f, makeup = 0.0f; };
    struct Ess  { float freq = 6000.0f, threshold = -12.0f, range = 0.0f; };
    enum Space { plate, room, hall };
    struct Verb { Space type = plate; float mix = 0.0f, preDelay = 0.0f, decay = 1.0f, size = 50.0f, damping = 7000.0f, lowCut = 250.0f, highCut = 9000.0f, duck = 0.0f; };

    /// Pitch correction. Styles that are rapped may want it only in the hook.
    struct Pitch { float speed = 25.0f, flex = 0.0f, humanize = 20.0f, mix = 0.0f; bool everywhere = false; };

    /// How the ad-lib of a style steps away from its lead.
    enum class Backing { thin, phone, dark };

    struct Style
    {
        const char* id;
        const char* name;
        const char* direction; // UTF-8
        const char* descriptions[kRoles];
        std::vector<juce::String> chain;

        float lowCut, noiseRange, noiseRelease;
        Bell  body, mud, extra;        // Corrective EQ. `body` is a low shelf.
        Fet   first, second;
        Ess   ess, second_ess;
        Bell  presence;                // Tone EQ.
        float airFreq, airGain, topCut;
        Verb  space;

        Space   hookSpace;
        Backing backing;
        float   levelTrim[kRoles];     // Makeup that brings all styles to one loudness. Measured, not chosen.
        Pitch   pitch {};              // Mix at zero: the style is not tuned.
    };

    const std::vector<Style>& styles()
    {
        static const std::vector<Style> list {
            { "clean", "Clean Start", "Any voice",
              { "Natural and clear. The safe first choice for any voice.", "Clean and open, with more room around it.", "Light and out of the way of the lead." },
              { "cleanup.1", "eq.1", "fet.1", "deess.1", "eq.2", "reverb.1" },
              80, 8, 250, {}, { 300, -2.0f, 1.1f }, {},
              { -16, 0, 0.5f, 110, 10, 0 }, {}, { 6000, -12, 6 }, {},
              { 4000, 1.5f, 0.8f }, 10000, 2.5f, 0,
              { plate, 9, 30, 1.0f, 40, 7000, 250, 9000, 4 }, plate, Backing::thin, { 6.1f, 6.7f, 5.7f } },

            { "midnight", "Midnight Melody", "V:RGO",
              { "Modern melodic trap: tuned, polished, dreamy space behind every line.", "Wide and floating. Made for the melody everyone remembers.", "Airy echoes of the lead, far in the back." },
              { "cleanup.1", "eq.1", "fet.1", "fet.2", "deess.1", "eq.2", "reverb.1" },
              100, 10, 250, {}, { 280, -3.0f, 1.2f }, { 520, -1.5f, 1.4f },
              { -18, 0, 1.0f, 90, 12, 3 }, { -14, 0, 5.0f, 300, 0, 0 }, { 6500, -13, 7 }, {},
              { 3500, 2.0f, 0.8f }, 12000, 4.5f, 0,
              { hall, 20, 45, 2.6f, 65, 8000, 320, 11000, 7 }, hall, Backing::thin, { 5.1f, 5.0f, 2.6f }, { 12, 0, 15, 100, true } },

            { "confession", "Confession", "Emil TRF",
              { "Close and emotional: soft dynamics, warm chest, quiet space.", "The same warmth, opening up for the big line.", "A whisper from the next room." },
              { "cleanup.1", "fet.1", "eq.1", "deess.1", "eq.2", "reverb.1" },
              75, 6, 400, { 180, 1.5f, 0.7f }, { 450, -2.0f, 1.0f }, { 3000, -1.5f, 1.4f },
              { -14, 0, 6.0f, 350, 8, 0 }, {}, { 5800, -14, 6 }, {},
              { 1600, 1.0f, 0.7f }, 10000, 2.0f, 0,
              { plate, 16, 60, 1.9f, 60, 5000, 220, 7500, 5 }, hall, Backing::dark, { 5.2f, 5.1f, 4.5f }, { 45, 20, 45, 100, true } },

            { "raw_street", "Raw Street", "\xd0\x91\xd0\x9d\xd0\xa0 / \xd0\x91\xd0\xb0\xd0\xbd\xd0\xb4\xd0\xb0\xd1\x82\xd0\xb0 \xd0\x9d\xd0\xb0 \xd0\xa0\xd1\x8a\xd0\xb1\xd0\xb0",
              { "In your face: hard compression, grit and almost no space.", "The whole crew shouting. Harder and a little wider.", "Shouts through a megaphone." },
              { "cleanup.1", "eq.1", "fet.1", "eq.2", "deess.1", "reverb.1" },
              110, 12, 150, {}, { 350, -3.5f, 1.0f }, { 1200, 1.5f, 0.9f },
              { -23, 2, 0.1f, 60, 45, 0 }, {}, { 6200, -11, 7 }, {},
              { 2500, 3.0f, 0.9f }, 8000, 2.0f, 0,
              { room, 6, 5, 0.4f, 25, 6000, 300, 8000, 0 }, room, Backing::phone, { 10.0f, 10.9f, 9.3f } },

            { "heavy_trap", "Heavy Trap", "MBT",
              { "Dense and solid: two compressors, saturation, strong presence.", "A wall of voice for the drop.", "Dark and gritty, tucked behind the lead." },
              { "cleanup.1", "fet.1", "eq.1", "fet.2", "eq.2", "deess.1", "reverb.1" },
              90, 12, 200, { 130, 2.0f, 0.7f }, { 400, -3.0f, 1.1f }, {},
              { -20, 1, 0.3f, 80, 55, 4 }, { -20, 0, 3.0f, 200, 30, 0 }, { 7000, -13, 8 }, {},
              { 5000, 3.0f, 0.9f }, 11000, 2.5f, 0,
              { plate, 10, 25, 1.2f, 45, 6000, 350, 8500, 8 }, plate, Backing::dark, { 5.7f, 5.9f, 7.1f }, { 6, 0, 5, 100, true } },

            { "club_diction", "Club Diction", "\xd0\x9d\xd0\xb0\xd1\x81\xd1\x8c\xd0\xbe \xd0\xa7\xd0\xb5\xd1\x80\xd0\xbd\xd0\xb8\xd1\x8f",
              { "Every word crisp over a loud club beat.", "Bright and big, with space that answers between the words.", "Sharp little answers between the lines." },
              { "cleanup.1", "eq.1", "deess.1", "fet.1", "eq.2", "deess.2", "reverb.1" },
              130, 10, 180, {}, { 250, -3.0f, 1.0f }, { 800, -2.0f, 1.0f },
              { -20, 1, 0.8f, 60, 15, 0 }, {}, { 7500, -12, 8 }, { 4200, -8, 4 },
              { 3200, 3.5f, 1.0f }, 9000, 5.0f, 0,
              { hall, 15, 90, 1.5f, 40, 9000, 500, 12000, 9 }, hall, Backing::thin, { 8.7f, 9.4f, 8.4f }, { 35, 10, 25, 100, false } },

            { "street_king", "Street King", "\xd0\x91\xd0\xbe\xd0\xb1\xd0\xbe \xd0\x90\xd1\x80\xd0\xbc\xd0\xb0\xd0\xbd\xd0\xb8",
              { "Thick, warm and full of character, like a voice in a real room.", "Bigger room, same swagger.", "Loud from across the street." },
              { "cleanup.1", "eq.1", "fet.1", "deess.1", "reverb.1", "eq.2" },
              70, 8, 250, { 170, 3.0f, 0.7f }, { 500, -2.5f, 1.2f }, {},
              { -22, 0, 2.0f, 140, 65, 0 }, {}, { 5600, -12, 5 }, {},
              { 1800, 2.0f, 0.8f }, 6500, 1.0f, 15000,
              { room, 15, 12, 0.8f, 65, 5000, 180, 8000, 2 }, plate, Backing::phone, { 5.9f, 6.3f, 4.1f }, { 35, 20, 30, 100, true } },

            { "rapid_fire", "Rapid Fire", "DJAANY",
              { "Fast rap: every syllable punches through, nothing smears.", "Tight and bright, a touch wider.", "Quick and thin, in and out." },
              { "cleanup.1", "eq.1", "fet.1", "fet.2", "eq.2", "deess.1", "reverb.1" },
              120, 14, 90, {}, { 300, -4.0f, 1.0f }, { 900, -1.5f, 1.2f },
              { -22, 1, 3.0f, 50, 20, 4 }, { -15, 3, 0.05f, 50, 0, 0 }, { 6800, -13, 9 }, {},
              { 4500, 3.5f, 0.9f }, 10000, 2.0f, 0,
              { room, 6, 0, 0.3f, 15, 9000, 400, 10000, 6 }, room, Backing::thin, { 5.4f, 5.7f, 5.1f }, { 25, 0, 15, 100, false } },

            { "broken_mirror", "Broken Mirror", "\xd0\xa1\xd0\xb5\xd0\xba\xd1\x82\xd0\xb0 / Secty",
              { "Alternative and rough: hard-tuned, crushed, dark on purpose.", "Everything breaks at once.", "A broken radio in the corner." },
              { "cleanup.1", "eq.1", "fet.1", "eq.2", "reverb.1", "deess.1" },
              160, 10, 200, {}, { 250, -4.0f, 0.9f }, { 700, 3.0f, 0.8f },
              { -27, 3, 0.05f, 50, 100, 0 }, {}, { 5200, -12, 6 }, {},
              { 2200, 3.0f, 0.9f }, 0, 0, 9000,
              { plate, 15, 0, 0.9f, 35, 2500, 300, 4500, 0 }, plate, Backing::phone, { 10.1f, 11.0f, 11.1f }, { 0, 0, 0, 100, true } },

            { "boom_bap", "Boom Bap", "Wosh MC",
              { "Old school: direct, dry, honest. The mic and nothing else.", "Two voices in the same booth.", "The hype man at the back of the stage." },
              { "cleanup.1", "fet.1", "eq.1", "deess.1", "reverb.1" },
              70, 5, 350, { 200, 1.5f, 0.7f }, { 3000, -1.0f, 1.0f }, {},
              { -14, 0, 8.0f, 250, 30, 0 }, {}, { 6000, -10, 4 }, {},
              {}, 0, 0, 14000,
              { room, 4, 0, 0.35f, 30, 4500, 150, 7000, 0 }, room, Backing::dark, { 4.4f, 4.7f, 3.6f } },
        };
        return list;
    }

    // ------------------------------------------------------- Parallel lanes
    //
    // Everything that sits beside the voice instead of on it. Levels are those
    // of the lead. Hooks get wider, ad-libs get more echo.

    enum Note { n16, n8t, n8, n8d, n4t, n4, n4d, n2 };
    struct Echo  { float level = -60.0f; Note note = n4; float repeats = 25.0f; bool pingPong = false; float highCut = 4500.0f; };
    struct Wide  { float level = -60.0f; float detune = 9.0f; bool four = false; };
    enum Colour  { tape, tube, clip };
    struct Crush { float level = -60.0f; Colour type = tape; float drive = 50.0f; };
    struct Lanes
    {
        Echo  echo;
        Wide  wide;                 // In the hook only.
        Crush crush;
        bool  echoOnLead = true;    // Otherwise only the ad-lib answers itself.
    };

    Lanes lanesOf (const juce::String& id)
    {
        if (id == "clean")         return { { -17, n4, 20 },               { -15, 7 },         {}, false };
        if (id == "midnight")      return { { -15, n8d, 38, true, 5500 },  { -10, 9, true },   {} };
        if (id == "confession")    return { { -19, n4, 25, false, 3000 },  { -14, 6 },         {} };
        if (id == "raw_street")    return { { -19, n16, 0, false, 5000 },  { -11, 14, true },  { -11, clip, 60 } };
        if (id == "heavy_trap")    return { { -18, n4, 30, false, 3500 },  { -9, 12, true },   { -10, tape, 75 } };
        if (id == "club_diction")  return { { -15, n8d, 30, true, 7000 },  { -11, 8 },         {} };
        if (id == "street_king")   return { { -16, n16, 10, false, 3500 }, { -13, 8 },         { -12, tube, 60 } };
        if (id == "rapid_fire")    return { { -15, n8, 15, true, 6000 },   { -13, 7 },         { -13, clip, 45 }, false };
        if (id == "broken_mirror") return { { -14, n8t, 50, true, 2500 },  { -9, 22, true },   { -9, clip, 95 } };
        if (id == "boom_bap")      return { { -18, n16, 0, false, 4000 },  { -12, 15 },        {} };
        return {};
    }

#include "WorldStyles.h"

    /// What a style sounds like, in words, from its settings.
    juce::String describe (const World& w, int role)
    {
        juce::StringArray words;
        words.add (w.tune < 0.0f ? "natural pitch" : w.tune <= 10.0f ? "hard-tuned" : w.tune <= 30.0f ? "tuned" : "gently tuned");
        words.add (w.grit >= 55.0f ? "very gritty" : w.grit >= 28.0f ? "gritty" : w.grit >= 15.0f ? "a little edge" : "clean");
        if (w.body >= 2.0f) words.add ("deep"); else if (w.body <= -2.0f) words.add ("light");
        if (w.air >= 4.0f) words.add ("airy"); else if (w.air <= -1.0f) words.add ("dark");
        words.add (w.space >= 22.0f ? "a lot of space" : w.space >= 13.0f ? "some space" : "close and dry");
        const auto text = words.joinIntoString (", ");
        return text.substring (0, 1).toUpperCase() + text.substring (1) + (role == 1 ? ". Wider and bigger." : role == 2 ? ". Thin and behind the lead." : ".");
    }

    constexpr float kWorldTrims[][kRoles] {
       #include "WorldLevels.h"
    };

    Style styleOf (const World& w, std::size_t index)
    {
        Style s = worldBases()[static_cast<std::size_t> (w.base)];
        s.id = w.id;
        s.name = w.name;
        s.direction = w.artist;
        if (w.tune >= 0.0f) s.pitch = { w.tune, w.tune >= 40.0f ? 15.0f : 0.0f, std::min (60.0f, 5.0f + 0.8f * w.tune), 100.0f, true };
        s.first.drive = w.grit;
        if (s.second.threshold < 0.0f) s.second.drive = 0.35f * w.grit;
        s.space.mix = w.space;
        s.space.decay = w.decay;
        s.body = { 170.0f, w.body, 0.7f };
        s.presence.gain = w.presence;
        s.airGain = w.air;
        for (int r = 0; r < kRoles; ++r) s.levelTrim[r] = index < std::size (kWorldTrims) ? kWorldTrims[index][r] : 0.0f;
        return s;
    }

    /// The lanes follow the same few numbers.
    Lanes lanesOf (const World& w)
    {
        Lanes l;
        const bool dark = w.air < 0.0f;
        l.echo = { w.echo, w.note, w.note == n16 ? 0.0f : std::min (45.0f, 12.0f + 0.9f * w.space), w.note == n8d || w.note == n4d, dark ? 3000.0f : w.air >= 4.0f ? 7000.0f : 5000.0f };
        l.wide = { w.space >= 12.0f ? -10.0f : -13.0f, w.grit >= 40.0f ? 14.0f : 8.0f, w.space >= 15.0f || w.grit >= 40.0f };
        if (w.grit >= 28.0f) l.crush = { -16.0f + 0.07f * w.grit, w.grit >= 60.0f ? clip : dark ? tape : tube, w.grit };
        l.echoOnLead = w.echo > -26.0f;
        return l;
    }

    ChainPreset build (const Style& s, int role, const Lanes& l)
    {
        ChainPreset preset;
        const bool hook = role == 1, adlib = role == 2;
        preset.id = juce::String (s.id) + (hook ? ".hook" : adlib ? ".adlib" : ".lead");
        preset.name = s.name;
        preset.role = roleNames[role];
        preset.direction = juce::String::fromUTF8 (s.direction);
        preset.description = s.descriptions[role];
        preset.session.chain = s.chain;

        auto& values = preset.session.values;
        const auto set = [&] (const juce::String& id, float v) { values.push_back ({ id, v }); };

        // Tuning comes right after the cleanup: it needs a clean voice, and
        // everything after it should work on the final notes.
        if (const auto& t = s.pitch; t.mix > 0.0f && (t.everywhere || hook))
        {
            auto& chain = preset.session.chain;
            chain.insert (std::find (chain.begin(), chain.end(), juce::String ("cleanup.1")) + 1, "tune.1");
            set ("tune.1.speed", hook ? 0.7f * t.speed : t.speed);
            set ("tune.1.flex", t.flex);
            set ("tune.1.humanize", t.humanize);
            set ("tune.1.mix", t.mix);
        }

        // Hooks are wider and wetter. Ad-libs are thinner, more squeezed, and sit behind.
        const float phoneCut = s.backing == Backing::phone ? 420.0f : s.backing == Backing::thin ? 280.0f : 180.0f;
        set ("cleanup.1.low_cut", std::min (300.0f, adlib ? s.lowCut + 60.0f : s.lowCut));
        set ("cleanup.1.threshold", -52.0f);
        set ("cleanup.1.range", s.noiseRange);
        set ("cleanup.1.release", s.noiseRelease);
        if (adlib) set ("cleanup.1.breath", 6.0f);

        const auto bell = [&] (const juce::String& band, const Bell& b)
        {
            if (b.freq <= 0.0f) return;
            set (band + ".freq", b.freq);
            set (band + ".gain", b.gain);
            set (band + ".q", b.q);
        };
        bell ("eq.1.b2", s.body);
        bell ("eq.1.b3", s.mud);
        bell ("eq.1.b4", s.extra);
        if (adlib)
        {
            set ("eq.1.b1.on", 1.0f);
            set ("eq.1.b1.freq", phoneCut);
        }

        const auto fet = [&] (const juce::String& id, const Fet& f, float deeper, float trim)
        {
            if (f.threshold >= 0.0f) return;
            set (id + ".threshold", f.threshold - deeper);
            set (id + ".ratio", (float) f.ratio);
            set (id + ".attack", f.attack);
            set (id + ".release", f.release);
            set (id + ".drive", std::min (100.0f, f.drive + (adlib ? 10.0f : 0.0f)));
            set (id + ".makeup", f.makeup + trim);
        };
        // The last compressor sets the loudness, so that it does not change how
        // hard any of them works.
        const bool two = s.second.threshold < 0.0f;
        fet ("fet.1", s.first, hook ? 1.5f : adlib ? 5.0f : 0.0f, two ? 0.0f : s.levelTrim[role]);
        fet ("fet.2", s.second, 0.0f, s.levelTrim[role]);

        const auto ess = [&] (const juce::String& id, const Ess& e)
        {
            if (e.range <= 0.0f) return;
            set (id + ".freq", e.freq);
            set (id + ".threshold", e.threshold);
            set (id + ".range", e.range);
        };
        ess ("deess.1", s.ess);
        ess ("deess.2", s.second_ess);

        // Ad-libs of styles without a tone EQ are shaped in the first one.
        const bool hasTone = std::find (s.chain.begin(), s.chain.end(), juce::String ("eq.2")) != s.chain.end();
        const juce::String tone = hasTone ? "eq.2" : "eq.1";
        if (s.presence.freq > 0.0f) bell (tone + ".b6", s.presence);
        if (s.airFreq > 0.0f)
        {
            set (tone + ".b7.freq", s.airFreq);
            set (tone + ".b7.gain", s.airGain + (hook ? 1.0f : 0.0f));
        }
        const float top = ! adlib ? s.topCut : s.backing == Backing::phone ? 4200.0f : s.backing == Backing::dark ? 6000.0f : s.topCut;
        if (top > 0.0f)
        {
            set (tone + ".b8.on", 1.0f);
            set (tone + ".b8.freq", top);
        }
        if (adlib && s.backing == Backing::phone)
        {
            set (tone + ".b5.freq", 1700.0f);
            set (tone + ".b5.gain", 4.0f);
            set (tone + ".b5.q", 0.9f);
        }

        const auto& v = s.space;
        const auto space = hook ? s.hookSpace : v.type;
        set ("reverb.1.type", (float) space);
        set ("reverb.1.mix", std::min (60.0f, hook ? v.mix * 1.6f + 3.0f : adlib ? v.mix * 2.0f + 8.0f : v.mix));
        set ("reverb.1.pre_delay", hook ? v.preDelay * 0.7f : v.preDelay);
        set ("reverb.1.decay", hook ? v.decay * 1.3f : adlib ? v.decay * 1.15f : v.decay);
        set ("reverb.1.size", std::min (100.0f, hook ? v.size + 15.0f : v.size));
        set ("reverb.1.damping", v.damping);
        set ("reverb.1.low_cut", adlib ? std::max (v.lowCut, phoneCut) : v.lowCut);
        set ("reverb.1.high_cut", v.highCut);
        set ("reverb.1.width", role == 0 ? 85.0f : 100.0f);
        set ("reverb.1.duck", hook || adlib ? v.duck * 0.6f : v.duck);

        // The lanes start from the finished voice, before its space.
        juce::String tap;
        for (const auto& id : preset.session.chain) if (! id.startsWith ("reverb")) tap = id;
        const auto lane = [&] (int number, std::vector<juce::String> chain, float level)
        {
            preset.session.lanes[(std::size_t) number] = { true, std::move (chain), tap };
            set ("lane." + juce::String (number + 1) + ".level", level);
        };
        if (const auto& e = l.echo; e.level > -60.0f && (l.echoOnLead || adlib))
        {
            lane (0, { "delay.1" }, e.level + (adlib ? 5.0f : hook ? 1.5f : 0.0f));
            set ("delay.1.mix", 100.0f);
            set ("delay.1.type", e.pingPong || adlib ? 1.0f : 0.0f);
            set ("delay.1.note", (float) e.note);
            set ("delay.1.feedback", e.repeats);
            set ("delay.1.low_cut", adlib ? std::max (300.0f, phoneCut) : 300.0f);
            set ("delay.1.high_cut", e.highCut);
            set ("delay.1.duck", e.note == n16 ? 0.0f : 10.0f); // A slap belongs to the word itself.
        }
        if (const auto& w = l.wide; w.level > -60.0f && hook)
        {
            lane (1, { "double.1" }, w.level);
            set ("double.1.mix", 100.0f);
            set ("double.1.detune", w.detune);
            set ("double.1.voices", w.four ? 1.0f : 0.0f);
        }
        if (const auto& c = l.crush; c.level > -60.0f && ! adlib)
        {
            lane (2, { "smooth.1", "sat.1" }, c.level);
            set ("smooth.1.mode", 1.0f);
            set ("smooth.1.threshold", -34.0f);
            set ("smooth.1.ratio", 8.0f);
            set ("smooth.1.attack", 3.0f);
            set ("smooth.1.release", 90.0f);
            set ("smooth.1.makeup", 14.0f);
            set ("sat.1.type", (float) c.type);
            set ("sat.1.drive", c.drive);
        }
        return preset;
    }

    // ---------------------------------------------------------- Single modules

    using P = std::vector<Session::Value>;

    std::vector<ModulePreset> cleanupPresets()
    {
        return {
            { "Gentle",          P { { "low_cut", 70 }, { "threshold", -55 }, { "range", 5 }, { "release", 350 } } },
            { "Quiet Room",      P { { "low_cut", 80 }, { "threshold", -52 }, { "range", 8 } } },
            { "Bedroom Studio",  P { { "low_cut", 90 }, { "threshold", -46 }, { "range", 12 }, { "breath", 3 } } },
            { "Noisy Computer",  P { { "low_cut", 110 }, { "threshold", -42 }, { "range", 18 }, { "hold", 120 }, { "release", 200 }, { "breath", 4 } } },
            { "Tight Rap",       P { { "low_cut", 110 }, { "threshold", -45 }, { "range", 14 }, { "hold", 70 }, { "release", 90 }, { "breath", 5 } } },
            { "Softer Breaths",  P { { "low_cut", 80 }, { "threshold", -55 }, { "range", 4 }, { "breath", 9 } } },
            { "Rumble Only",     P { { "low_cut", 100 }, { "range", 0 } } },
        };
    }

    std::vector<ModulePreset> eqPresets()
    {
        return {
            { "Clear Voice",    P { { "b3.freq", 300 }, { "b3.gain", -2.5f }, { "b6.freq", 4000 }, { "b6.gain", 2 }, { "b7.gain", 2.5f } } },
            { "Less Mud",       P { { "b3.freq", 280 }, { "b3.gain", -4 }, { "b3.q", 1 }, { "b4.freq", 500 }, { "b4.gain", -2 } } },
            { "Air",            P { { "b7.freq", 12000 }, { "b7.gain", 5 } } },
            { "Presence",       P { { "b6.freq", 3500 }, { "b6.gain", 3.5f }, { "b6.q", 0.8f } } },
            { "Warm Chest",     P { { "b2.freq", 180 }, { "b2.gain", 3 }, { "b4.freq", 500 }, { "b4.gain", -2 }, { "b7.gain", -1 } } },
            { "Male Rap",       P { { "b1.on", 1 }, { "b1.freq", 85 }, { "b3.freq", 320 }, { "b3.gain", -3 }, { "b5.freq", 1800 }, { "b5.gain", 1.5f }, { "b6.freq", 4500 }, { "b6.gain", 2.5f }, { "b7.gain", 2 } } },
            { "Female Lead",    P { { "b1.on", 1 }, { "b1.freq", 120 }, { "b3.freq", 400 }, { "b3.gain", -2 }, { "b6.freq", 3200 }, { "b6.gain", -1 }, { "b7.freq", 11000 }, { "b7.gain", 4 } } },
            { "Tame Harshness", P { { "b6.freq", 3300 }, { "b6.q", 1.6f }, { "b6.dyn_range", -6 }, { "b6.dyn_threshold", -34 }, { "b5.freq", 2300 }, { "b5.dyn_range", -3 }, { "b5.dyn_threshold", -32 } } },
            { "Nasal Fix",      P { { "b4.freq", 950 }, { "b4.gain", -3.5f }, { "b4.q", 2 }, { "b5.freq", 1500 }, { "b5.gain", -1.5f } } },
            { "Cheap Mic Fix",  P { { "b1.on", 1 }, { "b1.freq", 100 }, { "b2.freq", 160 }, { "b2.gain", 1.5f }, { "b3.freq", 420 }, { "b3.gain", -3 }, { "b6.freq", 5200 }, { "b6.gain", -2.5f }, { "b7.freq", 11000 }, { "b7.gain", 3 } } },
            { "Telephone",      P { { "b1.on", 1 }, { "b1.freq", 450 }, { "b5.freq", 1700 }, { "b5.gain", 6 }, { "b5.q", 0.9f }, { "b8.on", 1 }, { "b8.type", 6 }, { "b8.freq", 3400 } } },
            { "Old Radio",      P { { "b1.on", 1 }, { "b1.freq", 250 }, { "b4.freq", 900 }, { "b4.gain", 4 }, { "b8.on", 1 }, { "b8.freq", 5500 } } },
        };
    }

    std::vector<ModulePreset> compressorPresets()
    {
        return {
            { "Smooth Vocal",    P { { "threshold", -16 }, { "ratio", 0 }, { "attack", 3 }, { "release", 200 }, { "drive", 8 }, { "makeup", 2 } } },
            { "Rap Lead",        P { { "threshold", -20 }, { "ratio", 0 }, { "attack", 0.8f }, { "release", 80 }, { "drive", 20 }, { "makeup", 4 } } },
            { "Hard Rap",        P { { "threshold", -24 }, { "ratio", 1 }, { "attack", 0.3f }, { "release", 60 }, { "drive", 40 }, { "makeup", 7 } } },
            { "Catch the Peaks", P { { "threshold", -13 }, { "ratio", 2 }, { "attack", 0.05f }, { "release", 60 }, { "drive", 0 }, { "makeup", 1 } } },
            { "Punch",           P { { "threshold", -20 }, { "ratio", 0 }, { "attack", 8 }, { "release", 60 }, { "drive", 25 }, { "makeup", 4 } } },
            { "Soft Singing",    P { { "threshold", -14 }, { "ratio", 0 }, { "attack", 6 }, { "release", 350 }, { "drive", 5 }, { "makeup", 1.5f } } },
            { "In Your Face",    P { { "threshold", -28 }, { "ratio", 2 }, { "attack", 0.1f }, { "release", 55 }, { "drive", 50 }, { "makeup", 9 } } },
            { "Warm Colour",     P { { "threshold", -10 }, { "ratio", 0 }, { "attack", 5 }, { "release", 200 }, { "drive", 60 }, { "makeup", 0 } } },
            { "Crushed",         P { { "threshold", -36 }, { "ratio", 3 }, { "attack", 0.05f }, { "release", 50 }, { "drive", 90 }, { "makeup", 10 } } },
        };
    }

    std::vector<ModulePreset> deEsserPresets()
    {
        return {
            { "Light Touch",   P { { "freq", 6500 }, { "threshold", -10 }, { "range", 4 } } },
            { "Male Voice",    P { { "freq", 5500 }, { "threshold", -12 }, { "range", 7 } } },
            { "Female Voice",  P { { "freq", 7500 }, { "threshold", -12 }, { "range", 7 } } },
            { "Bright Mic",    P { { "freq", 6000 }, { "threshold", -15 }, { "range", 10 } } },
            { "Harsh \"Sh\"",  P { { "freq", 3500 }, { "threshold", -9 }, { "range", 6 } } },
            { "Strong",        P { { "freq", 5500 }, { "threshold", -17 }, { "range", 14 } } },
            { "Natural Wide",  P { { "freq", 6000 }, { "threshold", -11 }, { "range", 6 }, { "mode", 1 } } },
        };
    }

    std::vector<ModulePreset> reverbPresets()
    {
        const auto r = [] (const char* name, int type, float mix, float pre, float decay, float size, float damping, float low, float high, float duck)
        {
            return ModulePreset { name, P { { "type", (float) type }, { "mix", mix }, { "pre_delay", pre }, { "decay", decay }, { "size", size },
                                            { "damping", damping }, { "low_cut", low }, { "high_cut", high }, { "duck", duck } } };
        };
        return {
            r ("Vocal Plate",     plate, 14, 35, 1.4f, 45, 7000, 250, 9000, 4),
            r ("Bright Plate",    plate, 14, 40, 1.8f, 50, 12000, 400, 14000, 6),
            r ("Dark Plate",      plate, 18, 20, 2.0f, 55, 3000, 200, 5000, 4),
            r ("Trap Atmosphere", hall,  22, 50, 3.0f, 70, 8000, 350, 11000, 8),
            r ("Big Hook",        hall,  28, 30, 3.5f, 80, 9000, 300, 12000, 5),
            r ("Dream",           hall,  40, 20, 6.0f, 90, 6000, 300, 9000, 6),
            r ("Tight Room",      room,  10, 0, 0.35f, 20, 7000, 250, 9000, 0),
            r ("Vocal Booth",     room,  8, 0, 0.25f, 10, 5000, 200, 8000, 0),
            r ("Live Room",       room,  18, 10, 0.9f, 65, 6500, 180, 10000, 2),
            r ("Slow Ballad",     plate, 20, 70, 2.8f, 60, 5500, 220, 8000, 5),
            r ("Behind the Beat", hall,  16, 100, 1.6f, 40, 9000, 500, 12000, 10),
            r ("Far Away",        hall,  60, 0, 4.0f, 85, 4000, 300, 6000, 0),
        };
    }

    /// The key and the scale are the song's, so no preset sets them.
    std::vector<ModulePreset> tunePresets()
    {
        const auto t = [] (const char* name, float speed, float flex, float humanize, float mix = 100, float formant = 0, float transpose = 0)
        {
            return ModulePreset { name, P { { "speed", speed }, { "flex", flex }, { "humanize", humanize }, { "mix", mix }, { "formant", formant }, { "transpose", transpose } } };
        };
        return {
            t ("Nobody Will Notice", 90, 40, 70),
            t ("Natural",            50, 20, 50),
            t ("Modern Pop",         25, 0, 25),
            t ("Melodic Trap",       12, 0, 15),
            t ("Hard Tune",          0, 0, 0),
            t ("Half and Half",      0, 0, 0, 50),
            t ("Soft Double",        60, 0, 60, 40, 0.7f),
            t ("Deep Voice",         15, 0, 20, 100, -3),
            t ("Small Voice",        10, 0, 10, 100, 3.5f),
            t ("Octave Below",       15, 0, 20, 35, 0, -12),
            t ("Octave Above",       15, 0, 20, 25, 0, 12),
            t ("Robot",              0, 0, 0, 100, -1.5f),
        };
    }

    std::vector<ModulePreset> smoothPresets()
    {
        return {
            { "Invisible",        P { { "threshold", -20 }, { "ratio", 2 }, { "makeup", 1.5f } } },
            { "Ballad Lead",      P { { "threshold", -26 }, { "ratio", 3 }, { "makeup", 3 } } },
            { "After the FET",    P { { "threshold", -18 }, { "ratio", 3.5f }, { "makeup", 2 } } },
            { "Held in Place",    P { { "threshold", -32 }, { "ratio", 5 }, { "makeup", 6 } } },
            { "Quick and Clean",  P { { "mode", 1 }, { "threshold", -22 }, { "ratio", 3 }, { "attack", 4 }, { "release", 90 }, { "makeup", 3 } } },
            { "Slow Leveller",    P { { "mode", 1 }, { "threshold", -28 }, { "ratio", 2 }, { "attack", 50 }, { "release", 700 }, { "makeup", 3 } } },
            { "Parallel Weight",  P { { "mode", 1 }, { "threshold", -40 }, { "ratio", 8 }, { "attack", 3 }, { "release", 90 }, { "makeup", 14 }, { "mix", 35 } } },
        };
    }

    std::vector<ModulePreset> saturatorPresets()
    {
        return {
            { "Warm Tape",      P { { "type", 0 }, { "drive", 22 } } },
            { "Pushed Tape",    P { { "type", 0 }, { "drive", 48 }, { "tone", -15 } } },
            { "Tube Preamp",    P { { "type", 1 }, { "drive", 30 } } },
            { "Tube on Fire",   P { { "type", 1 }, { "drive", 75 }, { "mix", 60 } } },
            { "Edge",           P { { "type", 2 }, { "drive", 30 }, { "tone", 10 } } },
            { "Megaphone",      P { { "type", 2 }, { "drive", 85 }, { "tone", 30 } } },
            { "Destroyed",      P { { "type", 2 }, { "drive", 100 } } },
        };
    }

    std::vector<ModulePreset> airPresets()
    {
        return {
            { "A Breath of It", P { { "amount", 2 }, { "freq", 12000 } } },
            { "Open",           P { { "amount", 4 } } },
            { "Expensive Mic",  P { { "amount", 6 }, { "freq", 11000 }, { "guard", 90 } } },
            { "Sparkle",        P { { "amount", 8 }, { "freq", 14000 }, { "guard", 90 } } },
            { "Dull Mic Fix",   P { { "amount", 7 }, { "freq", 6500 }, { "guard", 100 } } },
        };
    }

    std::vector<ModulePreset> delayPresets()
    {
        const auto d = [] (const char* name, int note, float mix, float repeats, bool pingPong, float low, float high, float duck)
        {
            return ModulePreset { name, P { { "note", (float) note }, { "mix", mix }, { "feedback", repeats }, { "type", pingPong ? 1.0f : 0.0f }, { "low_cut", low }, { "high_cut", high }, { "duck", duck } } };
        };
        return {
            d ("Slap",             n16, 18, 0,  false, 250, 5000, 0),
            d ("Quarter Behind",   n4,  18, 25, false, 300, 4500, 10),
            d ("Trap Ping-Pong",   n8d, 20, 38, true,  350, 5500, 10),
            d ("Dotted and Dark",  n8d, 22, 45, false, 300, 2500, 8),
            d ("Half Note Throw",  n2,  28, 40, true,  400, 4000, 15),
            d ("Fast Triplets",    n8t, 18, 35, true,  400, 6000, 9),
            d ("Endless",          n4,  25, 80, true,  500, 3000, 12),
        };
    }

    std::vector<ModulePreset> doublerPresets()
    {
        return {
            { "Subtle",       P { { "mix", 25 }, { "detune", 6 }, { "delay", 12 } } },
            { "Wide Hook",    P { { "mix", 45 }, { "detune", 9 } } },
            { "Four Voices",  P { { "mix", 50 }, { "voices", 1 }, { "detune", 12 }, { "delay", 20 } } },
            { "Eighties",     P { { "mix", 55 }, { "detune", 16 }, { "delay", 10 } } },
            { "Drunk Choir",  P { { "mix", 70 }, { "voices", 1 }, { "detune", 32 }, { "delay", 35 } } },
        };
    }

    // ---------------------------------------------------------- The user's own

    juce::File& chosenFolder() { static juce::File f; return f; }

    constexpr auto kModuleTag = "BGVOCALLAB_MODULE";

    juce::File chainsFolder() { return folder().getChildFile ("Chains"); }
    juce::File modulesFolder (ModuleType type)
    {
        const char* names[] = { "Input", "Cleanup", "EQ", "Compressor", "De-Esser", "Output", "Reverb", "Plugin", "Tune",
                                "Lane", "Smooth Compressor", "Saturator", "Air", "Delay", "Doubler" };
        return folder().getChildFile ("Modules").getChildFile (names[(int) type]);
    }

    bool write (const juce::File& folderToUse, const juce::String& name, const juce::XmlElement& xml)
    {
        const auto fileName = juce::File::createLegalFileName (name.trim());
        return fileName.isNotEmpty() && folderToUse.createDirectory() && xml.writeTo (folderToUse.getChildFile (fileName + ".xml"));
    }

    std::vector<juce::File> filesIn (const juce::File& place)
    {
        std::vector<juce::File> files;
        for (const auto& f : place.findChildFiles (juce::File::findFiles, false, "*.xml")) files.push_back (f);
        std::sort (files.begin(), files.end(), [] (const auto& a, const auto& b) { return a.getFileName().compareNatural (b.getFileName()) < 0; });
        return files;
    }
} // namespace

const std::vector<ChainPreset>& factoryChains()
{
    static const auto list = []
    {
        std::vector<ChainPreset> all;
        for (const auto& s : styles()) for (int role = 0; role < kRoles; ++role)
        {
            all.push_back (build (s, role, lanesOf (juce::String (s.id))));
            all.back().genre = genreNames[0];
        }
        for (std::size_t i = 0; i < world().size(); ++i)
        {
            const auto& w = world()[i];
            const auto s = styleOf (w, i);
            for (int role = 0; role < kRoles; ++role)
            {
                all.push_back (build (s, role, lanesOf (w)));
                all.back().genre = w.genre;
                all.back().description = describe (w, role);
            }
        }
        return all;
    }();
    return list;
}

const std::vector<LaneTemplate>& laneTemplates()
{
    static const std::vector<LaneTemplate> list {
        { "Echo", "Repeats in time with the song. The lead stays dry.", { "delay.1" },
          { { "lane.level", -14 }, { "delay.1.mix", 100 }, { "delay.1.note", n8d }, { "delay.1.feedback", 32 }, { "delay.1.type", 1 }, { "delay.1.low_cut", 300 }, { "delay.1.duck", 10 } } },
        { "Space", "A second reverb with a level of its own.", { "reverb.2" },
          { { "lane.level", -13 }, { "reverb.2.mix", 100 }, { "reverb.2.type", 2 }, { "reverb.2.decay", 2.8f }, { "reverb.2.pre_delay", 45 }, { "reverb.2.low_cut", 350 }, { "reverb.2.duck", 7 } } },
        { "Width", "Detuned copies left and right.", { "double.1" }, { { "lane.level", -11 }, { "double.1.mix", 100 } } },
        { "Crush", "The same voice, flattened and driven, mixed in underneath for weight.", { "smooth.1", "sat.1" },
          { { "lane.level", -11 }, { "smooth.1.mode", 1 }, { "smooth.1.threshold", -34 }, { "smooth.1.ratio", 8 }, { "smooth.1.attack", 3 }, { "smooth.1.release", 90 }, { "smooth.1.makeup", 14 }, { "sat.1.drive", 65 } } },
        { "Empty lane", "A copy of the voice. Put anything on it.", {}, { { "lane.level", -12 } } },
    };
    return list;
}

const std::vector<ModulePreset>& factoryModules (ModuleType type)
{
    static const auto cleanup = cleanupPresets(), eq = eqPresets(), compressor = compressorPresets(), deEsser = deEsserPresets(), reverb = reverbPresets(), tune = tunePresets(),
                                           smooth = smoothPresets(), saturator = saturatorPresets(), air = airPresets(), delay = delayPresets(), doubler = doublerPresets();
    static const std::vector<ModulePreset> none;
    switch (type)
    {
        case ModuleType::cleanup: return cleanup;
        case ModuleType::eq:      return eq;
        case ModuleType::fet:     return compressor;
        case ModuleType::deEsser: return deEsser;
        case ModuleType::reverb:  return reverb;
        case ModuleType::tune:    return tune;
        case ModuleType::smooth:    return smooth;
        case ModuleType::saturator: return saturator;
        case ModuleType::air:       return air;
        case ModuleType::delay:     return delay;
        case ModuleType::doubler:   return doubler;
        case ModuleType::lane:
        case ModuleType::input:
        case ModuleType::output:
        case ModuleType::hosted:  break;
    }
    return none;
}

juce::File folder()
{
    if (chosenFolder() != juce::File()) return chosenFolder();
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("BG Vocal Lab").getChildFile ("Presets");
}

juce::StringArray favourites()
{
    juce::StringArray all;
    folder().getChildFile ("Favourites.txt").readLines (all);
    all.trim();
    all.removeEmptyStrings();
    return all;
}

void setFavourite (const juce::String& style, bool wanted)
{
    auto all = favourites(); // Read anew: another window may have added one.
    if (wanted) all.addIfNotAlreadyThere (style); else all.removeString (style);
    folder().createDirectory();
    folder().getChildFile ("Favourites.txt").replaceWithText (all.joinIntoString ("\n"));
}

void setFolder (const juce::File& f) { chosenFolder() = f; }

std::vector<ChainPreset> userChains()
{
    std::vector<ChainPreset> list;
    for (const auto& file : filesIn (chainsFolder()))
        if (const auto xml = juce::parseXML (file))
            if (auto session = Session::fromXml (*xml))
                list.push_back ({ "user." + file.getFileNameWithoutExtension(), file.getFileNameWithoutExtension(), {}, {}, {}, "Your own preset.", std::move (*session), false });
    return list;
}

std::vector<ModulePreset> userModules (ModuleType type)
{
    std::vector<ModulePreset> list;
    for (const auto& file : filesIn (modulesFolder (type)))
        if (const auto xml = juce::parseXML (file); xml != nullptr && xml->hasTagName (kModuleTag))
        {
            ModulePreset preset { file.getFileNameWithoutExtension(), {}, false };
            for (const auto* e : xml->getChildWithTagNameIterator ("p"))
                preset.values.push_back ({ e->getStringAttribute ("id"), (float) e->getDoubleAttribute ("v") });
            list.push_back (std::move (preset));
        }
    return list;
}

bool saveChain (const juce::String& name, const Session& session) { return write (chainsFolder(), name, *session.toXml()); }

bool saveModule (ModuleType type, const ModulePreset& preset)
{
    juce::XmlElement xml (kModuleTag);
    for (const auto& v : preset.values)
    {
        auto* const e = xml.createNewChildElement ("p");
        e->setAttribute ("id", v.id);
        e->setAttribute ("v", (double) v.value);
    }
    return write (modulesFolder (type), preset.name, xml);
}

} // namespace bgvl::presets
