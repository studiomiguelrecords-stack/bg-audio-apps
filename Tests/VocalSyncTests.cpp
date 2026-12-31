// Vocal sync in the whole plugin, played by a stand-in for the host.

#include "Plugin/PluginProcessor.h"
#include "SyncSignals.h"
#include "TestFramework.h"
#include "UI/Editor.h"

#include <thread>

using namespace bgvl;
using test::check;
using test::info;
using Mode = VocalSync::Mode;
using State = VocalSync::State;

namespace
{
    constexpr double kRate = 48000.0;

    struct Transport final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setIsPlaying (playing);
            if (knows) p.setTimeInSamples (at);
            return p;
        }
        juce::int64 at = 0;
        bool playing = true, knows = true;
    };

    std::vector<float> samples (const sync::Recording& r)
    {
        std::vector<float> x (static_cast<std::size_t> (r.length()));
        r.read (0, 0, x.data(), static_cast<int> (x.size()));
        return x;
    }
    sync::Recording recording (const std::vector<float>& x, double rate = kRate)
    {
        sync::Recording r;
        r.rate = rate;
        r.write (0, 0, x.data(), static_cast<std::int64_t> (x.size()));
        return r;
    }

    /// One plugin and the voices that arrive on its inputs.
    struct Player
    {
        explicit Player (double r = kRate) : rate (r)
        {
            p.setQuality (Quality::live);
            p.setPlayHead (&transport);
            p.prepareToPlay (rate, 512);
            const int slot = p.modules().inputIndex(); // Nothing after the inputs, so that the result shows what came out of sync.
            (void) slot;
            p.setChainOrder ({});
        }
        ~Player() { p.setPlayHead (nullptr); }

        /// Plays from the start, in blocks of changing size. Returns the left output.
        std::vector<float> play (const std::vector<std::vector<float>>& voices, std::size_t from = 0)
        {
            std::size_t length = 0;
            for (const auto& v : voices) length = std::max (length, v.size());
            std::vector<float> out (length);
            juce::MidiBuffer midi;
            juce::AudioBuffer<float> buffer (p.getTotalNumInputChannels(), 700);
            int turn = 0;
            transport.playing = true;
            for (std::size_t at = from; at < length;)
            {
                const int n = static_cast<int> (std::min<std::size_t> (length - at, std::array { 512, 64, 700, 333 }[static_cast<std::size_t> (turn++ % 4)]));
                juce::AudioBuffer<float> now (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), n);
                now.clear();
                for (std::size_t v = 0; v < voices.size(); ++v)
                    for (int i = 0; i < n; ++i)
                        if (at + static_cast<std::size_t> (i) < voices[v].size())
                            for (int c = 0; c < 2; ++c) now.setSample (static_cast<int> (v) * 2 + c, i, voices[v][at + static_cast<std::size_t> (i)]);
                transport.at = static_cast<juce::int64> (at);
                p.processBlock (now, midi);
                std::copy_n (now.getReadPointer (0), n, out.begin() + static_cast<std::ptrdiff_t> (at));
                at += static_cast<std::size_t> (n);
                if (turn % 40 == 0) p.vocalSync().update(); // The window's thread, a few times a second.
            }
            transport.playing = false;
            buffer.clear();
            juce::AudioBuffer<float> rest (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), 256);
            p.processBlock (rest, midi);
            return out;
        }
        void settle()
        {
            for (int i = 0; i < 6000; ++i)
            {
                p.vocalSync().update();
                if (p.vocalSync().status().state == State::idle) return;
                juce::Thread::sleep (5);
            }
            check (false, "the work comes to an end");
        }

        const double rate;
        Transport transport;
        PluginProcessor p;
    };

    double distance (const std::vector<float>& lead, const std::vector<float>& voice, double part = 0.9, double rate = kRate)
    {
        // Heard with the same ear, but on what came out: how far would it still have to move?
        const std::atomic<bool> never { false };
        const auto t = sync::findTiming (recording (lead, rate), recording (voice, rate), never);
        std::vector<double> ms;
        for (std::size_t i = 0; i < t.offsets.size(); ++i)
            if (std::abs (voice[std::min (voice.size() - 1, static_cast<std::size_t> (static_cast<double> (i) * t.kStep * rate))]) > 0.002f) ms.push_back (1000.0 * std::abs (t.offsets[i]));
        std::sort (ms.begin(), ms.end());
        return ms.empty() ? -1.0 : ms[static_cast<std::size_t> (part * static_cast<double> (ms.size() - 1))];
    }

    struct Song
    {
        std::vector<Word> lead = words (24, 1), voice = performed (lead, 0.12, 7);
        std::vector<float> first = samples (sing (lead, kRate, 1.0, 1)), second = samples (sing (voice, kRate, 1.0, 2));
    };

    void learn (std::initializer_list<Player*> players, const std::vector<std::vector<std::vector<float>>>& voices)
    {
        (*players.begin())->p.vocalSync().listen();
        std::size_t n = 0;
        for (auto* const p : players) p->play (voices[n++]);
        (*players.begin())->p.vocalSync().finish();
        for (auto* const p : players) p->settle();
    }

    std::vector<juce::String> filesOf (const PluginProcessor& p)
    {
        std::vector<juce::String> names;
        for (const auto& f : p.captureSession().sync.files) if (f.isNotEmpty()) names.push_back (f);
        return names;
    }
    juce::File fileOf (const juce::String& name) { return VocalSync::folder().getChildFile (name + ".bgsync"); }

    /// A folder of its own for every test group.
    struct Tidy
    {
        Tidy() { VocalSync::useFolder (place); }
        ~Tidy() { place.deleteRecursively(); }
        void add (const PluginProcessor& p) { for (const auto& n : filesOf (p)) names.push_back (n); }
        const juce::File place = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bgvl sync test " + juce::Uuid().toString());
        std::vector<juce::String> names;
    };
}

TEST_GROUP ("sync")
{
    Tidy tidy;
    const Song song;
    Player plain, lead, voice;
    const auto asSung = plain.play ({ song.second });
    check (plain.p.captureSession().toXml()->getChildByName ("sync") == nullptr, "off by default, and the project says nothing about it");

    voice.p.vocalSync().setMode (Mode::follow);
    voice.p.vocalSync().listen();
    check (voice.p.vocalSync().status().state == State::idle && voice.p.vocalSync().status().problem.contains ("Lead"), "without a lead it says so");
    lead.p.vocalSync().setMode (Mode::lead);
    const auto s = lead.p.vocalSync().status();
    check (s.leads == 1 && s.followers == 1, "they find each other: %d lead, %d follower", s.leads, s.followers);

    const int latency = voice.p.getLatencySamples();
    voice.p.vocalSync().listen(); // From the follower. The lead listens as well.
    check (lead.p.vocalSync().status().state == State::waiting, "one press is enough for all");
    check (lead.play ({ song.first }).size() > 0 && voice.play ({ song.second }) == asSung, "while it listens, the sound is the same as ever");
    check (voice.p.vocalSync().status().state == State::hearing, "it has heard %.1f s", voice.p.vocalSync().status().seconds);
    juce::Thread::sleep (450);
    voice.p.vocalSync().update();
    check (voice.p.vocalSync().status().state == State::working || voice.p.vocalSync().status().hasResult(), "when the song stops it goes to work by itself");
    voice.settle();
    lead.settle();
    const auto r = voice.p.vocalSync().status().results[0];
    check (r.moved == r.phrases && r.phrases > 0 && voice.p.vocalSync().status().problem.isEmpty(), "%d of %d phrases follow", r.moved, r.phrases);

    const auto synced = voice.play ({ song.second });
    check (distance (song.first, synced) < 25.0 && distance (song.first, asSung) > 45.0, "nine tenths of the voice: within %.0f ms of the lead before, %.0f ms after", distance (song.first, asSung), distance (song.first, synced));
    check (voice.p.getLatencySamples() == latency && latency == plain.p.getLatencySamples(), "and no latency was added: %d samples", latency);
    check (! voice.p.vocalSync().status().changed, "the same recording is recognised");
    check (lead.play ({ song.first }) == plain.play ({ song.first }), "the lead is not touched");
    {
        const std::size_t middle = static_cast<std::size_t> (4.0 * kRate);
        const auto again = voice.play ({ song.second }, middle);
        double off = 0.0;
        for (std::size_t i = middle + 24000; i < again.size(); ++i) off = std::max (off, static_cast<double> (std::abs (again[i] - synced[i])));
        check (off < 1.0e-3, "from the middle of the song it is the same");
    }

    voice.p.vocalSync().setOn (false);
    check (voice.play ({ song.second }) == asSung, "Original is what was sung, bit for bit");
    voice.p.vocalSync().setOn (true);
    voice.p.vocalSync().setTightness (0.5f);
    voice.p.vocalSync().update();
    voice.settle();
    const double half = distance (song.first, voice.play ({ song.second }));
    check (half > 1.3 * distance (song.first, synced) && half < 0.8 * distance (song.first, asSung), "50 %% tightness: within %.0f ms", half);
    voice.p.vocalSync().setTightness (1.0f);
    voice.p.vocalSync().update();
    voice.settle();

    // What has changed since is played as it arrives.
    const auto differs = [&] (const char* what, const std::vector<float>& now, double fromSecond)
    {
        const auto out = voice.play ({ now }), wanted = plain.play ({ now });
        double off = 0.0, all = 0.0;
        for (std::size_t i = static_cast<std::size_t> (fromSecond * kRate); i < out.size(); ++i) { off += std::pow (out[i] - wanted[i], 2.0); all += wanted[i] * wanted[i]; }
        check (voice.p.vocalSync().status().changed && off <= 0.05 * all + 0.5, "%s: noticed, and %.1f %% of what is heard is old", what, all > 0.0 ? 100.0 * off / all : 100.0 * off / 1000.0);
    };
    auto moved = song.second;
    std::rotate (moved.rbegin(), moved.rbegin() + 30000, moved.rend());
    differs ("the clip moved", moved, 0.0);
    differs ("another take", samples (sing (words (24, 99), kRate, 1.0, 5)), 0.0);
    differs ("the clip deleted", std::vector<float> (song.second.size()), 2.0);
    auto softer = song.second;
    for (auto& v : softer) v *= 0.6f;
    differs ("the clip turned down by 4 dB", softer, 0.0);
    check (distance (song.first, voice.play ({ song.second })) < 25.0 && ! voice.p.vocalSync().status().changed, "put back as it was, it is in time again");

    voice.p.bypassParameter().setNatural (1.0f);
    plain.p.bypassParameter().setNatural (1.0f);
    voice.play ({ song.second });
    plain.play ({ song.second });
    check (voice.play ({ song.second }) == plain.play ({ song.second }), "Bypass is the untouched input");
    plain.p.bypassParameter().setNatural (0.0f);
    voice.p.bypassParameter().setNatural (0.0f);
    tidy.add (voice.p);

    // Problems.
    learn ({ &voice, &lead }, { { song.second }, { std::vector<float> (song.first.size()) } });
    check (voice.p.vocalSync().status().problem.contains ("lead was silent"), "a silent lead: it says so");
    check (distance (song.first, voice.play ({ song.second })) < 25.0, "and keeps what it had");
    voice.transport.knows = false;
    voice.p.vocalSync().listen();
    voice.play ({ song.second });
    voice.settle();
    check (voice.p.vocalSync().status().problem.contains ("does not say"), "a host without a song position: it says so");
    voice.transport.knows = true;
    lead.settle();
}

TEST_GROUP ("sync-tracks")
{
    // Everything in one plugin: the double follows the main voice of the same plugin.
    Tidy tidy;
    const Song song;
    Player one, plain;
    for (auto* const x : { &one, &plain }) { x->p.setMain (0, true); x->p.setMain (1, false); }
    one.p.vocalSync().setMode (Mode::lead);
    learn ({ &one }, { { song.first, song.second } });
    const auto s = one.p.vocalSync().status();
    check (! s.results[0].heard && s.results[1].moved > 0 && s.results[1].moved == s.results[1].phrases, "track 1 leads, track 2 follows: %d of %d phrases", s.results[1].moved, s.results[1].phrases);
    const std::vector<float> silence (song.first.size());
    one.play ({ song.first, song.second });
    check (! one.p.vocalSync().status().changed, "both are recognised");
    one.p.trackParameter (0, TrackStrip::mute).setNatural (1.0f);
    plain.p.trackParameter (0, TrackStrip::mute).setNatural (1.0f);
    const double before = distance (song.first, plain.play ({ song.first, song.second })), after = distance (song.first, one.play ({ song.first, song.second }));
    check (after < 25.0 && before > 45.0, "track 2 alone: within %.0f ms before, %.0f ms after", before, after);
    tidy.add (one.p);

    // Two songs that are open at once.
    Player a, b;
    int first = 0, second = 0;
    a.p.vocalSync().setSong (&first);
    b.p.vocalSync().setSong (&second);
    a.p.vocalSync().setMode (Mode::lead);
    b.p.vocalSync().setMode (Mode::follow);
    check (a.p.vocalSync().status().followers == 0 && b.p.vocalSync().status().leads == 0, "two songs do not mix");
    a.p.vocalSync().listen();
    check (b.p.vocalSync().status().state == State::idle, "and do not listen together");
    a.p.vocalSync().cancel();
    b.p.vocalSync().setSong (&first);
    check (a.p.vocalSync().status().followers == 1, "until the track is moved over");
}

TEST_GROUP ("sync-project")
{
    Tidy tidy;
    const Song song;
    juce::MemoryBlock state;
    std::vector<float> synced;
    juce::String unsaved;
    {
        Player lead, voice;
        lead.p.vocalSync().setMode (Mode::lead);
        voice.p.vocalSync().setMode (Mode::follow);
        learn ({ &lead, &voice }, { { song.first }, { song.second } });
        voice.p.getStateInformation (state);
        tidy.add (voice.p);
        synced = voice.play ({ song.second });
        check (tidy.names.size() == 1 && fileOf (tidy.names[0]).existsAsFile(), "one file: %.0f kB for %.0f s of voice", fileOf (tidy.names[0]).getSize() / 1024.0, static_cast<double> (song.second.size()) / kRate);
        check (state.getSize() < 200000, "the project itself stays small: %.0f kB", static_cast<double> (state.getSize()) / 1024.0);
    }
    check (fileOf (tidy.names[0]).existsAsFile(), "a saved recording stays when the project is closed");
    {
        Player lead, voice;
        lead.p.vocalSync().setMode (Mode::lead);
        voice.p.vocalSync().setMode (Mode::follow);
        const auto before = VocalSync::folder().getNumberOfChildFiles (juce::File::findFiles);
        learn ({ &lead, &voice }, { { song.first }, { song.second } });
        check (VocalSync::folder().getNumberOfChildFiles (juce::File::findFiles) == before + 1, "listening makes one file");
        learn ({ &lead, &voice }, { { song.first }, { song.second } });
        check (VocalSync::folder().getNumberOfChildFiles (juce::File::findFiles) == before + 1, "listening again without saving replaces it");
        voice.p.vocalSync().setMode (Mode::off);
    }
    const auto same = [&] (const std::vector<float>& x)
    {
        double off = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) off = std::max (off, static_cast<double> (std::abs (x[i] - synced[i])));
        return off;
    };
    {
        Player voice;
        voice.p.setStateInformation (state.getData(), (int) state.getSize());
        check (voice.p.vocalSync().mode() == Mode::follow, "opened again it is still a follower");
        voice.settle();
        const double off = same (voice.play ({ song.second }));
        check (off < 1.0e-5, "and sounds the same (%.0f dB)", 20.0 * std::log10 (off + 1.0e-12));
        voice.p.setStateInformation (state.getData(), (int) state.getSize());
        check (voice.p.vocalSync().status().state == State::idle, "undo in the host does not load it anew");
        check (filesOf (voice.p) == tidy.names, "saved again it is the same file");
    }
    {
        Player voice;
        voice.p.setNonRealtime (true);
        voice.p.setStateInformation (state.getData(), (int) state.getSize());
        const double off = same (voice.play ({ song.second }));
        check (off < 1.0e-5, "an export right after opening waits until it is ready (%.0f dB)", 20.0 * std::log10 (off + 1.0e-12));
        voice.p.setNonRealtime (false);
    }
    {
        // An export at another sample rate.
        Player voice (44100.0);
        voice.p.setNonRealtime (true);
        voice.p.setStateInformation (state.getData(), (int) state.getSize());
        const auto first = samples (sync::resample (recording (song.first), 44100.0)), second = samples (sync::resample (recording (song.second), 44100.0));
        const double after = distance (first, voice.play ({ second }), 0.9, 44100.0);
        check (after < 25.0 && ! voice.p.vocalSync().status().changed, "at 44.1 kHz: within %.0f ms", after);
    }
    {
        const auto file = fileOf (tidy.names[0]);
        juce::MemoryBlock whole;
        file.loadFileAsData (whole);
        Player plain;
        const auto asSung = plain.play ({ song.second });
        for (const int kind : { 0, 1, 2 })
        {
            if (kind == 0) file.deleteFile(); else file.replaceWithData (whole.getData(), kind == 1 ? whole.getSize() / 2 : 12);
            Player voice;
            voice.p.setStateInformation (state.getData(), (int) state.getSize());
            voice.settle();
            check (voice.p.vocalSync().status().problem.contains ("Listen again") && voice.play ({ song.second }) == asSung && filesOf (voice.p) == tidy.names,
                   "a recording that is %s: it says so, plays the voice as it is, and forgets nothing", kind == 0 ? "missing" : kind == 1 ? "cut in half" : "only a beginning");
        }
    }
    {
        Session s;
        s.sync.mode = 2;
        s.sync.files[0] = "abc-123";
        auto xml = s.toXml();
        check (Session::fromXml (*xml)->sync.files[0] == "abc-123" && Session::fromXml (*xml)->sync.mode == 2, "the project remembers the name");
        xml->getChildByName ("sync")->getFirstChildElement()->setAttribute ("file", "..\\..\\other");
        check (Session::fromXml (*xml)->sync.files[0].isEmpty(), "a name that leads elsewhere is refused");
    }
}

TEST_GROUP ("sync-threads")
{
    Tidy tidy;
    const Song song;
    Player lead, voice;
    lead.p.vocalSync().setMode (Mode::lead);
    voice.p.vocalSync().setMode (Mode::follow);
    std::atomic<bool> stop { false }, sound { true };
    std::vector<std::thread> audio;
    for (auto* const x : { &lead, &voice })
        audio.emplace_back ([&, x]
        {
            juce::MidiBuffer midi;
            juce::AudioBuffer<float> buffer (x->p.getTotalNumInputChannels(), 256);
            const auto& in = x == &lead ? song.first : song.second;
            for (std::size_t at = 0; ! stop; at = (at + 256) % (in.size() - 256))
            {
                buffer.clear();
                for (int c = 0; c < 2; ++c) buffer.copyFrom (c, 0, in.data() + at, 256);
                x->transport.at = static_cast<juce::int64> (at);
                x->p.processBlock (buffer, midi);
                for (int i = 0; i < 256; ++i) if (! std::isfinite (buffer.getSample (0, i)) || std::abs (buffer.getSample (0, i)) > 8.0f) sound = false;
                juce::Thread::sleep (0);
            }
        });
    int turns = 0;
    const auto end = juce::Time::getMillisecondCounter() + 12000;
    while (juce::Time::getMillisecondCounter() < end)
    {
        auto& s = voice.p.vocalSync();
        switch (++turns % 9)
        {
            case 0: s.listen(); juce::Thread::sleep (300); break;
            case 1: s.finish(); break;
            case 2: s.setTightness (0.3f); break;
            case 3: s.setOn (false); break;
            case 4: s.setOn (true); break;
            case 5: { juce::MemoryBlock m; voice.p.getStateInformation (m); tidy.add (voice.p); if (turns % 2 == 0) voice.p.setStateInformation (m.getData(), (int) m.getSize()); break; }
            case 6: s.setTightness (1.0f); break;
            case 7: lead.p.vocalSync().cancel(); break;
            case 8: { Player other; other.p.vocalSync().setMode (Mode::follow); other.p.vocalSync().listen(); break; } // Comes and goes.
        }
        s.update();
        lead.p.vocalSync().update();
        juce::Thread::sleep (20);
    }
    stop = true;
    for (auto& t : audio) t.join();
    check (sound, "%d changes while both play: no broken sound", turns);
    voice.p.vocalSync().cancel();
    voice.settle();
    lead.settle();
}

TEST_GROUP ("sync-closing")
{
    // The project is closed while sync still works on it.
    Tidy tidy;
    const Song song;
    const std::vector<float> first (song.first.begin(), song.first.begin() + 200000), second (song.second.begin(), song.second.begin() + 200000);
    int working = 0;
    juce::uint32 slowest = 0;
    for (int i = 0; i < 20; ++i)
    {
        auto lead = std::make_unique<Player>(), voice = std::make_unique<Player>();
        lead->p.vocalSync().setMode (Mode::lead);
        voice->p.vocalSync().setMode (Mode::follow);
        lead->p.vocalSync().listen();
        lead->play ({ first });
        voice->play ({ second });
        lead->p.vocalSync().finish();
        juce::Thread::sleep (3 * i);
        working += voice->p.vocalSync().status().state == State::working;
        const auto start = juce::Time::getMillisecondCounter();
        voice.reset();
        lead.reset();
        slowest = std::max (slowest, juce::Time::getMillisecondCounter() - start);
    }
    check (working > 0 && slowest < 10000, "closed 20 times, %d of them in the middle of the work: at most %d ms", working, static_cast<int> (slowest));
    check (tidy.place.getNumberOfChildFiles (juce::File::findFiles) == 0, "and nothing is left on the disk");
}

TEST_GROUP ("sync-window")
{
    Tidy tidy;
    const Song song;
    Player lead, voice;
    std::unique_ptr<juce::AudioProcessorEditor> window (voice.p.createEditorAndMakeActive());
    auto& editor = dynamic_cast<ui::Editor&> (*window);
    editor.setSize (ui::Editor::kBaseWidth, ui::Editor::kBaseHeight);
    const auto shoot = [&] (const char* name)
    {
        editor.refresh (0.2);
        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile ("screenshots");
        folder.createDirectory();
        const auto file = folder.getChildFile (juce::String (name) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        check (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f), stream), "screenshot %s", name);
    };
    const std::function<juce::Button* (juce::Component&, const juce::String&)> find = [&] (juce::Component& c, const juce::String& title) -> juce::Button*
    {
        for (auto* const child : c.getChildren())
        {
            if (! child->isVisible()) continue;
            if (auto* const b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getTitle() == title) return b;
            if (auto* const b = find (*child, title)) return b;
        }
        return nullptr;
    };
    const auto press = [&] (const char* title) { auto* const b = find (editor, title); check (b != nullptr && b->isEnabled(), "there is a button \"%s\"", title); if (b != nullptr) b->onClick(); };
    editor.showSync();
    shoot ("sync_off");
    lead.p.vocalSync().setMode (Mode::lead);
    press ("Sync: Follow");
    check (voice.p.vocalSync().mode() == Mode::follow, "Follow makes it a follower");
    press ("Listen for sync");
    check (voice.p.vocalSync().status().state == State::waiting, "Listen waits for the song");
    lead.play ({ song.first });
    voice.play ({ song.second });
    shoot ("sync_hearing");
    press ("Listen for sync");
    voice.settle();
    lead.settle();
    shoot ("sync_ready");
    press ("Hear the original timing");
    check (! voice.p.vocalSync().isOn(), "Original switches it off");
    press ("Hear the synced timing");
    voice.play ({ std::vector<float> (song.second.size()) });
    shoot ("sync_changed");
    check (voice.p.captureSession().syncView && Session::fromXml (*voice.p.captureSession().toXml())->syncView, "the project remembers the page");
    tidy.add (voice.p);
    editor.showTracks();
    shoot ("sync_tabs");
    voice.p.editorBeingDeleted (window.get());
    window.reset();
}

// ------------------------------------------------------------- Mix it all

TEST_GROUP ("mix-all")
{
    using All = MixAll::State;
    using Mark = MixAll::Mark;
    Tidy tidy;
    const Song song;
    const auto finish = [] (Player& x)
    {
        for (int i = 0; i < 6000 && x.p.mixAll().isBusy(); ++i) { x.p.syncWithMaster(); juce::Thread::sleep (2); }
    };
    const auto preset = [] (const char* id) -> const ChainPreset& { for (const auto& c : presets::factoryChains()) if (c.id == id) return c; return presets::factoryChains()[0]; };

    { // Everything comes into one plugin.
        Player one;
        one.p.setMain (0, true);
        one.p.setMain (1, false);
        one.p.loadPreset (preset ("titanium.lead"));
        const auto before = one.p.captureSession();
        auto& all = one.p.mixAll();
        all.start();
        check (all.now() == All::waiting && one.p.vocalSync().mode() == Mode::lead, "it waits for the song, and the main voice leads");
        one.p.syncWithMaster();
        one.play ({ song.first, song.second });
        finish (one);
        const auto& m = all.marks();
        info ("%s", all.text().toRawUTF8());
        check (all.now() == All::done && m[MixAll::levels] == Mark::set && m[MixAll::timing] == Mark::set && m[MixAll::mix] == Mark::set && m[MixAll::effects] == Mark::set && m[MixAll::sideChain] == Mark::set, "levels, timing, mix, effects and side-chain are set");
        check (m[MixAll::key] == Mark::skipped, "without a key from the master it says so instead of guessing one");
        check (one.p.vocalSync().status().results[1].moved > 0 && one.p.globalParameter (GlobalFx::duck).natural() == 4.0f && one.p.trackParameter (1, TrackStrip::comp).natural() > 0.0f, "the double is moved, processed and pushed down by the lead");
        check (one.p.presetId() == "titanium.lead", "the chosen style stays");
        all.undo();
        const auto after = one.p.captureSession();
        int different = 0;
        for (std::size_t i = 0; i < before.values.size() && i < after.values.size(); ++i)
            if (before.values[i].id != after.values[i].id || std::abs (before.values[i].value - after.values[i].value) > 1.0e-3f) { ++different; info ("%s: %g, now %g", before.values[i].id.toRawUTF8(), before.values[i].value, after.values[i].value); }
        check (different == 0 && one.p.vocalSync().mode() == Mode::off && all.now() == All::idle, "undo brings every setting back");
        tidy.add (one.p);
    }
    { // One plugin on the only vocal: no timing to fix, and it does not need the whole song.
        Player one;
        one.p.loadPreset (preset ("toronto_nights.lead"));
        one.p.mixAll().start();
        one.p.syncWithMaster();
        one.play ({ song.first });
        finish (one);
        check (one.p.mixAll().now() == All::done && one.p.mixAll().marks()[MixAll::timing] == Mark::skipped && one.p.vocalSync().mode() == Mode::off, "a lone vocal is mixed, and sync stays off");
    }
    { // Lead and ad-lib in plugins of their own. One press is enough.
        Player lead, back;
        back.p.loadPreset (preset ("titanium.adlib"));
        lead.p.mixAll().start();
        check (back.p.vocalSync().mode() == Mode::follow, "the ad-lib's plugin joins by itself");
        lead.p.syncWithMaster();
        back.p.syncWithMaster();
        lead.play ({ song.first });
        back.play ({ song.second });
        for (int i = 0; i < 6000 && lead.p.mixAll().isBusy(); ++i) { lead.p.syncWithMaster(); back.p.syncWithMaster(); juce::Thread::sleep (2); }
        info ("%s", lead.p.mixAll().text().toRawUTF8());
        check (lead.p.mixAll().now() == All::done && back.p.vocalSync().status().results[0].moved > 0, "and its phrases are moved to the lead");
        tidy.add (lead.p);
        tidy.add (back.p);
    }
    { // Silence, and a change of mind.
        Player one;
        const std::vector<float> nothing (static_cast<std::size_t> (3 * kRate));
        one.p.mixAll().start();
        one.play ({ nothing });
        finish (one);
        check (one.p.mixAll().now() == All::failed, "silence: it says that no voice was heard");
        one.p.mixAll().start();
        one.p.mixAll().cancel();
        check (one.p.mixAll().now() == All::idle && ! one.p.tracks().isListening(), "cancel stops the listening");
    }
}

TEST_GROUP ("side-chain")
{
    TrackMixer m, plain;
    std::vector<float> lead (96000), back (96000);
    for (std::size_t i = 0; i < lead.size(); ++i)
    {
        const double t = static_cast<double> (i) / kRate;
        lead[i] = t < 1.0 ? 0.4f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 200.0 * t)) : 0.0f; // Sings for one second.
        back[i] = 0.2f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 330.0 * t));
    }
    const auto run = [&] (TrackMixer& x, float duck)
    {
        x.prepare (kRate);
        x.global().set (GlobalFx::duck, duck);
        std::vector<float> out;
        for (std::size_t at = 0; at + kMaxSegment <= lead.size(); at += kMaxSegment)
        {
            TrackMixer::Inputs in {};
            in[0] = { lead.data() + at, lead.data() + at };
            in[1] = { back.data() + at, back.data() + at };
            x.process (in, 2, kMaxSegment, false);
            out.insert (out.end(), x.beside()[0], x.beside()[0] + kMaxSegment);
        }
        return out;
    };
    const auto off = run (plain, 0.0f), on = run (m, 6.0f);
    const auto level = [&] (const std::vector<float>& x, double from, double to) { double s = 0.0; for (auto i = static_cast<std::size_t> (from * kRate); i < static_cast<std::size_t> (to * kRate); ++i) s += x[i] * x[i]; return 10.0 * std::log10 (s); };
    bool same = true;
    for (std::size_t i = 0; i < off.size(); ++i) same = same && off[i] == back[i];
    check (same, "at 0 dB nothing is touched, bit for bit");
    const double during = level (on, 0.3, 0.9) - level (off, 0.3, 0.9), after = level (on, 1.7, 1.95) - level (off, 1.7, 1.95);
    check (std::abs (during + 6.0) < 0.5 && std::abs (after) < 0.3, "at 6 dB the backs drop by %.1f dB while the lead sings and return to %.1f dB after", during, after);
}

TEST_GROUP ("beat")
{
    using All = MixAll::State;
    Tidy tidy;
    const Song song;
    std::vector<float> beat (song.first.size());
    juce::Random random (3);
    for (auto& x : beat) x = 1.4f * (random.nextFloat() - 0.5f); // Louder than the ceiling would let through.
    const std::vector<float> silence (song.first.size());

    { // Around everything: the limiter, the effects, the bypass. In time with the voices.
        for (const bool bypassed : { false, true })
        {
            Player one;
            one.p.setQuality (Quality::mix);
            one.p.loadPreset (presets::factoryChains()[4 * 3]);
            one.p.prepareToPlay (kRate, 512);
            one.p.setBeat (1, true);
            one.p.bypassParameter().setNatural (bypassed ? 1.0f : 0.0f);
            const auto late = static_cast<std::size_t> (one.p.getLatencySamples());
            const auto out = one.play ({ silence, beat });
            double worst = 0.0;
            for (std::size_t i = 48000; i < out.size(); ++i) worst = std::max (worst, static_cast<double> (std::abs (out[i] - beat[i - late])));
            check (late > 0 && worst < 1.0e-4, "%s: the beat comes out unchanged, %d samples late like the voices (difference %.6f)", bypassed ? "bypassed" : "playing", static_cast<int> (late), worst);
        }
    }
    { // The whole button with a lead, a double and a beat in one plugin.
        Player one;
        one.p.setMain (0, true);
        one.p.setMain (1, false);
        one.p.setBeat (2, true);
        one.p.mixAll().start();
        one.p.syncWithMaster();
        one.play ({ song.first, song.second, beat });
        for (int i = 0; i < 6000 && one.p.mixAll().isBusy(); ++i) { one.p.syncWithMaster(); juce::Thread::sleep (2); }
        info ("%s", one.p.mixAll().text().toRawUTF8());
        const auto r = one.p.vocalSync().status().results;
        check (one.p.mixAll().now() == All::done && r[1].moved > 0 && ! r[2].heard, "the double is put in time, and the beat is not touched by sync");
        check (one.p.globalParameter (GlobalFx::beatDuck).natural() > 0.0f && one.p.isBeat (2) && one.p.trackParameter (2, TrackStrip::level).natural() == 0.0f && one.p.trackParameter (2, TrackStrip::reverb).natural() == -60.0f, "the beat makes room and gets no effects and no new level");
        juce::MemoryBlock data;
        one.p.getStateInformation (data);
        PluginProcessor again;
        again.setStateInformation (data.getData(), static_cast<int> (data.getSize()));
        check (again.isBeat (2) && ! again.isBeat (1), "the beat is remembered in the project");
        tidy.add (one.p);
    }
    { // How far it goes down.
        TrackMixer m;
        m.prepare (kRate);
        m.strip (1).set (TrackStrip::beat, 1.0f);
        m.global().set (GlobalFx::beatDuck, 3.0f);
        double in = 0.0, with = 0.0, without = 0.0, inAfter = 0.0;
        for (int at = 0; at + kMaxSegment <= 96000; at += kMaxSegment)
        {
            std::array<float, kMaxSegment> a, b;
            for (int i = 0; i < kMaxSegment; ++i)
            {
                const double t = (at + i) / kRate;
                a[static_cast<std::size_t> (i)] = t < 1.0 ? 0.4f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 200.0 * t)) : 0.0f;
                b[static_cast<std::size_t> (i)] = 0.2f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 330.0 * t));
            }
            TrackMixer::Inputs x {};
            x[0] = { a.data(), a.data() };
            x[1] = { b.data(), b.data() };
            m.process (x, 2, kMaxSegment, false);
            for (int i = 0; i < kMaxSegment; ++i)
            {
                const double t = (at + i) / kRate, y = m.beat()[0][i], z = b[static_cast<std::size_t> (i)];
                if (t > 0.3 && t < 0.9) { in += z * z; with += y * y; }
                if (t > 1.7) { inAfter += z * z; without += y * y; }
            }
        }
        const double down = 10.0 * std::log10 (with / in), back = 10.0 * std::log10 (without / inAfter);
        check (std::abs (down + 3.0) < 0.3 && std::abs (back) < 0.2, "at 3 dB it drops by %.1f dB under the lead and returns to %.1f dB", down, back);
    }
}
