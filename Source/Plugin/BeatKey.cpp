#include "BeatKey.h"

#include "../Master/KeyFinder.h"
#include "../Master/SongFile.h"

namespace bgvl
{

void BeatKey::open (const juce::File& file)
{
    cancel();
    fromFile = true;
    says = "Looking for the key of " + file.getFileName() + "...";
    job.run ([this, file] (const std::atomic<bool>& stop)
    {
        result = {};
        if (const auto song = master::readSong (file, stop, result.problem)) result.key = master::findKey (*song, stop);
        ready = ! stop;
    });
}

void BeatKey::listen (double sampleRate)
{
    cancel();
    fromFile = false;
    recorder.start (sampleRate > 0.0 ? sampleRate : 44100.0, 60.0);
}

void BeatKey::finish()
{
    if (! recorder.isActive()) return;
    auto song = std::make_shared<master::Song>();
    song->rate = recorder.sampleRate();
    song->channels[0] = recorder.take();
    song->channels[1] = song->channels[0];
    if (song->seconds() < 5.0) return;
    job.run ([this, song] (const std::atomic<bool>& stop)
    {
        result = { master::findKey (*song, stop), {} };
        ready = ! stop;
    });
}

void BeatKey::cancel()
{
    if (recorder.isActive()) recorder.take();
    job.cancel();
    ready = false;
}

void BeatKey::collect()
{
    if (! ready.exchange (false)) return;
    if (result.key) found = result.key;
    if (! fromFile) return;
    says = result.problem.isNotEmpty() ? result.problem : result.key ? "The beat is in " + juce::String (result.key->text()) + ". The key is set." : juce::String ("This file has no clear key. Set it by hand.");
    news = result.key.has_value();
}

bool BeatKey::takeNews() { collect(); return std::exchange (news, false); }

} // namespace bgvl
