#include "EasyMix.h"

#include <algorithm>

namespace bgvl::easymix
{
namespace
{
    constexpr float kOff = -60.0f;

    /// An ordinary close voice, relative to its whole level. From published
    /// long-term averages of speech, so a starting point and not a verdict.
    constexpr float kMud = -4.0f, kPresence = -16.0f, kHiss = -20.0f, kSwing = 9.0f;

    float at (std::vector<float> values, double share)
    {
        if (values.empty()) return -120.0f;
        const auto n = values.begin() + static_cast<std::ptrdiff_t> (share * static_cast<double> (values.size() - 1));
        std::nth_element (values.begin(), n, values.end());
        return *n;
    }

    /// The level above which a moment counts as singing: well below the loud
    /// words, but above the noise of a room.
    float gateDb (const std::vector<Moments>& heard, std::size_t track)
    {
        std::vector<float> all;
        for (const auto& m : heard) if (const float db = powerToDb (m[track].loudness); db > -60.0f) all.push_back (db);
        return all.empty() ? 0.0f : std::max (-60.0f, at (std::move (all), 0.95) - 22.0f);
    }

    bool sings (const Moment& m, float gate) noexcept { return powerToDb (m.loudness) > gate; }

    void put (Inputs& inputs, int first, const std::vector<float>& values)
    {
        std::copy (values.begin(), values.end(), inputs.begin() + first);
    }
} // namespace

const std::vector<ParamSpec>& inputSpecs()
{
    using S = ParamSpec;
    static const std::vector<S> list {
        S::number ("working",   "Loud words at", "dB", -18.0f, -4.0f, -9.0f),
        S::number ("doubles",   "Doubles",   "dB", -30.0f, 6.0f, -8.0f),
        S::number ("harmonies", "Harmonies", "dB", -30.0f, 6.0f, -9.0f),
        S::number ("adlibs",    "Ad-libs",   "dB", -30.0f, 6.0f, -7.0f),
        S::number ("choir",     "Choir",     "dB", -30.0f, 6.0f, -10.0f),
        S::number ("spread",    "Spread",    "%", 0.0f, 100.0f, 70.0f, 0),
        S::number ("low_cut",   "Low Cut",   "Hz", 20.0f, 250.0f, 80.0f, 0),
        S::number ("body",      "Body",      "dB", -8.0f, 8.0f, 0.0f),
        S::number ("presence",  "Presence",  "dB", -8.0f, 8.0f, 0.0f),
        S::number ("air",       "Air",       "dB", -8.0f, 8.0f, 0.5f),
        S::number ("match",     "Fix tone",  "%", 0.0f, 100.0f, 50.0f, 0),
        S::number ("thin",      "Thin backs", "%", 0.0f, 100.0f, 40.0f, 0),
        S::number ("comp",      "Comp",      "%", 0.0f, 100.0f, 35.0f, 0),
        S::number ("deess",     "De-Ess",    "%", 0.0f, 100.0f, 40.0f, 0),
        S::number ("drive",     "Drive",     "%", 0.0f, 100.0f, 0.0f, 0),
        S::number ("reverb",    "Reverb",    "dB", kOff, 0.0f, -20.0f, 1, S::Scale::linear, "Off"),
        S::number ("delay",     "Delay",     "dB", kOff, 0.0f, -24.0f, 1, S::Scale::linear, "Off"),
        S::number ("width",     "Width",     "dB", kOff, 0.0f, -22.0f, 1, S::Scale::linear, "Off"),
    };
    return list;
}

Inputs defaults()
{
    Inputs v {};
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = inputSpecs()[i].def;
    return v;
}

Readings analyse (const std::vector<Moments>& heard)
{
    Readings all;
    for (std::size_t t = 0; t < all.size(); ++t)
    {
        const float gate = gateDb (heard, t);
        std::vector<float> loud, peaks;
        double loudness = 0.0, total = 0.0, mud = 0.0, presence = 0.0, hiss = 0.0;
        for (const auto& moment : heard)
        {
            const auto& m = moment[t];
            if (! sings (m, gate)) continue;
            loud.push_back (powerToDb (m.loudness));
            peaks.push_back (gainToDb (m.peak));
            loudness += m.loudness; total += m.total; mud += m.mud; presence += m.presence; hiss += m.hiss;
        }
        auto& r = all[t];
        r.seconds = static_cast<float> (kMomentSeconds * static_cast<double> (loud.size()));
        r.heard = r.seconds >= 0.5f;
        if (! r.heard) continue;
        const auto relative = [&] (double part) { return powerToDb (static_cast<float> (part / std::max (total, 1.0e-30))); };
        r.loudness = powerToDb (static_cast<float> (loudness / static_cast<double> (loud.size())));
        r.peak     = at (peaks, 0.95);
        r.mud      = relative (mud);
        r.presence = relative (presence);
        r.hiss     = relative (hiss);
        r.swing    = at (loud, 0.9) - at (loud, 0.3);
    }
    return all;
}

Roles guessRoles (const std::vector<Moments>& heard, const Readings& readings, const std::array<bool, kTracks>& mains)
{
    Roles roles;
    roles.fill (Role::dub);
    const bool known = std::find (mains.begin(), mains.end(), true) != mains.end();
    const auto settle = [&]
    {
        if (known) for (std::size_t t = 0; t < roles.size(); ++t) if (mains[t]) roles[t] = Role::lead;
        return roles;
    };
    if (! known) roles[0] = Role::lead;
    const bool mainHeard = [&] { for (std::size_t t = 0; t < mains.size(); ++t) if (mains[t] && readings[t].heard) return true; return false; }();

    // Who sings most. How loud somebody was recorded says little, and between
    // two that are close, the first input is where people put the lead.
    int lead = -1;
    float best = -1.0e9f;
    for (int t = 0; t < kTracks; ++t)
    {
        const auto& r = readings[static_cast<std::size_t> (t)];
        if (! r.heard || (mainHeard && ! mains[static_cast<std::size_t> (t)])) continue;
        const float score = 0.3f * r.loudness + 12.0f * std::log2 (std::max (0.1f, r.seconds)) + (t == 0 ? 5.0f : 0.0f);
        if (score > best) { best = score; lead = t; }
    }
    if (lead < 0) return settle();

    std::array<float, kTracks> gates;
    for (std::size_t t = 0; t < gates.size(); ++t) gates[t] = gateDb (heard, t);
    const auto l = static_cast<std::size_t> (lead);

    for (std::size_t t = 0; t < roles.size(); ++t)
    {
        if (t == l) { roles[t] = known ? Role::dub : Role::lead; continue; }
        const auto& r = readings[t];
        if (! r.heard) { if (t == 0) roles[t] = Role::dub; continue; }

        // How often the lead sings at the same time, and whether both rise and fall together.
        int own = 0, shared = 0;
        double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        for (const auto& m : heard)
        {
            if (! sings (m[t], gates[t])) continue;
            ++own;
            if (! sings (m[l], gates[l])) continue;
            ++shared;
            const double a = powerToDb (m[t].loudness), b = powerToDb (m[l].loudness);
            sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b;
        }
        const double n = std::max (1, shared), overlap = shared / static_cast<double> (std::max (1, own));
        const double spread = std::sqrt (std::max (1.0e-9, (saa - sa * sa / n) * (sbb - sb * sb / n)));
        const double together = (sab - sa * sb / n) / spread;
        const float share = r.seconds / std::max (0.1f, readings[l].seconds);

        if (overlap < 0.5) roles[t] = share > 0.6f && ! known ? Role::lead : Role::adlib; // A second singer, or answers between the lines.
        else               roles[t] = together > 0.6 ? Role::dub : Role::harmony;
    }
    return settle();
}

Result solve (const Inputs& in, const Situation& now)
{
    Result result;
    std::array<int, 5> count {}, placed {};
    for (std::size_t t = 0; t < now.roles.size(); ++t)
        if (now.inUse[t]) ++count[static_cast<std::size_t> (now.roles[t])];

    // Input volume: the loud words of every track arrive at the same level.
    std::array<float, kTracks> trim {}, loudness {};
    for (std::size_t t = 0; t < trim.size(); ++t)
    {
        const auto& r = now.readings[t];
        if (! r.heard) continue;
        trim[t] = std::clamp (in[workingLevel] - r.peak, -40.0f, 24.0f);
        loudness[t] = r.loudness + trim[t];
    }

    // The reference for the balance: the lead, or the loudest without one.
    float reference = -200.0f;
    for (const bool onlyLeads : { true, false })
        if (reference <= -200.0f)
            for (std::size_t t = 0; t < trim.size(); ++t)
                if (now.inUse[t] && now.readings[t].heard && (! onlyLeads || now.roles[t] == Role::lead)) reference = std::max (reference, loudness[t]);

    const float thin = 0.01f * in[easymix::thin], spread = 0.01f * in[easymix::spread], fix = 0.01f * in[match];
    result.chainSpace = in[reverb] <= kOff ? 0.0f : std::clamp (dbToGain (0.7f * (in[reverb] + 20.0f)), 0.2f, 1.5f);

    for (std::size_t t = 0; t < trim.size(); ++t)
    {
        if (! now.inUse[t]) continue;
        const auto role = now.roles[t];
        const auto& r = now.readings[t];
        const auto group = static_cast<std::size_t> (role);
        const int many = count[group], place = placed[group]++;
        TrackSettings s;
        if (r.heard) s.input = trim[t];
        s.style = role == Role::lead;

        // --- Balance. More voices in a group do not make the group louder.
        const float balances[] { 0.0f, in[doubles], in[harmonies], in[adlibs], in[choir] };
        const float sharing = role == Role::lead ? 0.0f : 8.0f * std::log10 (static_cast<float> (many));
        s.level = balances[group] - sharing + (r.heard ? reference - loudness[t] : 0.0f) + (s.style ? 0.0f : now.styleGainDb);
        s.level = std::clamp (s.level, -40.0f, 24.0f);

        // --- Places from left to right, in pairs. A lone double stays in the middle.
        const float reach[] { 0.0f, 85.0f, 65.0f, 45.0f, 100.0f };
        const float side = place % 2 == 0 ? -1.0f : 1.0f, depth = 1.0f - 0.35f * static_cast<float> (place / 2);
        const bool alone = many % 2 == 1 && place == many - 1;
        s.pan = alone ? (role == Role::adlib ? 30.0f * spread : role == Role::harmony ? -25.0f * spread : 0.0f)
                      : side * reach[group] * spread * std::max (0.2f, depth);

        // --- Effects. What the style already does to the lead is not done twice.
        struct Tone { float cut, body, presence, air, comp, ess, drive; };
        const Tone tones[] {
            {   0.0f,  0.0f,  0.0f, 0.0f, 0.0f,  0.0f, 0.0f },
            { 110.0f, -4.0f, -3.0f, 0.0f, 1.25f, 1.5f, 0.6f },
            { 150.0f, -5.0f, -3.0f, 1.0f, 1.15f, 1.3f, 0.4f },
            { 330.0f, -7.0f,  2.5f, -2.0f, 1.4f, 1.0f, 1.3f },
            { 170.0f, -5.0f, -2.0f, 1.5f, 1.0f,  1.3f, 0.2f } };
        const auto& tone = tones[group];
        const float own = s.style ? 0.0f : 1.0f;
        s.lowCut   = std::clamp (in[lowCut] + thin * tone.cut, 20.0f, 500.0f);
        s.body     = own * (in[body] + thin * tone.body);
        s.presence = own * (in[presence] + thin * tone.presence);
        s.air      = own * (in[air] + thin * tone.air);
        s.comp     = own * in[comp] * tone.comp;
        s.deEss    = own * in[deEss] * tone.ess;
        s.drive    = own * in[drive] * tone.drive;

        // --- What the track's own plugins have done is not done again. A cut
        // where a boost is wanted is a choice, and stays one.
        const auto& a = now.before[t];
        const auto rest = [] (float wanted, float done) { return wanted * done <= 0.0f ? wanted : std::abs (done) >= std::abs (wanted) ? 0.0f : wanted - done; };
        if (a.lowCut >= 0.85f * s.lowCut) s.lowCut = 20.0f;
        s.body     = rest (s.body, a.body);
        s.presence = rest (s.presence, a.presence);
        s.air      = rest (s.air, a.air);
        s.comp    *= 1.0f - 0.85f * a.comp; // A little holds the group together.
        s.deEss   *= 1.0f - a.deEss;
        s.drive   *= 1.0f - a.drive;
        if (r.heard && fix > 0.0f)
        {
            // Half of the distance to an ordinary voice, and never far.
            const auto towards = [fix] (float wanted, float is) { return fix * std::clamp (0.5f * (wanted - is), -4.0f, 4.0f); };
            s.body     += towards (kMud, r.mud);
            s.presence += towards (kPresence, r.presence);
            s.air      += std::min (0.0f, towards (kHiss, r.hiss)); // More hiss is never the cure.
            s.comp     *= 1.0f + fix * std::clamp ((r.swing - kSwing) / 12.0f, -0.5f, 0.5f);
            s.deEss    *= 1.0f + fix * std::clamp ((r.hiss - kHiss) / 8.0f, -0.8f, 1.0f);
        }
        for (float* const gain : { &s.body, &s.presence, &s.air }) *gain = std::clamp (*gain, -12.0f, 12.0f);
        for (float* const share : { &s.comp, &s.deEss, &s.drive }) *share = std::clamp (*share, 0.0f, 100.0f);

        // --- Level of the effects. A lead whose style has a space needs no second one.
        const float none = -200.0f;
        const float moreReverb[] { -3.0f, -1.0f, 3.0f, 3.0f, 5.0f }, moreDelay[] { 0.0f, none, -4.0f, 6.0f, none }, moreWidth[] { none, 0.0f, 2.0f, none, 3.0f };
        const auto send = [] (float wanted, float more) { return wanted <= kOff || more <= -200.0f ? kOff : std::clamp (wanted + more, kOff, 6.0f); };
        if (! (s.style && now.styleHasSpace))
        {
            s.reverb = send (in[reverb], moreReverb[group]);
            s.delay  = send (in[delay], moreDelay[group]);
            s.width  = send (in[width], moreWidth[group]);
        }
        const auto less = [] (float level, float done) { return done <= 0.0f || level <= kOff ? level : done >= 0.95f ? kOff : std::max (kOff, level + gainToDb (1.0f - done)); };
        s.reverb = less (s.reverb, a.reverb);
        s.delay  = less (s.delay, a.delay);
        s.width  = less (s.width, a.width);
        result.tracks[t] = s;
    }
    return result;
}

// ------------------------------------------------------------------- Presets
//
// All PRELIMINARY: from general mixing practice and measurements on synthetic
// voices, not yet approved by ear.

const std::vector<Group>& gainPresets()
{
    static const std::vector<Group> list {
        { "balanced",  "Balanced",      "The lead in front, everyone else clearly there.",  { -9, -8, -9, -7, -10, 70 } },
        { "lead_up",   "Lead Up Front", "Backing vocals are felt more than heard.",         { -9, -13, -13, -11, -15, 80 } },
        { "big_hook",  "Big Hook",      "Doubles and harmonies almost as loud as the lead, wide.", { -9, -5, -5.5f, -6, -7, 100 } },
        { "choir_wall", "Choir Wall",   "Many voices as one big sound.",                    { -10, -6, -4, -9, -3, 100 } },
        { "tight_rap", "Tight Rap",     "Doubles close to the middle, loud ad-libs.",       { -9, -9, -14, -5, -14, 35 } },
    };
    return list;
}

const std::vector<Group>& fxPresets()
{
    // lowCut, body, presence, air, match, thin, comp, deEss, drive
    static const std::vector<Group> list {
        { "natural",  "Natural",    "Only what is needed.",                         { 80, 0, 0, 0.5f, 50, 40, 35, 40, 0 } },
        { "modern",   "Modern Pop", "Clear, bright and even.",                      { 90, -1, 1.5f, 2.5f, 60, 60, 55, 55, 8 } },
        { "trap",     "Trap",       "Dense, bright and a little dirty.",            { 100, -1.5f, 2, 2.5f, 50, 65, 70, 60, 25 } },
        { "warm",     "Warm",       "Full and soft, nothing sharp.",                { 70, 1.5f, -1, -1, 50, 35, 45, 40, 18 } },
        { "raw",      "Raw Rap",    "Hard compression and bite.",                   { 100, -1.5f, 2.5f, 1, 30, 55, 80, 45, 40 } },
        { "far",      "Thin Backs", "Backing vocals like through a small speaker.", { 90, -1, 1.5f, 1, 40, 100, 60, 50, 20 } },
    };
    return list;
}

const std::vector<Group>& levelPresets()
{
    static const std::vector<Group> list {
        { "dry",      "Dry",      "No reverb, delay or width.",     { kOff, kOff, kOff } },
        { "light",    "Light",    "Just enough to sit in a room.",  { -26, -32, -28 } },
        { "normal",   "Normal",   "Clearly there, never in the way.", { -20, -24, -22 } },
        { "wet",      "Wet",      "Space you notice.",              { -15, -18, -17 } },
        { "drenched", "Drenched", "The effect is the sound.",       { -9, -12, -12 } },
    };
    return list;
}

const std::vector<Mix>& mixes()
{
    static const std::vector<Mix> list {
        { "natural",  "Natural",     "Balanced and honest. The safe first choice.",  0, 0, 1 },
        { "pop",      "Pop Radio",   "The lead up front, bright and polished.",      1, 1, 2 },
        { "trap",     "Trap",        "Dense lead, wide doubles, ad-libs that echo.", 0, 2, 2 },
        { "hook",     "Big Hook",    "Everyone sings, as wide as it goes.",          2, 1, 3 },
        { "rap",      "Raw Rap",     "Dry, hard and in the middle.",                 4, 4, 0 },
        { "choir",    "Dream Choir", "A warm wall of voices far behind the lead.",   3, 3, 4 },
    };
    return list;
}

void applyGain (Inputs& inputs, int preset)  { put (inputs, workingLevel, gainPresets()[static_cast<std::size_t> (preset)].values); }
void applyFx (Inputs& inputs, int preset)    { put (inputs, lowCut, fxPresets()[static_cast<std::size_t> (preset)].values); }
void applyLevel (Inputs& inputs, int preset) { put (inputs, reverb, levelPresets()[static_cast<std::size_t> (preset)].values); }

} // namespace bgvl::easymix
