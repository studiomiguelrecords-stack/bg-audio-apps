#include "SongFile.h"

namespace bgvl::master
{
namespace { constexpr double kLongestSeconds = 20.0 * 60.0; }

std::shared_ptr<const Song> readSong (const juce::File& file, const std::atomic<bool>& cancel, juce::String& problem)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr) { problem = "This file cannot be read. Use WAV, AIFF, FLAC, MP3 or OGG."; return nullptr; }
    if (reader->sampleRate < 32000.0 || reader->sampleRate > 192000.0) { problem = "The sample rate has to be between 32 and 192 kHz."; return nullptr; }
    if (reader->lengthInSamples < (juce::int64) reader->sampleRate) { problem = "This file is shorter than one second."; return nullptr; }
    if ((double) reader->lengthInSamples > kLongestSeconds * reader->sampleRate) { problem = "This file is longer than 20 minutes."; return nullptr; }

    auto song = std::make_shared<Song>();
    song->rate = reader->sampleRate;
    for (auto& c : song->channels) c.resize ((std::size_t) reader->lengthInSamples);
    constexpr int kChunk = 65536;
    for (juce::int64 at = 0; at < reader->lengthInSamples; at += kChunk)
    {
        if (cancel) return nullptr;
        float* const targets[] = { song->channels[0].data() + at, song->channels[1].data() + at };
        juce::AudioBuffer<float> part (targets, 2, (int) std::min<juce::int64> (kChunk, reader->lengthInSamples - at));
        if (! reader->read (&part, 0, part.getNumSamples(), at, true, true)) { problem = "This file is damaged."; return nullptr; }
    }
    for (auto& c : song->channels) for (auto& x : c) if (! std::isfinite (x)) x = 0.0f;
    return song;
}

} // namespace bgvl::master
