#include "PluginProcessor.h"

namespace bgvl
{
namespace
{
    constexpr std::size_t kSteps = 100;
    constexpr double kSameMove = 700.0; ///< Milliseconds. A wheel or a key sends many small changes.
}

// Everything that makes the sound of this plugin, except the bypass and the mode.
// A step knows how it was before and after, and going there writes only what
// differs. So automation and everything else that moved meanwhile stays put.

std::vector<SlotParameter*> PluginProcessor::soundParameters() const
{
    std::vector<SlotParameter*> all;
    for (const auto* lists : { &slotParameters, &trackParameters }) for (const auto& list : *lists) all.insert (all.end(), list.begin(), list.end());
    all.insert (all.end(), voiceParameters.begin(), voiceParameters.end());
    return all;
}

PluginProcessor::SoundState PluginProcessor::capture() const
{
    const std::scoped_lock guard (notesLock);
    SoundState s;
    for (const auto* p : soundParameters()) s.values.push_back (p->natural());
    s.routing = chain.routing();
    s.amounts = amounts;
    s.moduleNames = modulePresetNames;
    s.presetId = currentPresetId;
    s.presetName = currentPresetName;
    s.preset = currentPreset;
    s.voice = profile;
    s.side = activeSide;
    for (const auto& h : hostedStates)
    {
        s.hosted.push_back ({ h.plugin, h.description, h.plugin == nullptr ? h.savedState : juce::MemoryBlock(), h.problem, h.used });
    }
    return s;
}

bool PluginProcessor::SoundState::sameAs (const SoundState& o) const
{
    const auto sameHosted = std::equal (hosted.begin(), hosted.end(), o.hosted.begin(), o.hosted.end(), [] (const auto& a, const auto& b) { return a.used == b.used && a.plugin == b.plugin; });
    return values == o.values && routing == o.routing && amounts == o.amounts && moduleNames == o.moduleNames && presetId == o.presetId && presetName == o.presetName
        && preset == o.preset && voice == o.voice && side == o.side && sameHosted;
}

void PluginProcessor::goTo (const SoundState& from, const SoundState& to)
{
    const std::scoped_lock guard (notesLock);
    const Quiet quiet (*this);
    if (from.side != to.side) sides[static_cast<std::size_t> (activeSide)] = std::make_unique<SoundState> (capture());

    std::vector<int> gone;
    for (std::size_t i = 0; i < hostedStates.size(); ++i)
    {
        const auto& a = from.hosted[i];
        const auto& b = to.hosted[i];
        if (a.used == b.used && a.plugin == b.plugin) continue;
        const int slot = static_cast<int> (i);
        if (! b.used) { gone.push_back (slot); continue; }
        hostedStates[i] = b;
        if (b.plugin != nullptr)
        {
            b.plugin->instance().setNonRealtime (isNonRealtime());
            b.plugin->prepare (getSampleRate() > 0.0 ? getSampleRate() : 44100.0);
        }
        chain.setExternal (slot, b.plugin);
        if (! isTimerRunning()) startTimerHz (4);
    }

    const auto all = soundParameters();
    for (std::size_t i = 0; i < all.size(); ++i) if (! juce::exactlyEqual (from.values[i], to.values[i])) all[i]->setNatural (to.values[i]);
    if (! (from.amounts == to.amounts)) amounts = to.amounts;
    if (from.moduleNames != to.moduleNames) modulePresetNames = to.moduleNames;
    if (from.presetId != to.presetId || from.presetName != to.presetName || from.preset != to.preset)
    {
        currentPresetId = to.presetId;
        currentPresetName = to.presetName;
        currentPreset = to.preset;
    }
    if (! (from.voice == to.voice)) profile = to.voice;
    activeSide = to.side;
    if (from.routing != to.routing) applyRouting (to.routing, chain.quality(), true);
    for (const int slot : gone) clearHosted (slot);
    setLatencySamples (chain.latencySamples());
    link.voiceChanged();
    chainChanges.sendChangeMessage();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void PluginProcessor::record (const juce::String& label, SoundState before, SoundState after, bool whole)
{
    const std::scoped_lock guard (notesLock);
    if (! whole && before.sameAs (after)) return;
    steps.resize (stepsDone);
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (! steps.empty() && ! whole && ! steps.back().whole && steps.back().label == label && now - steps.back().time < kSameMove)
    {
        steps.back().after = std::move (after);
        steps.back().time = now;
        return;
    }
    steps.push_back ({ label, std::move (before), std::move (after), now, whole });
    if (steps.size() > kSteps) steps.erase (steps.begin());
    stepsDone = steps.size();
}

PluginProcessor::Edit::Edit (PluginProcessor& p, juce::String name) : processor (p), label (std::move (name))
{
    const std::scoped_lock guard (p.notesLock);
    if (p.quietly == 0 && p.editDepth == 0 && p.gestures.empty()) before = std::make_unique<SoundState> (p.capture());
    else if (! p.gestures.empty()) p.gestureChangedAll = true;
    ++p.editDepth;
}

PluginProcessor::Edit::~Edit()
{
    --processor.editDepth;
    if (before != nullptr) processor.record (label, std::move (*before), processor.capture());
}

void PluginProcessor::audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index)
{
    const std::scoped_lock guard (notesLock);
    beforeGesture[index] = getParameters()[index]->getValue();
    if (index == bypass->getParameterIndex() || (gestures.empty() && (quietly > 0 || editDepth > 0))) return;
    if (gestures.empty())
    {
        gestureStart = std::make_unique<SoundState> (capture());
        gestureLabel = getParameters()[index]->getName (60);
        touched.clear();
        gestureChangedAll = false;
    }
    gestures.insert (index);
    touched.insert (index);
}

void PluginProcessor::audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index)
{
    const std::scoped_lock guard (notesLock);
    if (const auto before = beforeGesture.find (index); before != beforeGesture.end())
    {
        if (! juce::exactlyEqual (before->second, getParameters()[index]->getValue())) link.voiceChanged();
        beforeGesture.erase (before);
    }
    if (gestures.erase (index) == 0 || ! gestures.empty() || gestureStart == nullptr) return;
    auto after = capture();
    if (! gestureChangedAll) // Automation may have moved other controls meanwhile.
    {
        const int skipped = bypass->getParameterIndex();
        for (std::size_t i = 0; i < after.values.size(); ++i)
            if (const int host = static_cast<int> (i) < skipped ? static_cast<int> (i) : static_cast<int> (i) + 1; ! touched.contains (host)) after.values[i] = gestureStart->values[i];
    }
    record (gestureLabel, std::move (*gestureStart), std::move (after));
    gestureStart.reset();
}

bool PluginProcessor::canUndo() const { const std::scoped_lock guard (notesLock); return stepsDone > 0 && ! allInOne.isBusy(); }
bool PluginProcessor::canRedo() const { const std::scoped_lock guard (notesLock); return stepsDone < steps.size() && ! allInOne.isBusy(); }
juce::String PluginProcessor::undoLabel() const { const std::scoped_lock guard (notesLock); return stepsDone > 0 ? steps[stepsDone - 1].label : juce::String(); }
juce::String PluginProcessor::redoLabel() const { const std::scoped_lock guard (notesLock); return stepsDone < steps.size() ? steps[stepsDone].label : juce::String(); }

void PluginProcessor::undo()
{
    const std::scoped_lock guard (notesLock);
    if (! canUndo() || ! gestures.empty()) return;
    auto& step = steps[stepsDone - 1];
    if (step.whole && allInOne.canUndo())
    {
        // It also moved timing, other plugins and tracks of the song, so it cannot be redone from here.
        const Quiet quiet (*this);
        allInOne.undo();
        steps.resize (--stepsDone);
        return;
    }
    goTo (step.after, step.before);
    if (step.whole) steps.resize (--stepsDone); else --stepsDone;
}

void PluginProcessor::redo()
{
    const std::scoped_lock guard (notesLock);
    if (! canRedo() || ! gestures.empty()) return;
    const auto step = steps[stepsDone++];
    goTo (step.before, step.after);
}

void PluginProcessor::undoMixAll()
{
    const std::scoped_lock guard (notesLock);
    if (stepsDone > 0 && steps[stepsDone - 1].whole) { undo(); return; }
    const Edit edit (*this, "Undo mix");
    allInOne.undo();
}

void PluginProcessor::wholeSongMixed (const SoundState& before) { record ("Mix it all", before, capture(), true); }

void PluginProcessor::forgetSteps()
{
    const std::scoped_lock guard (notesLock);
    steps.clear();
    stepsDone = 0;
    gestures.clear();
    gestureStart.reset();
    for (auto& s : sides) s.reset();
    activeSide = 0;
}

void PluginProcessor::switchSide()
{
    const std::scoped_lock guard (notesLock);
    if (allInOne.isBusy() || ! gestures.empty()) return;
    const Edit edit (*this, activeSide == 0 ? "Switch to B" : "Switch to A");
    const auto now = capture();
    const auto& other = sides[static_cast<std::size_t> (1 - activeSide)];
    auto target = other != nullptr ? *other : now; // The first time B starts as a copy of A.
    target.side = 1 - activeSide;
    goTo (now, target);
}

void PluginProcessor::copySide() { const std::scoped_lock guard (notesLock); sides[static_cast<std::size_t> (1 - activeSide)] = std::make_unique<SoundState> (capture()); }

// ------------------------------------------------- What belongs to the voice

VoiceProfile PluginProcessor::voiceProfile() const { const std::scoped_lock guard (notesLock); return profile; }

ChainPreset PluginProcessor::fitted (ChainPreset preset) const
{
    if (! preset.isFactory) return preset;
    const auto put = [&] (ModuleType type, int index, const std::optional<float>& value)
    {
        if (! value) return;
        for (int i = 0; i < pool.size(); ++i)
        {
            if (pool[i].info().type != type) continue;
            const auto id = parameter (i, index).getParameterID();
            auto& values = preset.session.values;
            if (const auto at = std::find_if (values.begin(), values.end(), [&] (const auto& v) { return v.id == id; }); at != values.end()) at->value = *value;
            else values.push_back ({ id, *value });
        }
    };
    put (ModuleType::deEsser, DeEsser::freq, profile.essFreq);
    put (ModuleType::cleanup, Cleanup::threshold, profile.gate);
    return preset;
}

void PluginProcessor::setVoiceProfile (const VoiceProfile& wanted, const std::vector<std::pair<int, float>>& before)
{
    const std::scoped_lock guard (notesLock);
    const auto old = profile;
    profile = wanted;
    const ChainPreset* design = nullptr;
    if (currentPreset != nullptr && currentPreset->isFactory)
        for (const auto& p : presets::factoryChains()) if (p.id == currentPresetId) design = &p;
    if (design != nullptr) currentPreset = std::make_shared<const ChainPreset> (fitted (*design));

    const auto adapt = [&] (ModuleType type, int index, const std::optional<float>& was, const std::optional<float>& now)
    {
        if (was == now) return;
        for (int i = 0; i < pool.size(); ++i)
        {
            if (pool[i].info().type != type) continue;
            auto& p = parameter (i, index);
            float value = p.spec().def;
            if (now) value = *now;
            else if (design != nullptr)
            {
                for (const auto& v : design->session.values) if (v.id == p.getParameterID()) value = v.value;
            }
            else if (const auto at = std::find_if (before.begin(), before.end(), [i] (const auto& b) { return b.first == i; }); at != before.end()) value = at->second;
            else value = p.natural();

            // The module keeps its place between 0 and 150 %.
            auto& a = amounts[static_cast<std::size_t> (i)];
            if (! a.anchor.empty() && holds (i, scaled (i, a.anchor, a.amount))) a.anchor[static_cast<std::size_t> (index)] = p.spec().clamp (value);
            p.setNatural (value);
        }
    };
    adapt (ModuleType::deEsser, DeEsser::freq, old.essFreq, wanted.essFreq);
    adapt (ModuleType::cleanup, Cleanup::threshold, old.gate, wanted.gate);
    link.voiceChanged();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

} // namespace bgvl
