#include "Link.h"

#include <atomic>
#include <cmath>
#include <string>

#ifdef _WIN32
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#endif

namespace bgvl::link
{

/// The layout is shared between plugins that may be of different versions. Never
/// change it. A new layout needs a new name in open().
struct Member::Row
{
    std::atomic<std::uint32_t> id;        ///< 0: free. kClaimed: being filled in.
    std::atomic<std::uint32_t> kind;
    std::atomic<std::uint64_t> song;
    std::atomic<std::uint32_t> changes;   ///< Voice.
    std::atomic<std::int32_t>  gain;      ///< Voice, in hundredths of a dB.
    std::atomic<std::int32_t>  nudge;     ///< For a voice, in tenths of a dB.
    std::atomic<std::uint32_t> reserved;
    std::atomic<std::uint64_t> key;       ///< Master. When it was found above, key + 1 in the lowest 8 bits. 0: none.
};

struct Member::Table
{
    static constexpr std::size_t kRows = 256;
    std::atomic<std::uint32_t> lastId, lastKey;
    Row rows[kRows];
};

namespace
{
    constexpr std::uint32_t kClaimed = 0xffffffffu;
    static_assert (std::atomic<std::uint64_t>::is_always_lock_free && std::atomic<std::uint32_t>::is_always_lock_free);
}

/// Stays open until the process ends. The memory starts out as zeros, which is an empty table.
Member::Table* Member::open()
{
   #ifdef _WIN32
    static_assert (sizeof (Row) == 40 && sizeof (Table) == 8 + 40 * Table::kRows);
    static Table* const shared = []() -> Table*
    {
        const auto name = L"Local\\BGVocalLab.Link.1." + std::to_wstring (GetCurrentProcessId());
        const HANDLE file = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof (Table), name.c_str());
        return file != nullptr ? static_cast<Table*> (MapViewOfFile (file, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (Table))) : nullptr;
    }();
    return shared;
   #else
    return nullptr; // Not built for other systems yet. The plugins work alone there.
   #endif
}

Member::Member (Kind k) : table (open()), kind (k)
{
    if (table == nullptr) return;
    for (auto& r : table->rows)
    {
        std::uint32_t free = 0;
        if (! r.id.compare_exchange_strong (free, kClaimed)) continue;
        r.kind = static_cast<std::uint32_t> (k);
        r.song = 0;
        r.changes = 0;
        r.gain = 0;
        r.nudge = 0;
        r.key = 0;
        std::uint32_t id = 0;
        while (id == 0 || id == kClaimed) id = ++table->lastId;
        r.id = id;
        row = &r;
        return;
    }
}

Member::~Member() { if (row != nullptr) row->id = 0; }

void Member::setSong (const void* song) noexcept
{
    if (row != nullptr) row->song = static_cast<std::uint64_t> (reinterpret_cast<std::uintptr_t> (song));
}

namespace
{
    /// Runs over the rows of one kind that belong to the same song.
    template <typename Rows, typename OwnRow, typename Work>
    void forEach (Rows& rows, const OwnRow* own, Member::Kind kind, Work&& work)
    {
        if (own == nullptr) return;
        for (auto& r : rows)
            if (const auto id = r.id.load(); id != 0 && id != kClaimed && r.kind == static_cast<std::uint32_t> (kind) && r.song == own->song) work (r, id);
    }
}

int Member::partners() const noexcept
{
    int count = 0;
    if (row != nullptr) forEach (table->rows, row, kind == Kind::voice ? Kind::master : Kind::voice, [&] (Row&, std::uint32_t) { ++count; });
    return count;
}

void Member::voiceChanged() noexcept { if (row != nullptr) ++row->changes; }

void Member::publishGain (float dB) noexcept { if (row != nullptr) row->gain = static_cast<std::int32_t> (std::lround (100.0f * dB)); }

float Member::takeNudge() noexcept { return row != nullptr ? 0.1f * static_cast<float> (row->nudge.exchange (0)) : 0.0f; }

std::optional<SongKey> Member::songKey() const noexcept
{
    std::uint64_t latest = 0;
    if (row != nullptr) forEach (table->rows, row, Kind::master, [&] (Row& r, std::uint32_t) { latest = std::max (latest, r.key.load()); });
    return SongKey::fromIndex (static_cast<int> (latest & 0xff) - 1);
}

std::vector<Member::Voice> Member::voices() const
{
    std::vector<Voice> all;
    if (row != nullptr) forEach (table->rows, row, Kind::voice, [&] (Row& r, std::uint32_t id) { all.push_back ({ id, r.changes, 0.01f * static_cast<float> (r.gain) }); });
    return all;
}

void Member::nudgeVoices (float dB) noexcept
{
    const auto steps = static_cast<std::int32_t> (std::lround (10.0f * dB));
    if (row != nullptr) forEach (table->rows, row, Kind::voice, [&] (Row& r, std::uint32_t) { r.nudge += steps; });
}

void Member::publishKey (std::optional<SongKey> key) noexcept
{
    const int now = key ? key->index() : -1;
    if (row == nullptr || now == publishedKey) return;
    publishedKey = now;
    row->key = key ? (static_cast<std::uint64_t> (++table->lastKey) << 8) | static_cast<std::uint64_t> (now + 1) : 0;
}

} // namespace bgvl::link
