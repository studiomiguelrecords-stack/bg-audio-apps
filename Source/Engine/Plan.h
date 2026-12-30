#pragma once

#include "ModulePool.h"

#include <algorithm>
#include <map>
#include <utility>

namespace bgvl
{

/// What plays where. The main lane runs from the input to the output. Each
/// parallel lane takes a copy of the voice from somewhere along the main lane,
/// works on it alone, and is added back before the output stage.
struct Routing
{
    static constexpr int kFromInput = -1;

    struct Lane
    {
        bool active = false;
        std::vector<int> modules; ///< Slots, in order. May be empty: a plain copy.
        int tap = kFromInput;     ///< The main lane's module it starts after.

        bool operator== (const Lane&) const = default;
    };

    std::vector<int> main;
    std::array<Lane, ModulePool::kLanes> lanes;

    bool operator== (const Routing&) const = default;

    /// Lane of a slot: -1 for the main one, -2 when it is not in use.
    int laneOf (int slot) const noexcept;

    /// Another main lane with the same parallel ones. A lane whose starting
    /// module is gone starts after the one that came before it. Modules that
    /// are now on the main lane leave the others.
    Routing withMain (std::vector<int> newMain) const;

    /// Takes a slot out, wherever it is.
    Routing without (int slot) const;

    /// Puts a slot on a lane (-1: the main one), wherever it was before.
    Routing with (int slot, int lane, std::size_t position) const;

    /// The slots of a lane, -1 for the main one.
    const std::vector<int>& on (int lane) const { return lane < 0 ? main : lanes[static_cast<std::size_t> (lane)].modules; }
};

/// One step the audio thread executes.
struct PlanOp
{
    enum class Kind : std::uint8_t
    {
        module,   ///< Run the module in `slot` on its lane.
        tap,      ///< Copy the main lane into `lane`.
        align,    ///< Delay the main lane until the slowest lane has caught up.
        mix,      ///< Add `lane` to the main lane.
        laneFade  ///< Where everything is silenced while a new plan takes over.
    };

    Kind kind = Kind::module;
    std::int8_t  lane = -1; ///< -1: the main lane.
    std::int16_t slot = -1;
    ExternalProcessor* external = nullptr; ///< Hosted slots only. Null: pass through.
    int externalLatency = 0;
};

/// External processors by slot.
using ExternalMap = std::map<int, std::shared_ptr<ExternalProcessor>>;

/// Immutable processing order. Built and validated off the audio thread, then
/// handed over by pointer. Never modified afterwards.
class Plan
{
public:
    static constexpr int kMaxOps = 64;

    /// Returns null when the routing is invalid for this pool.
    static std::unique_ptr<const Plan> compile (const ModulePool& pool, const Routing& routing, Quality quality, const ExternalMap& externals = {});

    /// Every entry must be a movable slot, no slot may appear twice, and lanes
    /// must start after something on the main lane.
    static bool isValid (const ModulePool& pool, const Routing& routing) noexcept;

    std::span<const PlanOp> ops() const noexcept { return { operations.data(), static_cast<std::size_t> (numOps) }; }
    Quality quality() const noexcept             { return planQuality; }
    bool    contains (int slot) const noexcept;
    bool    hasExternals() const noexcept        { return ! keptAlive.empty(); }

    /// Delays that bring all lanes together, in samples.
    struct Timing
    {
        int total = 0;     ///< What the host is told.
        int mainDelay = 0;
        std::array<int, ModulePool::kLanes> laneDelay {};
    };
    Timing timing (const ModulePool& pool) const noexcept;

private:
    Plan() = default;

    std::array<PlanOp, kMaxOps> operations {};
    int     numOps = 0;
    std::vector<std::shared_ptr<ExternalProcessor>> keptAlive; ///< As long as any plan refers to them.
    Quality planQuality = Quality::mix;
};

} // namespace bgvl
