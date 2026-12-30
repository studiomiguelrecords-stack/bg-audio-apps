#include "Plan.h"

namespace bgvl
{
namespace
{
    bool holds (const std::vector<int>& list, int slot) noexcept { return std::find (list.begin(), list.end(), slot) != list.end(); }
}

Routing Routing::without (int slot) const
{
    auto rest = main;
    std::erase (rest, slot);
    auto r = withMain (std::move (rest));
    for (auto& l : r.lanes) std::erase (l.modules, slot);
    return r;
}

Routing Routing::with (int slot, int lane, std::size_t position) const
{
    auto target = on (lane);
    std::erase (target, slot);
    target.insert (target.begin() + static_cast<std::ptrdiff_t> (std::min (position, target.size())), slot);
    if (lane < 0) return withMain (std::move (target)); // Lanes that start after it follow it.
    auto r = without (slot);
    r.lanes[static_cast<std::size_t> (lane)].active = true;
    r.lanes[static_cast<std::size_t> (lane)].modules = std::move (target);
    return r;
}

int Routing::laneOf (int slot) const noexcept
{
    if (holds (main, slot)) return -1;
    for (int i = 0; i < ModulePool::kLanes; ++i)
        if (const auto& lane = lanes[static_cast<std::size_t> (i)]; lane.active && holds (lane.modules, slot)) return i;
    return -2;
}

Routing Routing::withMain (std::vector<int> newMain) const
{
    Routing r = *this;
    for (auto& lane : r.lanes)
    {
        std::erase_if (lane.modules, [&] (int slot) { return holds (newMain, slot); });
        auto at = std::find (main.begin(), main.end(), lane.tap);
        while (lane.tap != kFromInput && ! holds (newMain, lane.tap))
            lane.tap = at == main.begin() || at == main.end() ? kFromInput : *--at;
    }
    r.main = std::move (newMain);
    return r;
}

bool Plan::isValid (const ModulePool& pool, const Routing& routing) noexcept
{
    std::array<bool, 256> used {};
    std::size_t steps = 4; // Input, align, fade, output.
    const auto accept = [&] (const std::vector<int>& list)
    {
        for (const int slot : list)
        {
            if (slot < 0 || slot >= pool.size() || ! pool[slot].info().movable) return false;
            if (std::exchange (used[static_cast<std::size_t> (slot)], true)) return false;
        }
        steps += list.size();
        return true;
    };

    if (! accept (routing.main)) return false;
    for (const auto& lane : routing.lanes)
    {
        if (! lane.active) continue;
        steps += 2;
        if (! accept (lane.modules)) return false;
        if (lane.tap != Routing::kFromInput && ! holds (routing.main, lane.tap)) return false;
    }
    return steps <= static_cast<std::size_t> (kMaxOps);
}

std::unique_ptr<const Plan> Plan::compile (const ModulePool& pool, const Routing& routing, Quality quality, const ExternalMap& externals)
{
    if (! isValid (pool, routing)) return nullptr;

    std::unique_ptr<Plan> plan (new Plan());
    plan->planQuality = quality;

    const auto emit = [&] (PlanOp::Kind kind, int slot, int lane)
    {
        PlanOp op;
        op.kind = kind;
        op.slot = static_cast<std::int16_t> (slot);
        op.lane = static_cast<std::int8_t> (lane);
        if (const auto e = externals.find (slot); e != externals.end() && e->second != nullptr)
        {
            op.external = e->second.get();
            op.externalLatency = std::clamp (op.external->latencySamples(), 0, ExternalProcessor::kMaxLatency);
            plan->keptAlive.push_back (e->second);
        }
        plan->operations[static_cast<std::size_t> (plan->numOps++)] = op;
    };

    bool parallel = false;
    const auto forEachLane = [&] (auto&& work)
    {
        for (int i = 0; i < ModulePool::kLanes; ++i)
            if (const auto& lane = routing.lanes[static_cast<std::size_t> (i)]; lane.active) { parallel = true; work (i, lane); }
    };
    const auto tapsAfter = [&] (int slot)
    {
        forEachLane ([&] (int i, const Routing::Lane& lane) { if (lane.tap == slot) emit (PlanOp::Kind::tap, pool.laneIndex (i), i); });
    };

    emit (PlanOp::Kind::module, pool.inputIndex(), -1);
    tapsAfter (Routing::kFromInput);
    for (const int slot : routing.main)
    {
        emit (PlanOp::Kind::module, slot, -1);
        tapsAfter (slot);
    }
    forEachLane ([&] (int i, const Routing::Lane& lane) { for (const int slot : lane.modules) emit (PlanOp::Kind::module, slot, i); });
    if (parallel) emit (PlanOp::Kind::align, -1, -1);
    forEachLane ([&] (int i, const Routing::Lane&) { emit (PlanOp::Kind::mix, pool.laneIndex (i), i); });
    emit (PlanOp::Kind::laneFade, -1, -1);
    emit (PlanOp::Kind::module, pool.outputIndex(), -1);
    return plan;
}

bool Plan::contains (int slot) const noexcept
{
    for (const auto& op : ops())
        if ((op.kind == PlanOp::Kind::module || op.kind == PlanOp::Kind::mix) && op.slot == slot) return true;
    return false;
}

Plan::Timing Plan::timing (const ModulePool& pool) const noexcept
{
    Timing t;
    int main = 0;
    std::array<int, ModulePool::kLanes> arrival {};
    for (const auto& op : ops())
    {
        const auto lane = static_cast<std::size_t> (std::max<int> (0, op.lane));
        switch (op.kind)
        {
            case PlanOp::Kind::module: (op.lane < 0 ? main : arrival[lane]) += op.externalLatency + pool[op.slot].latencySamples (planQuality); break;
            case PlanOp::Kind::tap:    arrival[lane] = main; break;
            case PlanOp::Kind::align:
            {
                const int together = std::max (main, *std::max_element (arrival.begin(), arrival.end()));
                t.mainDelay = together - main;
                for (std::size_t i = 0; i < arrival.size(); ++i) t.laneDelay[i] = together - arrival[i];
                main = together;
                break;
            }
            case PlanOp::Kind::mix:
            case PlanOp::Kind::laneFade: break;
        }
    }
    t.total = main;
    return t;
}

} // namespace bgvl
