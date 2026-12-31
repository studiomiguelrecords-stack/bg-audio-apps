#include "ChainReader.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>

namespace bgvl::chainreader
{
namespace
{
    std::string lower (std::string s)
    {
        for (auto& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char> (c + 32);
        return s;
    }

    bool has (const std::string& s, const char* part) { return s.find (part) != std::string::npos; }
    bool hasAny (const std::string& s, std::initializer_list<const char*> parts) { return std::any_of (parts.begin(), parts.end(), [&] (auto* p) { return has (s, p); }); }

    /// "VST3: Pro-Q 3 (FabFilter) (Mono)" becomes "Pro-Q 3".
    std::string plainName (std::string s)
    {
        if (const auto p = s.find (": "); p != std::string::npos && p < 6) s = s.substr (p + 2);
        if (const auto p = s.find (" ("); p != std::string::npos && p > 0) s = s.substr (0, p);
        if (s.rfind ("FabFilter ", 0) == 0) s = s.substr (10);
        return s;
    }

    // ------------------------------------------------------------- Numbers

    struct Number { float value = 0.0f; std::string unit; };

    /// "3.2 kHz" is 3200 "hz", "-INF dB" is -200 "db", "4.00:1" is 4 ":1".
    std::optional<Number> number (const std::string& original)
    {
        const auto s = lower (original);
        const auto start = s.find_first_of ("0123456789");
        if (const auto inf = s.find ("inf"); inf != std::string::npos && (start == std::string::npos || inf < start))
            return Number { inf > 0 && s[inf - 1] == '-' ? -200.0f : 200.0f, has (s, "db") ? "db" : "" };
        if (start == std::string::npos) return {};
        auto from = start;
        if (from > 0 && s[from - 1] == '.') --from;
        if (from > 0 && s[from - 1] == '-') --from;
        char* end = nullptr;
        Number n { std::strtof (s.c_str() + from, &end), end };
        while (! n.unit.empty() && n.unit.front() == ' ') n.unit.erase (0, 1);
        if (n.unit.rfind ("khz", 0) == 0 || n.unit == "k") { n.value *= 1000.0f; n.unit = "hz"; }
        return n;
    }

    std::string shown (float v)
    {
        char text[32];
        std::snprintf (text, sizeof text, std::abs (v - std::round (v)) < 0.05f ? "%.0f" : "%.1f", static_cast<double> (v));
        return text;
    }
    std::string signedDb (float v) { return (v > 0.0f ? "+" : "") + shown (v) + " dB"; }

    void add (std::string& list, const std::string& what) { list += (list.empty() ? "" : ", ") + what; }

    // -------------------------------------------------------------- Controls

    /// Controls that listen, but do not touch the voice.
    bool isDetector (const std::string& n) { return hasAny (n, { "side chain", "sidechain", "side-chain", "s/c", "detector", "audition" }) || n.rfind ("sc ", 0) == 0; }

    class Controls
    {
    public:
        explicit Controls (const Plugin& p) : plugin (p) { for (const auto& c : p.controls) names.push_back (lower (c));

            // REAPER adds three controls of its own to the end of every plugin.
            const auto n = names.size();
            if (n >= 3 && names[n - 3] == "bypass" && names[n - 2] == "wet" && names[n - 1] == "delta")
            {
                if (const auto wet = value (static_cast<int> (n - 2))) hostWet = std::clamp (0.01f * wet->value, 0.0f, 1.0f);
                names.resize (n - 3);
            }
        }

        std::string text (int i) const { return plugin.text ? plugin.text (i) : std::string(); }
        std::optional<Number> value (int i) const { return i < 0 ? std::nullopt : number (text (i)); }

        int exactly (std::initializer_list<const char*> wanted) const
        {
            for (const auto* w : wanted)
                for (std::size_t i = 0; i < names.size(); ++i) if (names[i] == w) return static_cast<int> (i);
            return -1;
        }
        /// The plain name first, then the first one that contains it.
        int find (std::initializer_list<const char*> wanted) const
        {
            if (const int i = exactly (wanted); i >= 0) return i;
            for (const auto* w : wanted)
                for (std::size_t i = 0; i < names.size(); ++i) if (has (names[i], w) && ! isDetector (names[i])) return static_cast<int> (i);
            return -1;
        }

        /// Share of the effect in what comes out: 1 is only the effect.
        std::optional<float> wetShare() const
        {
            const int mix = exactly ({ "mix", "dry/wet", "wet/dry", "wetmix", "wet mix", "dry wet", "global mix", "blend" });
            if (const auto m = value (mix)) return std::clamp (0.01f * (has (m->unit, "%") || m->value > 1.0f ? m->value : 100.0f * m->value), 0.0f, 1.0f);
            const auto wet = value (exactly ({ "wet", "wet gain", "wet level", "wet/reverb", "reverb level" })), dry = value (exactly ({ "dry", "dry gain", "dry level" }));
            if (! wet) return {};
            if (has (wet->unit, "%")) return std::clamp (0.01f * wet->value, 0.0f, 1.0f);
            const float w = dbToGain (wet->value), d = dry ? dbToGain (dry->value) : 1.0f;
            return w + d > 1.0e-6f ? w / (w + d) : 0.0f;
        }

        const Plugin& plugin;
        std::vector<std::string> names;
        float hostWet = 1.0f; ///< The wet knob that the host puts beside every plugin.
    };

    bool says (const std::string& text, std::initializer_list<const char*> words)
    {
        const auto t = lower (text);
        return std::any_of (words.begin(), words.end(), [&] (auto* w) { return t == w; });
    }

    bool bypassedInside (const Controls& c)
    {
        for (const int i : { c.exactly ({ "bypass" }), c.exactly ({ "host bypass" }) }) if (i >= 0 && says (c.text (i), { "bypassed", "on", "yes", "1", "1.00", "true" })) return true;
        const int power = c.exactly ({ "power" });
        return power >= 0 && says (c.text (power), { "no", "off", "0" });
    }

    // ------------------------------------------------------------- Equalisers

    enum class Shape { bell, lowCut, highCut, lowShelf, highShelf, tilt, none };
    struct Band { Shape shape = Shape::bell; float freq = 0.0f, gain = 0.0f, octaves = 1.4f, dynamic = 0.0f; };

    Shape shapeOf (const std::string& text)
    {
        const auto t = lower (text);
        if (hasAny (t, { "low cut", "high pass", "highpass", "hipass", "locut", "lowcut" })) return Shape::lowCut;
        if (hasAny (t, { "high cut", "low pass", "lowpass", "lopass", "hicut", "highcut" })) return Shape::highCut;
        if (has (t, "tilt")) return Shape::tilt;
        if (hasAny (t, { "low shelf", "lowshelf", "low-shelf" })) return Shape::lowShelf;
        if (hasAny (t, { "high shelf", "highshelf", "high-shelf" })) return Shape::highShelf;
        if (hasAny (t, { "notch", "band pass", "all pass", "allpass" })) return Shape::none;
        return Shape::bell;
    }

    /// Roughly what a band does at a frequency. Good enough to tell "already
    /// brighter" from "not touched", which is all that it is used for.
    float gainAt (const Band& b, float freq)
    {
        const float away = std::log2 (freq / std::max (5.0f, b.freq));
        switch (b.shape)
        {
            case Shape::bell:      return b.gain * std::exp2 (-std::pow (away / (0.5f * std::max (0.1f, b.octaves)), 2.0f));
            case Shape::lowShelf:  return b.gain / (1.0f + std::exp2 (3.0f * away));
            case Shape::highShelf: return b.gain / (1.0f + std::exp2 (-3.0f * away));
            case Shape::tilt:      return b.gain * std::clamp (0.5f * away, -1.0f, 1.0f);
            case Shape::highCut:   return away > 0.0f ? std::max (-12.0f, -12.0f * away) : 0.0f;
            case Shape::lowCut:    return away < 0.0f ? std::max (-12.0f, 12.0f * away) : 0.0f;
            case Shape::none:      break;
        }
        return 0.0f;
    }

    std::vector<Band> cockosBands (const Controls& c)
    {
        // Three controls for each band, and the kind of a band is part of their names.
        std::vector<Band> bands;
        for (int b = 0; 3 * b + 2 < static_cast<int> (c.names.size()) && has (c.names[static_cast<std::size_t> (3 * b)], "freq"); ++b)
        {
            if (c.plugin.config && c.plugin.config (("BANDENABLED" + std::to_string (b)).c_str()) == "0") continue;
            const auto f = c.value (3 * b), g = c.value (3 * b + 1), w = c.value (3 * b + 2);
            if (f) bands.push_back ({ shapeOf (c.names[static_cast<std::size_t> (3 * b)]), f->value, g ? g->value : 0.0f, w ? w->value : 1.4f, 0.0f });
        }
        return bands;
    }

    std::vector<Band> bandsOf (const Controls& c)
    {
        struct Raw { std::map<std::string, int> parts; };
        std::vector<std::pair<std::string, Raw>> groups;
        for (std::size_t i = 0; i < c.names.size(); ++i)
        {
            const auto& n = c.names[i];
            if (isDetector (n) || hasAny (n, { "decay", "crossover" })) continue;
            for (const auto& [ending, part] : std::initializer_list<std::pair<const char*, const char*>> { { " dynamic range", "dynamic" }, { " dynamics enabled", "dynamics on" }, { " frequency", "freq" }, { " freq", "freq" }, { " gain", "gain" }, { " shape", "shape" }, { " type", "shape" }, { " used", "used" }, { " enabled", "on" }, { " state", "on" }, { " on", "on" }, { " q", "q" } })
            {
                const std::string e (ending);
                if (n.size() <= e.size() || n.compare (n.size() - e.size(), e.size(), e) != 0) continue;
                const auto prefix = n.substr (0, n.size() - e.size());
                auto at = std::find_if (groups.begin(), groups.end(), [&] (const auto& g) { return g.first == prefix; });
                if (at == groups.end()) at = groups.insert (groups.end(), { prefix, {} });
                at->second.parts.emplace (part, static_cast<int> (i));
                break;
            }
        }
        std::vector<Band> bands;
        for (const auto& [prefix, raw] : groups)
        {
            const auto at = [&raw = raw] (const char* k) { const auto f = raw.parts.find (k); return f == raw.parts.end() ? -1 : f->second; };
            if (at ("freq") < 0) continue;
            if (at ("used") >= 0 && says (c.text (at ("used")), { "unused" })) continue;
            if (at ("on") >= 0 && says (c.text (at ("on")), { "disabled", "off", "unused", "no", "out", "0" })) continue;
            const auto f = c.value (at ("freq"));
            if (! f) continue;
            Band b;
            b.freq = f->value;
            b.shape = shapeOf (at ("shape") >= 0 ? c.text (at ("shape")) : prefix);
            if (at ("shape") < 0 && (prefix == "hp" || prefix == "hpf")) b.shape = Shape::lowCut;
            if (at ("shape") < 0 && (prefix == "lp" || prefix == "lpf")) b.shape = Shape::highCut;
            if (const auto g = c.value (at ("gain"))) b.gain = g->value;
            if (const auto q = c.value (at ("q")); q && q->value > 0.0f) b.octaves = 1.4f / q->value;
            if (const auto d = c.value (at ("dynamic")); d && ! (at ("dynamics on") >= 0 && has (lower (c.text (at ("dynamics on"))), "disabled"))) b.dynamic = d->value;
            if (b.shape == Shape::bell && b.gain == 0.0f && b.dynamic == 0.0f) continue;
            bands.push_back (b);
        }
        return bands;
    }

    void readEq (const Controls& c, Found& f)
    {
        auto bands = has (lower (f.name), "reaeq") ? cockosBands (c) : bandsOf (c);
        // Channel strips and simple equalisers have one control for the low cut.
        if (const int i = c.exactly ({ "low cut", "lowcut", "high pass", "highpass", "hpf", "hp", "lo cut", "locut", "high-pass" }); i >= 0)
            if (const auto v = c.value (i); v && v->value > 21.0f) bands.push_back ({ Shape::lowCut, v->value });

        for (const auto& b : bands)
        {
            if (b.shape == Shape::lowCut) { f.work.lowCut = std::max (f.work.lowCut, b.freq); continue; }
            f.work.body     += gainAt (b, 280.0f);
            f.work.presence += gainAt (b, 3500.0f);
            f.work.air      += gainAt (b, 11000.0f);
            if (b.dynamic < 0.0f && b.freq >= 4500.0f && b.shape != Shape::lowShelf) f.work.deEss = std::max (f.work.deEss, std::min (1.0f, -b.dynamic / 6.0f));
        }
        for (float* const g : { &f.work.body, &f.work.presence, &f.work.air }) *g = std::clamp (*g, -12.0f, 12.0f);
        f.read = f.read || ! bands.empty() || c.exactly ({ "band 1 used" }) >= 0 || has (lower (f.name), "reaeq");

        if (f.work.lowCut > 0.0f) add (f.summary, "low cut " + shown (std::round (f.work.lowCut)) + " Hz");
        for (const auto& [what, v] : { std::pair { "body", f.work.body }, std::pair { "presence", f.work.presence }, std::pair { "air", f.work.air } })
            if (std::abs (v) >= 0.5f) add (f.summary, std::string (what) + " " + signedDb (v));
        if (f.work.deEss > 0.0f) add (f.summary, "softens s");
        if (f.summary.empty() && f.read) f.summary = "changes nothing here";
    }

    // --------------------------------------------------------------- Dynamics

    /// Loud words usually reach a compressor at about this level.
    constexpr float kLoudWords = -12.0f;
    /// Enough for an ordinary voice. Guides ask for 3 to 6 dB in all.
    constexpr float kEnoughCompression = 6.0f;

    void readCompressor (const Controls& c, Found& f)
    {
        const auto threshold = c.value (c.find ({ "threshold", "thresh", "thrsh" })), ratio = c.value (c.find ({ "ratio" }));
        const auto peak = c.value (c.exactly ({ "peak reduction", "peak red", "compression", "compress", "comp" }));
        float db = 4.0f; // The usual amount, where the controls do not say.
        if (threshold && threshold->value <= 0.0f)
        {
            const float by = ratio ? std::max (1.0f, std::abs (ratio->value)) : 4.0f;
            db = std::max (0.0f, kLoudWords - threshold->value) * (1.0f - 1.0f / by);
            db = std::min (db, 20.0f);
            f.read = true;
            add (f.summary, (ratio ? shown (by) + ":1 from " : "from ") + shown (threshold->value) + " dB");
        }
        else if (peak && peak->value <= 0.0f) { db = std::min (20.0f, 0.5f * -peak->value); f.read = true; } // Vocal Rider style: one slider.
        else if (peak) { db = 0.1f * std::min (100.0f, peak->value); f.read = true; }

        if (f.measured) { db = f.compression; f.read = true; }
        else if (const auto range = c.value (c.exactly ({ "range" })); range && range->value != 0.0f) db = std::min (db, std::abs (range->value));
        if (const auto wet = c.wetShare()) db *= *wet;
        f.compression = db;
        f.work.comp = std::clamp (db / kEnoughCompression, 0.0f, 1.0f);
        if (db < 0.3f) add (f.summary, "does nothing");
        else           add (f.summary, (f.measured ? "takes " : "about ") + shown (db) + " dB");
    }

    void readMultiband (const Controls& c, Found& f)
    {
        bool any = false;
        for (int b = 1; b <= 6; ++b)
        {
            const auto name = [b] (const char* part) { return "band " + std::to_string (b) + " " + part; };
            const int state = c.exactly ({ name ("state").c_str() });
            const int rangeAt = c.exactly ({ name ("range").c_str() });
            if (state < 0 || rangeAt < 0) break;
            f.read = true;
            if (! says (c.text (state), { "enabled" })) continue;
            const auto range = c.value (rangeAt), low = c.value (c.exactly ({ name ("low crossover").c_str() }));
            if (! range || range->value >= -0.4f) continue;
            any = true;
            if (low && low->value >= 4000.0f) f.work.deEss = std::max (f.work.deEss, std::min (1.0f, -range->value / 6.0f));
            else                              f.compression = std::max (f.compression, std::min (8.0f, -0.5f * range->value));
        }
        for (int b = 1; b <= 16; ++b) // ReaXcomp
        {
            const auto name = [b] (const char* part) { return std::to_string (b) + "-" + part; };
            const int at = c.exactly ({ name ("threshold").c_str() }), on = c.exactly ({ name ("active").c_str() });
            const auto threshold = c.value (at), ratio = c.value (c.exactly ({ name ("ratio").c_str() }));
            if (! threshold || ! ratio) break;
            f.read = true;
            if (on >= 0 && says (c.text (on), { "off", "0" })) continue;
            const float db = std::min (12.0f, std::max (0.0f, kLoudWords - threshold->value) * (1.0f - 1.0f / std::max (1.0f, ratio->value)));
            any = any || db > 0.3f;
            f.compression = std::max (f.compression, db);
        }
        if (! f.read) { f.compression = f.measured ? f.compression : 3.0f; any = true; }
        f.work.comp = std::clamp (f.compression / kEnoughCompression, 0.0f, 1.0f);
        if (f.compression > 0.3f) add (f.summary, "about " + shown (f.compression) + " dB");
        if (f.work.deEss > 0.0f) add (f.summary, "softens s");
        if (! any) f.summary = "does nothing";
    }

    void readDeEsser (const Controls& c, Found& f)
    {
        if (const auto range = c.value (c.find ({ "range", "reduction", "max reduction", "amount", "depth" })))
        {
            f.read = true;
            const bool share = has (range->unit, "%");
            f.work.deEss = std::clamp (std::abs (range->value) / (share ? 100.0f : 6.0f), 0.0f, 1.0f);
            add (f.summary, "up to " + shown (std::abs (range->value)) + (share ? " %" : " dB"));
        }
        else { f.work.deEss = 0.6f; add (f.summary, "softens s"); }
    }

    void readDrive (const Controls& c, Found& f)
    {
        float most = -1.0f;
        const auto active = c.value (c.exactly ({ "num active bands" }));
        for (std::size_t i = 0; i < c.names.size(); ++i)
        {
            const auto& n = c.names[i];
            if (n != "drive" && n != "saturation" && n != "amount" && ! (n.size() > 6 && n.compare (n.size() - 6, 6, " drive") == 0)) continue;
            if (active && n.rfind ("band ", 0) == 0 && std::atoi (n.c_str() + 5) > static_cast<int> (active->value)) continue;
            if (const auto v = c.value (static_cast<int> (i))) most = std::max (most, has (v->unit, "%") ? v->value : has (v->unit, "db") ? 5.0f * v->value : v->value <= 1.0f ? 100.0f * v->value : 10.0f * v->value);
        }
        f.read = most >= 0.0f;
        f.work.drive = f.read ? std::clamp (most / 40.0f, 0.0f, 1.0f) : 0.5f;
        if (const auto wet = c.wetShare()) f.work.drive *= *wet;
        add (f.summary, f.read ? "drive " + shown (std::min (100.0f, most)) + " %" : std::string ("adds dirt"));
    }

    /// A fifth of effect in the mix of an insert is a clearly heard one.
    float readShare (const Controls& c, Found& f)
    {
        const auto wet = c.wetShare();
        f.read = wet.has_value();
        if (wet) add (f.summary, shown (std::round (100.0f * *wet)) + " % wet");
        return wet ? std::clamp (*wet / 0.2f, 0.0f, 1.0f) : 0.7f;
    }

    void readTune (const Controls& c, Found& f)
    {
        f.work.tune = true;
        const auto show = [&] (int i, const char* label)
        {
            if (i < 0) return;
            if (const auto t = c.text (i); ! t.empty()) { add (f.summary, label + t); f.read = true; }
        };
        show (c.exactly ({ "key" }), "key ");
        show (c.exactly ({ "scale" }), "");
        show (c.exactly ({ "retune speed", "retune", "speed" }), "speed ");
        if (f.summary.empty()) f.summary = "tunes the voice";
    }

    /// For names that say nothing: what the controls look like.
    Kind kindFromControls (const Controls& c)
    {
        const bool threshold = c.find ({ "threshold" }) >= 0;
        if (threshold && c.find ({ "ratio" }) >= 0) return Kind::compressor;
        if (c.exactly ({ "retune speed" }) >= 0) return Kind::tune;
        if (c.find ({ "feedback" }) >= 0 && c.find ({ "delay time", "time" }) >= 0) return Kind::delay;
        if (c.find ({ "room size", "decay time", "reverb time", "pre-delay", "predelay" }) >= 0 && c.wetShare()) return Kind::reverb;
        if (bandsOf (c).size() >= 2) return Kind::eq;
        return Kind::other;
    }
} // namespace

const char* nameOf (Kind k) noexcept
{
    constexpr const char* names[] { "EQ", "Compressor", "Multiband", "De-Esser", "Gate", "Limiter", "Reverb", "Delay", "Drive", "Tuning", "Doubler", "Repair", "Channel strip", "Other" };
    return names[static_cast<std::size_t> (k)];
}

Kind kindOf (const std::string& full)
{
    const auto n = lower (plainName (full));
    struct Known { Kind kind; std::vector<const char*> names; };
    // Special names first: "de-esser" before anything with "eq" or "comp" in it.
    static const std::vector<Known> list {
        { Kind::eq,         { "vocal eq" } },
        { Kind::compressor, { "vocal compressor" } },
        { Kind::other,      { "auto-key", "vocodist", "auto-tune slice", "vocodine", "bg vocal lab", "bg master lab", "loudness meter", "stemsplitter" } },
        { Kind::repair,     { "vocalign", "revoice", "aligner", "de-reverb", "dereverb", "de-noise", "denoise", "de-click", "de-clip", "de-crackle", "de-hum", "de-plosive", "breath control", "debreath", "dxrevive", "clarity", "supertone", "soundsoap", "dialogue isolate", "repair assistant", "reafir", "ns1", "x-noise", "z-noise" } },
        { Kind::deEsser,    { "de-ess", "deess", "de ess", "pro-ds", "sibilance", "spiff", "weiss deess", "lisp", "esser" } },
        { Kind::tune,       { "auto-tune", "autotune", "auto tune", "melodyne", "waves tune", "wavestune", "metatune", "reatune", "littlealterboy", "little alterboy", "gsnap", "graillon", "pitch correction", "newtone", "pitcher" } },
        { Kind::doubler,    { "doubler", "microshift", "micro shift", "avox duo", "dimension", "chorus", "ada stf", "widener", "imager", "s1 ", "stereo width", "reel adt" } },
        { Kind::multiband,  { "pro-mb", "reaxcomp", "multiband", "multipressor", "ott ", "c4 ", "c6 ", "linmb", "multicomp" } },
        { Kind::limiter,    { "limit", "pro-l", "l1 ", "l2 ", "l3 ", "maximizer", "loudmax", "clipper" } },
        { Kind::gate,       { "gate", "pro-g", "expander" } },
        { Kind::strip,      { "channel strip", "sslchannel", "ssl e-channel", "ssl g-channel", "ssl 4000", "nectar", "neutron", "omni channel", "rack", "strip", "vocal suite", "vocal synth", "ozone", "console 1", "virtual mix", "cla vocals", "cla-vocals", "jjp-vocals", "greg wells voice", "butch vig vocals" } },
        { Kind::reverb,     { "reverb", "verb", "pro-r", "plate", "valhalla", "seventh heaven", "blackhole", "emt 140", "altiverb", "lexicon", "raum", "crystalline", "room" } },
        { Kind::delay,      { "delay", "echo", "timeless", "h-delay", "replika" } },
        { Kind::compressor, { "comp", "pro-c", "cla-76", "cla-2a", "cla-3a", "1176", "la-2a", "la2a", "la-3a", "la3a", "cl 1b", "cl1b", "cl 1a", "rvox", "r-vox", "renaissance vox", "mv2", "kotelnikov", "the glue", "fairchild", "puigchild", "distressor", "dbx 160", "black 76", "white 2a", "molot", "avox punch", "vocal rider", "dynassist", "smart:comp", "dynamics", "3630", "leveler", "levelling", "leveling" } },
        { Kind::saturation, { "saturn", "decapitator", "satur", "distort", "tape", "tube", "drive", "rc-20", "warm", "exciter", "trash", "camelcrusher", "radiator", "devil-loc", "black box", "vsm-3", "preamp", "inflator" } },
        { Kind::eq,         { "eq", "pro-q", "pultec", "equal", "tdr nova", "slickeq", "soothe", "bloom", "gullfoss", "spec craft", "fresh air", "aspire", "mic mod", "micro", "simplon" } },
    };
    const auto spaced = n + " "; // So that "l1 " also matches at the end.
    for (const auto& k : list) for (const auto* p : k.names) if (has (spaced, p)) return k.kind;
    return Kind::other;
}

Found read (const Plugin& p)
{
    const Controls c (p);
    Found f;
    f.name = plainName (p.name);
    f.kind = kindOf (p.name);
    f.on = p.on && ! bypassedInside (c);
    if (! f.on) { f.summary = "switched off"; f.read = true; return f; }
    if (f.kind == Kind::other) f.kind = kindFromControls (c);
    f.measured = p.reduction >= 0.0f;
    f.compression = std::max (0.0f, p.reduction);

    switch (f.kind)
    {
        case Kind::eq:         readEq (c, f); break;
        case Kind::compressor: readCompressor (c, f); break;
        case Kind::multiband:  readMultiband (c, f); break;
        case Kind::deEsser:    f.compression = 0.0f; readDeEsser (c, f); break;
        case Kind::saturation: readDrive (c, f); break;
        case Kind::reverb:     f.work.reverb = readShare (c, f); break;
        case Kind::delay:      f.work.delay = readShare (c, f); break;
        case Kind::doubler:    f.work.width = readShare (c, f); break;
        case Kind::tune:       readTune (c, f); break;
        case Kind::strip:      // Only what can be read. A guess about a whole strip would be too bold.
            readEq (c, f);
            if (f.measured || (c.find ({ "threshold" }) >= 0 && c.find ({ "ratio" }) >= 0)) readCompressor (c, f);
            break;
        case Kind::gate:       f.compression = 0.0f; f.read = true; break;
        case Kind::limiter:    f.read = true; if (f.compression >= 0.3f) f.summary = "takes " + shown (f.compression) + " dB"; break;
        case Kind::repair:     f.compression = 0.0f; f.read = true; break;
        case Kind::other:      f.compression = 0.0f; break;
    }
    if (c.hostWet < 0.995f)
    {
        f.compression *= c.hostWet;
        for (float* const v : { &f.work.body, &f.work.presence, &f.work.air, &f.work.comp, &f.work.deEss, &f.work.drive, &f.work.reverb, &f.work.delay, &f.work.width }) *v *= c.hostWet;
        if (c.hostWet < 0.5f) f.work.lowCut = 0.0f; // Too much comes past it.
        add (f.summary, "mixed in at " + shown (std::round (100.0f * c.hostWet)) + " %");
    }
    if (! f.read && f.kind != Kind::other) add (f.summary, "settings not readable");
    if (f.kind == Kind::other) f.summary = "not known, left out";
    return f;
}

Report read (const std::vector<Plugin>& chain)
{
    Report r;
    int tuners = 0, spaceAt = -1, heavyAt = -1;
    float deEss = 0.0f;
    bool tuneLate = false, squeezedSpace = false;
    for (const auto& p : chain)
    {
        const auto& f = r.plugins.emplace_back (read (p));
        if (! f.on) continue;
        const int here = static_cast<int> (r.plugins.size());
        auto& w = r.work;
        w.lowCut = std::max (w.lowCut, f.work.lowCut);
        w.body += f.work.body; w.presence += f.work.presence; w.air += f.work.air;
        w.deEss = std::min (1.0f, w.deEss + f.work.deEss);
        w.drive = std::min (1.0f, w.drive + f.work.drive);
        w.reverb = std::max (w.reverb, f.work.reverb);
        w.delay = std::max (w.delay, f.work.delay);
        w.width = std::max (w.width, f.work.width);
        w.tune = w.tune || f.work.tune;
        if (f.kind != Kind::limiter) r.compression += f.compression;
        deEss += f.work.deEss;

        if (f.work.tune) { ++tuners; tuneLate = tuneLate || heavyAt > 0 || spaceAt > 0; }
        if (spaceAt > 0 && f.compression >= 2.0f) squeezedSpace = true;
        if (f.work.reverb > 0.3f || f.work.delay > 0.3f) spaceAt = here;
        if (f.compression >= 2.0f || f.work.drive > 0.3f) heavyAt = here;
    }
    r.work.comp = std::clamp (r.compression / kEnoughCompression, 0.0f, 1.0f);

    if (tuners > 1)               r.advice.push_back ("Two plugins tune this voice. One is cleaner.");
    if (tuneLate)                 r.advice.push_back ("Tuning works best first in the chain, before compression and effects.");
    if (r.compression > 10.0f)    r.advice.push_back ("About " + shown (std::round (r.compression)) + " dB of compression is a lot. 3 to 6 dB in all usually sounds more natural.");
    if (deEss > 1.4f)             r.advice.push_back ("Several de-essers work hard here. Too much of it sounds like a lisp.");
    if (squeezedSpace)            r.advice.push_back ("A compressor after the reverb or delay also pulls the effect up.");
    return r;
}

std::string savings (const easymix::Already& a, bool isMain)
{
    std::string s;
    if (a.lowCut >= 60.0f) add (s, "low cut");
    if (! isMain && (std::abs (a.body) >= 1.0f || std::abs (a.presence) >= 1.0f || std::abs (a.air) >= 1.0f)) add (s, "EQ");
    if (a.comp >= 0.15f)   add (s, "compression");
    if (a.deEss >= 0.15f)  add (s, "de-essing");
    if (a.drive >= 0.15f)  add (s, "drive");
    if (a.reverb >= 0.15f) add (s, "reverb");
    if (a.delay >= 0.15f)  add (s, "delay");
    if (a.width >= 0.15f)  add (s, "width");
    if (isMain && a.tune)  add (s, "tuning");
    return s;
}

} // namespace bgvl::chainreader
