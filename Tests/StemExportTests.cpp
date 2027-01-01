#include "Plugin/PluginProcessor.h"
#include "Plugin/StemExport.h"
#include "UI/Editor.h"

#include "Signals.h"
#include "TestFramework.h"

using namespace bgvl;
using sig::Buffer;
using test::check;
using test::info;

namespace
{
    using Audio = juce::AudioBuffer<float>;

    void save (const juce::File& file, const std::vector<Buffer>& channels, double rate, int bits = 24)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels ((int) channels.size()).withBitsPerSample (bits));
        std::vector<const float*> p;
        for (const auto& c : channels) p.push_back (c.data());
        check (writer != nullptr && writer->writeFromFloatArrays (p.data(), (int) p.size(), (int) channels[0].size()), "test file %s", file.getFileName().toRawUTF8());
    }

    struct Read { Audio audio; double rate = 0.0; int bits = 0; };
    Read load (const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        Read r;
        if (const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file)); reader != nullptr)
        {
            r.rate = reader->sampleRate;
            r.bits = (int) reader->bitsPerSample;
            r.audio.setSize (2, (int) reader->lengthInSamples);
            reader->read (&r.audio, 0, r.audio.getNumSamples(), 0, true, true);
        }
        return r;
    }

    /// Loudest difference in dBFS, from `from` to `to`.
    double difference (const Audio& a, const std::function<float (int ch, int i)>& want, int from, int to)
    {
        double worst = 1.0e-9;
        for (int ch = 0; ch < 2; ++ch) for (int i = from; i < to; ++i) worst = std::max (worst, (double) std::abs (a.getSample (ch, i) - want (ch, i)));
        return 20.0 * std::log10 (worst);
    }

    bool wait (StemExport& e, double seconds = 90.0)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + 1000.0 * seconds;
        while (e.isBusy() && juce::Time::getMillisecondCounterHiRes() < end) { juce::Thread::sleep (5); e.advance(); }
        return ! e.isBusy();
    }

    struct Folder
    {
        Folder() { at.createDirectory(); }
        ~Folder() { at.deleteRecursively(); }
        juce::File at = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("bgvl stems test", {});
    };

    juce::File fileNamed (const juce::File& folder, const juce::String& name) { return folder.getChildFile (name + ".wav"); }

    void switchAllOff (PluginProcessor& p)
    {
        for (const int slot : p.chainOrder()) p.parameter (slot, Slot::kSwitchParam).setNatural (0.0f);
    }
}

TEST_GROUP ("stems")
{
    const Folder folder;
    const double rate = 48000.0;
    Buffer voice = sig::phrase (rate, 4.0);
    sig::scaleToPeak (voice, 0.4);
    const auto lead = folder.at.getChildFile ("My lead.wav"), dub = folder.at.getChildFile ("Dub L.wav"), beat = folder.at.getChildFile ("Beat.wav");
    save (lead, { voice }, rate);
    Buffer tone ((std::size_t) (2.5 * 44100));
    for (std::size_t i = 0; i < tone.size(); ++i) tone[i] = 0.25f * (float) std::sin (2.0 * 3.14159265358979 * 1000.0 * (double) i / 44100.0);
    save (dub, { tone, tone }, 44100.0);
    Buffer left ((std::size_t) (3.0 * rate)), right (left.size());
    std::mt19937 rng (4);
    std::uniform_real_distribution<float> u (-0.9f, 0.9f);
    for (std::size_t i = 0; i < left.size(); ++i) { left[i] = u (rng); right[i] = u (rng); }
    save (beat, { left, right }, rate);

    check (StemExport::partFromName ("My lead", true) == StemExport::lead && StemExport::partFromName ("Dub L", false) == StemExport::hook
           && StemExport::partFromName ("adlib 2", true) == StemExport::adlib && StemExport::partFromName ("Beat", true) == StemExport::music
           && StemExport::partFromName ("take 7", true) == StemExport::lead && StemExport::partFromName ("take 8", false) == StemExport::hook
           && StemExport::partFromName ("Hook", true) == StemExport::hook, "names say what the files are");

    PluginProcessor p;
    const std::vector<StemExport::Item> all { { lead, StemExport::lead }, { dub, StemExport::hook }, { beat, StemExport::music } };

    { // Nothing but the way through: the recording has to come out where it went in.
        PluginProcessor q;
        switchAllOff (q);
        // A preset of the user's own, or another role would bring its modules back.
        auto session = q.captureSession();
        session.presetId = {};
        StemExport e;
        check (e.start (session, all, {}, folder.at) && wait (e) && e.problem().isEmpty(), "export without effects: %s", e.problem().toRawUTF8());
        check (e.filesWritten() == 3 && e.folder().getFileName() == "Vocal Lab Stems", "3 files in a folder of their own");
        const auto a = load (fileNamed (e.folder(), "01 My lead")), b = load (fileNamed (e.folder(), "02 Dub L")), c = load (fileNamed (e.folder(), "03 Beat"));
        check (a.rate == rate && b.rate == rate && c.rate == rate && a.bits == 24 && b.bits == 24 && c.bits == 24, "one sample rate, 24 bit");
        check (a.audio.getNumSamples() == b.audio.getNumSamples() && b.audio.getNumSamples() == c.audio.getNumSamples() && a.audio.getNumSamples() >= (int) (4.5 * rate), "one length, %d samples", a.audio.getNumSamples());
        const double errorA = difference (a.audio, [&] (int, int i) { return voice[(std::size_t) i]; }, 0, (int) voice.size());
        const double errorB = difference (b.audio, [&] (int, int i) { return 0.25f * (float) std::sin (2.0 * 3.14159265358979 * 1000.0 * i / rate); }, 4800, (int) (2.4 * rate));
        const double errorC = difference (c.audio, [&] (int ch, int i) { return (ch == 0 ? left : right)[(std::size_t) i]; }, 0, (int) left.size());
        info ("difference from the recording: voice %.1f dB, 44.1 to 48 kHz %.1f dB, beat %.1f dB", errorA, errorB, errorC);
        check (errorA < -100.0, "the voice is in time to the sample");
        check (errorB < -85.0, "another sample rate keeps its pitch and its place");
        check (errorC < -130.0, "the beat is untouched");
    }

    juce::File first;
    { // The style of the window, and the same style in other roles.
        const auto& styles = presets::factoryChains();
        p.loadPreset (styles[0]);
        StemExport e;
        check (e.start (p.captureSession(), all, {}, folder.at) && wait (e) && e.problem().isEmpty(), "export with a style: %s", e.problem().toRawUTF8());
        first = e.folder();
        check (first.getFileName() == "Vocal Lab Stems (2)", "an earlier export stays: %s", first.getFileName().toRawUTF8());
        const auto whole = load (fileNamed (first, "01 My lead"));
        check (whole.audio.getMagnitude (0, whole.audio.getNumSamples()) > 0.05f && whole.audio.getMagnitude (0, whole.audio.getNumSamples()) <= 1.0f, "there is sound, and it does not clip");
        check (difference (whole.audio, [&] (int, int i) { return (std::size_t) i < voice.size() ? voice[(std::size_t) i] : 0.0f; }, 0, whole.audio.getNumSamples()) > -40.0, "the style is in it");

        // What a DAW would make of the same sound.
        PluginProcessor q;
        q.loadPreset (styles[0]);
        q.setQuality (Quality::mix);
        q.setNonRealtime (true);
        juce::AudioProcessor::BusesLayout layout;
        for (int i = 0; i < q.getBusCount (true); ++i) layout.inputBuses.add (i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
        layout.outputBuses.add (juce::AudioChannelSet::stereo());
        q.setBusesLayout (layout);
        q.setRateAndBufferSizeDetails (rate, 512);
        q.prepareToPlay (rate, 512);
        const int late = q.getLatencySamples(), n = whole.audio.getNumSamples();
        Audio daw (2, (n + late + 511) / 512 * 512);
        daw.clear();
        for (int ch = 0; ch < 2; ++ch) daw.copyFrom (ch, 0, voice.data(), (int) voice.size());
        juce::MidiBuffer midi;
        for (int at = 0; at < daw.getNumSamples(); at += 512) { Audio block (daw.getArrayOfWritePointers(), 2, at, 512); q.processBlock (block, midi); }
        const double same = difference (whole.audio, [&] (int ch, int i) { return daw.getSample (ch, i + late); }, 0, n - 4800);
        info ("difference from the plugin in a DAW: %.1f dB, latency %d samples", same, late);
        check (same < -100.0, "the file is what the plugin plays");
    }

    { // Reverb and echo on their own.
        StemExport e;
        check (e.start (p.captureSession(), { { lead, StemExport::lead } }, { 90.0, true }, folder.at) && wait (e) && e.filesWritten() == 2, "two files for one voice");
        StemExport w;
        check (w.start (p.captureSession(), { { lead, StemExport::lead } }, { 90.0, false }, folder.at) && wait (w), "the same in one file");
        const auto dry = load (fileNamed (e.folder(), "01 My lead - dry")), wet = load (fileNamed (e.folder(), "01 My lead - reverb and echo")), whole = load (fileNamed (w.folder(), "01 My lead"));
        const double sum = difference (whole.audio, [&] (int ch, int i) { return dry.audio.getSample (ch, i) + wet.audio.getSample (ch, i); }, 0, whole.audio.getNumSamples());
        const int after = (int) (4.1 * rate), rest = whole.audio.getNumSamples() - after - 2400;
        const double tailDry = juce::Decibels::gainToDecibels (dry.audio.getMagnitude (after, rest)), tailWet = juce::Decibels::gainToDecibels (wet.audio.getMagnitude (after, rest));
        info ("both together differ by %.1f dB. After the last word: dry %.1f dB, reverb %.1f dB", sum, tailDry, tailWet);
        check (sum < -120.0, "both together are the finished voice");
        check (tailWet > tailDry + 10.0, "the reverb is only in its own file");
    }

    { // What goes wrong leaves nothing behind.
        const auto folders = [&] { return folder.at.findChildFiles (juce::File::findDirectories, false).size(); };
        const int before = folders();
        StemExport e;
        check (! e.start (p.captureSession(), {}, {}, folder.at) && e.problem().isNotEmpty(), "nothing to export");
        const auto bad = folder.at.getChildFile ("text.wav");
        bad.replaceWithText ("no sound");
        check (! e.start (p.captureSession(), { { bad, StemExport::lead } }, {}, folder.at) && e.problem().contains ("text.wav"), "a broken file is named");
        check (! e.start (p.captureSession(), all, {}, folder.at.getChildFile ("nowhere")) && e.problem().isNotEmpty(), "a folder that is not there");
        check (e.start (p.captureSession(), all, {}, folder.at), "begins");
        e.cancel();
        check (wait (e) && e.folder() == juce::File() && folders() == before, "stopping removes what was written");
        { StemExport closing; closing.start (p.captureSession(), all, {}, folder.at); }
        check (folders() == before, "closing the window in the middle as well");
        check (lead.existsAsFile() && fileNamed (first, "01 My lead").existsAsFile(), "recordings and earlier exports are still there");
    }

    { // The page.
        std::unique_ptr<juce::AudioProcessorEditor> window (p.createEditorAndMakeActive());
        auto& ed = dynamic_cast<ui::Editor&> (*window);
        ed.setSize (ui::Editor::kBaseWidth, ui::Editor::kBaseHeight);
        const auto shots = juce::File::getCurrentWorkingDirectory().getChildFile ("screenshots");
        shots.createDirectory();
        const auto snap = [&] (const char* name)
        {
            const auto file = shots.getChildFile (juce::String (name) + ".png");
            file.deleteFile();
            juce::FileOutputStream stream (file);
            check (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (ed.createComponentSnapshot (ed.getLocalBounds(), true, 1.0f), stream), "screenshot %s", name);
        };
        ed.showExport();
        snap ("export_empty");
        auto& page = ed.exportView();
        ed.filesDropped ({ lead.getFullPathName(), dub.getFullPathName(), beat.getFullPathName(), lead.getFullPathName() }, 0, 0);
        check (page.isVisible() && page.count() == 3, "dropped files are in the list once");
        page.exportTo (folder.at);
        ed.refresh (0.2);
        snap ("export_running");
        check (wait (page.exporter()) && page.exporter().filesWritten() == 3, "the page exports: %s", page.exporter().problem().toRawUTF8());
        ed.refresh (0.2);
        snap ("export_done");
        ed.showAdvanced (false);
        check (! page.isVisible(), "another page closes it");
    }
}
