#include "ChainController.h"

namespace bgvl
{

ChainController::ChainController (ModulePool& modulePool, Engine& audioEngine)
    : pool (modulePool), engine (audioEngine)
{
    Routing start;
    start.main = defaultOrder (pool);
    apply (std::move (start), Quality::mix);
}

std::vector<int> ChainController::defaultOrder (const ModulePool& pool)
{
    return { pool.find ("cleanup.1"), pool.find ("eq.1"), pool.find ("fet.1"), pool.find ("deess.1"), pool.find ("eq.2") };
}

std::vector<int> ChainController::order() const
{
    const std::scoped_lock guard (lock);
    return current.main;
}

Routing ChainController::routing() const
{
    const std::scoped_lock guard (lock);
    return current;
}

Quality ChainController::quality() const
{
    const std::scoped_lock guard (lock);
    return currentQuality;
}

bool ChainController::apply (Routing newRouting, Quality newQuality)
{
    for (auto& lane : newRouting.lanes) if (! lane.active) lane = {};
    const std::scoped_lock guard (lock);
    if (! rebuild (newRouting, newQuality)) return false;
    current = std::move (newRouting);
    currentQuality = newQuality;
    return true;
}

bool ChainController::rebuild (const Routing& wanted, Quality q)
{
    auto plan = Plan::compile (pool, wanted, q, externals);
    if (plan == nullptr) return false;
    submitted = Plan::compile (pool, wanted, q, externals);
    engine.submit (std::move (plan));
    return true;
}

void ChainController::setExternal (int slot, std::shared_ptr<ExternalProcessor> processor)
{
    const std::scoped_lock guard (lock);
    if (processor != nullptr) externals[slot] = std::move (processor);
    else                      externals.erase (slot);
    rebuild (current, currentQuality);
}

bool ChainController::refreshLatency()
{
    const std::scoped_lock guard (lock);
    bool changed = false;
    for (const auto& op : submitted->ops())
        if (op.external != nullptr)
            changed = changed || std::clamp (op.external->latencySamples(), 0, ExternalProcessor::kMaxLatency) != op.externalLatency;
    if (changed) rebuild (current, currentQuality);
    return changed;
}

int ChainController::latencySamples() const
{
    const std::scoped_lock guard (lock);
    return submitted->timing (pool).total;
}

} // namespace bgvl
