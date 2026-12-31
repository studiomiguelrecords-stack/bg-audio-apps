#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace bgvl::sync
{

/// Sound at its place in the song. Kept in chunks, and those without sound are left out.
struct Recording
{
    static constexpr int kChunk = 65536;
    using Chunk = std::vector<float>; ///< One channel after the other, kChunk samples each.

    double rate = 48000.0;
    int channels = 1;
    std::vector<std::shared_ptr<Chunk>> chunks; ///< Null: silence.

    std::int64_t length() const noexcept { return static_cast<std::int64_t> (chunks.size()) * kChunk; }
    bool isEmpty() const noexcept { return std::none_of (chunks.begin(), chunks.end(), [] (const auto& c) { return c != nullptr; }); }

    bool has (std::int64_t index) const noexcept { return index >= 0 && index < static_cast<std::int64_t> (chunks.size()) && chunks[static_cast<std::size_t> (index)] != nullptr; }

    /// Silence outside of what is there. A mono recording has the same sound on both channels.
    void read (int channel, std::int64_t from, float* to, int count) const noexcept
    {
        const auto c = static_cast<std::size_t> (std::min (channel, channels - 1)) * kChunk;
        while (count > 0)
        {
            const std::int64_t index = from >= 0 ? from / kChunk : -((-from + kChunk - 1) / kChunk);
            const auto at = static_cast<std::size_t> (from - index * kChunk);
            const int n = std::min (count, kChunk - static_cast<int> (at));
            if (has (index)) std::copy_n (chunks[static_cast<std::size_t> (index)]->data() + c + at, n, to);
            else std::fill_n (to, n, 0.0f);
            to += n;
            from += n;
            count -= n;
        }
    }

    /// Makes chunks as needed. Not for the audio thread.
    void write (int channel, std::int64_t from, const float* source, std::int64_t count)
    {
        while (count > 0)
        {
            const auto index = static_cast<std::size_t> (from / kChunk), at = static_cast<std::size_t> (from % kChunk);
            const auto n = std::min (count, static_cast<std::int64_t> (kChunk - at));
            if (index >= chunks.size()) chunks.resize (index + 1);
            if (chunks[index] == nullptr) chunks[index] = std::make_shared<Chunk> (static_cast<std::size_t> (channels) * kChunk);
            std::copy_n (source, n, chunks[index]->data() + static_cast<std::size_t> (channel) * kChunk + at);
            source += n;
            from += n;
            count -= n;
        }
    }
};

} // namespace bgvl::sync
