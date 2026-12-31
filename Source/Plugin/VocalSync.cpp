#include "VocalSync.h"

#include <condition_variable>
#include <deque>

namespace bgvl
{

using sync::Recording;

struct VocalSync::Kept
{
    explicit Kept (juce::String n, bool alreadySaved) : name (std::move (n)), saved (alreadySaved) {}
    ~Kept() { if (! saved) fileFor (name).deleteFile(); }
    static juce::File fileFor (const juce::String& name) { return folder().getChildFile (name + ".bgsync"); }

    const juce::String name;
    std::atomic<bool> saved;
};

struct VocalSync::Capture
{
    static constexpr double kLongest = 30.0 * 60.0; ///< Seconds from the start of the song.

    explicit Capture (double r) : rate (r)
    {
        for (auto& t : tracks) t.resize (static_cast<std::size_t> (kLongest * r / Recording::kChunk) + 1);
        refill();
    }
    ~Capture() { for (auto& s : spare) delete s.load(); }

    /// Always two channels. Message thread.
    void refill()
    {
        for (auto& s : spare)
            if (s.load() == nullptr) s.store (new Recording::Chunk (2 * Recording::kChunk));
    }

    std::shared_ptr<const Recording> finished (std::size_t track)
    {
        Recording r;
        r.rate = rate;
        r.channels = 1;
        auto& all = tracks[track];
        for (const auto& c : all) if (c != nullptr && ! std::equal (c->begin(), c->begin() + Recording::kChunk, c->begin() + Recording::kChunk)) r.channels = 2;
        std::size_t used = all.size();
        while (used > 0 && all[used - 1] == nullptr) --used;
        r.chunks.resize (used);
        for (std::size_t i = 0; i < used; ++i)
        {
            if (all[i] == nullptr) continue;
            if (r.channels == 1) { all[i]->resize (Recording::kChunk); all[i]->shrink_to_fit(); }
            r.chunks[i] = std::shared_ptr<Recording::Chunk> (std::move (all[i]));
        }
        return std::make_shared<const Recording> (std::move (r));
    }

    const double rate;
    std::array<std::vector<std::unique_ptr<Recording::Chunk>>, kTracks> tracks;
    std::array<std::atomic<Recording::Chunk*>, 16> spare {};
    std::atomic<bool> missed { false }, noPosition { false };
    std::atomic<std::int64_t> heard { 0 }; ///< Samples while the song played.
};

namespace
{
    constexpr auto kMagic = "BGSYNC1";
    constexpr float kFine = 20000.0f; ///< Timing is saved in steps of 1 / kFine seconds.

    juce::String& otherFolder() { static juce::String path; return path; }

    bool writeFile (const juce::File& file, const Recording& r, const sync::Timing& timing)
    {
        float peak = 0.0f;
        juce::Array<int> places;
        for (std::size_t i = 0; i < r.chunks.size(); ++i)
            if (r.chunks[i] != nullptr)
            {
                places.add (static_cast<int> (i));
                for (const float v : *r.chunks[i]) peak = std::max (peak, std::abs (v));
            }
        const float gain = peak > 0.99f ? peak / 0.99f : 1.0f;

        juce::MemoryBlock sound;
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (sound, false);
            juce::FlacAudioFormat flac;
            const auto writer = flac.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (std::round (r.rate)).withNumChannels (r.channels).withBitsPerSample (24));
            if (writer == nullptr) return false;
            juce::AudioBuffer<float> piece (r.channels, Recording::kChunk);
            for (const int i : places)
            {
                for (int c = 0; c < r.channels; ++c)
                    juce::FloatVectorOperations::copyWithMultiply (piece.getWritePointer (c), r.chunks[static_cast<std::size_t> (i)]->data() + c * Recording::kChunk, 1.0f / gain, Recording::kChunk);
                if (! writer->writeFromAudioSampleBuffer (piece, 0, Recording::kChunk)) return false;
            }
        }
        if (! file.getParentDirectory().createDirectory()) return false;
        juce::TemporaryFile temporary (file);
        {
            juce::FileOutputStream out (temporary.getFile());
            if (! out.openedOk()) return false;
            out.writeString (kMagic);
            out.writeDouble (r.rate);
            out.writeInt (r.channels);
            out.writeFloat (gain);
            out.writeInt (places.size());
            for (const int i : places) out.writeInt (i);
            out.writeInt (timing.phrases);
            out.writeInt (timing.moved);
            out.writeInt (static_cast<int> (timing.offsets.size()));
            for (const float o : timing.offsets) out.writeShort (static_cast<short> (juce::roundToInt (kFine * o)));
            out.writeInt (static_cast<int> (sound.getSize()));
            out.write (sound.getData(), sound.getSize());
            out.flush();
            if (out.getStatus().failed()) return false;
        }
        return temporary.overwriteTargetFileWithTemporary();
    }

    /// Null if it is not there or damaged.
    std::shared_ptr<const Recording> readFile (const juce::File& file, sync::Timing& timing)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk() || in.readString() != kMagic) return nullptr;
        Recording r;
        r.rate = in.readDouble();
        r.channels = in.readInt();
        const float gain = in.readFloat();
        const int count = in.readInt();
        if (! (r.rate > 1000.0 && r.rate < 1.0e6) || r.channels < 1 || r.channels > 2 || ! std::isfinite (gain) || count < 0 || count > 100000) return nullptr;
        std::vector<int> places;
        for (int i = 0; i < count; ++i)
        {
            places.push_back (in.readInt());
            if (places.back() < 0 || places.back() > 100000) return nullptr;
        }
        timing.phrases = in.readInt();
        timing.moved = in.readInt();
        const int steps = in.readInt();
        if (steps < 0 || steps > 10000000 || steps > in.getNumBytesRemaining()) return nullptr;
        for (int i = 0; i < steps; ++i) timing.offsets.push_back (static_cast<float> (in.readShort()) / kFine);
        const int size = in.readInt();
        if (size <= 0 || size != in.getNumBytesRemaining()) return nullptr;
        juce::MemoryBlock sound;
        in.readIntoMemoryBlock (sound, size);

        juce::FlacAudioFormat flac;
        const std::unique_ptr<juce::AudioFormatReader> reader (flac.createReaderFor (new juce::MemoryInputStream (sound, false), true));
        if (reader == nullptr || static_cast<int> (reader->numChannels) != r.channels || reader->lengthInSamples < static_cast<juce::int64> (count) * Recording::kChunk) return nullptr;
        juce::AudioBuffer<float> piece (r.channels, Recording::kChunk);
        for (int i = 0; i < count; ++i)
        {
            if (! reader->read (&piece, 0, Recording::kChunk, static_cast<juce::int64> (i) * Recording::kChunk, true, true)) return nullptr;
            piece.applyGain (gain);
            for (int c = 0; c < r.channels; ++c) r.write (c, static_cast<std::int64_t> (places[static_cast<std::size_t> (i)]) * Recording::kChunk, piece.getReadPointer (c), Recording::kChunk);
        }
        return std::make_shared<const Recording> (std::move (r));
    }

    void add (Recording& sum, const Recording& r)
    {
        std::vector<float> a (Recording::kChunk), b (a);
        for (std::size_t i = 0; i < r.chunks.size(); ++i)
        {
            if (r.chunks[i] == nullptr) continue;
            const auto at = static_cast<std::int64_t> (i) * Recording::kChunk;
            sum.read (0, at, a.data(), Recording::kChunk);
            for (int c = 0; c < r.channels; ++c)
            {
                r.read (c, at, b.data(), Recording::kChunk);
                for (std::size_t n = 0; n < a.size(); ++n) a[n] += b[n] / static_cast<float> (r.channels);
            }
            sum.write (0, at, a.data(), Recording::kChunk);
        }
    }
}

struct VocalSync::Job
{
    std::atomic<bool> stop { false }, done { false };
    bool fromListening = false;
    double rate = 48000.0;
    float tightness = 1.0f;
    Shared lead;
    std::array<Voice, kTracks> voices;            ///< With a lead: only the originals. In the end: what follows.
    std::array<juce::String, kTracks> files;      ///< To load first.

    std::array<juce::String, kTracks> missing;
    std::array<Result, kTracks> results;
    std::shared_ptr<Take> take = std::make_shared<Take>();
    juce::String problem;

    void run()
    {
        take->rate = rate;
        take->tightness = tightness;
        for (std::size_t t = 0; t < voices.size() && ! stop; ++t)
        {
            auto& v = voices[t];
            if (files[t].isNotEmpty())
            {
                v.original = readFile (Kept::fileFor (files[t]), v.timing);
                if (v.original != nullptr) v.file = std::make_shared<Kept> (files[t], true);
                else { missing[t] = files[t]; v = {}; problem = "The recording for sync is not on this computer. Press Listen again."; }
            }
            if (v.original == nullptr) continue;
            if (lead != nullptr)
            {
                v.timing = sync::findTiming (*lead, *v.original, stop);
                if (stop) break;
                for (auto& o : v.timing.offsets) o = std::round (kFine * o) / kFine; // As it is saved, so that it sounds the same when it is opened again.
            }
            results[t] = { true, v.timing.phrases, v.timing.moved };
            if (v.timing.moved == 0) { v = {}; continue; } // Nothing to do, so nothing to keep.
            if (lead != nullptr)
            {
                v.file = std::make_shared<Kept> (juce::Uuid().toString(), false);
                if (! writeFile (Kept::fileFor (v.file->name), *v.original, v.timing)) problem = "The recording could not be saved. Sync works until the project is closed.";
            }
            if (stop) break;
            auto& track = take->tracks[t];
            track.original = v.original->rate == rate ? v.original : std::make_shared<const Recording> (sync::resample (*v.original, rate));
            track.synced = std::make_shared<const Recording> (sync::render (*track.original, v.timing, tightness));
        }
        done = true;
    }
};

struct VocalSync::Room
{
    /// Not a juce::ThreadPool: that one kills a thread that takes over half a second to end. On a
    /// busy computer it may then hold a lock of Windows itself, and the host never closes.
    struct Worker final : juce::Thread
    {
        explicit Worker (Room& r) : Thread ("BG Vocal Sync"), room (r) {}
        void run() override { while (const auto work = room.next()) work->run(); }
        Room& room;
    };

    ~Room()
    {
        {
            const std::scoped_lock guard (queueLock);
            closing = true;
            queue.clear();
        }
        ready.notify_all();
        for (auto& w : workers) w->stopThread (-1); // However long it takes. Every job here has been told to stop.
    }

    void add (std::shared_ptr<Job> work)
    {
        {
            const std::scoped_lock guard (queueLock);
            queue.push_back (std::move (work));
            if (workers.size() < 3) // None at all until sync is used.
            {
                workers.push_back (std::make_unique<Worker> (*this));
                workers.back()->startThread (juce::Thread::Priority::low);
            }
        }
        ready.notify_one();
    }

    /// Waits for work. Null: the end.
    std::shared_ptr<Job> next()
    {
        std::unique_lock guard (queueLock);
        ready.wait (guard, [this] { return closing || ! queue.empty(); });
        if (closing) return nullptr;
        auto work = std::move (queue.front());
        queue.pop_front();
        return work;
    }

    std::mutex lock;
    std::vector<VocalSync*> all;

private:
    std::mutex queueLock;
    std::condition_variable ready;
    std::deque<std::shared_ptr<Job>> queue;
    std::vector<std::unique_ptr<Worker>> workers;
    bool closing = false;
};

// ---------------------------------------------------------------------- Setup

VocalSync::VocalSync (std::function<bool (int)> main, std::function<void()> changed) : isMain (std::move (main)), onChange (std::move (changed))
{
    const std::scoped_lock guard (room->lock);
    room->all.push_back (this);
}

VocalSync::~VocalSync()
{
    {
        const std::scoped_lock guard (room->lock);
        std::erase (room->all, this);
    }
    if (job != nullptr) job->stop = true;
}

void VocalSync::useFolder (const juce::File& f) { otherFolder() = f.getFullPathName(); }

juce::File VocalSync::folder()
{
    if (otherFolder().isNotEmpty()) return juce::File (otherFolder());
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("BG Vocal Lab").getChildFile ("Sync");
}

void VocalSync::setMode (Mode m)
{
    if (mode() == m) return;
    currentMode = static_cast<int> (m);
    if (m == Mode::off) cancel();
    { const std::scoped_lock guard (lock); problem.clear(); }
    onChange();
}

void VocalSync::setTightness (float t)
{
    t = juce::jlimit (0.0f, 1.0f, t);
    {
        const std::scoped_lock guard (lock);
        if (juce::exactlyEqual (wantedTightness, t)) return;
        wantedTightness = t;
    }
    onChange();
}

void VocalSync::setOn (bool o)
{
    if (on.exchange (o) != o) onChange();
}

VocalSync::Mode VocalSync::mode() const { return static_cast<Mode> (currentMode.load()); }
bool VocalSync::isOn() const { return on; }
float VocalSync::tightness() const { const std::scoped_lock guard (lock); return wantedTightness; }

// ------------------------------------------------------------------ Listening

std::vector<VocalSync*> VocalSync::ofThisSong() const
{
    std::vector<VocalSync*> found;
    for (auto* const v : room->all)
    {
        const std::scoped_lock guard (v->lock);
        if (v->song == song && v->mode() != Mode::off) found.push_back (v);
    }
    return found;
}

void VocalSync::listen()
{
    const std::scoped_lock guard (room->lock);
    const auto all = ofThisSong();
    const bool anyLead = std::any_of (all.begin(), all.end(), [] (const auto* v) { return v->mode() == Mode::lead; });
    if (! anyLead)
    {
        const std::scoped_lock mine (lock);
        problem = "First choose Lead in BG Vocal Lab on the main vocal.";
        return;
    }
    for (auto* const v : all)
    {
        if (v->rate <= 0.0) continue;
        auto fresh = std::make_shared<Capture> (v->rate);
        const std::scoped_lock theirs (v->lock);
        v->problem.clear();
        const juce::SpinLock::ScopedLockType swap (v->audioLock);
        std::swap (v->capture, fresh);
    }
}

void VocalSync::drop()
{
    std::shared_ptr<Capture> old;
    const std::scoped_lock guard (lock);
    const juce::SpinLock::ScopedLockType swap (audioLock);
    std::swap (capture, old);
}

void VocalSync::cancel()
{
    const std::scoped_lock guard (room->lock);
    drop();
    for (auto* const v : ofThisSong()) v->drop();
}

void VocalSync::finish()
{
    const std::scoped_lock guard (room->lock);
    struct Heard { VocalSync* voice; std::shared_ptr<Capture> capture; std::array<Shared, kTracks> sound; };
    std::vector<Heard> all;
    for (auto* const v : ofThisSong())
    {
        std::shared_ptr<Capture> c;
        {
            const std::scoped_lock theirs (v->lock);
            const juce::SpinLock::ScopedLockType swap (v->audioLock);
            std::swap (v->capture, c);
        }
        if (c != nullptr) all.push_back ({ v, std::move (c), {} });
    }
    auto lead = std::make_shared<Recording>();
    bool missed = false, noPosition = false;
    for (auto& h : all)
    {
        missed = missed || h.capture->missed;
        noPosition = noPosition || h.capture->noPosition;
        for (std::size_t t = 0; t < h.sound.size(); ++t)
        {
            h.sound[t] = h.capture->finished (t);
            if (h.sound[t]->isEmpty()) h.sound[t] = nullptr;
        }
        lead->rate = h.capture->rate;
        if (h.voice->mode() == Mode::lead)
            for (int t = 0; t < kTracks; ++t)
                if (const auto& s = h.sound[static_cast<std::size_t> (t)]; s != nullptr && h.voice->isMain (t)) add (*lead, *s);
    }
    const juce::String trouble = noPosition ? "This program does not say where in the song it is, so sync cannot work here."
                               : missed ? "Some of the song was missed. Play it at normal speed and listen again."
                               : lead->isEmpty() ? "The lead was silent. Listen again and play a part where it sings." : "";
    for (auto& h : all)
    {
        const std::scoped_lock theirs (h.voice->lock);
        h.voice->problem = trouble;
        if (trouble.isNotEmpty()) continue;
        auto work = std::make_shared<Job>();
        work->fromListening = true;
        work->lead = lead;
        bool any = false;
        for (int t = 0; t < kTracks; ++t)
        {
            const auto n = static_cast<std::size_t> (t);
            if (h.voice->mode() == Mode::lead && h.voice->isMain (t)) continue;
            work->voices[n].original = h.sound[n];
            any = any || h.sound[n] != nullptr;
        }
        if (! any && h.voice->mode() == Mode::follow) h.voice->problem = "This voice was silent. Listen again and play a part where it sings.";
        else h.voice->start (std::move (work));
    }
}

// ----------------------------------------------------------------- Background

void VocalSync::start (std::shared_ptr<Job> work)
{
    if (job != nullptr) job->stop = true;
    work->rate = rate > 0.0 ? rate.load() : 48000.0;
    work->tightness = wantedTightness;
    job = work;
    busy = true;
    room->add (std::move (work));
}

void VocalSync::workIfNeeded()
{
    const std::scoped_lock guard (lock);
    if (job != nullptr || rate <= 0.0 || take == nullptr) return;
    if (std::none_of (voices.begin(), voices.end(), [] (const auto& v) { return v.original != nullptr; })) return;
    if (take->rate == rate && juce::exactlyEqual (take->tightness, wantedTightness)) return;
    auto work = std::make_shared<Job>();
    work->voices = voices;
    work->missing = missing;
    start (std::move (work));
}

bool VocalSync::collect()
{
    std::shared_ptr<const Take> old; // Freed here, after the locks, and not on the audio thread.
    std::shared_ptr<Job> finished;
    std::array<Voice, kTracks> before;
    const std::scoped_lock guard (lock);
    if (job == nullptr || ! job->done) return false;
    finished = std::move (job);
    job = nullptr;
    old = finished->take;
    {
        const juce::SpinLock::ScopedLockType swap (audioLock);
        std::swap (take, old);
        if (finished->fromListening) compares.fill ({});
    }
    before = std::exchange (voices, finished->voices);
    missing = finished->missing;
    results = finished->results;
    if (finished->problem.isNotEmpty()) problem = finished->problem;
    if (finished->fromListening) changedInput = false;
    busy = false;
    return finished->fromListening;
}

void VocalSync::update()
{
    std::shared_ptr<Capture> now;
    {
        const std::scoped_lock guard (lock);
        now = capture;
    }
    if (now != nullptr)
    {
        now->refill();
        // The song has stopped, or the host no longer calls because it has.
        const bool over = now->noPosition || (now->heard > 0 && juce::Time::getMillisecondCounter() - lastPlayed > 400);
        now.reset();
        if (over) finish();
    }
    if (collect()) onChange();
    workIfNeeded();
}

VocalSync::Status VocalSync::status() const
{
    Status s;
    {
        const std::scoped_lock guard (room->lock);
        for (const auto* const v : ofThisSong()) ++(v->mode() == Mode::lead ? s.leads : s.followers);
    }
    const std::scoped_lock guard (lock);
    s.problem = problem;
    s.results = results;
    s.changed = changedInput;
    if (const auto now = capture; now != nullptr)
    {
        s.seconds = static_cast<double> (now->heard) / now->rate;
        s.state = now->heard > 0 ? State::hearing : State::waiting;
    }
    else if (job != nullptr) s.state = State::working;
    return s;
}

// --------------------------------------------------------------------- Project

Session::Sync VocalSync::save() const
{
    const std::scoped_lock guard (lock);
    Session::Sync s;
    s.mode = currentMode;
    s.tightness = wantedTightness;
    s.on = on;
    s.files = missing;
    if (job != nullptr) for (std::size_t t = 0; t < s.files.size(); ++t) if (job->files[t].isNotEmpty()) s.files[t] = job->files[t];
    for (std::size_t t = 0; t < voices.size(); ++t)
        if (const auto& f = voices[t].file; f != nullptr) { f->saved = true; s.files[t] = f->name; }
    return s;
}

void VocalSync::restore (const Session::Sync& s)
{
    const std::scoped_lock guard (lock);
    const auto now = save().files;
    currentMode = juce::jlimit (0, 2, s.mode);
    on = s.on;
    wantedTightness = juce::jlimit (0.0f, 1.0f, s.tightness);
    if (now == s.files) return; // Undo in the host. Nothing to load.
    if (job != nullptr) { job->stop = true; job = nullptr; }
    busy = false;
    voices = {};
    missing = {};
    results = {};
    problem.clear();
    std::shared_ptr<const Take> old;
    {
        const juce::SpinLock::ScopedLockType swap (audioLock);
        std::swap (take, old);
        compares.fill ({});
    }
    changedInput = false;
    if (std::all_of (s.files.begin(), s.files.end(), [] (const auto& f) { return f.isEmpty(); })) return;
    auto work = std::make_shared<Job>();
    work->files = s.files;
    start (std::move (work));
}

void VocalSync::prepare (double sampleRate)
{
    if (juce::exactlyEqual (rate.exchange (sampleRate), sampleRate)) return;
    drop(); // The places in the song have changed.
    workIfNeeded();
}

// ----------------------------------------------------------------------- Audio

void VocalSync::record (Capture& c, const TrackMixer::Inputs& in, int count, std::int64_t position) noexcept
{
    c.heard.fetch_add (count, std::memory_order_relaxed);
    if (position < 0) return; // Before the start of the song.
    for (std::size_t t = 0; t < in.size(); ++t)
    {
        if (in[t][0] == nullptr) continue;
        for (int done = 0; done < count;)
        {
            const std::int64_t place = position + done;
            const auto index = static_cast<std::size_t> (place / Recording::kChunk), at = static_cast<std::size_t> (place % Recording::kChunk);
            const int n = std::min (count - done, Recording::kChunk - static_cast<int> (at));
            if (index >= c.tracks[t].size()) return;
            auto& chunk = c.tracks[t][index];
            if (chunk == nullptr)
            {
                const auto loud = [n, done] (const float* x) { return std::any_of (x + done, x + done + n, [] (float v) { return std::abs (v) > 1.0e-6f; }); };
                if (loud (in[t][0]) || loud (in[t][1]))
                {
                    for (auto& s : c.spare) if (auto* const got = s.exchange (nullptr)) { chunk.reset (got); break; }
                    if (chunk == nullptr) c.missed = true;
                }
            }
            if (chunk != nullptr) for (std::size_t ch = 0; ch < kMaxChannels; ++ch) std::copy_n (in[t][ch] + done, n, chunk->data() + ch * Recording::kChunk + at);
            done += n;
        }
    }
}

void VocalSync::process (TrackMixer::Inputs& in, int count, std::int64_t position, bool playing, bool offline, bool bypassed) noexcept
{
    if (playing) lastPlayed = juce::Time::getMillisecondCounter();
    const bool started = playing && ! wasPlaying;
    wasPlaying = playing;
    if (offline && playing) // An export may wait, and has to be right from the first sample.
    {
        workIfNeeded();
        while (busy) { collect(); if (busy) juce::Thread::sleep (2); }
    }

    const juce::SpinLock::ScopedTryLockType hold (audioLock);
    if (! hold.isLocked()) return;
    constexpr std::int64_t kNowhere = std::numeric_limits<std::int64_t>::min();
    if (playing && capture != nullptr)
    {
        if (position == kNowhere) capture->noPosition = true; else record (*capture, in, count, position);
    }

    const double now = rate.load (std::memory_order_relaxed);
    const bool usable = take != nullptr && take->rate == now && position != kNowhere;
    if (! usable) return;
    const bool wanted = on.load (std::memory_order_relaxed) && currentMode.load (std::memory_order_relaxed) != 0 && ! bypassed;
    const int window = static_cast<int> (0.025 * now);
    const float slope = static_cast<float> (1.0 / (0.005 * now));
    if (started) changedInput = false;
    for (std::size_t t = 0; t < in.size(); ++t)
    {
        const auto& track = take->tracks[t];
        if (track.synced == nullptr || in[t][0] == nullptr) continue;
        auto& c = compares[t];
        if (started) c = {};
        const float goal = playing && wanted && c.use ? 1.0f : 0.0f;
        if (started) c.mix = goal;
        if (! playing && c.mix <= 0.0f) continue;

        for (std::size_t ch = 0; ch < kMaxChannels; ++ch)
        {
            track.original->read (static_cast<int> (ch), position, kept[ch].data(), count);
            track.synced->read (static_cast<int> (ch), position, made[t][ch].data(), count);
        }
        const float first = c.mix;
        for (std::size_t ch = 0; ch < kMaxChannels; ++ch)
        {
            float mix = first;
            for (int n = 0; n < count; ++n)
            {
                mix += std::clamp (goal - mix, -slope, slope);
                auto& v = made[t][ch][static_cast<std::size_t> (n)];
                v = mix >= 1.0f ? v : in[t][ch][n] + mix * (v - in[t][ch][n]);
            }
            c.mix = mix;
        }

        // Is it still the same sound? A quieter clip counts as another one too.
        if (playing)
            for (int n = 0; n < count; ++n)
            {
                for (std::size_t ch = 0; ch < kMaxChannels; ++ch)
                {
                    const double a = in[t][ch][n], b = kept[ch][static_cast<std::size_t> (n)];
                    c.live += a * a;
                    c.kept += b * b;
                    c.off += (a - b) * (a - b);
                }
                if (++c.count < window) continue;
                const double sum = c.live + c.kept;
                if (sum > 2.0e-7 * window)
                {
                    if (c.off > 0.02 * sum) { c.same = 0; ++c.different; ++c.total; } else { c.different = 0; ++c.same; }
                    if (c.different >= 2) c.use = false;
                    if (c.same >= 2) c.use = true;
                    if (c.total >= 12) changedInput = true;
                }
                c.live = c.kept = c.off = 0.0;
                c.count = 0;
            }
        if (first > 0.0f || c.mix > 0.0f) for (std::size_t ch = 0; ch < kMaxChannels; ++ch) in[t][ch] = made[t][ch].data();
    }
}

} // namespace bgvl
