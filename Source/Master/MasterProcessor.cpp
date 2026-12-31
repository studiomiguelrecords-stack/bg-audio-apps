#include "MasterProcessor.h"

#include "KeyFinder.h"
#include "MasterEditor.h"
#include "Match.h"
#include "SongFile.h"

#include <charconv>

namespace bgvl::master
{
namespace
{
    constexpr auto kRoot = "BGMASTERLAB";
    constexpr int kSchema = 1;
    constexpr double kLongestSeconds = 20.0 * 60.0;
    constexpr double kSettleSeconds = 0.35; ///< After the last change, before the song is measured again.

    /// Reads back as exactly the same float, in any locale.
    juce::String exactText (float v)
    {
        char buffer[32];
        const auto result = std::to_chars (buffer, buffer + sizeof buffer, v);
        return juce::String (buffer, (std::size_t) (result.ptr - buffer));
    }

    std::optional<float> exactValue (const juce::String& text)
    {
        const auto s = text.toStdString();
        float v = 0.0f;
        const auto result = std::from_chars (s.data(), s.data() + s.size(), v);
        return result.ec == std::errc() && std::isfinite (v) ? std::optional (v) : std::nullopt;
    }

    double now() { return 0.001 * juce::Time::getMillisecondCounterHiRes(); }

    struct Named { const char* id; float Report::* value; };
    constexpr Named reportFields[] = { { "input", &Report::inputLoudness }, { "inputpeak", &Report::inputPeak }, { "loudness", &Report::loudness }, { "peak", &Report::truePeak }, { "range", &Report::range },
                                       { "short", &Report::highestShortTerm }, { "reduction", &Report::highestReduction }, { "lost", &Report::lost } };
}

MasterProcessor::MasterProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo()).withOutput ("Output", juce::AudioChannelSet::stereo())),
      destination (destinations().front().id), style (styles().front().id)
{
    for (int s = 0; s < numStages; ++s)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> (Chain::id (s), Chain::name (s), " | ");
        auto& list = stageParameters.emplace_back();
        const auto specs = processing[s].specs();
        for (int p = 0; p < (int) specs.size(); ++p)
        {
            const auto& spec = specs[(std::size_t) p];
            auto parameter = std::make_unique<SlotParameter> (processing[s].raw (p), spec, juce::String (Chain::id (s)) + "." + spec.id, juce::String (Chain::name (s)) + " " + spec.name);
            parameter->addListener (this);
            list.push_back (parameter.get());
            group->addChild (std::move (parameter));
        }
        addParameterGroup (std::move (group));
    }
    addParameter (bypass = new SlotParameter (processing.bypass, ParamSpec::toggle ("bypass", "Bypass", false), "bypass", "Bypass"));
    applyValues (withStyle (processing.values(), styles().front(), 1.0f));
    processing.prepare (44100.0);
    setLatencySamples (processing.latencySamples());
    linkTimer.startTimerHz (10);
}

MasterProcessor::~MasterProcessor()
{
    linkTimer.stopTimer();
    stopTimer();
    stopWork();
    for (auto& list : stageParameters) for (auto* p : list) p->removeListener (this);
}

// ------------------------------------------------------------------ The host

void MasterProcessor::prepareToPlay (double sampleRate, int)
{
    processing.prepare (sampleRate);
    setLatencySamples (processing.latencySamples());
    for (auto& r : resamplers) r.reset();
}

bool MasterProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() && (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono());
}

void MasterProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const int samples = buffer.getNumSamples(), inputs = std::min (getMainBusNumInputChannels(), buffer.getNumChannels());
    if (samples == 0) return;
    for (int ch = inputs; ch < buffer.getNumChannels(); ++ch)
        if (inputs > 0) buffer.copyFrom (ch, 0, buffer, 0, 0, samples); else buffer.clear (ch, 0, samples);

    if (playing || remembering)
        if (const juce::SpinLock::ScopedTryLockType lock (playLock); lock.isLocked())
        {
            if (remembering) remember (buffer, samples);
            if (playing) fillFromSong (buffer);
        }
    processing.process (buffer.getArrayOfWritePointers(), std::min (buffer.getNumChannels(), kMaxChannels), samples);
}

void MasterProcessor::fillFromSong (juce::AudioBuffer<float>& buffer) noexcept
{
    const int samples = buffer.getNumSamples();
    buffer.clear();
    if (playSong == nullptr) { playing = false; return; }
    const auto length = (std::int64_t) playSong->length();
    const double ratio = playSong->rate / std::max (1.0, getSampleRate());
    int used = 0;
    for (int ch = 0; ch < std::min (2, buffer.getNumChannels()); ++ch)
    {
        const float* const from = playSong->channels[(std::size_t) ch].data() + playAt;
        const int left = (int) std::min<std::int64_t> (length - playAt, std::numeric_limits<int>::max());
        if (std::abs (ratio - 1.0) < 1.0e-9) buffer.copyFrom (ch, 0, from, used = std::min (samples, left));
        else used = resamplers[(std::size_t) ch].process (ratio, from, buffer.getWritePointer (ch), samples, left, 0);
    }
    playAt = std::min (length, playAt + used);
    playPart = (double) playAt / (double) std::max<std::int64_t> (1, length);
    if (playAt >= length) { playAt = 0; playPart = 0.0; playing = false; }
}

/// Writes down what comes in while the DAW plays. The song ends when the DAW
/// stops or jumps, or after three silent seconds where nobody tells.
void MasterProcessor::remember (const juce::AudioBuffer<float>& buffer, int samples) noexcept
{
    if (songEnded) return;
    const bool started = songStarted;
    if (const auto* const head = getPlayHead())
        if (const auto position = head->getPosition())
        {
            const auto at = position->getTimeInSamples();
            const bool stopped = ! position->getIsPlaying(), jumped = started && at.hasValue() && expectedPosition >= 0 && std::abs (*at - expectedPosition) > samples;
            expectedPosition = at.hasValue() ? *at + samples : -1;
            if (stopped || jumped) { if (started) songEnded = true; return; }
            songStarted = true;
        }
    const bool silent = buffer.getMagnitude (0, samples) < 0.001f;
    if (! songStarted) { if (silent) return; songStarted = true; }
    silentFor = silent ? silentFor + samples : 0;
    if (expectedPosition < 0 && (double) silentFor > 3.0 * getSampleRate()) { songEnded = true; return; }

    if (memory->getFreeSpace() < 2 * samples) { memoryOverflow = true; songEnded = true; return; }
    int start1, size1, start2, size2;
    memory->prepareToWrite (2 * samples, start1, size1, start2, size2);
    const float *left = buffer.getReadPointer (0), *right = buffer.getReadPointer (std::min (1, buffer.getNumChannels() - 1));
    for (int i = 0; i < 2 * samples; ++i)
        memoryData[(std::size_t) (i < size1 ? start1 + i : start2 + i - size1)] = i % 2 == 0 ? left[i / 2] : right[i / 2];
    memory->finishedWrite (size1 + size2);
}

// ------------------------------------------------------------ Getting a song

void MasterProcessor::fail (const juce::String& problem)
{
    lastProblem = problem;
    currentPhase = current != nullptr ? Phase::ready : Phase::empty;
    changedAt = -1.0;
}

void MasterProcessor::stopWork()
{
    ++work;
    mastering.cancel = true;
    worker.removeAllJobs (true, 20000);
    mastering.cancel = false;
}

void MasterProcessor::runInBackground (std::function<void()> job) { worker.addJob (std::move (job)); }

void MasterProcessor::openSong (const juce::File& file)
{
    remembering = false;
    play (false);
    stopWork();
    lastProblem.clear();
    folder = file.getParentDirectory();
    currentPhase = Phase::loading;
    runInBackground ([this, file, job = work, weak = juce::WeakReference<MasterProcessor> (this)]
    {
        juce::String problem;
        auto song = readSong (file, mastering.cancel, problem);
        juce::MessageManager::callAsync ([weak, job, song, problem, title = file.getFileNameWithoutExtension()]
        {
            if (weak == nullptr || job != weak->work) return;
            if (song == nullptr) weak->fail (problem); else weak->takeSong (song, title, true);
        });
    });
}

void MasterProcessor::takeSong (std::shared_ptr<const Song> newSong, const juce::String& songName, bool isFile)
{
    {
        const juce::SpinLock::ScopedLockType lock (playLock);
        std::swap (playSong, newSong); // The old one is let go of below, not on the audio thread.
        playAt = 0;
        playPart = 0.0;
        for (auto& r : resamplers) r.reset();
    }
    current = playSong;
    finished.reset();
    name = songName;
    fromFile = isFile;
    savedFile = juce::File();
    keySearched = false;
    syncWithVocals();
    {
        const std::scoped_lock guard (notesLock);
        foundKey.reset();
        heardFromDaw = ! isFile;
        vocalChanged = false;
        if (whileListening) knownVocals = *whileListening;
        whileListening.reset();
        vocalsComplete = true;
    }
    setLevel();
}

void MasterProcessor::closeSong()
{
    remembering = false;
    playing = false;
    stopWork();
    std::shared_ptr<const Song> old;
    {
        const juce::SpinLock::ScopedLockType lock (playLock);
        std::swap (playSong, old);
    }
    current.reset();
    finished.reset();
    name.clear();
    lastProblem.clear();
    changedAt = -1.0;
    currentPhase = Phase::empty;
}

void MasterProcessor::startListening()
{
    closeSong();
    heard.clear();
    heardRate = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
    {
        const juce::SpinLock::ScopedLockType lock (playLock);
        if (memory == nullptr)
        {
            constexpr int kRoom = 1 << 21; // More than 20 s at 48 kHz, should the interface be busy.
            memory = std::make_unique<juce::AbstractFifo> (kRoom);
            memoryData.assign ((std::size_t) kRoom, 0.0f);
        }
        memory->reset();
        songStarted = songEnded = memoryOverflow = false;
        expectedPosition = -1;
        silentFor = 0;
    }
    processing.inputLoudness.requestReset();
    processing.outputLoudness.requestReset();
    whileListening.reset();
    currentPhase = Phase::waiting;
    remembering = true;
    startTimerHz (20);
}

void MasterProcessor::drainMemory()
{
    if (memory == nullptr) return;
    int start1, size1, start2, size2;
    const int ready = memory->getNumReady();
    memory->prepareToRead (ready, start1, size1, start2, size2);
    heard.insert (heard.end(), memoryData.begin() + start1, memoryData.begin() + start1 + size1);
    heard.insert (heard.end(), memoryData.begin() + start2, memoryData.begin() + start2 + size2);
    memory->finishedRead (size1 + size2);
}

void MasterProcessor::finishListening()
{
    if (currentPhase != Phase::waiting && currentPhase != Phase::listening) return;
    remembering = false;
    { const juce::SpinLock::ScopedLockType lock (playLock); } // The audio thread is done with it.
    drainMemory();
    const auto samples = heard.size() / 2;
    if (memoryOverflow) { heard.clear(); return fail ("The DAW played faster than real time. Listening works during normal playback."); }
    if ((double) samples < 3.0 * heardRate) { heard.clear(); return fail ("That was too short. Play the whole song."); }

    auto song = std::make_shared<Song>();
    song->rate = heardRate;
    for (auto& c : song->channels) c.resize (samples);
    for (std::size_t i = 0; i < samples; ++i) for (std::size_t ch = 0; ch < 2; ++ch) song->channels[ch][i] = std::isfinite (heard[2 * i + ch]) ? heard[2 * i + ch] : 0.0f;
    heard = {};
    takeSong (song, "Heard from your DAW", false);
}

void MasterProcessor::timerCallback()
{
    if (remembering)
    {
        drainMemory();
        if (songStarted) currentPhase = Phase::listening;
        if (songEnded || heardSeconds() > kLongestSeconds) finishListening();
    }
    else if (changedAt >= 0.0) { if (now() - changedAt > kSettleSeconds) setLevel(); }
    else stopTimer();
}

// ------------------------------------------------------------------- Mastering

void MasterProcessor::setLevel()
{
    if (current == nullptr) return;
    stopWork();
    lastProblem.clear();
    changedAt = -1.0;
    currentPhase = Phase::working;
    mastering.progress = 0.0f;
    runInBackground ([this, song = current, values = processing.values(), job = work, weak = juce::WeakReference<MasterProcessor> (this)]() mutable
    {
        Report r;
        auto result = std::make_shared<Song>();
        const bool ok = mastering.solve (*song, values, r, result.get());
        juce::MessageManager::callAsync ([weak, job, ok, r, values, result]
        {
            if (weak == nullptr || job != weak->work) return;
            auto& p = *weak;
            if (! ok) return p.fail ("This song is too quiet to measure.");
            p.applying = true;
            for (const auto& [stage, index] : { std::pair<int, int> { inputStage, InputStage::trim }, std::pair<int, int> { loudnessStage, Limiter::push } })
            {
                auto& target = p.parameter (stage, index);
                target.beginChangeGesture();
                target.setNatural (values[(std::size_t) Mastering::indexOf (stage, index)]);
                target.endChangeGesture();
            }
            p.applying = false;
            {
                const std::scoped_lock guard (p.notesLock);
                p.measured = r;
                p.measuredValues = values;
                p.estimate = false;
            }
            p.finished = result;
            p.processing.inputLoudness.requestReset();
            p.processing.outputLoudness.requestReset();
            p.currentPhase = Phase::ready;
            p.updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
        });
    });
    if (! keySearched) // After the level, which is what the user waits for.
        runInBackground ([this, song = current, job = work, weak = juce::WeakReference<MasterProcessor> (this)]
        {
            const auto key = findKey (*song, mastering.cancel);
            juce::MessageManager::callAsync ([weak, job, key]
            {
                if (weak == nullptr || job != weak->work) return;
                weak->keySearched = true;
                { const std::scoped_lock guard (weak->notesLock); weak->foundKey = key; }
                weak->syncWithVocals();
                weak->updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
            });
        });
}

// ------------------------------------------------ BG Vocal Lab in the same song

std::optional<SongKey> MasterProcessor::songKey() const { const std::scoped_lock guard (notesLock); return foundKey; }
bool MasterProcessor::vocalHasChanged() const            { const std::scoped_lock guard (notesLock); return vocalChanged; }

MasterProcessor::Vocals MasterProcessor::vocals() const
{
    Vocals v;
    for (const auto& voice : link.voices()) { ++v.count; v.gainDb += voice.gainDb; }
    if (v.count > 0) v.gainDb /= (float) v.count;
    return v;
}

void MasterProcessor::syncWithVocals()
{
    link.setSong (hostSong.song());
    Changes seen;
    for (const auto& v : link.voices()) seen[v.id] = v.changes;
    bool tellHost = false;
    {
        const std::scoped_lock guard (notesLock);
        link.publishKey (foundKey);
        if (currentPhase == Phase::listening && ! whileListening) whileListening = seen; // The song has just begun.
        bool changed = vocalsComplete && seen.size() != knownVocals.size();
        for (const auto& [id, changes] : seen)
        {
            const auto known = knownVocals.find (id);
            changed = changed || (known == knownVocals.end() ? vocalsComplete : known->second != changes);
        }
        knownVocals = std::move (seen);
        if (changed && heardFromDaw && ! vocalChanged) vocalChanged = tellHost = true;
    }
    if (tellHost) updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void MasterProcessor::saveMaster (const juce::File& file)
{
    if (current == nullptr || currentPhase != Phase::ready) return;
    lastProblem.clear();
    currentPhase = Phase::saving;
    mastering.progress = 0.0f;
    runInBackground ([this, file, song = current, values = processing.values(), job = work, weak = juce::WeakReference<MasterProcessor> (this)]
    {
        Song result;
        bool ok = mastering.render (*song, values, result);
        if (ok)
        {
            // Written next to the target first, so a full disk cannot leave half a master behind.
            const juce::TemporaryFile temporary (file);
            ok = false;
            if (std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream())
            {
                const auto options = juce::AudioFormatWriterOptions{}.withSampleRate (song->rate).withNumChannels (2).withBitsPerSample (24);
                if (auto writer = juce::WavAudioFormat().createWriterFor (stream, options))
                {
                    const float* const channels[] = { result.channels[0].data(), result.channels[1].data() };
                    ok = writer->writeFromFloatArrays (channels, 2, (int) result.length()) && writer->flush();
                }
            }
            ok = ok && temporary.overwriteTargetFileWithTemporary();
        }
        juce::MessageManager::callAsync ([weak, job, ok, file]
        {
            if (weak == nullptr || job != weak->work) return;
            weak->currentPhase = Phase::ready;
            if (ok) weak->savedFile = file; else weak->lastProblem = "The master could not be saved there.";
        });
    });
}

juce::String MasterProcessor::suggestedFileName() const
{
    const auto* const d = findDestination (destinationId());
    return juce::File::createLegalFileName ((fromFile ? name : juce::String ("Song")) + " - " + (d != nullptr ? d->name : juce::String()) + " master") + ".wav";
}

// -------------------------------------------------------------------- Playing

void MasterProcessor::play (bool shouldPlay)
{
    if (shouldPlay && ! canPlay()) return;
    if (shouldPlay)
    {
        processing.inputLoudness.requestReset();
        processing.outputLoudness.requestReset();
    }
    playing = shouldPlay;
}

double MasterProcessor::playPosition() const { return playPart; }

void MasterProcessor::setPlayPosition (double part)
{
    if (current == nullptr) return;
    const juce::SpinLock::ScopedLockType lock (playLock);
    playAt = std::clamp<std::int64_t> ((std::int64_t) (part * (double) current->length()), 0, (std::int64_t) current->length() - 1);
    playPart = (double) playAt / (double) current->length();
    for (auto& r : resamplers) r.reset();
}

void MasterProcessor::updateOriginalGain()
{
    auto& in = processing.inputLoudness;
    float before = in.integrated, highest = in.truePeak, after = processing.outputLoudness.integrated;
    if (hasReport() && ! isEstimate()) { const auto r = report(); before = r.inputLoudness; highest = r.inputPeak; after = r.loudness; }
    if (before < -70.0f || after < -70.0f) { processing.originalGain = 1.0f; originalMissing = 0.0f; return; }
    const float wanted = after - before, possible = std::min (wanted, std::max (0.0f, -highest)); // Never into clipping.
    processing.originalGain = dbToGain (possible);
    originalMissing = wanted - possible;
}

// ------------------------------------------------------------------- Settings

void MasterProcessor::applyValues (const std::vector<float>& values)
{
    std::size_t at = 0;
    applying = true;
    for (auto& list : stageParameters) for (auto* p : list) p->setNatural (values[at++]);
    applying = false;
}

/// With the song at hand it is measured again. Without it, the change in target is all that can be allowed for.
void MasterProcessor::settingsChanged()
{
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    if (current == nullptr) { const std::scoped_lock guard (notesLock); estimate = measured.has_value(); return; }
    if (currentPhase == Phase::working) { stopWork(); currentPhase = Phase::ready; }
    changedAt = now();
    startTimerHz (20);
}

void MasterProcessor::parameterGestureChanged (int index, bool starting)
{
    if (starting || applying || ! juce::MessageManager::existsAndIsCurrentThread()) return;
    const auto& all = getParameters();
    if (all[index] == bypass) return;
    // Levels set by hand are to stay that way, until something else changes.
    if (all[index] == &parameter (inputStage, InputStage::trim) || all[index] == &parameter (loudnessStage, Limiter::push)) return;
    if (all[index] == &parameter (loudnessStage, Limiter::target) || all[index] == &parameter (loudnessStage, Limiter::ceiling))
    {
        const std::scoped_lock guard (notesLock);
        const auto* const d = findDestination (destination);
        if (d == nullptr || d->target != parameter (loudnessStage, Limiter::target).natural() || d->ceiling != parameter (loudnessStage, Limiter::ceiling).natural()) destination = "custom";
    }
    settingsChanged();
}

void MasterProcessor::chooseDestination (const juce::String& id)
{
    const auto* const d = findDestination (id);
    if (d == nullptr) return;
    auto &target = parameter (loudnessStage, Limiter::target), &push = parameter (loudnessStage, Limiter::push);
    const float before = target.natural();
    const bool known = hasReport(); // Asked first: the new target makes the report out of date.
    { const std::scoped_lock guard (notesLock); destination = id; }
    if (id != "custom")
    {
        target.setNatural (d->target);
        parameter (loudnessStage, Limiter::ceiling).setNatural (d->ceiling);
        if (current == nullptr && known) push.setNatural (push.natural() + d->target - before);
    }
    settingsChanged();
}

void MasterProcessor::chooseStyle (const juce::String& id)
{
    const auto* const s = findStyle (id);
    if (s == nullptr) return;
    { const std::scoped_lock guard (notesLock); style = id; styleStrength = 1.0f; matched.clear(); }
    applyValues (withStyle (processing.values(), *s, 1.0f));
    settingsChanged();
}

void MasterProcessor::setStrength (float wanted)
{
    wanted = juce::jlimit (0.0f, 1.5f, wanted);
    const std::scoped_lock guard (notesLock);
    if (wanted == styleStrength) return;
    const auto* const s = findStyle (style);
    if (s == nullptr) return;
    // From the style itself as long as nobody changed it, so nothing is lost at 0 or at a limit.
    applyValues (isStyleEdited() ? withStrength (processing.values(), styleStrength, std::max (0.02f, wanted)) : withStyle (processing.values(), *s, wanted));
    styleStrength = wanted;
    settingsChanged();
}

bool MasterProcessor::isStyleEdited() const
{
    const std::scoped_lock guard (notesLock);
    const auto* const s = findStyle (style);
    const auto values = processing.values();
    return s == nullptr || withStyle (values, *s, styleStrength) != values;
}

// ----------------------------------------------------------------- Signal path

const std::vector<MasterProcessor::Path>& MasterProcessor::paths()
{
    static const std::vector<Path> all {
        { "Usual", "Tone, glue, warmth, width. Everything works on the whole song.", kUsualOrder, {} },
        { "Parallel Glue", "Half compressed, half untouched: dense, but the drums keep their punch.", kUsualOrder, { { glueStage, Route::stereo, 50.0f } } },
        { "Glue the Middle", "Holds voice, kick and bass together. The sides stay open.", kUsualOrder, { { glueStage, Route::mid, 100.0f } } },
        { "Tone on the Sides", "Shine and body for the sides only. The voice in the middle stays as it is.", kUsualOrder, { { toneStage, Route::side, 100.0f } } },
        { "Warm Middle", "Harmonics for voice and bass, clean sides.", kUsualOrder, { { warmthStage, Route::mid, 100.0f } } },
        { "Warmth First", "Like a tape in front of the desk: the tone controls shape what it adds.", { warmthStage, toneStage, glueStage, widthStage }, {} },
        { "Glue First", "Even out the song before it is coloured.", { glueStage, toneStage, warmthStage, widthStage }, {} } };
    return all;
}

void MasterProcessor::setOrder (const Order& wanted)
{
    if (wanted == processing.order()) return;
    processing.setOrder (wanted);
    if (processing.order() == wanted) settingsChanged();
}

void MasterProcessor::choosePath (const Path& path)
{
    applying = true;
    for (int s = 0; s < numStages; ++s)
    {
        if (! Chain::hasRoute (s)) continue;
        Path::Routed wanted { s, Route::stereo, 100.0f };
        for (const auto& r : path.routed) if (r.stage == s) wanted = r;
        for (const auto& [index, value] : { std::pair { Chain::routeIndex (s), (float) wanted.route }, std::pair { Chain::mixIndex (s), wanted.mix } })
        {
            auto& p = parameter (s, index);
            p.beginChangeGesture();
            p.setNatural (value);
            p.endChangeGesture();
        }
    }
    applying = false;
    processing.setOrder (path.order);
    settingsChanged();
}

bool MasterProcessor::isUsualPath() const
{
    if (processing.order() != kUsualOrder) return false;
    for (int s = 0; s < numStages; ++s)
        if (Chain::hasRoute (s) && (parameter (s, Chain::routeIndex (s)).natural() != 0.0f || parameter (s, Chain::mixIndex (s)).natural() != 100.0f)) return false;
    return true;
}

juce::String MasterProcessor::matchedTo() const { const std::scoped_lock guard (notesLock); return matched; }

void MasterProcessor::matchTone (const juce::File& file)
{
    if (! canMatch()) return;
    stopWork();
    lastProblem.clear();
    changedAt = -1.0;
    currentPhase = Phase::working;
    mastering.progress = 0.0f;
    runInBackground ([this, file, song = current, job = work, weak = juce::WeakReference<MasterProcessor> (this)]
    {
        juce::String problem;
        std::optional<Balance> own, wanted;
        if (const auto reference = readSong (file, mastering.cancel, problem))
        {
            wanted = listenToBalance (*reference, mastering.cancel);
            own = listenToBalance (*song, mastering.cancel);
            if (! wanted) problem = "That song is too quiet to compare.";
            else if (! own) problem = "This song is too quiet to compare.";
        }
        juce::MessageManager::callAsync ([weak, job, own, wanted, problem, title = file.getFileNameWithoutExtension()]
        {
            if (weak == nullptr || job != weak->work) return;
            auto& p = *weak;
            if (! own || ! wanted) return p.fail (problem);
            const auto gains = toneToMatch (*own, *wanted);
            p.currentPhase = Phase::ready;
            p.applying = true;
            const auto set = [&p] (int index, float value)
            {
                auto& target = p.parameter (toneStage, index);
                target.beginChangeGesture();
                target.setNatural (value);
                target.endChangeGesture();
            };
            // The gains were found for these frequencies, on the whole song.
            for (const int f : { ToneEq::on, ToneEq::lowFreq, ToneEq::bodyFreq, ToneEq::presenceFreq, ToneEq::airFreq, ToneEq::route, ToneEq::mix }) set (f, p.parameter (toneStage, f).spec().def);
            set (ToneEq::lowGain, gains[0]);
            set (ToneEq::bodyGain, gains[1]);
            set (ToneEq::presenceGain, gains[2]);
            set (ToneEq::airGain, gains[3]);
            p.applying = false;
            { const std::scoped_lock guard (p.notesLock); p.matched = title; }
            p.setLevel();
            p.updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
        });
    });
}

juce::String MasterProcessor::destinationId() const { const std::scoped_lock guard (notesLock); return destination; }
juce::String MasterProcessor::styleId() const       { const std::scoped_lock guard (notesLock); return style; }
float MasterProcessor::strength() const             { const std::scoped_lock guard (notesLock); return styleStrength; }
Report MasterProcessor::report() const              { const std::scoped_lock guard (notesLock); return measured.value_or (Report {}); }

bool MasterProcessor::hasReport() const
{
    const std::scoped_lock guard (notesLock);
    return measured.has_value() && (estimate || measuredValues == processing.values());
}

float MasterProcessor::highestShortTermAllowed() const
{
    const auto* const d = findDestination (destinationId());
    return d != nullptr ? d->highestShortTerm : 0.0f;
}

// ------------------------------------------------------------------- Projects

void MasterProcessor::getStateInformation (juce::MemoryBlock& data)
{
    juce::XmlElement root (kRoot);
    root.setAttribute ("schema", kSchema);
    {
        const std::scoped_lock guard (notesLock);
        root.setAttribute ("destination", destination);
        root.setAttribute ("style", style);
        root.setAttribute ("strength", exactText (styleStrength));
        if (matched.isNotEmpty()) root.setAttribute ("matched", matched);
        if (foundKey) root.setAttribute ("key", foundKey->index());
        if (heardFromDaw) root.setAttribute ("heard", true);
        if (vocalChanged) root.setAttribute ("vocalchanged", true);
        juce::StringArray order;
        for (const int s : processing.order()) order.add (Chain::id (s));
        root.setAttribute ("order", order.joinIntoString (" "));
        if (measured.has_value())
        {
            auto* const e = root.createNewChildElement ("report");
            for (const auto& f : reportFields) e->setAttribute (f.id, exactText ((*measured).*f.value));
            e->setAttribute ("reached", measured->reached);
            e->setAttribute ("current", hasReport() && ! estimate);
        }
    }
    auto* const params = root.createNewChildElement ("params");
    const auto add = [params] (const SlotParameter& p)
    {
        auto* const e = params->createNewChildElement ("p");
        e->setAttribute ("id", p.getParameterID());
        e->setAttribute ("v", exactText (p.natural()));
    };
    for (const auto& list : stageParameters) for (const auto* p : list) add (*p);
    add (*bypass);
    auto* const ui = root.createNewChildElement ("ui");
    ui->setAttribute ("scale", exactText (interfaceScale));
    ui->setAttribute ("view", advancedView ? "advanced" : "simple");
    copyXmlToBinary (root, data);
}

void MasterProcessor::setStateInformation (const void* data, int size)
{
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (kRoot)) return;

    // Values that an older project does not know go to their defaults.
    std::map<juce::String, float> saved;
    if (const auto* const params = xml->getChildByName ("params"))
        for (const auto* e : params->getChildWithTagNameIterator ("p"))
            if (const auto v = exactValue (e->getStringAttribute ("v"))) saved[e->getStringAttribute ("id")] = *v;
    const auto restore = [&saved] (SlotParameter& p) { const auto v = saved.find (p.getParameterID()); p.setNatural (v != saved.end() ? v->second : p.spec().def); };
    for (auto& list : stageParameters) for (auto* p : list) restore (*p);
    restore (*bypass);

    // Without a complete order it is the usual one, as it always was before there was a choice.
    Order order = kUsualOrder;
    if (const auto names = juce::StringArray::fromTokens (xml->getStringAttribute ("order"), " ", {}); names.size() == kFreeStages)
        for (int i = 0; i < kFreeStages; ++i)
            for (int s = 0; s < numStages; ++s) if (names[i] == Chain::id (s)) order[(std::size_t) i] = s;
    processing.setOrder (kUsualOrder);
    processing.setOrder (order);

    {
        const std::scoped_lock guard (notesLock);
        const auto id = xml->getStringAttribute ("destination");
        destination = findDestination (id) != nullptr ? id : juce::String ("custom");
        style = xml->getStringAttribute ("style");
        if (findStyle (style) == nullptr) style = styles().front().id;
        matched = xml->getStringAttribute ("matched");
        foundKey = SongKey::fromIndex (xml->getIntAttribute ("key", -1));
        heardFromDaw = xml->getBoolAttribute ("heard");
        vocalChanged = xml->getBoolAttribute ("vocalchanged");
        vocalsComplete = false;
        styleStrength = juce::jlimit (0.0f, 1.5f, exactValue (xml->getStringAttribute ("strength")).value_or (1.0f));
        measured.reset();
        measuredValues.clear();
        estimate = false;
        if (const auto* const e = xml->getChildByName ("report"))
        {
            Report r;
            for (const auto& f : reportFields) r.*f.value = exactValue (e->getStringAttribute (f.id)).value_or (0.0f);
            r.reached = e->getBoolAttribute ("reached");
            measured = r;
            if (e->getBoolAttribute ("current")) measuredValues = processing.values();
        }
    }
    if (const auto* const ui = xml->getChildByName ("ui"))
    {
        interfaceScale = exactValue (ui->getStringAttribute ("scale")).value_or (0.0f);
        advancedView = ui->getStringAttribute ("view") == "advanced";
    }
    processing.restart();
}

juce::AudioProcessorEditor* MasterProcessor::createEditor() { return new ui::MasterEditor (*this); }

} // namespace bgvl::master

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new bgvl::master::MasterProcessor(); }
