#include "Master/MasterEditor.h"

#include "MasterSignals.h"
#include "TestFramework.h"

#include <fstream>
#include <set>
#include <thread>

#if JUCE_WINDOWS
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#endif

using namespace bgvl;
using namespace bgvl::master;
using test::check;
using test::info;
using Phase = MasterProcessor::Phase;

namespace
{
    void prepare (MasterProcessor& p, double rate, int blockSize)
    {
        p.setRateAndBufferSizeDetails (rate, blockSize);
        p.prepareToPlay (rate, blockSize);
    }

    void pumpMessages (int rounds = 5)
    {
       #if JUCE_WINDOWS
        for (int i = 0; i < rounds; ++i)
        {
            MSG m;
            while (PeekMessageW (&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage (&m); DispatchMessageW (&m); }
            juce::Thread::sleep (2);
        }
       #endif
    }

    /// Lets the plugin work until it is ready, or gives up.
    bool waitFor (MasterProcessor& p, const std::function<bool()>& done, double seconds = 40.0)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + 1000.0 * seconds;
        while (juce::Time::getMillisecondCounterHiRes() < end) { pumpMessages (1); if (done()) return true; }
        info ("gave up in phase %d: %s", (int) p.phase(), p.problem().toRawUTF8());
        return false;
    }
    bool waitUntilReady (MasterProcessor& p) { return waitFor (p, [&p] { return p.phase() == Phase::ready && p.hasReport() && ! p.isEstimate(); }); }

    struct Folder
    {
        juce::File path = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bgmaster_test_" + juce::Uuid().toString());
        Folder() { path.createDirectory(); }
        ~Folder() { path.deleteRecursively(); }
    };

    juce::File writeWav (const juce::File& file, const Song& song, int bits = 24, int channels = 2)
    {
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (song.rate).withNumChannels (channels).withBitsPerSample (bits));
        const float* const data[] = { song.channels[0].data(), song.channels[1].data() };
        writer->writeFromFloatArrays (data, channels, (int) song.length());
        return file;
    }

    Song readWav (const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        Song s;
        if (reader == nullptr) return s;
        s.rate = reader->sampleRate;
        for (auto& c : s.channels) c.resize ((std::size_t) reader->lengthInSamples);
        float* const data[] = { s.channels[0].data(), s.channels[1].data() };
        juce::AudioBuffer<float> all (data, 2, (int) s.length());
        reader->read (&all, 0, all.getNumSamples(), 0, true, true);
        return s;
    }

    struct Reading { double loudness, truePeak; };
    Reading read (const Song& song)
    {
        LoudnessMeter m;
        m.prepare (song.rate, false);
        AudioBlock b;
        b.numChannels = 2;
        auto copy = song;
        for (std::size_t at = 0; at < song.length(); at += kControlInterval)
        {
            b.numSamples = (int) std::min<std::size_t> (kControlInterval, song.length() - at);
            b.channels = { copy.channels[0].data() + at, copy.channels[1].data() + at };
            m.process (b);
        }
        return { m.integrated, std::max (referenceTruePeak (song.channels[0]), referenceTruePeak (song.channels[1])) };
    }

    Song play (MasterProcessor& p, const Song& in, int blockSize = 512, juce::AudioPlayHead* head = nullptr, const std::function<void (std::size_t)>& between = {})
    {
        Song out = in;
        juce::MidiBuffer midi;
        for (std::size_t at = 0; at < in.length(); at += (std::size_t) blockSize)
        {
            float* const data[] = { out.channels[0].data() + at, out.channels[1].data() + at };
            juce::AudioBuffer<float> block (data, 2, (int) std::min ((std::size_t) blockSize, in.length() - at));
            p.setPlayHead (head);
            if (between) between (at);
            p.processBlock (block, midi);
        }
        return out;
    }

    struct PlayHead final : juce::AudioPlayHead
    {
        bool playing = true;
        std::int64_t at = 0;
        juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setIsPlaying (playing); i.setTimeInSamples (at); return i; }
    };

    std::vector<SlotParameter*> allParameters (MasterProcessor& p)
    {
        std::vector<SlotParameter*> all;
        for (auto* q : p.getParameters()) all.push_back (dynamic_cast<SlotParameter*> (q));
        return all;
    }

    void savePicture (juce::Component& c, const char* name)
    {
        const auto folder = juce::SystemStats::getEnvironmentVariable ("BGVL_PICTURES", {});
        if (folder.isEmpty()) return;
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 1.5f);
        juce::FileOutputStream out (juce::File (folder).getChildFile (juce::String (name) + ".png"));
        out.setPosition (0);
        out.truncate();
        juce::PNGImageFormat().writeImageToStream (image, out);
    }
}

TEST_GROUP ("m-parameters")
{
    MasterProcessor p;
    juce::StringArray lines;
    std::set<juce::String> ids;
    for (auto* q : allParameters (p))
    {
        const auto& s = q->spec();
        juce::StringArray choices;
        for (const auto& c : s.choices) choices.add (c);
        ids.insert (q->getParameterID());
        lines.add (q->getParameterID() + " | " + juce::String (s.min) + " .. " + juce::String (s.max) + (s.scale == ParamSpec::Scale::logarithmic ? " log" : " lin")
                   + (choices.isEmpty() ? juce::String() : " | " + choices.joinIntoString (", ")));
    }
    check ((int) ids.size() == lines.size(), "%d parameters, every ID is unique", lines.size());

    // Released parameters must never change. Write the file once, then only add to it.
    const juce::File contract { juce::String (BGVL_TEST_DIR) + "/master_parameter_contract.txt" };
    if (juce::SystemStats::getEnvironmentVariable ("BGVL_WRITE_CONTRACT", {}).isNotEmpty() && ! contract.existsAsFile()) contract.replaceWithText (lines.joinIntoString ("\n") + "\n", false, false, "\n");
    juce::StringArray wanted;
    contract.readLines (wanted);
    wanted.removeEmptyStrings();
    int missing = 0;
    for (const auto& w : wanted) if (! lines.contains (w)) { ++missing; info ("changed or gone: %s", w.toRawUTF8()); }
    check (wanted.size() == lines.size() && missing == 0, "all %d parameters are as released", wanted.size());

    std::set<juce::String> seen;
    for (const auto& d : destinations())
    {
        seen.insert (d.id);
        const auto t = p.parameter (loudnessStage, Limiter::target).spec(), c = p.parameter (loudnessStage, Limiter::ceiling).spec();
        if (t.clamp (d.target) != d.target || c.clamp (d.ceiling) != d.ceiling) check (false, "%s asks for values out of range", d.name.toRawUTF8());
    }
    check (seen.size() == destinations().size(), "%d destinations", (int) seen.size());
    seen.clear();
    int outOfRange = 0;
    for (const auto& s : styles())
    {
        seen.insert (s.id);
        for (const auto& v : s.values) if (p.parameter (v.stage, v.parameter).spec().clamp (v.value) != v.value) { ++outOfRange; info ("%s: %s = %g", s.name.toRawUTF8(), p.parameter (v.stage, v.parameter).getParameterID().toRawUTF8(), v.value); }
    }
    check (seen.size() == styles().size() && outOfRange == 0, "%d styles, all values within range", (int) seen.size());
}

TEST_GROUP ("m-session")
{
    std::mt19937 rng (4);
    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    MasterProcessor a;
    a.chooseDestination ("ebu");
    a.chooseStyle ("rock");
    a.setStrength (0.7f);
    for (auto* q : allParameters (a)) if (q->getParameterID() != "bypass") q->setValueNotifyingHost (u (rng));
    a.advancedView = true;
    a.setOrder ({ widthStage, warmthStage, toneStage, glueStage });
    juce::MemoryBlock state;
    a.getStateInformation (state);
    MasterProcessor b;
    b.setStateInformation (state.getData(), (int) state.getSize());
    check (a.chain().values() == b.chain().values(), "every value survives a saved project, bit for bit");
    check (b.destinationId() == "ebu" && b.styleId() == "rock" && b.strength() == 0.7f && b.advancedView, "so do destination, style, strength and view");
    check (b.order() == Order { widthStage, warmthStage, toneStage, glueStage }, "and the order of the stages");

    // Unknown things from a newer version, and missing ones from an older version.
    const juce::String text = "<BGMASTERLAB schema=\"9\" destination=\"mars\" style=\"polka\"><params><p id=\"tone.low_gain\" v=\"3\"/><p id=\"new.thing\" v=\"1\"/></params></BGMASTERLAB>";
    juce::MemoryBlock strange;
    juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (text), strange);
    b.setStateInformation (strange.getData(), (int) strange.getSize());
    check (b.parameter (toneStage, ToneEq::lowGain).natural() == 3.0f && b.parameter (glueStage, Glue::threshold).natural() == b.parameter (glueStage, Glue::threshold).spec().def && b.destinationId() == "custom",
           "unknown and missing entries do no harm");
    check (b.order() == kUsualOrder && b.isUsualPath(), "a project from before there was a signal path gets the usual one");
    for (const char* order : { "tone tone glue width", "tone glue", "width warmth glue moon", "input glue tone width" })
    {
        juce::AudioProcessor::copyXmlToBinary (*juce::parseXML ("<BGMASTERLAB order=\"" + juce::String (order) + "\"/>"), strange);
        b.setStateInformation (strange.getData(), (int) strange.getSize());
        if (b.order() != kUsualOrder) check (false, "\"%s\" was taken for an order", order);
    }
    check (true, "an order that is none is ignored");
    const auto before = b.chain().values();
    b.setStateInformation ("nonsense", 8);
    check (b.chain().values() == before, "damaged data is ignored");
}

TEST_GROUP ("m-file")
{
    const Folder folder;
    const auto song = makeSong (24.0, 44100.0, 0.5);
    const auto file = writeWav (folder.path.getChildFile ("My Song.wav"), song);
    MasterProcessor p;
    prepare (p, 44100.0, 512);
    p.openSong (file);
    check (waitUntilReady (p) && p.songName() == "My Song", "a file is opened and mastered by itself");
    auto r = p.report();
    check (r.reached && std::abs (r.loudness + 14.0f) < 0.1f, "to %.2f LUFS, %.2f dBTP", r.loudness, r.truePeak);

    const struct { const char* id; float target, ceiling; } goals[] = { { "ebu", -23.0f, -1.0f }, { "atsc", -24.0f, -2.0f }, { "applemusic", -16.0f, -1.0f }, { "club", -8.0f, -0.5f }, { "spotify", -14.0f, -1.0f } };
    p.chooseStyle ("pop");
    for (const auto& g : goals)
    {
        p.chooseDestination (g.id);
        const bool ready = waitUntilReady (p);
        const auto target = folder.path.getChildFile (p.suggestedFileName());
        p.saveMaster (target);
        const bool saved = waitFor (p, [&p] { return p.phase() == Phase::ready; }) && p.lastSaved() == target;
        const auto result = readWav (target);
        const auto m = read (result);
        check (ready && saved && result.length() == song.length() && std::abs (m.loudness - g.target) <= 0.1 && m.truePeak <= g.ceiling + 0.1,
               "%s: %.2f LUFS, %.2f dBTP in the saved file", target.getFileName().toRawUTF8(), m.loudness, m.truePeak);
    }

    // What the DAW plays is the same master.
    {
        MasterProcessor q;
        prepare (q, 44100.0, 512);
        juce::MemoryBlock state;
        p.getStateInformation (state);
        q.setStateInformation (state.getData(), (int) state.getSize());
        check (q.hasReport() && ! q.isEstimate() && q.report().loudness == p.report().loudness, "a reopened project still knows its result");
        const auto m = read (play (q, song));
        check (std::abs (m.loudness + 14.0) <= 0.15 && m.truePeak <= -0.9, "played through the plugin: %.2f LUFS, %.2f dBTP", m.loudness, m.truePeak);
    }

    // Levels set by hand stay, until something else is changed.
    auto& push = p.parameter (loudnessStage, Limiter::push);
    push.beginChangeGesture();
    push.setNatural (push.natural() + 2.0f);
    push.endChangeGesture();
    pumpMessages (300);
    check (! p.hasReport() && p.phase() == Phase::ready, "a level set by hand is respected");
    p.setStrength (1.5f);
    check (waitUntilReady (p) && std::abs (p.report().loudness + 14.0f) < 0.1f, "a change of strength lands on the target again (%.2f LUFS)", p.report().loudness);

    // Playing the song from the plugin, also when the sound card runs at another rate.
    for (const double rate : { 44100.0, 48000.0 })
    {
        prepare (p, rate, 480);
        p.play (true);
        Song silence;
        silence.rate = rate;
        for (auto& c : silence.channels) c.assign ((std::size_t) (24.0 * rate), 0.0f);
        const auto out = play (p, silence, 480);
        const auto m = read (out);
        check (std::abs (m.loudness + 14.0) < 0.2 && m.truePeak < -0.7, "played at %.1f kHz: %.2f LUFS, %.2f dBTP", rate / 1000, m.loudness, m.truePeak);
        p.play (false);
    }

    // The fair comparison.
    prepare (p, 44100.0, 512);
    p.updateOriginalGain();
    p.chain().hearOriginal = true;
    const auto original = read (play (p, song));
    check (std::abs (original.loudness + p.originalStaysQuieterBy() + 14.0) < 0.2, "the original is heard at %.2f LUFS, %.2f below the master as the window says", original.loudness, p.originalStaysQuieterBy());
    p.chain().hearOriginal = false;

    // Files that cannot work.
    const auto text = folder.path.getChildFile ("text.wav");
    text.replaceWithText ("this is no audio");
    p.openSong (text);
    const bool refused = waitFor (p, [&p] { return p.problem().isNotEmpty(); });
    check (refused && p.phase() == Phase::ready && p.songName() == "My Song", "not audio: \"%s\" The song before stays", p.problem().toRawUTF8());
    Song quiet;
    quiet.rate = 48000.0;
    for (auto& c : quiet.channels) c.assign (48000 * 4, 0.0f);
    p.openSong (writeWav (folder.path.getChildFile ("silence.wav"), quiet));
    const bool silenceRefused = waitFor (p, [&p] { return p.problem().isNotEmpty(); });
    check (silenceRefused, "silence: \"%s\"", p.problem().toRawUTF8());
    auto mono = makeSong (8.0, 48000.0, 0.5);
    p.openSong (writeWav (folder.path.getChildFile ("mono.wav"), mono, 16, 1));
    check (waitUntilReady (p) && p.song()->channels[0] == p.song()->channels[1], "a mono file works on both sides");
    // Other kinds of files, if a folder with some is given.
    if (const auto more = juce::SystemStats::getEnvironmentVariable ("BGVL_FILES", {}); more.isNotEmpty())
        for (const auto& f : juce::File (more).findChildFiles (juce::File::findFiles, false))
        {
            p.openSong (f);
            const bool ready = waitUntilReady (p);
            check (ready && std::abs (p.report().loudness + 14.0f) < 0.1f, "%s: the mix has %.1f LUFS, the master %.2f", f.getFileName().toRawUTF8(), p.report().inputLoudness, p.report().loudness);
        }
    p.saveMaster (folder.path.getChildFile ("no such folder/x.wav"));
    const bool finished = waitFor (p, [&p] { return p.phase() == Phase::ready; });
    check (finished && p.problem().isNotEmpty(), "a place that cannot be written to: \"%s\"", p.problem().toRawUTF8());
    p.openSong (file);
    p.closeSong();
    pumpMessages (100);
    check (p.phase() == Phase::empty && p.song() == nullptr, "closing while it loads");
    p.openSong (file); // Destroyed while working.
}

TEST_GROUP ("m-listen")
{
    const auto song = makeSong (20.0, 48000.0, 0.4);
    MasterProcessor p;
    prepare (p, 48000.0, 480);
    PlayHead head;
    head.playing = false;
    Song waiting = song;
    for (auto& c : waiting.channels) c.resize (48000);

    p.startListening();
    play (p, waiting, 480, &head);
    pumpMessages (60);
    check (p.phase() == Phase::waiting, "it waits until the DAW plays");
    head.playing = true;
    head.at = 0;
    play (p, song, 480, &head, [&] (std::size_t at) { head.at = (std::int64_t) at; if (at % 48000 == 0) pumpMessages (15); });
    check (p.phase() == Phase::listening && std::abs (p.heardSeconds() - 20.0) < 2.0, "it listens (%.1f s so far)", p.heardSeconds());
    head.playing = false;
    play (p, waiting, 480, &head);
    check (waitUntilReady (p), "when the DAW stops, the levels are set");
    check (p.song()->length() == song.length() && p.song()->channels[0] == song.channels[0] && p.song()->channels[1] == song.channels[1], "the song was remembered bit for bit");
    check (p.report().reached && ! p.canPlay(), "result: %.2f LUFS, %.2f dBTP", p.report().loudness, p.report().truePeak);

    // Loop: only the first pass counts.
    p.startListening();
    head.playing = true;
    play (p, song, 480, &head, [&] (std::size_t at) { head.at = (std::int64_t) at; if (at % 48000 == 0) pumpMessages (15); });
    play (p, waiting, 480, &head, [&] (std::size_t at) { head.at = (std::int64_t) at; });
    check (waitUntilReady (p) && p.song()->length() == song.length(), "a loop ends the listening at the jump");

    // A host without a transport.
    p.startListening();
    Song tail = song;
    for (auto& c : tail.channels) c.assign (48000 * 4, 0.0f);
    play (p, waiting, 480, nullptr, [&] (std::size_t at) { if (at % 48000 == 0) pumpMessages (15); });
    play (p, song, 480, nullptr, [&] (std::size_t at) { if (at % 48000 == 0) pumpMessages (15); });
    play (p, tail, 480, nullptr);
    check (waitUntilReady (p) && std::abs (p.report().loudness + 14.0f) < 0.1f, "without a transport it ends after three silent seconds");

    // Without the song: the change of target is carried over and marked as an estimate.
    p.closeSong();
    const float before = p.parameter (loudnessStage, Limiter::push).natural();
    p.chooseDestination ("ebu");
    check (p.isEstimate() && std::abs (p.parameter (loudnessStage, Limiter::push).natural() - before + 9.0f) < 0.01f, "another destination without the song: the push follows, marked as an estimate");

    p.startListening();
    head.playing = true;
    play (p, waiting, 480, &head, [&] (std::size_t at) { head.at = (std::int64_t) at; });
    p.finishListening();
    check (p.phase() == Phase::empty && p.problem().isNotEmpty(), "one second: \"%s\"", p.problem().toRawUTF8());
}

TEST_GROUP ("m-link")
{
    using link::Member;
    // The chords of a song in A minor, so that there is a key to find.
    Song song;
    song.rate = 48000.0;
    for (auto& c : song.channels) c.resize (48000 * 12);
    const int roots[] = { -12, -7, -5, -12 };
    for (std::size_t i = 0; i < song.length(); ++i)
    {
        const double t = (double) i / song.rate;
        double x = 0.0;
        for (const int step : { -24, 0, 3, 7 })
            for (int h = 1; h <= 4; ++h) x += 0.05 / h * std::sin (2.0 * sig::kPi * h * t * 440.0 * std::pow (2.0, (roots[(int) (t / 2.0) % 4] + step) / 12.0));
        for (auto& c : song.channels) c[i] = (float) x;
    }
    MasterProcessor p;
    prepare (p, 48000.0, 480);
    p.syncWithVocals();
    check (p.vocals().count == 0 && ! p.songKey() && ! p.vocalHasChanged(), "alone: no vocal, no key, no notice");

    auto voice = std::make_unique<Member> (Member::Kind::voice);
    voice->publishGain (-1.5f);
    p.syncWithVocals();
    check (p.vocals().count == 1 && std::abs (p.vocals().gainDb + 1.5f) < 0.01f && voice->partners() == 1, "connected to one vocal at %.1f dB", p.vocals().gainDb);

    PlayHead head;
    const auto listen = [&] (const std::function<void (std::size_t)>& during = {})
    {
        p.startListening();
        head.playing = true;
        play (p, song, 480, &head, [&] (std::size_t at) { head.at = (std::int64_t) at; if (at % 48000 == 0) pumpMessages (60); if (during) during (at); });
        head.playing = false;
        Song stopped = song;
        for (auto& c : stopped.channels) c.resize (4800);
        play (p, stopped, 480, &head);
        return waitUntilReady (p) && waitFor (p, [&] { return p.songKey() || p.isKeyUnclear(); });
    };
    const bool heard = listen();
    check (heard && p.songKey() == SongKey { 9, true } && voice->songKey() == p.songKey(), "the song is heard, and the vocal is told its key: %s", p.songKey() ? p.songKey()->text().c_str() : "none");
    p.syncWithVocals();
    check (! p.vocalHasChanged(), "right after listening nothing is out of date");

    std::unique_ptr<juce::AudioProcessorEditor> window (p.createEditorAndMakeActive());
    window->setSize (ui::MasterEditor::kBaseWidth, ui::MasterEditor::kBaseHeight);
    auto& e = dynamic_cast<ui::MasterEditor&> (*window);
    const std::function<juce::Button* (juce::Component&, const juce::String&)> find = [&] (juce::Component& parent, const juce::String& title) -> juce::Button*
    {
        for (auto* c : parent.getChildren())
        {
            if (auto* const b = dynamic_cast<juce::Button*> (c); b != nullptr && b->isVisible() && (b->getTitle() == title || b->getButtonText() == title)) return b;
            if (auto* const inside = find (*c, title)) return inside;
        }
        return nullptr;
    };
    e.refresh (0.2);
    check (find (e, "Vocal changed, listen again") == nullptr, "and the window says nothing");
    auto* const louder = find (e, "Vocal louder");
    auto* const quieter = find (e, "Vocal quieter");
    check (louder != nullptr && quieter != nullptr, "louder and quieter are there");
    if (louder != nullptr && quieter != nullptr) { louder->onClick(); louder->onClick(); quieter->onClick(); }
    const float by = voice->takeNudge();
    check (std::abs (by - 0.5f) < 1.0e-4f, "twice louder, once quieter: %+.1f dB for the vocal", by);

    voice->voiceChanged();
    p.syncWithVocals();
    e.refresh (0.2);
    savePicture (e, "master_link");
    check (p.vocalHasChanged() && find (e, "Vocal changed, listen again") != nullptr, "the vocal changes: \"Vocal changed, listen again\"");

    juce::MemoryBlock state;
    p.getStateInformation (state);
    {
        MasterProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        q.syncWithVocals();
        check (q.vocalHasChanged() && q.songKey() == SongKey { 9, true }, "key and notice are saved with the project");
    }
    const bool again = listen();
    p.syncWithVocals();
    check (again && ! p.vocalHasChanged(), "after listening again the notice is gone");
    p.getStateInformation (state);
    {
        MasterProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        q.syncWithVocals();
        Member late (Member::Kind::voice);
        q.syncWithVocals();
        check (! q.vocalHasChanged(), "vocals that arrive while a project opens are no change");
        late.voiceChanged();
        q.syncWithVocals();
        check (q.vocalHasChanged(), "but what the user does then is");
        p.syncWithVocals();
        check (p.vocalHasChanged(), "a vocal that is added to a song that was heard is a change");
    }
    const bool during = listen ([&] (std::size_t at) { if (at == 480 * 600) voice->voiceChanged(); });
    p.syncWithVocals();
    check (during && p.vocalHasChanged(), "a change in the middle of the listening is noticed");

    // A finished file has nothing to do with the vocal in this project.
    const Folder folder;
    p.openSong (writeWav (folder.path.getChildFile ("Mix.wav"), song));
    const bool opened = waitUntilReady (p) && waitFor (p, [&] { return p.songKey().has_value(); });
    voice->voiceChanged();
    p.syncWithVocals();
    check (opened && p.songKey() == SongKey { 9, true } && ! p.vocalHasChanged(), "an opened file has its key found too, and gives no notice");

    // A settings change ends the background work. The key must still be found.
    p.openSong (folder.path.getChildFile ("Mix.wav"));
    waitFor (p, [&] { return p.phase() == Phase::working; });
    p.chooseDestination ("ebu");
    p.chooseStyle ("rock");
    check (waitUntilReady (p) && waitFor (p, [&] { return p.songKey().has_value(); }), "the key is found although the settings changed meanwhile");

    voice.reset();
    p.syncWithVocals();
    e.refresh (0.2);
    check (p.vocals().count == 0 && find (e, "Vocal louder") == nullptr, "without a vocal the controls go away");
    p.editorBeingDeleted (window.get());
}

TEST_GROUP ("m-styles")
{
    // Every style lands on its target without being crushed, and none changes the loudness it was asked for.
    const auto song = makeSong (17.0, 44100.0, 0.5);
    Chain example;
    const auto base = example.values();
    std::vector<std::vector<float>> spectra;
    int good = 0;
    float mostLost = 0.0f;
    for (const auto& s : styles())
        for (const float strength : { 1.0f, 1.5f })
        {
            auto values = withStyle (base, s, strength);
            Mastering m;
            Report r;
            m.solve (song, values, r);
            const bool ok = r.reached && r.truePeak <= -0.99f;
            good += ok;
            mostLost = std::max (mostLost, r.lost);
            if (! ok || strength == 1.0f) info ("%-13s %.2f LUFS, %.2f dBTP, range %.1f LU, limiter took %.1f LU", s.name.toRawUTF8(), r.loudness, r.truePeak, r.range, r.lost);
            if (strength == 1.0f) spectra.push_back (values);
        }
    check (good == 2 * (int) styles().size(), "%d of %d land on -14 LUFS under -1 dBTP, at 100 and at 150 %% strength", good, 2 * (int) styles().size());
    check (mostLost < 3.0f, "none is crushed for streaming: the limiter takes at most %.1f LU", mostLost);
    int same = 0;
    for (std::size_t i = 0; i < styles().size(); ++i) for (std::size_t j = 0; j < i; ++j) { auto a = withStyle (base, styles()[i], 1.0f), b = withStyle (base, styles()[j], 1.0f); same += a == b; }
    check (same == 0, "no two styles are the same");

    int wrong = 0;
    for (const auto& s : styles())
    {
        const auto neutral = withStyle (base, s, 0.0f);
        const auto at = [&] (int stage, int i) { return neutral[(std::size_t) Mastering::indexOf (stage, i)]; };
        wrong += at (toneStage, ToneEq::lowGain) != 0.0f || at (toneStage, ToneEq::airGain) != 0.0f || at (glueStage, Glue::amount) != 0.0f || at (warmthStage, Warmth::amount) != 0.0f || at (widthStage, Width::width) != 100.0f;
    }
    check (wrong == 0, "strength 0 leaves nothing of the style but the low cut and the mono bass");

    MasterProcessor p;
    p.chooseStyle ("warm");
    const auto warm = p.chain().values();
    for (const float x : { 0.0f, 1.5f, 0.3f, 1.0f }) p.setStrength (x);
    check (p.chain().values() == warm && ! p.isStyleEdited(), "strength there and back gives exactly the same settings");
    p.choosePath (MasterProcessor::paths()[2]);
    p.setOrder ({ glueStage, warmthStage, toneStage, widthStage });
    p.chooseStyle ("pop");
    p.setStrength (0.4f);
    check (p.parameter (glueStage, Glue::route).natural() == 1.0f && p.order()[0] == glueStage && ! p.isUsualPath() && ! p.isStyleEdited(), "the signal path stays when another style is chosen");
    p.choosePath (MasterProcessor::paths()[0]);
    check (p.isUsualPath(), "and one choice brings back the usual one");
}

TEST_GROUP ("m-editor")
{
    const Folder folder;
    MasterProcessor p;
    prepare (p, 48000.0, 480);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditorIfNeeded());
    auto& e = dynamic_cast<ui::MasterEditor&> (*editor);
    e.setSize (ui::MasterEditor::kBaseWidth, ui::MasterEditor::kBaseHeight);
    e.refresh (0.02);
    savePicture (e, "master_start");
    check (e.results().content().state == ui::ResultView::State::waiting, "at the start: \"%s\"", e.results().content().title.toRawUTF8());

    auto song = makeSong (32.0, 48000.0, 0.5);
    e.filesDropped ({ writeWav (folder.path.getChildFile ("Summer Demo.wav"), song).getFullPathName() }, 0, 0);
    check (waitUntilReady (p), "a dropped file is opened");

    /// Presses a button the way a person does.
    const auto press = [&] (const juce::String& name)
    {
        std::function<juce::Button* (juce::Component&)> find = [&] (juce::Component& c) -> juce::Button*
        {
            for (auto* child : c.getChildren())
            {
                if (auto* const b = dynamic_cast<juce::Button*> (child); b != nullptr && b->isVisible() && (b->getName() == name || b->getButtonText() == name)) return b;
                if (auto* const inside = find (*child)) return inside;
            }
            return nullptr;
        };
        auto* const b = find (e);
        if (b == nullptr || ! b->isEnabled()) { check (false, "no button \"%s\" to press", name.toRawUTF8()); return; }
        if (b->getClickingTogglesState()) b->setToggleState (! b->getToggleState(), juce::sendNotificationSync);
        else if (b->onClick) b->onClick();
    };
    e.refresh (0.2);
    press ("Spotify");
    press ("Trap & Drill");
    waitUntilReady (p);
    e.refresh (0.2);
    check (p.destinationId() == "spotify" && p.styleId() == "trap", "tiles choose destination and style");
    check (e.results().content().state == ui::ResultView::State::good && e.results().content().title == "Ready for Spotify", "\"%s\" %s LUFS", e.results().content().title.toRawUTF8(), e.results().content().loudness.toRawUTF8());

    press ("Play");
    Song silence = song;
    for (auto& c : silence.channels) std::fill (c.begin(), c.end(), 0.0f);
    int frames = 0;
    for (auto& c : silence.channels) c.resize (48000 * 14);
    play (p, silence, 480, nullptr, [&] (std::size_t at) { if (at % 960 == 0) { e.refresh (0.02); ++frames; } });
    savePicture (e, "master_simple");
    e.showAdvanced (true);
    for (int i = 0; i < 5; ++i) e.refresh (0.02);
    savePicture (e, "master_advanced");
    check (p.isPlaying(), "the song plays from the window");
    press ("Hear Original");
const float gain = gainToDb (p.chain().originalGain), wanted = p.report().loudness - p.report().inputLoudness;
    check (p.chain().hearOriginal && std::abs (gain + p.originalStaysQuieterBy() - wanted) < 0.01f && gain + p.report().inputPeak < 0.01f,
           "Hear Original plays the mix %.1f dB louder of %.1f: \"%s\"", gain, wanted, e.results().content().text.toRawUTF8());
    press ("Hear Original");
    press ("Stop");
    {
        // The path, by hand: put Warmth in front, glue only the middle, half of it.
        std::function<juce::Component* (juce::Component&, const juce::String&)> titled = [&] (juce::Component& c, const juce::String& title) -> juce::Component*
        {
            for (auto* child : c.getChildren()) { if (child->getTitle() == title) return child; if (auto* const inside = titled (*child, title)) return inside; }
            return nullptr;
        };
        auto *const warmth = titled (e, "Warmth in the path"), *const tone = titled (e, "Tone in the path"), *const mid = titled (e, "Glue mid"), *const mix = titled (e, "Glue Mix");
        check (warmth != nullptr && tone != nullptr && mid != nullptr && mix != nullptr, "every stage can be taken hold of");
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto event = [&] (juce::Component& c, juce::Point<float> at, juce::Point<float> down, bool moved)
        {
            const auto t = juce::Time::getCurrentTime();
            return juce::MouseEvent (source, at, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, t, down, t, 1, moved);
        };
        const juce::Point<float> grab { 20.0f, 10.0f };
        const float way = (float) (tone->getX() - warmth->getX());
        warmth->mouseDown (event (*warmth, grab, grab, false));
        for (int i = 1; i <= 10; ++i)
        {
            warmth->mouseDrag (event (*warmth, grab.translated (0.1f * way, 0.0f), grab, true));
        }
        warmth->mouseUp (event (*warmth, grab, grab, true));
        check (p.order() == Order { warmthStage, toneStage, glueStage, widthStage }, "a stage is dragged to another place");
        dynamic_cast<juce::Button&> (*mid).onClick();
        p.parameter (glueStage, Glue::mix).setNatural (50.0f);
        const bool again = waitUntilReady (p);
        check (again && p.report().reached && p.parameter (glueStage, Glue::route).natural() == 1.0f, "the song is mastered again along the new path: %.2f LUFS", p.report().loudness);

        // A darker song with less bass as the model.
        Chain other;
        other[glueStage].set (Glue::on, 0.0f);
        other[toneStage].set (ToneEq::lowGain, -4.0f);
        other[toneStage].set (ToneEq::airGain, -5.0f);
        Song model;
        Mastering().render (song, other.values(), model);
        p.matchTone (writeWav (folder.path.getChildFile ("Model.wav"), model));
        const bool matched = waitUntilReady (p); // First, because the order in which arguments are read is not fixed.
        check (matched && p.matchedTo() == "Model" && p.parameter (toneStage, ToneEq::airGain).natural() < -1.0f && p.report().reached,
               "tone matched to another song: low %+.1f, body %+.1f, presence %+.1f, air %+.1f dB, still %.2f LUFS", p.parameter (toneStage, ToneEq::lowGain).natural(), p.parameter (toneStage, ToneEq::bodyGain).natural(),
               p.parameter (toneStage, ToneEq::presenceGain).natural(), p.parameter (toneStage, ToneEq::airGain).natural(), p.report().loudness);
        for (int i = 0; i < 5; ++i) e.refresh (0.2);
        savePicture (e, "master_path");
        p.matchTone (folder.path.getChildFile ("missing.wav"));
        const bool answered = waitUntilReady (p);
        check (answered && p.problem().isNotEmpty() && p.matchedTo() == "Model", "a model that cannot be read: \"%s\"", p.problem().toRawUTF8());
    }
    e.showAdvanced (false);

    press ("EBU R128 Ad");
    waitUntilReady (p);
    e.refresh (0.2);
    const auto ad = e.results().content();
    check (ad.lines.size() == 5, "the rule for ads adds the loudest three seconds: %s, \"%s\"", ad.lines[2].value.toRawUTF8(), ad.title.toRawUTF8());
    press ("Club & DJ");
    waitUntilReady (p);
    e.refresh (0.2);
    savePicture (e, "master_loud");
    info ("Club: \"%s\" %s", e.results().content().title.toRawUTF8(), e.results().content().text.toRawUTF8());
    press ("Custom");
    check (p.advancedView, "Custom opens the view with the numbers");
    waitUntilReady (p);

    press ("Close Song");
    e.refresh (0.2);
    press ("Listen");
    e.refresh (0.2);
    savePicture (e, "master_listen");
    check (p.phase() == Phase::waiting, "Listen waits for the DAW");
    press ("Cancel");

    for (const auto& [w, h] : { std::pair { 702, 474 }, std::pair { 2160, 1460 } }) { e.setSize (w, h); e.refresh (0.02); e.createComponentSnapshot (e.getLocalBounds()); }
    check (true, "smallest and largest window are drawn");
    p.editorBeingDeleted (editor.get());
    editor.reset();
    for (int i = 0; i < 10; ++i) { std::unique_ptr<juce::AudioProcessorEditor> again (p.createEditorIfNeeded()); p.editorBeingDeleted (again.get()); }
    check (true, "the window opens and closes ten times");
}

TEST_GROUP ("m-host")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        MasterProcessor p;
        prepare (p, rate, 333);
        const auto song = makeSong (2.0, rate, 0.5);
        const auto late = (std::size_t) p.getLatencySamples();
        p.bypassParameter().setValueNotifyingHost (1.0f);
        const auto out = play (p, song, 333);
        check (std::equal (song.channels[0].begin(), song.channels[0].end() - (std::ptrdiff_t) late, out.channels[0].begin() + (std::ptrdiff_t) late), "%.1f kHz: bypass is bit for bit the input, %d samples late as reported", rate / 1000, (int) late);
    }
    {
        MasterProcessor p;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (juce::AudioChannelSet::mono());
        layout.outputBuses.add (juce::AudioChannelSet::stereo());
        check (p.setBusesLayout (layout), "a mono track with a stereo output is accepted");
        prepare (p, 48000.0, 256);
        const auto song = makeSong (2.0, 48000.0, 0.5);
        Song in = song;
        std::fill (in.channels[1].begin(), in.channels[1].end(), 0.0f);
        const auto out = play (p, in, 256);
        check (out.channels[0] == out.channels[1] && read (out).loudness > -40.0, "and sounds on both sides");
    }

    // Audio, interface and host all at once.
    MasterProcessor p;
    prepare (p, 48000.0, 256);
    const Folder folder;
    const auto song = makeSong (10.0, 48000.0, 0.5);
    const auto file = writeWav (folder.path.getChildFile ("a.wav"), song);
    std::atomic<bool> stop { false };
    std::atomic<int> bad { 0 }, blocks { 0 };
    std::thread audio ([&]
    {
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> b (2, 256);
        for (std::size_t at = 0; ! stop; at = (at + 256) % (song.length() - 256), ++blocks)
        {
            for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, song.channels[(std::size_t) ch].data() + at, 256);
            p.processBlock (b, midi);
            const float m = b.getMagnitude (0, 256);
            if (! std::isfinite (m) || m > 1.0f) ++bad;
            if (blocks % 4 == 0) std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    });
    std::thread host ([&]
    {
        juce::MemoryBlock state;
        while (! stop) { p.getStateInformation (state); std::this_thread::sleep_for (std::chrono::milliseconds (3)); }
    });
    std::mt19937 rng (9);
    for (int i = 0; i < 120; ++i)
    {
        switch (rng() % 12)
        {
            case 0: p.openSong (file); break;
            case 1: p.closeSong(); break;
            case 2: p.startListening(); break;
            case 3: p.finishListening(); break;
            case 4: p.chooseDestination (destinations()[rng() % destinations().size()].id); break;
            case 5: p.chooseStyle (styles()[rng() % styles().size()].id); break;
            case 6: p.setStrength ((float) (rng() % 150) * 0.01f); break;
            case 7: p.play (rng() % 2 == 0); break;
            case 8: p.setPlayPosition (0.01 * (double) (rng() % 100)); break;
            case 9: { auto o = p.order(); std::shuffle (o.begin(), o.end(), rng); p.setOrder (o); break; }
            case 10: p.choosePath (MasterProcessor::paths()[rng() % MasterProcessor::paths().size()]); break;
            case 11: p.matchTone (file); break;
        }
        pumpMessages ((int) (rng() % 40));
    }
    stop = true;
    audio.join();
    host.join();
    check (bad == 0 && blocks > 500, "120 random actions while audio runs: %d blocks, none broken", blocks.load());
}

namespace
{
    /// In debug builds, JUCE reports misuse and leaks here.
    struct AssertionLog final : juce::Logger
    {
        void logMessage (const juce::String& message) override
        {
            if (message.containsIgnoreCase ("assertion")) check (false, "%s", message.toRawUTF8()); else info ("%s", message.toRawUTF8());
        }
    };
    void reportCrash (void*)
    {
        std::printf ("  FAIL  crashed at:\n%s\n", juce::SystemStats::getStackBacktrace().toRawUTF8());
        std::fflush (stdout);
    }
}

int main (int argc, char** argv)
{
    juce::Logger::setCurrentLogger (new AssertionLog());
    juce::SystemStats::setApplicationCrashHandler (reportCrash);
    const juce::ScopedJuceInitialiser_GUI gui;
    return test::main (argc, argv);
}
