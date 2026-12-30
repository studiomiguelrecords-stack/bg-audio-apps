#pragma once

#include "Metering.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace bgvl
{

/// Describes one parameter in natural units (dB, Hz, ms, ...).
///
/// Once released, `id`, `min`, `max`, `scale` and the order of `choices` are a
/// contract with every saved project. Add parameters freely, never change these.
struct ParamSpec
{
    enum class Kind  { continuous, choice, toggle };
    enum class Scale { linear, logarithmic };

    std::string id;
    std::string name;
    std::string unit;
    Kind  kind  = Kind::continuous;
    Scale scale = Scale::linear;
    float min = 0.0f, max = 1.0f, def = 0.0f;
    int   decimals = 1;
    std::vector<std::string> choices;
    std::string minLabel; ///< Shown instead of the number at the minimum, e.g. "Off".

    static ParamSpec toggle (std::string id, std::string name, bool def)
    {
        ParamSpec s;
        s.id = std::move (id);
        s.name = std::move (name);
        s.kind = Kind::toggle;
        s.def = def ? 1.0f : 0.0f;
        return s;
    }

    static ParamSpec choice (std::string id, std::string name, std::vector<std::string> choices, int def)
    {
        ParamSpec s;
        s.id = std::move (id);
        s.name = std::move (name);
        s.kind = Kind::choice;
        s.max = static_cast<float> (choices.size() - 1);
        s.def = static_cast<float> (def);
        s.choices = std::move (choices);
        return s;
    }

    static ParamSpec number (std::string id, std::string name, std::string unit,
                             float min, float max, float def, int decimals = 1,
                             Scale scale = Scale::linear, std::string minLabel = {})
    {
        ParamSpec s;
        s.id = std::move (id);
        s.name = std::move (name);
        s.unit = std::move (unit);
        s.min = min;
        s.max = max;
        s.def = def;
        s.decimals = decimals;
        s.scale = scale;
        s.minLabel = std::move (minLabel);
        return s;
    }

    float clamp (float v) const noexcept;       ///< Limits to range, rounds discrete kinds, rejects NaN.
    float toNormalised (float v) const noexcept;
    float fromNormalised (float n) const noexcept;
};

/// Base class of every processing module.
///
/// Parameter values are atomics written by any thread and read by the audio
/// thread at control ticks. prepare() may allocate; everything else that runs
/// during playback may not.
class Module
{
public:
    explicit Module (std::vector<ParamSpec> paramSpecs);
    virtual ~Module() = default;

    Module (const Module&) = delete;
    Module& operator= (const Module&) = delete;

    std::span<const ParamSpec> specs() const noexcept { return paramList; }
    int indexOf (std::string_view paramId) const noexcept; ///< -1 when unknown.

    float get (int index) const noexcept { return values[static_cast<std::size_t> (index)].load (std::memory_order_relaxed); }
    void  set (int index, float v) noexcept;
    void  setDefaults() noexcept;

    virtual void prepare (double sampleRate) = 0;

    /// Clears audio history and snaps smoothed values to their targets.
    virtual void reset() noexcept = 0;

    /// Called on the audio thread while the output is silent.
    virtual void setQuality (Quality) noexcept {}
    virtual int  latencySamples (Quality) const noexcept { return 0; }

    /// Modules with a long memory stop listening while the order of the chain
    /// changes, or the jump in their input would ring on in their tail.
    /// Called at control ticks; closeFeed() takes effect at once.
    virtual void setFeed (bool /*open*/) noexcept {}
    virtual void closeFeed() noexcept {}

    /// In a parallel lane, effects that add to the voice leave the voice itself
    /// out: the main lane already carries it. Called while the output is silent.
    virtual void setWetOnly (bool) noexcept {}
    virtual bool addsToVoice() const noexcept { return false; }

    /// Processes in place. Called with at most kControlInterval samples.
    virtual void process (AudioBlock& block) noexcept = 0;

    /// Direct access for code that binds a parameter to a host or a control.
    /// Write only values that went through ParamSpec::clamp().
    std::atomic<float>& raw (int index) noexcept { return values[static_cast<std::size_t> (index)]; }

    // Raised while processing. The slot moves both into its MeterTrack.
    PeakMeter reductionDb; ///< Gain reduction, positive dB.
    PeakMeter detector;    ///< What the threshold is compared with, as a linear value.

private:
    std::vector<ParamSpec> paramList;
    std::unique_ptr<std::atomic<float>[]> values;
};

} // namespace bgvl
