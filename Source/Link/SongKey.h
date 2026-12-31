#pragma once

#include <array>
#include <optional>
#include <string>

namespace bgvl
{

/// The key of a song, as the master hears it.
struct SongKey
{
    int note = 0;       ///< 0 is C, 11 is B.
    bool minor = false;

    bool operator== (const SongKey&) const = default;

    /// 0 to 23, for saving and sending.
    int index() const noexcept { return note + (minor ? 12 : 0); }
    static std::optional<SongKey> fromIndex (int i) noexcept
    {
        return i >= 0 && i < 24 ? std::optional (SongKey { i % 12, i >= 12 }) : std::nullopt;
    }

    std::string text() const
    {
        static constexpr std::array<const char*, 12> names { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return std::string (names[static_cast<std::size_t> (note)]) + (minor ? " minor" : " major");
    }
};

} // namespace bgvl
