#include "PluginProcessor.h"

#include "../Modules/Reverb.h"
#include "../Modules/Stages.h"
#include "../Modules/Tune.h"
#include "../UI/Editor.h"

namespace bgvl
{

/// The main input and one for every further track. The standalone app has a
/// sound card in front of it, not a mixer, so there they start switched off.
juce::AudioProcessor::BusesProperties PluginProcessor::buses()
{
    using Set = juce::AudioChannelSet;
    const bool inHost = juce::PluginHostType::getPluginLoadedAs() != wrapperType_Standalone;
    auto b = BusesProperties().withInput ("Input", Set::stereo()).withOutput ("Output", Set::stereo());
    for (int t = 2; t <= kTracks; ++t) b = b.withInput ("Track " + juce::String (t), Set::stereo(), inHost);
    return b;
}

PluginProcessor::PluginProcessor() : AudioProcessor (buses())
{
    const Quiet quiet (*this);
    // One host parameter for every value of every module in the pool, whether
    // or not the module is in the chain. The list never changes at run time.
    for (int i = 0; i < pool.size(); ++i)
    {
        auto& slot = pool[i];
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> (slot.info().id, slot.info().name, " | ");
        auto& list = slotParameters.emplace_back();

        const auto specs = slot.module().specs();
        for (std::size_t p = 0; p < specs.size(); ++p)
        {
            auto parameter = std::make_unique<SlotParameter> (slot.module().raw (static_cast<int> (p)), specs[p],
                                                              slot.info().id + "." + specs[p].id,
                                                              slot.info().name + " " + specs[p].name);
            list.push_back (parameter.get());
            group->addChild (std::move (parameter));
        }
        addParameterGroup (std::move (group));
    }
    addParameter (bypass = new SlotParameter (engine.bypass, ParamSpec::toggle ("bypass", "Bypass", false), "bypass", "Bypass"));

    // Version 0.3: the incoming tracks.
    const auto addTrack = [this] (Module& module, const juce::String& id, const juce::String& name)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> (id, name, " | ");
        auto& list = trackParameters.emplace_back();
        const auto specs = module.specs();
        for (std::size_t i = 0; i < specs.size(); ++i)
        {
            auto parameter = std::make_unique<SlotParameter> (module.raw (static_cast<int> (i)), specs[i], id + "." + specs[i].id, name + " " + specs[i].name);
            list.push_back (parameter.get());
            group->addChild (std::move (parameter));
        }
        addParameterGroup (std::move (group));
    };
    for (int t = 0; t < kTracks; ++t) addTrack (mixer.strip (t), "track." + juce::String (t + 1), "Track " + juce::String (t + 1));
    addTrack (mixer.global(), "tracks", "All Tracks");

    // Version 0.4: what this voice needs. New ones always go to the end of the list.
    addTrack (fit, "voice", "Voice");
    voiceParameters = trackParameters.back();
    trackParameters.pop_back();

    amounts.resize (static_cast<std::size_t> (pool.size()));
    modulePresetNames.resize (amounts.size());
    hostedStates.resize (amounts.size());
    for (int i = 0; i < pool.size(); ++i) if (auto* const d = pool.as<Delay> (i)) delays.push_back (d);

    loadPreset (presets::factoryChains().front());
    mixer.prepare (44100.0);
    fit.prepare (44100.0);
    for (auto& line : beatLine) line.assign (kBeatLine, 0.0f);
    engine.prepare (44100.0); // Safe to run even if a host forgets to prepare.
    setLatencySamples (chain.latencySamples());
    addListener (this);
    linkTimer.startTimerHz (10);
}

PluginProcessor::~PluginProcessor()
{
    linkTimer.stopTimer();
    stopTimer();
    removeListener (this);
}

SlotParameter* PluginProcessor::findParameter (const juce::String& id) const
{
    if (bypass->getParameterID() == id) return bypass;
    for (const auto& list : slotParameters)
        for (auto* p : list)
            if (p->getParameterID() == id) return p;
    for (const auto& list : trackParameters)
        for (auto* p : list)
            if (p->getParameterID() == id) return p;
    for (auto* p : voiceParameters) if (p->getParameterID() == id) return p;
    return nullptr;
}

void PluginProcessor::applyRouting (Routing r, Quality q, bool editedByUser)
{
    if (! chain.apply (std::move (r), q)) return;
    setLatencySamples (chain.latencySamples());
    chainChanges.sendChangeMessage();
    if (! editedByUser) return;
    link.voiceChanged();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); // The project needs saving.
}

void PluginProcessor::setChainOrder (std::vector<int> order) { const Edit edit (*this, "Chain order"); applyRouting (chain.routing().withMain (std::move (order)), chain.quality(), true); }
void PluginProcessor::setRouting (Routing r)                 { const Edit edit (*this, "Chain"); applyRouting (std::move (r), chain.quality(), true); }
void PluginProcessor::setQuality (Quality q)                 { applyRouting (chain.routing(), q, true); }

void PluginProcessor::prepareToPlay (double sampleRate, int)
{
    {
        const std::scoped_lock guard (notesLock);
        for (auto& h : hostedStates) if (h.plugin != nullptr) h.plugin->prepare (sampleRate);
    }
    chain.refreshLatency();
    sync.prepare (sampleRate);
    mixer.prepare (sampleRate);
    fit.prepare (sampleRate);
    fitPhase = 0;
    for (auto& line : beatLine) line.assign (kBeatLine, 0.0f);
    beatLeft = 0;
    engine.prepare (sampleRate);
    setLatencySamples (chain.latencySamples());
}

bool PluginProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    for (int bus = 1; bus < layouts.inputBuses.size(); ++bus)
        if (const auto& set = layouts.inputBuses.getReference (bus); ! set.isDisabled() && set != mono && set != stereo) return false;
    return (in == mono && (out == mono || out == stereo)) || (in == stereo && out == stereo);
}

void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const int samples = buffer.getNumSamples();
    const int outputs = std::min ({ getMainBusNumOutputChannels(), buffer.getNumChannels(), kMaxChannels });
    if (outputs <= 0) return;

    std::int64_t position = std::numeric_limits<std::int64_t>::min();
    bool playing = true; // Without a transport, as in the standalone app, everything counts.
    if (auto* const host = getPlayHead())
        if (const auto now = host->getPosition())
        {
            playing = now->getIsPlaying();
            if (const auto at = now->getTimeInSamples()) position = *at;
            if (const auto bpm = now->getBpm())
            {
                for (auto* const d : delays) d->setTempo (*bpm);
                mixer.setTempo (*bpm);
            }
        }
    songPlaying.store (playing, std::memory_order_relaxed);

    // A mono track with a stereo output runs in stereo, so that the reverb is wide.
    TrackMixer::Inputs sources {};
    for (int t = 0; t < std::min (kTracks, getBusCount (true)); ++t)
        for (int ch = 0, channels = getChannelCountOfBus (true, t); ch < kMaxChannels && channels > 0; ++ch)
            if (const int at = getChannelIndexInProcessBlockBuffer (true, t, std::min (ch, channels - 1)); at < buffer.getNumChannels())
                sources[static_cast<std::size_t> (t)][static_cast<std::size_t> (ch)] = buffer.getReadPointer (at);

    playHeadRelay->source.store (getPlayHead(), std::memory_order_release);
    engine.compare.store (isComparing() && ! isNonRealtime(), std::memory_order_relaxed);
    for (int done = 0; done < samples;)
    {
        const int length = std::min (samples - done, kMaxSegment);
        auto now = sources;
        for (auto& track : now)
        {
            if (track[0] == nullptr || track[1] == nullptr) { track = {}; continue; }
            for (auto& channel : track) channel += done;
        }
        const bool known = position != std::numeric_limits<std::int64_t>::min();
        auto voices = now; // Timing is for voices only.
        for (std::size_t t = 0; t < voices.size(); ++t) if (mixer.strip (static_cast<int> (t)).isBeat()) voices[t] = {};
        sync.process (voices, length, known ? position + done : position, playing, isNonRealtime(), bypass->natural() >= 0.5f);
        for (std::size_t t = 0; t < voices.size(); ++t) if (mixer.strip (static_cast<int> (t)).isBeat()) voices[t] = now[t];
        mixer.setBypassed (bypass->natural() >= 0.5f);
        mixer.process (voices, outputs, length, playing);

        // From here on the inputs of this stretch have been read, so it can be written over.
        std::array<float*, kMaxChannels> audio {};
        Engine::Side side;
        for (int ch = 0; ch < outputs; ++ch)
        {
            const auto c = static_cast<std::size_t> (ch);
            audio[c] = buffer.getWritePointer (ch) + done;
            std::copy_n (mixer.chain()[c], length, audio[c]);
            side.dry[c] = mixer.dry()[c];
            side.beside[c] = mixer.beside()[c];
        }
        if (bypass->natural() < 0.5f)
        {
            check.hear (mixer.chain()[0], mixer.chain()[static_cast<std::size_t> (outputs - 1)], length);
            keyOfBeat.hear (mixer.beat()[0], mixer.beat()[static_cast<std::size_t> (outputs - 1)], length);
        }
        for (int at = 0; at < length;)
        {
            AudioBlock part;
            part.numChannels = outputs;
            part.numSamples = std::min (length - at, kControlInterval - fitPhase);
            part.controlTick = fitPhase == 0;
            for (int ch = 0; ch < outputs; ++ch) part.channels[static_cast<std::size_t> (ch)] = audio[static_cast<std::size_t> (ch)] + at;
            fit.process (part);
            fitPhase = (fitPhase + part.numSamples) % kControlInterval;
            at += part.numSamples;
        }
        engine.process (audio.data(), outputs, length, &side);
        addBeat (buffer, done, length, outputs);
        done += length;
    }
    playHeadRelay->source.store (nullptr, std::memory_order_release);

    for (std::size_t t = 0; t < trackSeen.size(); ++t)
        if (! trackSeen[t].load (std::memory_order_relaxed) && mixer.strip (static_cast<int> (t)).arrived()) trackSeen[t].store (true, std::memory_order_relaxed);
}

void PluginProcessor::addBeat (juce::AudioBuffer<float>& buffer, int from, int length, int channels) noexcept
{
    bool any = false;
    for (int t = 0; t < kTracks; ++t) any = any || mixer.strip (t).isBeat();
    if (any) beatLeft = kBeatLine;
    if (beatLeft <= 0) return;
    beatLeft -= length;
    const int late = juce::jlimit (0, kBeatLine - kMaxSegment, getLatencySamples());
    for (int ch = 0; ch < channels; ++ch)
    {
        auto& line = beatLine[static_cast<std::size_t> (ch)];
        const float* const in = mixer.beat()[static_cast<std::size_t> (ch)];
        float* const out = buffer.getWritePointer (ch) + from;
        for (int i = 0; i < length; ++i)
        {
            const int at = (beatAt + i) & (kBeatLine - 1);
            line[static_cast<std::size_t> (at)] = in[i];
            out[i] += line[static_cast<std::size_t> ((at - late) & (kBeatLine - 1))];
        }
    }
    beatAt = (beatAt + length) & (kBeatLine - 1);
}

bool PluginProcessor::isTrackConnected (int track) const
{
    const auto* const bus = getBus (true, track);
    return bus != nullptr && bus->isEnabled();
}

double PluginProcessor::getTailLengthSeconds() const
{
    double tail = mixer.tailSeconds();
    const auto routing = chain.routing();
    for (int slot = 0; slot < pool.size(); ++slot)
    {
        if (routing.laneOf (slot) == -2 || ! pool[slot].isOn()) continue;
        if (pool[slot].info().type == ModuleType::reverb)
            tail += parameter (slot, Reverb::decay).natural() + 0.001 * parameter (slot, Reverb::preDelay).natural();
        else if (pool[slot].info().type == ModuleType::delay) // Until the repeats are 60 dB down.
            tail += std::min (30.0, static_cast<const Delay&> (pool[slot].module()).seconds() * (1.0 + std::log (0.001) / std::log (std::max (0.001, 0.01 * parameter (slot, Delay::feedback).natural()))));
    }
    const std::scoped_lock guard (notesLock);
    for (const auto& h : hostedStates)
        if (h.plugin != nullptr) tail += juce::jlimit (0.0, 30.0, h.plugin->instance().getTailLengthSeconds());
    return tail;
}

void PluginProcessor::setNonRealtime (bool offline) noexcept
{
    AudioProcessor::setNonRealtime (offline);
    const std::scoped_lock guard (notesLock);
    for (auto& h : hostedStates) if (h.plugin != nullptr) h.plugin->instance().setNonRealtime (offline);
}

/// Runs only while hosted plugins exist or have just been removed.
void PluginProcessor::timerCallback()
{
    engine.collectRetired();
    if (chain.refreshLatency()) setLatencySamples (chain.latencySamples());
}

// ------------------------------------------------------------------ Sessions

Session PluginProcessor::captureSession() const
{
    Session s;
    s.quality = chain.quality();
    const auto now = chain.routing();
    for (const int slot : now.main) s.chain.push_back (pool[slot].info().id);
    for (std::size_t i = 0; i < now.lanes.size(); ++i)
    {
        const auto& lane = now.lanes[i];
        s.lanes[i].active = lane.active;
        if (lane.active && lane.tap != Routing::kFromInput) s.lanes[i].tap = pool[lane.tap].info().id;
        for (const int slot : lane.modules) s.lanes[i].chain.push_back (pool[slot].info().id);
    }
    for (const auto& list : slotParameters)
        for (const auto* p : list) s.values.push_back ({ p->getParameterID(), p->natural() });
    s.values.push_back ({ bypass->getParameterID(), bypass->natural() });
    for (const auto& list : trackParameters)
        for (const auto* p : list) s.values.push_back ({ p->getParameterID(), p->natural() });
    for (const auto* p : voiceParameters) s.values.push_back ({ p->getParameterID(), p->natural() });
    s.interfaceScale = interfaceScale;
    s.selectedSlot = pool[selectedSlot].info().id;
    s.advancedView = advancedView;
    s.tracksView = tracksView;
    s.syncView = syncView;
    s.sync = sync.save();

    const std::scoped_lock guard (notesLock);
    s.easyMix = easy;
    s.mainsChosen = mainsChosen;
    s.tracksOffered = tracksOffered;
    s.declinedKey = declinedKey;
    s.voice = profile;
    s.presetId = currentPresetId;
    s.presetName = currentPresetName;
    for (int i = 0; i < pool.size(); ++i)
    {
        const auto n = static_cast<std::size_t> (i);
        const auto& id = pool[i].info().id;
        if (modulePresetNames[n].isNotEmpty()) s.modulePresets.emplace_back (id, modulePresetNames[n]);
        if (const float a = amountLocked (i); a != 1.0f) s.amounts.push_back ({ id, a, amounts[n].anchor });

        const auto& h = hostedStates[n];
        if (! h.used) continue;
        Session::Hosted saved { id, std::shared_ptr<juce::XmlElement> (h.description.createXml()), h.savedState };
        if (h.plugin != nullptr)
        {
            saved.state.reset();
            h.plugin->instance().getStateInformation (saved.state);
        }
        s.hosted.push_back (std::move (saved));
    }
    return s;
}

namespace
{
    /// The key belongs to the song. Presets never touch it, and changing it is
    /// not editing a preset.
    bool belongsToSong (ModuleType type, const std::string& id) noexcept { return type == ModuleType::tune && (id == "key" || id == "scale"); }
}

void PluginProcessor::applyValues (const std::vector<Session::Value>& values, bool everything)
{
    std::map<juce::String, float> stored;
    for (const auto& v : values) stored[v.id] = v.value;

    const auto load = [&stored] (SlotParameter& p)
    {
        const auto found = stored.find (p.getParameterID());
        p.setNatural (found != stored.end() ? found->second : p.spec().def);
    };
    // A lane that holds one of the user's own plugins keeps its settings, unless the preset has plans for it.
    const auto now = chain.routing();
    const auto keepsPlugin = [&] (int slot)
    {
        for (std::size_t l = 0; l < now.lanes.size(); ++l)
            if (slot == pool.laneIndex (static_cast<int> (l)))
                return ! stored.contains (juce::String (pool[slot].info().id) + ".level")
                       && std::any_of (now.lanes[l].modules.begin(), now.lanes[l].modules.end(), [this] (int m) { return isHosted (m); });
        return false;
    };
    for (int i = 0; i < pool.size(); ++i)
    {
        const auto type = pool[i].info().type;
        const bool staysPut = type == ModuleType::input || type == ModuleType::output || type == ModuleType::hosted || keepsPlugin (i);
        if (everything || ! staysPut)
            for (auto* p : slotParameters[static_cast<std::size_t> (i)])
                if (everything || ! belongsToSong (type, p->spec().id)) load (*p);
    }
    if (! everything) return; // The tracks belong to the song, like the key.
    load (*bypass);
    for (const auto& list : trackParameters) for (auto* p : list) load (*p);
    for (auto* p : voiceParameters) load (*p);
}

/// Skips modules this version does not know, and any that appear twice.
Routing PluginProcessor::usableRouting (const Session& s) const
{
    static_assert (Session::kLanes == ModulePool::kLanes);
    std::set<int> used;
    const auto known = [&] (const std::vector<juce::String>& ids)
    {
        std::vector<int> order;
        for (const auto& id : ids)
            if (const int slot = pool.find (id.toStdString()); slot >= 0 && pool[slot].info().movable && used.insert (slot).second) order.push_back (slot);
        return order;
    };
    Routing r;
    r.main = known (s.chain);
    for (std::size_t i = 0; i < r.lanes.size(); ++i)
    {
        if (! s.lanes[i].active) continue;
        const int tap = pool.find (s.lanes[i].tap.toStdString());
        r.lanes[i] = { true, known (s.lanes[i].chain), std::find (r.main.begin(), r.main.end(), tap) != r.main.end() ? tap : Routing::kFromInput };
    }
    return r;
}

void PluginProcessor::applySession (const Session& s)
{
    const std::scoped_lock guard (notesLock);
    const Quiet quiet (*this);
    forgetSteps();
    const auto sound = [this]
    {
        std::vector<float> values { bypass->natural() };
        for (const auto* lists : { &slotParameters, &trackParameters }) for (const auto& list : *lists) for (const auto* p : list) values.push_back (p->natural());
        for (const auto* p : voiceParameters) values.push_back (p->natural());
        return values;
    };
    const auto valuesBefore = sound();
    const auto routingBefore = chain.routing();
    applyValues (s.values, true);

    for (std::size_t i = 0; i < amounts.size(); ++i) { amounts[i] = {}; modulePresetNames[i].clear(); }
    for (const auto& a : s.amounts)
        if (const int slot = pool.find (a.slot.toStdString()); slot >= 0 && a.anchor.size() == pool[slot].module().specs().size())
            amounts[static_cast<std::size_t> (slot)] = { a.amount, a.anchor };
    for (const auto& [id, name] : s.modulePresets)
        if (const int slot = pool.find (id.toStdString()); slot >= 0) modulePresetNames[static_cast<std::size_t> (slot)] = name;

    currentPresetId = s.presetId;
    currentPresetName = s.presetName;
    currentPreset.reset();
    profile = s.voice;
    // An older project keeps its older sound. The preset of that name has moved
    // on, so there is nothing to compare it with.
    if (s.knowsLanes) for (const auto& p : presets::factoryChains()) if (p.id == s.presetId) currentPreset = std::make_shared<const ChainPreset> (fitted (p));

    interfaceScale = s.interfaceScale;
    selectedSlot = std::max (0, pool.find (s.selectedSlot.toStdString()));
    advancedView = s.advancedView;
    tracksView = s.tracksView;
    syncView = s.syncView;
    sync.restore (s.sync);
    easy = s.easyMix;
    mainsChosen = s.mainsChosen;
    tracksOffered = tracksOffered || s.tracksOffered; // Undo in the host must not start it again.
    beforeEasyMix.clear();
    amountsBeforeEasyMix.clear();

    restoreHosted (s.hosted);
    applyRouting (usableRouting (s), s.quality, false);
    declinedKey = s.declinedKey;
    // Undo in the host is a change like any other. Opening a project is not.
    if (wasLinked && (sound() != valuesBefore || chain.routing() != routingBefore)) link.voiceChanged();
}

void PluginProcessor::getStateInformation (juce::MemoryBlock& destination)
{
    copyXmlToBinary (*captureSession().toXml(), destination);
}

void PluginProcessor::setStateInformation (const void* data, int size)
{
    if (const auto xml = getXmlFromBinary (data, size))
        if (const auto session = Session::fromXml (*xml))
            applySession (*session); // Anything else is not ours: keep what we have.
}

// ------------------------------------------------------------------- Presets

void PluginProcessor::loadPreset (const ChainPreset& asDesigned)
{
    const Edit edit (*this, asDesigned.name + (asDesigned.role.isEmpty() ? juce::String() : ", " + asDesigned.role));
    const std::scoped_lock guard (notesLock);
    const auto preset = fitted (asDesigned);
    link.voiceChanged();
    applyValues (preset.session.values, false);
    for (std::size_t i = 0; i < amounts.size(); ++i) { amounts[i] = {}; modulePresetNames[i].clear(); }
    currentPresetId = preset.id;
    currentPresetName = preset.name;
    currentPreset = std::make_shared<const ChainPreset> (preset);

    auto next = usableRouting (preset.session);
    if (preset.isFactory)
    {
        // The user's own plugins stay behind the module they were placed after.
        const auto old = chain.routing();
        const auto& before = old.main;
        auto& order = next.main;
        for (std::size_t i = 0; i < before.size(); ++i)
        {
            if (! isHosted (before[i])) continue;
            auto place = order.begin();
            for (std::size_t j = i; j-- > 0;)
                if (const auto at = std::find (order.begin(), order.end(), before[j]); at != order.end()) { place = at + 1; break; }
            order.insert (place, before[i]);
        }
        for (std::size_t l = 0; l < old.lanes.size(); ++l)
            for (const int slot : old.lanes[l].modules)
            {
                if (! isHosted (slot)) continue;
                auto& lane = next.lanes[l];
                if (! lane.active && std::find (order.begin(), order.end(), old.lanes[l].tap) != order.end()) lane.tap = old.lanes[l].tap;
                lane.active = true;
                lane.modules.push_back (slot);
            }
    }
    else restoreHosted (preset.session.hosted);
    applyRouting (std::move (next), chain.quality(), true);
}

void PluginProcessor::loadModulePreset (int slot, const ModulePreset& preset)
{
    const Edit edit (*this, juce::String (pool[slot].info().name) + ": " + preset.name);
    const std::scoped_lock guard (notesLock);
    link.voiceChanged();
    for (auto* p : slotParameters[static_cast<std::size_t> (slot)])
    {
        if (belongsToSong (pool[slot].info().type, p->spec().id)) continue;
        const juce::String id (p->spec().id);
        const auto found = std::find_if (preset.values.begin(), preset.values.end(), [&] (const auto& v) { return v.id == id; });
        p->setNatural (found != preset.values.end() ? found->value : p->spec().def);
    }
    amounts[static_cast<std::size_t> (slot)] = {};
    modulePresetNames[static_cast<std::size_t> (slot)] = preset.name;
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

ModulePreset PluginProcessor::captureModule (int slot, const juce::String& name) const
{
    ModulePreset preset { name, {}, false };
    for (const auto* p : slotParameters[static_cast<std::size_t> (slot)])
        if (p->spec().id != "on" && ! belongsToSong (pool[slot].info().type, p->spec().id)) preset.values.push_back ({ juce::String (p->spec().id), p->natural() });
    return preset;
}

juce::String PluginProcessor::presetId() const                { const std::scoped_lock guard (notesLock); return currentPresetId; }
juce::String PluginProcessor::presetName() const              { const std::scoped_lock guard (notesLock); return currentPresetName; }
juce::String PluginProcessor::modulePresetName (int slot) const { const std::scoped_lock guard (notesLock); return modulePresetNames[static_cast<std::size_t> (slot)]; }

bool PluginProcessor::isPresetEdited() const
{
    const std::scoped_lock guard (notesLock);
    if (! currentPreset) return false;

    // The user's own plugins do not count, nor does a lane that holds nothing else.
    const auto design = usableRouting (currentPreset->session);
    auto now = chain.routing();
    if (currentPreset->isFactory)
    {
        for (int slot = 0; slot < pool.size(); ++slot) if (isHosted (slot) && now.laneOf (slot) != -2) now = now.without (slot);
        const auto actual = chain.routing();
        for (std::size_t l = 0; l < now.lanes.size(); ++l)
            if (! design.lanes[l].active && now.lanes[l].modules.empty() && ! actual.lanes[l].modules.empty()) now.lanes[l] = {};
    }
    if (now != design) return true;

    std::map<juce::String, float> stored;
    for (const auto& v : currentPreset->session.values) stored[v.id] = v.value;
    for (int slot = 0; slot < pool.size(); ++slot)
    {
        const bool isLane = pool[slot].info().type == ModuleType::lane && design.lanes[static_cast<std::size_t> (slot - pool.laneIndex (0))].active;
        if (isHosted (slot) || ! (isLane || design.laneOf (slot) != -2)) continue;
        std::vector<float> designed;
        for (const auto* p : slotParameters[static_cast<std::size_t> (slot)])
        {
            const auto found = stored.find (p->getParameterID());
            designed.push_back (p->spec().clamp (found != stored.end() ? found->second : p->spec().def));
        }
        if (! holds (slot, scaled (slot, designed, amountLocked (slot)))) return true;
    }
    return false;
}

bool PluginProcessor::isModulePresetEdited (int slot) const
{
    const std::scoped_lock guard (notesLock);
    const auto& name = modulePresetNames[static_cast<std::size_t> (slot)];
    const auto type = pool[slot].info().type;
    const auto differs = [&] (const ModulePreset& preset)
    {
        std::vector<float> designed;
        for (const auto* p : slotParameters[static_cast<std::size_t> (slot)])
        {
            const juce::String id (p->spec().id);
            const auto found = std::find_if (preset.values.begin(), preset.values.end(), [&] (const auto& v) { return v.id == id; });
            designed.push_back (p->spec().clamp (found != preset.values.end() ? found->value : p->spec().def));
        }
        return ! holds (slot, scaled (slot, designed, amountLocked (slot)));
    };
    for (const auto& p : presets::factoryModules (type)) if (p.name == name) return differs (p);
    return false;
}

// ------------------------------------------------------------------- Amounts

namespace
{
    /// The settings that decide how much a module does. All are neutral at zero.
    bool scalesWithAmount (ModuleType type, const std::string& id) noexcept
    {
        switch (type)
        {
            case ModuleType::cleanup: return id == "range" || id == "breath";
            case ModuleType::eq:      return id.ends_with (".gain") || id.ends_with (".dyn_range");
            case ModuleType::fet:     return id == "threshold" || id == "drive" || id == "makeup";
            case ModuleType::deEsser: return id == "range";
            case ModuleType::reverb:  return id == "mix";
            case ModuleType::smooth:    return id == "threshold" || id == "makeup";
            case ModuleType::saturator: return id == "drive";
            case ModuleType::air:       return id == "amount";
            case ModuleType::delay:
            case ModuleType::doubler:   return id == "mix";
            case ModuleType::tune:    return id == "mix" || id == "speed" || id == "flex" || id == "humanize";
            case ModuleType::input:
            case ModuleType::output:
            case ModuleType::lane:
            case ModuleType::hosted:  break;
        }
        return false;
    }

    /// Below 100 % less of the tuned voice is heard. Above it the tuning gets
    /// harder, and at 150 % it is as hard as it can be.
    float tuneFactor (const std::string& id, float by) noexcept
    {
        return id == "mix" ? std::min (1.0f, by) : juce::jlimit (0.0f, 1.0f, 3.0f - 2.0f * by);
    }
}

bool PluginProcessor::hasAmount (ModuleType type) noexcept
{
    return type != ModuleType::input && type != ModuleType::output && type != ModuleType::hosted && type != ModuleType::lane;
}

std::vector<float> PluginProcessor::moduleValues (int slot) const
{
    std::vector<float> values;
    for (const auto* p : slotParameters[static_cast<std::size_t> (slot)]) values.push_back (p->natural());
    return values;
}

std::vector<float> PluginProcessor::scaled (int slot, const std::vector<float>& anchor, float by) const
{
    auto values = anchor;
    const auto& info = pool[slot].info();
    const auto specs = pool[slot].module().specs();
    for (std::size_t i = 0; i < values.size(); ++i)
        if (scalesWithAmount (info.type, specs[i].id)) 
            values[i] = specs[i].clamp (anchor[i] * (info.type == ModuleType::tune ? tuneFactor (specs[i].id, by) : by));
    return values;
}

/// Whether the module still has these settings. Switching it off, or muting and
/// soloing a lane, does not count. Neither does the key of the song.
bool PluginProcessor::holds (int slot, const std::vector<float>& values) const
{
    const auto now = moduleValues (slot);
    if (now.size() != values.size()) return false;
    const auto type = pool[slot].info().type;
    const auto isSwitch = [type] (int i) { return type == ModuleType::lane ? i == LaneStrip::mute || i == LaneStrip::solo : i == Slot::kSwitchParam; };
    for (std::size_t i = 0; i < now.size(); ++i)
        if (! isSwitch (static_cast<int> (i)) && ! belongsToSong (type, pool[slot].module().specs()[i].id) && std::abs (now[i] - values[i]) > 1.0e-3f * std::max (1.0f, std::abs (values[i]))) return false;
    return true;
}

/// A module that was edited since it was turned up or down is at 100 % again:
/// what is there now is the new design.
float PluginProcessor::amountLocked (int slot) const
{
    const auto& a = amounts[static_cast<std::size_t> (slot)];
    return ! a.anchor.empty() && holds (slot, scaled (slot, a.anchor, a.amount)) ? a.amount : 1.0f;
}

float PluginProcessor::amount (int slot) const
{
    const std::scoped_lock guard (notesLock);
    return amountLocked (slot);
}

void PluginProcessor::setAmount (int slot, float newAmount)
{
    const std::scoped_lock guard (notesLock);
    auto& a = amounts[static_cast<std::size_t> (slot)];
    if (a.anchor.empty() || ! holds (slot, scaled (slot, a.anchor, a.amount))) a.anchor = moduleValues (slot);
    a.amount = juce::jlimit (0.0f, 1.5f, newAmount);

    const auto values = scaled (slot, a.anchor, a.amount);
    const auto& list = slotParameters[static_cast<std::size_t> (slot)];
    for (std::size_t i = 0; i < list.size(); ++i)
        if (scalesWithAmount (pool[slot].info().type, list[i]->spec().id)) list[i]->setNatural (values[i]);
}

void PluginProcessor::amountGesture (int slot, bool begin)
{
    for (auto* p : slotParameters[static_cast<std::size_t> (slot)])
        if (scalesWithAmount (pool[slot].info().type, p->spec().id))
        {
            if (begin) p->beginChangeGesture(); else p->endChangeGesture();
        }
}

// ------------------------------------------------------ Tracks of the song

bool PluginProcessor::isMain (int track) const
{
    return ! isBeat (track) && juce::roundToInt (trackParameter (track, TrackStrip::role).natural()) == static_cast<int> (Role::lead) && trackParameter (track, TrackStrip::style).natural() >= 0.5f;
}

namespace
{
    /// Writes only real changes: the host makes an undo step of every one.
    void change (SlotParameter& p, float value)
    {
        if (juce::approximatelyEqual (p.natural(), value)) return;
        p.beginChangeGesture();
        p.setNatural (value);
        p.endChangeGesture();
    }
}

// ----------------------------------------------- BG Master Lab in the same song

void PluginProcessor::syncWithMaster()
{
    check.update();
    if (keyOfBeat.takeNews()) useKey (*keyOfBeat.key());
    const Quiet quiet (*this); // What comes from outside is not the user's step here.
    link.setSong (reaper.song());
    sync.setSong (reaper.song());
    sync.update();
    allInOne.update();
    if (isLinked()) wasLinked = true;
    auto& gain = parameter (pool.outputIndex(), OutputStage::gain);
    if (const float by = link.takeNudge(); by != 0.0f) change (gain, gain.spec().clamp (gain.natural() + by));
    link.publishGain (gain.natural());
}

std::optional<SongKey> PluginProcessor::offeredKey() const
{
    const auto key = songKey();
    if (! key || key->index() == declinedKey) return {};
    const int slot = pool.find ("tune.1"), note = juce::roundToInt (parameter (slot, Tune::key).natural()), scale = juce::roundToInt (parameter (slot, Tune::scale).natural());

    // A finer scale on the same key note was chosen on purpose, and a relative key has the same notes.
    constexpr int kMajor = 1, kMinor = 2;
    const bool fits = scale != 0 && Tune::isAllowed (key->minor ? 3 : 4, 0, scale);
    bool sameNotes = true;
    for (int n = 0; n < 12; ++n) sameNotes = sameNotes && Tune::isAllowed (n, note, scale) == Tune::isAllowed (n, key->note, key->minor ? kMinor : kMajor);
    return sameNotes || (note == key->note && fits) ? std::nullopt : key;
}

void PluginProcessor::useKey (SongKey key)
{
    const Edit edit (*this, "Key");
    const int slot = pool.find ("tune.1");
    change (parameter (slot, Tune::key), static_cast<float> (key.note));
    change (parameter (slot, Tune::scale), key.minor ? 2.0f : 1.0f);
}

void PluginProcessor::declineKey (SongKey key)
{
    { const std::scoped_lock guard (notesLock); declinedKey = key.index(); }
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

// ------------------------------------------------------ Tracks of the song

void PluginProcessor::setRole (int track, Role role) { change (trackParameter (track, TrackStrip::role), static_cast<float> (role)); }

void PluginProcessor::setBeat (int track, bool beat)
{
    change (trackParameter (track, TrackStrip::beat), beat ? 1.0f : 0.0f);
}

void PluginProcessor::setMain (int track, bool main)
{
    const Edit edit (*this, "Main voice");
    if (main) setBeat (track, false);
    const std::scoped_lock guard (notesLock);
    mainsChosen = true;
    const bool leads = juce::roundToInt (trackParameter (track, TrackStrip::role).natural()) == static_cast<int> (Role::lead);
    if (main != leads) setRole (track, main ? Role::lead : Role::dub);
    change (trackParameter (track, TrackStrip::style), main ? 1.0f : 0.0f);
}

bool PluginProcessor::useTracks (const std::vector<juce::String>& ids, const std::vector<juce::String>& mains, const std::vector<juce::String>& beats)
{
    const Quiet quiet (*this); // The wiring of the song is the host's, with an undo of its own.
    // Main voices first, so that they get the first inputs.
    const auto isIn = [] (const std::vector<juce::String>& list, const juce::String& id) { return std::find (list.begin(), list.end(), id) != list.end(); };
    auto order = ids;
    std::stable_partition (order.begin(), order.end(), [&] (const auto& id) { return isIn (mains, id); });
    {
        const std::scoped_lock guard (notesLock);
        tracksOffered = true;
    }
    const bool connected = songTracks->connect (order, [&]
    {
        std::array<bool, kTracks> music {};
        for (const auto& t : songTracks->list())
        {
            if (t.input < 0) continue;
            const bool main = isIn (mains, t.id);
            const auto named = HostTracks::roleFromName (t.name);
            if (! main && named && *named != Role::lead) setRole (t.input, *named); // First, so that setMain leaves it alone.
            setMain (t.input, main);
            music[static_cast<std::size_t> (t.input)] = ! t.own && ! main && isIn (beats, t.id);
        }
        for (int t = 0; t < kTracks; ++t) setBeat (t, music[static_cast<std::size_t> (t)]); // Inputs that are free again too.
    });
    if (connected) link.voiceChanged();
    if (connected) updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    return connected;
}

PluginProcessor::Offer PluginProcessor::offerTracks()
{
    {
        const std::scoped_lock guard (notesLock);
        if (tracksOffered) return Offer::nothing;
    }
    const auto all = songTracks->list();
    if (all.empty() || std::any_of (all.begin(), all.end(), [] (const auto& t) { return ! t.own && t.input >= 0; })) return Offer::nothing;
    const auto s = HostTracks::suggest (all);
    if (s.ids.empty()) return Offer::nothing;
    {
        const std::scoped_lock guard (notesLock);
        tracksOffered = true;
    }
    // A track with a voice of its own may only want its effects, so there it asks.
    const bool ownVoice = std::any_of (all.begin(), all.end(), [] (const auto& t) { return t.own && t.audio; });
    if (! s.sure || ownVoice) return Offer::ask;
    return useTracks (s.ids, s.mains) ? Offer::connected : Offer::ask;
}

// ------------------------------------------------- Plugins before the inputs

void PluginProcessor::watchReductions()
{
    if (! mixer.isListening()) return;
    for (int t = 0; t < kTracks; ++t)
    {
        auto& seen = reductionsSeen[static_cast<std::size_t> (t)];
        const auto now = songTracks->reductions (t);
        if (now.size() != seen.size()) seen.assign (now.size(), {});
        for (std::size_t i = 0; i < now.size(); ++i) if (now[i] >= 0.0f) seen[i].push_back (std::min (40.0f, now[i]));
    }
}

void PluginProcessor::readChain (int track)
{
    const auto n = static_cast<std::size_t> (track);
    auto plugins = songTracks->chain (track);
    const auto& seen = reductionsSeen[n];
    for (std::size_t i = 0; i < plugins.size() && seen.size() == plugins.size(); ++i)
    {
        // The loud words. A plugin that always says zero may only not know better,
        // so then its controls decide, except for REAPER's own, which do know.
        auto values = seen[i];
        if (values.size() < 10) continue;
        const auto at = values.begin() + static_cast<std::ptrdiff_t> (0.9 * static_cast<double> (values.size() - 1));
        std::nth_element (values.begin(), at, values.end());
        if (*at >= 0.1f || plugins[i].name.find ("Cockos") != std::string::npos) plugins[i].reduction = *at;
    }
    chains[n] = chainreader::read (plugins);
}

float PluginProcessor::stillNeeded (int slot) const
{
    const auto type = pool[slot].info().type;
    float done = 1.0f;
    bool any = false;
    for (int t = 0; t < kTracks; ++t) // The style is shared, so the voice that needs it most decides.
    {
        if (! isMain (t) || ! isTrackConnected (t) || ! (t == 0 || wasTrackHeard (t) || easy.readings[static_cast<std::size_t> (t)].heard)) continue;
        any = true;
        const auto& w = chainOf (t).work;
        done = std::min (done, type == ModuleType::fet || type == ModuleType::smooth ? 0.7f * w.comp : type == ModuleType::deEsser ? w.deEss
                             : type == ModuleType::tune ? (w.tune ? 1.0f : 0.0f) : type == ModuleType::saturator ? w.drive : type == ModuleType::reverb ? w.reverb
                             : type == ModuleType::delay ? w.delay : type == ModuleType::doubler ? w.width : 0.0f);
    }
    return any && easy.chains ? 1.0f - done : 1.0f;
}

// ---------------------------------------------------------------- Easy Mix

PluginProcessor::EasyMix PluginProcessor::easyMix() const { const std::scoped_lock guard (notesLock); return easy; }

void PluginProcessor::setEasyMix (const EasyMix& wanted)
{
    const std::scoped_lock guard (notesLock);
    easy = wanted;
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void PluginProcessor::startEasyListening()
{
    mixer.stopListening();
    for (auto& seen : reductionsSeen) seen.clear();
    mixer.startListening();
}

int PluginProcessor::finishEasyListening()
{
    const Edit edit (*this, "Easy Mix");
    mixer.stopListening();
    const auto heard = mixer.heard();
    const auto readings = easymix::analyse (heard);
    const auto sang = static_cast<int> (std::count_if (readings.begin(), readings.end(), [] (const auto& r) { return r.heard; }));
    if (sang == 0) return 0; // Keep what was known before.

    const std::scoped_lock guard (notesLock);
    easy.readings = readings;
    if (easy.mode == static_cast<int> (EasyMode::automatic))
    {
        std::array<bool, kTracks> mains {};
        for (int t = 0; t < kTracks; ++t) mains[static_cast<std::size_t> (t)] = mainsChosen && isMain (t);
        auto roles = easymix::guessRoles (heard, readings, mains);
        for (const auto& t : songTracks->list()) // A name knows better than a guess.
            if (t.input >= 0)
                if (const auto role = HostTracks::roleFromName (t.name); role && *role != Role::lead && ! mains[static_cast<std::size_t> (t.input)]) roles[static_cast<std::size_t> (t.input)] = *role;
        for (int t = 0; t < kTracks; ++t)
            if (readings[static_cast<std::size_t> (t)].heard) trackParameter (t, TrackStrip::role).setNatural (static_cast<float> (roles[static_cast<std::size_t> (t)]));
    }
    return sang;
}

namespace
{
    /// Two seconds of a voice made of harmonics, with loud and quiet words and
    /// pauses. Shows how much louder or quieter a set of effects makes singing.
    struct TestVoice
    {
        static constexpr double rate = 48000.0;
        static constexpr int length = 96256; ///< A whole number of kMaxSegment.
        std::vector<float> samples = std::vector<float> (length);

        explicit TestVoice (float loudWordsDb)
        {
            constexpr float words[] { 0.7f, 1.0f, 0.5f, 0.85f };
            constexpr double period = 0.4, sung = 0.3;
            float loudest = 0.0f;
            for (int i = 0; i < length; ++i)
            {
                const double t = i / rate, within = std::fmod (t, period);
                if (within > sung) continue;
                double x = 0.0;
                for (int h = 1; h <= 24; ++h) x += std::sin (2.0 * std::numbers::pi * 165.0 * h * t) / std::pow (h, 1.2);
                samples[(std::size_t) i] = (float) (x * std::sin (std::numbers::pi * within / sung)) * words[(int) (t / period) % 4];
                loudest = std::max (loudest, std::abs (samples[(std::size_t) i]));
            }
            for (auto& x : samples) x *= dbToGain (loudWordsDb) / loudest;
        }

        /// Weighted like the ear, once the effects have settled.
        static float loudness (const std::vector<float>& x)
        {
            SvfState a, b;
            const auto low  = SvfCoeffs::from (design::highPass (2.0 * std::numbers::pi * 80.0 / rate, 0.707));
            const auto high = SvfCoeffs::from (design::highShelf (2.0 * std::numbers::pi * 1700.0 / rate, 0.707, 4.0));
            double sum = 1.0e-12;
            for (std::size_t i = 0; i < x.size(); ++i) { const double y = b.process (a.process (x[i], low), high); if (i > x.size() / 5) sum += y * y; }
            return 10.0f * (float) std::log10 (sum);
        }
    };
}

/// Plays the test voice through a private copy of the chain. The styles make up
/// for their own compression, and tracks beside the chain have to keep up.
float PluginProcessor::styleGainDb (float loudWordsDb) const
{
    ModulePool copy;
    for (int i = 0; i < pool.size(); ++i)
        for (std::size_t p = 0; p < pool[i].module().specs().size(); ++p) copy[i].module().set (static_cast<int> (p), pool[i].module().get (static_cast<int> (p)));
    copy[copy.inputIndex()].module().set (InputStage::trim, 0.0f);
    copy[copy.outputIndex()].module().set (OutputStage::gain, 0.0f); // Applies to all tracks alike.
    copy[copy.outputIndex()].module().set (OutputStage::ceiling, 0.0f);

    Engine test (copy);
    test.submit (Plan::compile (copy, chain.routing(), Quality::live));
    test.prepare (TestVoice::rate);
    TestVoice voice (loudWordsDb);
    const float before = TestVoice::loudness (voice.samples);
    float* channels[] { voice.samples.data() };
    test.process (channels, 1, TestVoice::length);
    return juce::jlimit (-12.0f, 18.0f, TestVoice::loudness (voice.samples) - before);
}

/// The same for the effects of single tracks, so that a thin or squeezed voice
/// still lands where the balance wants it.
void PluginProcessor::levelTrackFx (easymix::Result& result, float loudWordsDb) const
{
    const TestVoice voice (loudWordsDb);
    const float before = TestVoice::loudness (voice.samples);
    TrackMixer test;
    for (int i = 0; i < GlobalFx::numParams; ++i) test.global().set (i, mixer.global().get (i));
    for (const auto p : { GlobalFx::reverb, GlobalFx::delay, GlobalFx::width }) test.global().set (p, -60.0f);
    test.prepare (TestVoice::rate);
    auto& strip = test.strip (1);
    std::vector<float> after (voice.samples.size());
    for (auto& t : result.tracks)
    {
        if (! t || t->style) continue;
        using P = TrackStrip;
        for (const auto& [p, v] : std::initializer_list<std::pair<P::Param, float>> { { P::lowCut, t->lowCut }, { P::body, t->body }, { P::presence, t->presence }, { P::air, t->air }, { P::comp, t->comp }, { P::deEss, t->deEss }, { P::drive, t->drive } })
            strip.set (p, strip.specs()[p].clamp (v));
        test.restart();
        for (int at = 0; at < TestVoice::length; at += kMaxSegment)
        {
            TrackMixer::Inputs in {};
            in[1] = { voice.samples.data() + at, voice.samples.data() + at };
            test.process (in, 1, kMaxSegment, false);
            std::copy_n (test.beside()[0], kMaxSegment, after.begin() + at);
        }
        t->level = juce::jlimit (-40.0f, 24.0f, t->level - juce::jlimit (-12.0f, 12.0f, TestVoice::loudness (after) - before));
    }
}

void PluginProcessor::applyEasyMix()
{
    const Edit edit (*this, "Easy Mix");
    const std::scoped_lock guard (notesLock);
    const auto routing = chain.routing();
    std::vector<int> spaces;
    for (int slot = 0; slot < pool.size(); ++slot)
        if (routing.laneOf (slot) != -2 && ! isHosted (slot) && pool[slot].module().addsToVoice()) spaces.push_back (slot);
    std::vector<int> doubles; // Modules of the style that the main voices' own plugins may make needless.
    for (const int slot : routing.main)
        if (const auto type = pool[slot].info().type; ! isHosted (slot) && (type == ModuleType::fet || type == ModuleType::smooth || type == ModuleType::deEsser || type == ModuleType::tune || type == ModuleType::saturator)) doubles.push_back (slot);
    for (int t = 0; t < kTracks; ++t) readChain (t);
    auto& trim = parameter (pool.inputIndex(), InputStage::trim);

    if (beforeEasyMix.empty())
    {
        for (const auto& list : trackParameters) for (const auto* p : list) beforeEasyMix.push_back ({ p->getParameterID(), p->natural() });
        beforeEasyMix.push_back ({ trim.getParameterID(), trim.natural() });
        amountsBeforeEasyMix.clear();
        for (const int slot : spaces) amountsBeforeEasyMix.emplace_back (slot, amountLocked (slot));
        for (const int slot : doubles) amountsBeforeEasyMix.emplace_back (slot, amountLocked (slot));
    }

    easymix::Situation now;
    now.readings = easy.readings;
    for (int t = 0; t < kTracks; ++t)
    {
        const auto n = static_cast<std::size_t> (t);
        now.roles[n] = static_cast<Role> (juce::roundToInt (trackParameter (t, TrackStrip::role).natural()));
        if (easy.chains) now.before[n] = chains[n].work;
        now.inUse[n] = isTrackConnected (t) && ! isBeat (t) && (now.readings[n].heard || wasTrackHeard (t) || t == 0);
    }
    now.styleHasSpace = std::any_of (spaces.begin(), spaces.end(), [this] (int slot) { return pool[slot].info().type == ModuleType::reverb && pool[slot].isOn(); });
    const float loudWords = easy.inputs[easymix::workingLevel];
    for (const int slot : spaces) setAmount (slot, easymix::solve (easy.inputs, now).chainSpace * stillNeeded (slot)); // First, because it is part of what is measured.
    for (const int slot : doubles)
    {
        const auto old = std::find_if (amountsBeforeEasyMix.begin(), amountsBeforeEasyMix.end(), [slot] (const auto& a) { return a.first == slot; });
        const float need = stillNeeded (slot), is = amountLocked (slot), wanted = std::min (old != amountsBeforeEasyMix.end() ? old->second : is, need);
        if (std::abs (wanted - is) > 0.01f && (need < 1.0f || is < 1.0f)) setAmount (slot, wanted);
    }
    now.styleGainDb = styleGainDb (loudWords);

    auto result = easymix::solve (easy.inputs, now);
    levelTrackFx (result, loudWords);
    bool heardAny = false;
    for (int t = 0; t < kTracks; ++t)
    {
        const auto& wanted = result.tracks[static_cast<std::size_t> (t)];
        if (! wanted) continue;
        const auto set = [&] (TrackStrip::Param p, float v)
        {
            auto& q = trackParameter (t, p);
            if (q.spec().clamp (v) == q.natural()) return;
            q.beginChangeGesture();
            q.setNatural (v);
            q.endChangeGesture();
        };
        using P = TrackStrip;
        if (wanted->input) { set (P::input, *wanted->input); heardAny = true; }
        set (P::pan, wanted->pan);           set (P::lowCut, wanted->lowCut);
        set (P::body, wanted->body);         set (P::presence, wanted->presence);
        set (P::air, wanted->air);           set (P::comp, wanted->comp);
        set (P::deEss, wanted->deEss);       set (P::drive, wanted->drive);
        set (P::reverb, wanted->reverb);     set (P::delay, wanted->delay);
        set (P::width, wanted->width);       set (P::level, wanted->level);
        set (P::style, wanted->style ? 1.0f : 0.0f);
    }
    if (heardAny) trim.setNatural (0.0f); // The input volumes do its work now.
    link.voiceChanged();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void PluginProcessor::undoEasyMix()
{
    const Edit edit (*this, "Undo Easy Mix");
    const std::scoped_lock guard (notesLock);
    for (const auto& v : beforeEasyMix) if (auto* const p = findParameter (v.id)) p->setNatural (v.value);
    for (const auto& [slot, amount] : amountsBeforeEasyMix) if (chain.routing().laneOf (slot) != -2) setAmount (slot, amount);
    beforeEasyMix.clear();
    amountsBeforeEasyMix.clear();
    link.voiceChanged();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

// ----------------------------------------------------------- Parallel lanes

bool PluginProcessor::canAddLane (const LaneTemplate& t) const
{
    const auto now = chain.routing();
    return std::any_of (now.lanes.begin(), now.lanes.end(), [] (const auto& l) { return ! l.active; })
        && std::all_of (t.chain.begin(), t.chain.end(), [&] (const auto& id) { return now.laneOf (pool.find (id.toStdString())) == -2; });
}

int PluginProcessor::addLane (const LaneTemplate& t)
{
    if (! canAddLane (t)) return -1;
    const Edit edit (*this, "New lane");
    const std::scoped_lock guard (notesLock);
    auto next = chain.routing();
    const auto lane = static_cast<int> (std::find_if (next.lanes.begin(), next.lanes.end(), [] (const auto& l) { return ! l.active; }) - next.lanes.begin());

    const auto fill = [&] (int slot, const juce::String& id)
    {
        for (auto* p : slotParameters[static_cast<std::size_t> (slot)])
        {
            const auto wanted = std::find_if (t.values.begin(), t.values.end(), [&] (const auto& v) { return v.id == id + "." + juce::String (p->spec().id); });
            p->setNatural (wanted != t.values.end() ? wanted->value : p->spec().def);
        }
        amounts[static_cast<std::size_t> (slot)] = {};
        modulePresetNames[static_cast<std::size_t> (slot)].clear();
    };
    auto& l = next.lanes[static_cast<std::size_t> (lane)];
    l = { true, {}, Routing::kFromInput };
    for (const auto& id : t.chain)
    {
        l.modules.push_back (pool.find (id.toStdString()));
        fill (l.modules.back(), id);
    }
    fill (pool.laneIndex (lane), "lane");

    // From the finished voice, but not from the space around it.
    for (const int slot : next.main) if (! pool[slot].module().addsToVoice()) l.tap = slot;
    applyRouting (std::move (next), chain.quality(), true);
    return lane;
}

void PluginProcessor::removeLane (int lane)
{
    const Edit edit (*this, "Remove lane");
    auto next = chain.routing();
    const auto modules = next.on (lane);
    next.lanes[static_cast<std::size_t> (lane)] = {};
    applyRouting (std::move (next), chain.quality(), true);
    for (const int slot : modules) if (isHosted (slot)) clearHosted (slot);
}

juce::String PluginProcessor::laneName (int lane) const
{
    const auto now = chain.routing();
    juce::String name;
    for (const int slot : now.on (lane))
        switch (pool[slot].info().type)
        {
            case ModuleType::delay:     return "Echo";
            case ModuleType::reverb:    return "Space";
            case ModuleType::doubler:   return "Width";
            case ModuleType::saturator:
            case ModuleType::fet:
            case ModuleType::smooth:    if (name.isEmpty()) name = "Crush"; break;
            case ModuleType::air:       if (name.isEmpty()) name = "Air"; break;
            default: break;
        }
    return name.isNotEmpty() ? name : "Lane " + juce::String (lane + 1);
}

// ---------------------------------------------------- Other makers' plugins

int PluginProcessor::addHosted (const juce::PluginDescription& description, int afterSlot, juce::String& problem, std::optional<int> wantedLane)
{
    const Edit edit (*this, "Add " + description.name);
    const std::scoped_lock guard (notesLock);
    int slot = -1;
    for (int i = 0; i < pool.size() && slot < 0; ++i)
        if (pool[i].info().type == ModuleType::hosted && ! hostedStates[static_cast<std::size_t> (i)].used) slot = i;
    if (slot < 0)
    {
        problem = "All " + juce::String (ModulePool::kHostedSlots) + " places for your own plugins are taken. Remove one first.";
        return -1;
    }

    auto& state = hostedStates[static_cast<std::size_t> (slot)];
    state = {};
    state.used = true;
    state.description = description;
    bringBack (slot);
    if (state.plugin == nullptr)
    {
        problem = state.problem;
        state = {};
        return -1;
    }
    parameter (slot, Slot::kSwitchParam).setNatural (1.0f);
    const auto now = chain.routing();
    const int lane = std::max (-1, wantedLane.value_or (now.laneOf (afterSlot)));
    const auto& order = now.on (lane);
    const auto after = std::find (order.begin(), order.end(), afterSlot);
    applyRouting (now.with (slot, lane, after == order.end() ? order.size() : static_cast<std::size_t> (after - order.begin()) + 1), chain.quality(), true);
    return slot;
}

void PluginProcessor::removeHosted (int slot)
{
    const Edit edit (*this, "Remove " + hostedName (slot));
    applyRouting (chain.routing().without (slot), chain.quality(), true);
    clearHosted (slot);
}

void PluginProcessor::clearHosted (int slot)
{
    const std::scoped_lock guard (notesLock);
    auto& state = hostedStates[static_cast<std::size_t> (slot)];
    if (! state.used) return;
    state = {};
    chain.setExternal (slot, nullptr);
}

/// Creates the plugin described in the slot's state. Message thread.
void PluginProcessor::bringBack (int slot)
{
    auto& state = hostedStates[static_cast<std::size_t> (slot)];
    state.problem.clear();
    const double rate = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
    auto instance = sharedCatalog->create (state.description, rate, state.problem);
    if (instance == nullptr) return;

    instance->setNonRealtime (isNonRealtime());
    if (state.savedState.getSize() > 0) instance->setStateInformation (state.savedState.getData(), (int) state.savedState.getSize());
    state.plugin = HostedPlugin::wrap (std::move (instance), playHeadRelay, rate);
    chain.setExternal (slot, state.plugin);
    setLatencySamples (chain.latencySamples());
    if (! isTimerRunning()) startTimerHz (4);
}

void PluginProcessor::restoreHosted (const std::vector<Session::Hosted>& saved)
{
    std::vector<int> toLoad;
    for (int i = 0; i < pool.size(); ++i)
    {
        if (pool[i].info().type != ModuleType::hosted) continue;
        const auto wanted = std::find_if (saved.begin(), saved.end(), [&] (const auto& h) { return h.slot == juce::String (pool[i].info().id); });
        juce::PluginDescription description;
        if (wanted == saved.end() || wanted->description == nullptr || ! description.loadFromXml (*wanted->description)) { clearHosted (i); continue; }

        // The same plugin again, as with a host's undo: only its settings change.
        auto& state = hostedStates[static_cast<std::size_t> (i)];
        if (state.plugin != nullptr && state.description.isDuplicateOf (description))
        {
            state.plugin->instance().setStateInformation (wanted->state.getData(), (int) wanted->state.getSize());
            continue;
        }
        clearHosted (i);
        state.used = true;
        state.description = description;
        state.savedState = wanted->state;
        state.problem = "Loading...";
        toLoad.push_back (i);
    }
    if (toLoad.empty()) return;

    // Plugins may only be created on the message thread. Most hosts restore a
    // project there, and then everything is ready before the first block.
    const auto load = [toLoad] (PluginProcessor& p)
    {
        const std::scoped_lock guard (p.notesLock);
        for (const int slot : toLoad)
            if (const auto& state = p.hostedStates[static_cast<std::size_t> (slot)]; state.used && state.plugin == nullptr) p.bringBack (slot);
        p.chainChanges.sendChangeMessage();
    };
    if (juce::MessageManager::existsAndIsCurrentThread()) load (*this);
    else juce::MessageManager::callAsync ([load, weak = juce::WeakReference<PluginProcessor> (this)] { if (weak != nullptr) load (*weak); });
}

std::shared_ptr<HostedPlugin> PluginProcessor::hosted (int slot) const
{
    const std::scoped_lock guard (notesLock);
    return hostedStates[static_cast<std::size_t> (slot)].plugin;
}

juce::String PluginProcessor::hostedName (int slot) const
{
    const std::scoped_lock guard (notesLock);
    const auto& h = hostedStates[static_cast<std::size_t> (slot)];
    return h.used ? h.description.name : juce::String (pool[slot].info().name);
}

juce::String PluginProcessor::hostedProblem (int slot) const
{
    const std::scoped_lock guard (notesLock);
    return hostedStates[static_cast<std::size_t> (slot)].problem;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new ui::Editor (*this); }

} // namespace bgvl

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new bgvl::PluginProcessor(); }
