#pragma once

#include "SongKey.h"

#include <cstdint>
#include <vector>

namespace bgvl::link
{

/// How BG Vocal Lab and BG Master Lab find each other.
///
/// They are two separate files, but the DAW loads both into one process. There
/// they share a small table in memory, one row for every plugin that is open.
/// No files, no network, and nothing is left when the DAW closes. Every value
/// is a single atomic, so nobody ever waits. Not meant for the audio thread.
///
/// A plugin that the DAW runs in a process of its own simply finds nobody.
class Member
{
public:
    enum class Kind : std::uint32_t { voice = 1, master = 2 };

    explicit Member (Kind);
    ~Member();
    Member (const Member&) = delete;
    Member& operator= (const Member&) = delete;

    /// Only members of the same song see each other. Null where the DAW does
    /// not say, which is right for all that have one song open at a time.
    void setSong (const void* song) noexcept;

    /// Plugins of the other kind in this song.
    int partners() const noexcept;

    // --- On the voice ----------------------------------------------------------

    void voiceChanged() noexcept;              ///< The user made it sound different.
    void publishGain (float dB) noexcept;      ///< Where its output gain stands.
    float takeNudge() noexcept;                ///< dB that masters asked for since the last call.
    std::optional<SongKey> songKey() const noexcept; ///< The latest one that a master of this song found.

    // --- On the master ---------------------------------------------------------

    struct Voice { std::uint32_t id = 0, changes = 0; float gainDb = 0.0f; };
    std::vector<Voice> voices() const;
    void nudgeVoices (float dB) noexcept;      ///< In steps of 0.1 dB. All by the same amount.
    void publishKey (std::optional<SongKey>) noexcept;

private:
    struct Table;
    struct Row;
    static Table* open();

    Table* const table;
    Row* row = nullptr; ///< Null when there is no table or no room in it.
    const Kind kind;
    int publishedKey = -1;
};

} // namespace bgvl::link
