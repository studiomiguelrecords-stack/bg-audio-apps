#include "StemExport.h"

#include "../Master/SongFile.h"
#include "../Modules/Stages.h"
#include "PluginProcessor.h"

#include <cmath>
#include <numbers>

namespace bgvl
{
namespace
{
    constexpr int kBlock = 512, kTogether = 4;
    constexpr double kShortestTail = 0.5, kLongestTail = 12.0;
    using Stereo = std::array<std::vector<float>, 2>;

    struct Clock final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setIsPlaying (true);
            p.setBpm (tempo);
            p.setTimeInSamples (at);
            p.setTimeInSeconds ((double) at / rate);
            p.setPpqPosition ((double) at / rate * tempo / 60.0);
            return p;
        }
        double tempo = 120.0, rate = 48000.0;
        juce::int64 at = 0;
    };

    /// Windowed sinc, 64 zero crossings to each side. Offline, so quality comes before speed.
    std::vector<float> convert (const std::vector<float>& in, double from, double to, const std::atomic<bool>& stop)
    {
        constexpr int kSide = 64, kSteps = 512;
        const double step = from / to, cut = 0.97 * std::min (1.0, to / from);
        const int reach = (int) std::ceil (kSide / cut);
        std::vector<float> table ((std::size_t) (reach * kSteps + 2), 0.0f);
        for (std::size_t i = 0; i < table.size(); ++i)
        {
            const double x = (double) i / kSteps, w = std::min (1.0, x / reach);
            const double s = x < 1.0e-9 ? cut : std::sin (std::numbers::pi * cut * x) / (std::numbers::pi * x);
            table[i] = (float) (s * (0.42 + 0.5 * std::cos (std::numbers::pi * w) + 0.08 * std::cos (2.0 * std::numbers::pi * w)));
        }
        std::vector<float> out ((std::size_t) std::ceil ((double) in.size() * to / from));
        for (std::size_t n = 0; n < out.size(); ++n)
        {
            if ((n & 0xffff) == 0 && stop) return {};
            const double at = (double) n * step;
            const auto middle = (juce::int64) std::floor (at);
            const auto last = std::min<juce::int64> ((juce::int64) in.size() - 1, middle + reach);
            double sum = 0.0;
            for (auto i = std::max<juce::int64> (0, middle - reach + 1); i <= last; ++i)
            {
                const double place = std::abs (at - (double) i) * kSteps;
                const auto k = (std::size_t) place;
                if (k + 1 >= table.size()) continue;
                const double part = place - (double) k;
                sum += in[(std::size_t) i] * (table[k] + part * (table[k + 1] - table[k]));
            }
            out[n] = (float) sum;
        }
        return out;
    }

    bool write (const juce::File& file, const Stereo& audio, double rate)
    {
        float peak = 0.0f;
        for (const auto& c : audio) for (const float x : c) peak = std::max (peak, std::abs (x));
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (stream == nullptr) return false;
        // Above full scale only 32-bit files keep everything.
        const auto form = juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (peak > 1.0f ? 32 : 24);
        auto writer = juce::WavAudioFormat().createWriterFor (stream, form);
        const float* const channels[] = { audio[0].data(), audio[1].data() };
        return writer != nullptr && writer->writeFromFloatArrays (channels, 2, (int) audio[0].size()) && writer->flush();
    }

    bool isSpace (const Slot& s) { return s.info().type == ModuleType::reverb || s.info().type == ModuleType::delay; }
}

/// One recording. The processors are made and destroyed on the message thread,
/// where other makers' plugins expect it, and work on a thread of their own.
struct StemExport::Job
{
    Item item;
    juce::String name;
    std::unique_ptr<PluginProcessor> whole, dry;
    std::thread thread;
    std::atomic<float> done { 0.0f };
    std::atomic<bool> finished { false };
    bool started = false;
    int files = 0;
    juce::String problem;

    /// The finished sound, in time with the recording.
    bool render (PluginProcessor& p, const Stereo& in, Stereo& out, double rate, double tempo, const std::atomic<bool>& stop, float from, float share)
    {
        const auto frames = (juce::int64) out[0].size(), heard = (juce::int64) in[0].size();
        Clock clock;
        clock.tempo = tempo;
        clock.rate = rate;
        p.setPlayHead (&clock);
        juce::AudioBuffer<float> block (std::max (2, std::max (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels())), kBlock);
        juce::MidiBuffer midi;
        const auto late = (juce::int64) p.getLatencySamples();
        for (juce::int64 at = 0; at < frames + late; at += kBlock)
        {
            if (stop) break;
            clock.at = at;
            block.clear();
            if (const auto n = (int) std::min<juce::int64> (kBlock, heard - at); n > 0)
                for (int ch = 0; ch < 2; ++ch) block.copyFrom (ch, 0, in[(std::size_t) ch].data() + at, n);
            p.processBlock (block, midi);
            for (int i = 0; i < kBlock; ++i)
                if (const auto to = at + i - late; to >= 0 && to < frames)
                    for (int ch = 0; ch < 2; ++ch) out[(std::size_t) ch][(std::size_t) to] = block.getSample (ch, i);
            done = from + share * (float) at / (float) (frames + late);
        }
        p.setPlayHead (nullptr);
        return ! stop;
    }

    void run (const juce::File& folder, double rate, juce::int64 frames, double tempo, const std::atomic<bool>& stop)
    {
        const auto song = master::readSong (item.file, stop, problem);
        if (song == nullptr) return;
        Stereo in;
        for (std::size_t ch = 0; ch < 2; ++ch) in[ch] = std::abs (song->rate - rate) < 0.5 ? song->channels[ch] : convert (song->channels[ch], song->rate, rate, stop);
        if (stop) return;
        done = 0.1f;
        const auto save = [&] (const juce::String& ending, const Stereo& audio)
        {
            if (stop) return false;
            if (write (folder.getChildFile (name + ending + ".wav"), audio, rate)) { ++files; return true; }
            problem = "The files could not be written. Is the disk full?";
            return false;
        };
        const auto n = (std::size_t) frames;
        if (item.part == music)
        {
            for (auto& c : in) c.resize (n, 0.0f);
            save ({}, in);
            return;
        }
        Stereo out { std::vector<float> (n), std::vector<float> (n) };
        if (! render (*whole, in, out, rate, tempo, stop, 0.1f, dry != nullptr ? 0.42f : 0.85f)) return;
        // What still rings at the very end goes out softly.
        const auto soften = [&] (Stereo& a)
        {
            const auto fade = (std::size_t) (0.05 * rate);
            for (auto& c : a) for (std::size_t i = 0; i < fade && i < n; ++i) c[n - 1 - i] *= (float) i / (float) fade;
        };
        soften (out);
        if (dry == nullptr) { save ({}, out); return; }
        Stereo plain { std::vector<float> (n), std::vector<float> (n) };
        if (! render (*dry, in, plain, rate, tempo, stop, 0.52f, 0.42f)) return;
        soften (plain);
        if (! save (" - dry", plain)) return;
        for (std::size_t ch = 0; ch < 2; ++ch) for (std::size_t i = 0; i < n; ++i) out[ch][i] -= plain[ch][i];
        save (" - reverb and echo", out);
    }

    ~Job() { if (thread.joinable()) thread.join(); }
};

StemExport::StemExport() = default;

StemExport::~StemExport()
{
    stop = true;
    jobs.clear();
    if (working != juce::File()) working.deleteRecursively();
}

StemExport::Part StemExport::partFromName (const juce::String& name, bool first)
{
    if (HostTracks::isBeat (name) || (HostTracks::isInstrument (name) && ! HostTracks::isVocal (name))) return music;
    if (const auto role = HostTracks::roleFromName (name))
        return *role == Role::lead ? lead : *role == Role::adlib ? adlib : hook;
    if (name.containsIgnoreCase ("hook") || name.containsIgnoreCase ("chorus") || name.containsIgnoreCase (juce::CharPointer_UTF8 ("припев"))) return hook;
    return first ? lead : hook;
}

/// The sound of the window, or the same style in another role.
std::unique_ptr<PluginProcessor> StemExport::makeProcessor (Part part, bool withoutSpace) const
{
    auto p = std::make_unique<PluginProcessor>();
    juce::AudioProcessor::BusesLayout layout;
    for (int i = 0; i < p->getBusCount (true); ++i) layout.inputBuses.add (i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
    layout.outputBuses.add (juce::AudioChannelSet::stereo());
    p->setBusesLayout (layout);
    p->setNonRealtime (true);
    p->applySession (session);

    const auto& styles = presets::factoryChains();
    for (std::size_t i = 0; i < styles.size(); ++i)
        if (styles[i].id == session.presetId && i % presets::kRoles != (std::size_t) part)
            p->loadPreset (styles[i - i % presets::kRoles + (std::size_t) part]);

    // What was only for listening in the window has no place in a file.
    p->bypassParameter().setNatural (0.0f);
    for (int t = 0; t < kTracks; ++t) for (const int off : { TrackStrip::mute, TrackStrip::solo, TrackStrip::beat }) p->trackParameter (t, off).setNatural (0.0f);
    p->setQuality (Quality::mix);

    if (withoutSpace)
    {
        const auto routing = p->routing();
        for (int slot = 0; slot < p->modules().size(); ++slot)
        {
            if (! isSpace (p->modules()[slot])) continue;
            const int lane = routing.laneOf (slot);
            if (lane >= 0) p->laneParameter (lane, LaneStrip::mute).setNatural (1.0f); // Without its echo a lane would only double the voice.
            else if (lane == -1) p->parameter (slot, Slot::kSwitchParam).setNatural (0.0f);
        }
        for (const int send : { TrackStrip::reverb, TrackStrip::delay }) p->trackParameter (0, send).setNatural (-60.0f);
    }
    p->setRateAndBufferSizeDetails (rate, kBlock);
    p->prepareToPlay (rate, kBlock);
    return p;
}

bool StemExport::start (const Session& sound, const std::vector<Item>& items, Options o, const juce::File& parent)
{
    if (isBusy()) return false;
    trouble.clear();
    target = juce::File();
    written = 0;
    stop = false;
    session = sound;
    session.sync = {}; // Recordings of another song do not belong into these files.
    options = o;
    options.tempo = juce::jlimit (30.0, 300.0, o.tempo);
    const auto fail = [this] (const juce::String& why) { trouble = why; return false; };
    if (items.empty()) return fail ("Add the recordings first.");

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    rate = 0.0;
    double seconds = 0.0;
    for (const auto& i : items)
    {
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (i.file));
        if (reader == nullptr || reader->sampleRate <= 0.0) return fail (i.file.getFileName() + " cannot be read.");
        if (rate <= 0.0) rate = reader->sampleRate;
        seconds = std::max (seconds, (double) reader->lengthInSamples / reader->sampleRate);
    }
    if (rate < 32000.0 || rate > 192000.0) return fail ("The sample rate has to be between 32 and 192 kHz.");

    double tail = kShortestTail;
    for (const Part part : { lead, hook, adlib })
        if (std::any_of (items.begin(), items.end(), [part] (const Item& i) { return i.part == part; }))
            tail = std::max (tail, makeProcessor (part, false)->getTailLengthSeconds());
    length = (juce::int64) std::ceil ((seconds + std::min (tail, kLongestTail)) * rate);

    // Under another name until everything is there, so that half an export is never taken for a whole one.
    working = parent.getNonexistentChildFile ("Vocal Lab Stems (working)", {}, true);
    if (! parent.isDirectory() || working.createDirectory().failed()) { working = juce::File(); return fail ("This folder cannot be written to. Choose another one."); }

    for (std::size_t i = 0; i < items.size(); ++i)
    {
        auto job = std::make_unique<Job>();
        job->item = items[i];
        job->name = juce::String ((int) i + 1).paddedLeft ('0', 2) + " " + juce::File::createLegalFileName (items[i].file.getFileNameWithoutExtension());
        jobs.push_back (std::move (job));
    }
    startTimerHz (20);
    advance();
    return true;
}

void StemExport::cancel() { stop = true; }

float StemExport::progress() const noexcept
{
    if (jobs.empty()) return target != juce::File() ? 1.0f : 0.0f;
    float sum = 0.0f;
    for (const auto& j : jobs) sum += j->finished ? 1.0f : j->done.load();
    return sum / (float) jobs.size();
}

void StemExport::advance()
{
    if (jobs.empty()) return;
    int running = 0;
    for (auto& j : jobs)
    {
        if (! j->started) continue;
        if (! j->finished) { ++running; continue; }
        if (j->thread.joinable()) j->thread.join();
        j->whole.reset();
        j->dry.reset();
        if (j->problem.isNotEmpty() && trouble.isEmpty()) { trouble = j->item.file.getFileName() + ": " + j->problem; stop = true; }
    }
    const int most = juce::jlimit (1, kTogether, juce::SystemStats::getNumPhysicalCpus() - 1);
    for (auto& j : jobs)
    {
        if (j->started || stop || running >= most) continue;
        if (j->item.part != music)
        {
            j->whole = makeProcessor (j->item.part, false);
            if (options.separateSpace) j->dry = makeProcessor (j->item.part, true);
        }
        j->started = true;
        ++running;
        j->thread = std::thread ([this, job = j.get()]
        {
            const juce::ScopedNoDenormals noDenormals;
            job->run (working, rate, length, options.tempo, stop);
            job->finished = true;
        });
    }
    if (running == 0) finish();
}

void StemExport::finish()
{
    stopTimer();
    for (const auto& j : jobs) written += j->files;
    jobs.clear();
    if (! stop)
    {
        const auto parent = working.getParentDirectory();
        target = parent.getChildFile ("Vocal Lab Stems");
        for (int i = 2; target.exists(); ++i) target = parent.getChildFile ("Vocal Lab Stems (" + juce::String (i) + ")");
        if (! working.moveFileTo (target)) target = working; // They are finished. Only the name is not.
    }
    else
    {
        working.deleteRecursively(); // Only what this export has written.
        written = 0;
    }
    working = juce::File();
}

} // namespace bgvl
