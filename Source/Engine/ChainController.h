#pragma once

#include "Engine.h"

#include <mutex>

namespace bgvl
{

/// Owns the editable module order and turns every change into a new plan.
///
/// Safe to call from the interface and from host state callbacks, which some
/// hosts issue on other threads. Never called by the audio thread, so taking a
/// lock here is harmless.
class ChainController
{
public:
    ChainController (ModulePool& modulePool, Engine& audioEngine);

    std::vector<int> order() const; ///< Of the main lane.
    Routing routing() const;
    Quality quality() const;

    /// Replaces order and quality together. Returns false and changes nothing
    /// when the order is invalid.
    bool apply (Routing newRouting, Quality newQuality);

    /// Changes the main lane and keeps the parallel ones.
    bool apply (std::vector<int> newOrder, Quality newQuality) { return apply (routing().withMain (std::move (newOrder)), newQuality); }

    bool setOrder (std::vector<int> newOrder) { return apply (std::move (newOrder), quality()); }
    bool setQuality (Quality q)               { return apply (routing(), q); }

    /// Puts a hosted plugin into its slot, or takes it out with null. The old one
    /// is released once the audio thread has let go of it.
    void setExternal (int slot, std::shared_ptr<ExternalProcessor> processor);

    /// Rebuilds the plan after a hosted plugin has changed its latency. False
    /// when nothing had changed.
    bool refreshLatency();

    /// Latency of the current order, as it should be reported to the host.
    int latencySamples() const;

    /// Cleanup, corrective EQ, compressor, de-esser, tone EQ.
    static std::vector<int> defaultOrder (const ModulePool& pool);

private:
    ModulePool& pool;
    Engine& engine;

    mutable std::mutex lock;
    bool rebuild (const Routing&, Quality);

    Routing current;
    ExternalMap externals;
    std::unique_ptr<const Plan> submitted; ///< A copy of what the engine was given last, for its latency.
    Quality currentQuality = Quality::mix;
};

} // namespace bgvl
