#include "Session.h"

#include <charconv>

namespace bgvl
{
namespace
{
    constexpr auto kRoot = "BGVOCALLAB";

    /// Shortest text that reads back as exactly the same float, in any locale.
    juce::String exactText (float v)
    {
        char buffer[32];
        const auto result = std::to_chars (buffer, buffer + sizeof buffer, v);
        return juce::String (buffer, static_cast<std::size_t> (result.ptr - buffer));
    }

    std::optional<float> exactValue (const juce::String& text)
    {
        const std::string s = text.toStdString();
        float v = 0.0f;
        const auto result = std::from_chars (s.data(), s.data() + s.size(), v);
        if (result.ec != std::errc() || ! std::isfinite (v)) return std::nullopt;
        return v;
    }
} // namespace

std::unique_ptr<juce::XmlElement> Session::toXml() const
{
    auto root = std::make_unique<juce::XmlElement> (kRoot);
    root->setAttribute ("schema", kSchema);
    root->setAttribute ("mode", quality == Quality::live ? "live" : "mix");

    const auto addModule = [this] (juce::XmlElement& parent, const juce::String& slot)
    {
        auto* const module = parent.createNewChildElement ("module");
        const auto plugin = std::find_if (hosted.begin(), hosted.end(), [&] (const Hosted& h) { return h.slot == slot; });
        module->setAttribute ("kind", plugin == hosted.end() ? "internal" : "hosted");
        module->setAttribute ("slot", slot);
        if (plugin == hosted.end()) return;
        if (plugin->description != nullptr) module->addChildElement (new juce::XmlElement (*plugin->description));
        module->createNewChildElement ("state")->addTextElement (plugin->state.toBase64Encoding());
    };
    auto* const chainXml = root->createNewChildElement ("chain");
    for (const auto& slot : chain) addModule (*chainXml, slot);

    auto* const lanesXml = root->createNewChildElement ("lanes");
    for (std::size_t i = 0; i < lanes.size(); ++i)
    {
        if (! lanes[i].active) continue;
        auto* const lane = lanesXml->createNewChildElement ("lane");
        lane->setAttribute ("number", static_cast<int> (i) + 1);
        lane->setAttribute ("after", lanes[i].tap);
        for (const auto& slot : lanes[i].chain) addModule (*lane, slot);
    }

    auto* const amountsXml = root->createNewChildElement ("amounts");
    for (const auto& a : amounts)
    {
        auto* const e = amountsXml->createNewChildElement ("a");
        juce::StringArray numbers;
        for (const float v : a.anchor) numbers.add (exactText (v));
        e->setAttribute ("slot", a.slot);
        e->setAttribute ("v", exactText (a.amount));
        e->setAttribute ("anchor", numbers.joinIntoString (" "));
    }

    auto* const preset = root->createNewChildElement ("preset");
    preset->setAttribute ("id", presetId);
    preset->setAttribute ("name", presetName);
    for (const auto& [slot, name] : modulePresets)
    {
        auto* const e = preset->createNewChildElement ("module");
        e->setAttribute ("slot", slot);
        e->setAttribute ("name", name);
    }

    auto* const params = root->createNewChildElement ("params");
    for (const auto& v : values)
    {
        auto* const p = params->createNewChildElement ("p");
        p->setAttribute ("id", v.id);
        p->setAttribute ("v", exactText (v.value));
    }

    auto* const ui = root->createNewChildElement ("ui");
    ui->setAttribute ("scale", exactText (interfaceScale));
    ui->setAttribute ("selected", selectedSlot);
    ui->setAttribute ("view", syncView ? "sync" : tracksView ? "tracks" : advancedView ? "advanced" : "simple");

    auto* const easy = root->createNewChildElement ("easymix");
    easy->setAttribute ("mode", easyMix.mode);
    easy->setAttribute ("mix", easyMix.mix);
    easy->setAttribute ("gain", easyMix.gain);
    easy->setAttribute ("fx", easyMix.fx);
    easy->setAttribute ("level", easyMix.level);
    easy->setAttribute ("chains", easyMix.chains);
    easy->setAttribute ("mains", mainsChosen);
    easy->setAttribute ("offered", tracksOffered);
    if (declinedKey >= 0) root->setAttribute ("declinedkey", declinedKey);
    if (! (voice == VoiceProfile()))
    {
        auto* const e = root->createNewChildElement ("voice");
        e->setAttribute ("checked", voice.checked);
        if (voice.essFreq) e->setAttribute ("ess", exactText (*voice.essFreq));
        if (voice.gate) e->setAttribute ("gate", exactText (*voice.gate));
    }
    if (sync.mode != 0 || sync.tightness != 1.0f || ! sync.on || std::any_of (sync.files.begin(), sync.files.end(), [] (const auto& f) { return f.isNotEmpty(); }))
    {
        auto* const e = root->createNewChildElement ("sync");
        e->setAttribute ("mode", sync.mode == 1 ? "lead" : sync.mode == 2 ? "follow" : "off");
        e->setAttribute ("tightness", exactText (sync.tightness));
        e->setAttribute ("on", sync.on);
        for (std::size_t t = 0; t < sync.files.size(); ++t)
        {
            if (sync.files[t].isEmpty()) continue;
            auto* const f = e->createNewChildElement ("voice");
            f->setAttribute ("track", static_cast<int> (t) + 1);
            f->setAttribute ("file", sync.files[t]);
        }
    }
    for (std::size_t i = 0; i < easyMix.inputs.size(); ++i)
    {
        auto* const e = easy->createNewChildElement ("i");
        e->setAttribute ("id", juce::String (easymix::inputSpecs()[i].id));
        e->setAttribute ("v", exactText (easyMix.inputs[i]));
    }
    for (std::size_t t = 0; t < easyMix.readings.size(); ++t)
    {
        const auto& r = easyMix.readings[t];
        if (! r.heard) continue;
        auto* const e = easy->createNewChildElement ("heard");
        e->setAttribute ("track", static_cast<int> (t) + 1);
        juce::StringArray numbers;
        for (const float v : { r.loudness, r.peak, r.seconds, r.mud, r.presence, r.hiss, r.swing }) numbers.add (exactText (v));
        e->setAttribute ("v", numbers.joinIntoString (" "));
    }
    return root;
}

std::optional<Session> Session::fromXml (const juce::XmlElement& xml)
{
    if (! xml.hasTagName (kRoot)) return std::nullopt;

    // Schema 1 is the first one. Later versions convert older data here.
    Session s;
    s.quality = xml.getStringAttribute ("mode") == "live" ? Quality::live : Quality::mix;

    const auto readModules = [&s] (const juce::XmlElement& parent, std::vector<juce::String>& chain)
    {
        for (const auto* module : parent.getChildWithTagNameIterator ("module"))
        {
            const auto kind = module->getStringAttribute ("kind", "internal"), slot = module->getStringAttribute ("slot");
            if (kind != "internal" && kind != "hosted") continue;
            chain.push_back (slot);
            if (kind == "internal") continue;

            Hosted h { slot, nullptr, {} };
            if (const auto* const d = module->getChildByName ("PLUGIN")) h.description = std::make_shared<juce::XmlElement> (*d);
            if (const auto* const state = module->getChildByName ("state")) h.state.fromBase64Encoding (state->getAllSubText());
            s.hosted.push_back (std::move (h));
        }
    };
    if (const auto* const chainXml = xml.getChildByName ("chain")) readModules (*chainXml, s.chain);

    const auto* const lanesXml = xml.getChildByName ("lanes");
    s.knowsLanes = lanesXml != nullptr;
    if (lanesXml != nullptr)
        for (const auto* e : lanesXml->getChildWithTagNameIterator ("lane"))
            if (const int n = e->getIntAttribute ("number"); n >= 1 && n <= kLanes)
            {
                auto& lane = s.lanes[static_cast<std::size_t> (n - 1)];
                lane = { true, {}, e->getStringAttribute ("after") };
                readModules (*e, lane.chain);
            }

    if (const auto* const amountsXml = xml.getChildByName ("amounts"))
        for (const auto* e : amountsXml->getChildWithTagNameIterator ("a"))
        {
            Amount a { e->getStringAttribute ("slot"), exactValue (e->getStringAttribute ("v")).value_or (1.0f), {} };
            for (const auto& t : juce::StringArray::fromTokens (e->getStringAttribute ("anchor"), " ", {}))
                if (const auto v = exactValue (t)) a.anchor.push_back (*v);
            s.amounts.push_back (std::move (a));
        }

    s.declinedKey = xml.getIntAttribute ("declinedkey", -1);
    if (const auto* const e = xml.getChildByName ("voice"))
    {
        s.voice.checked = e->getBoolAttribute ("checked");
        if (const auto v = exactValue (e->getStringAttribute ("ess"))) s.voice.essFreq = std::clamp (*v, 2500.0f, 12000.0f);
        if (const auto v = exactValue (e->getStringAttribute ("gate"))) s.voice.gate = std::clamp (*v, -80.0f, -20.0f);
    }
    if (const auto* const e = xml.getChildByName ("sync"))
    {
        const auto mode = e->getStringAttribute ("mode");
        s.sync.mode = mode == "lead" ? 1 : mode == "follow" ? 2 : 0;
        s.sync.tightness = std::clamp (exactValue (e->getStringAttribute ("tightness")).value_or (1.0f), 0.0f, 1.0f);
        s.sync.on = e->getBoolAttribute ("on", true);
        for (const auto* f : e->getChildWithTagNameIterator ("voice"))
            if (const int t = f->getIntAttribute ("track"); t >= 1 && t <= kTracks) // Only a name. It must never lead out of the folder.
                if (const auto name = f->getStringAttribute ("file"); name.length() <= 64 && name.containsOnly ("0123456789abcdefABCDEF-")) s.sync.files[static_cast<std::size_t> (t - 1)] = name;
    }

    if (const auto* const preset = xml.getChildByName ("preset"))
    {
        s.presetId = preset->getStringAttribute ("id");
        s.presetName = preset->getStringAttribute ("name");
        for (const auto* e : preset->getChildWithTagNameIterator ("module"))
            s.modulePresets.emplace_back (e->getStringAttribute ("slot"), e->getStringAttribute ("name"));
    }

    if (const auto* const params = xml.getChildByName ("params"))
        for (const auto* p : params->getChildWithTagNameIterator ("p"))
            if (const auto v = exactValue (p->getStringAttribute ("v")))
                s.values.push_back ({ p->getStringAttribute ("id"), *v });

    if (const auto* const ui = xml.getChildByName ("ui"))
    {
        s.interfaceScale = exactValue (ui->getStringAttribute ("scale")).value_or (0.0f);
        s.selectedSlot = ui->getStringAttribute ("selected");
        s.advancedView = ui->getStringAttribute ("view") == "advanced";
        s.tracksView = ui->getStringAttribute ("view") == "tracks";
        s.syncView = ui->getStringAttribute ("view") == "sync";
    }

    if (const auto* const easy = xml.getChildByName ("easymix"))
    {
        const auto choice = [easy] (const char* id, int lowest, std::size_t count, int otherwise)
        {
            const int v = easy->getIntAttribute (id, otherwise);
            return v >= lowest && v < static_cast<int> (count) ? v : otherwise;
        };
        s.easyMix.chains = easy->getBoolAttribute ("chains", true);
        s.mainsChosen   = easy->getBoolAttribute ("mains");
        s.tracksOffered = easy->getBoolAttribute ("offered");
        s.easyMix.mode  = choice ("mode", 0, 3, 0);
        s.easyMix.mix   = choice ("mix", -1, easymix::mixes().size(), -1);
        s.easyMix.gain  = choice ("gain", -1, easymix::gainPresets().size(), 0);
        s.easyMix.fx    = choice ("fx", -1, easymix::fxPresets().size(), 0);
        s.easyMix.level = choice ("level", -1, easymix::levelPresets().size(), 2);
        for (const auto* e : easy->getChildWithTagNameIterator ("i"))
            for (std::size_t i = 0; i < s.easyMix.inputs.size(); ++i)
                if (const auto& spec = easymix::inputSpecs()[i]; e->getStringAttribute ("id") == juce::String (spec.id))
                    s.easyMix.inputs[i] = spec.clamp (exactValue (e->getStringAttribute ("v")).value_or (spec.def));
        for (const auto* e : easy->getChildWithTagNameIterator ("heard"))
        {
            const int track = e->getIntAttribute ("track");
            std::vector<float> v;
            for (const auto& t : juce::StringArray::fromTokens (e->getStringAttribute ("v"), " ", {})) if (const auto x = exactValue (t)) v.push_back (*x);
            if (track >= 1 && track <= kTracks && v.size() == 7)
                s.easyMix.readings[static_cast<std::size_t> (track - 1)] = { true, v[0], v[1], v[2], v[3], v[4], v[5], v[6] };
        }
    }
    return s;
}

} // namespace bgvl
