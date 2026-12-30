#include "Module.h"

namespace bgvl
{

float ParamSpec::clamp (float v) const noexcept
{
    if (! std::isfinite (v)) return def;
    if (kind == Kind::toggle) return v >= 0.5f ? 1.0f : 0.0f;
    if (kind == Kind::choice) v = std::round (v);
    return std::clamp (v, min, max);
}

float ParamSpec::toNormalised (float v) const noexcept
{
    v = clamp (v);
    if (max <= min) return 0.0f;
    if (scale == Scale::logarithmic)
        return std::clamp (std::log (v / min) / std::log (max / min), 0.0f, 1.0f);
    return (v - min) / (max - min);
}

float ParamSpec::fromNormalised (float n) const noexcept
{
    n = std::isfinite (n) ? std::clamp (n, 0.0f, 1.0f) : toNormalised (def);
    if (scale == Scale::logarithmic)
        return clamp (min * std::exp (n * std::log (max / min)));
    return clamp (min + n * (max - min));
}

Module::Module (std::vector<ParamSpec> paramSpecs)
    : paramList (std::move (paramSpecs)),
      values (std::make_unique<std::atomic<float>[]> (paramList.size()))
{
    setDefaults();
}

int Module::indexOf (std::string_view paramId) const noexcept
{
    for (std::size_t i = 0; i < paramList.size(); ++i)
        if (paramList[i].id == paramId)
            return static_cast<int> (i);
    return -1;
}

void Module::set (int index, float v) noexcept
{
    const auto i = static_cast<std::size_t> (index);
    values[i].store (paramList[i].clamp (v), std::memory_order_relaxed);
}

void Module::setDefaults() noexcept
{
    for (std::size_t i = 0; i < paramList.size(); ++i)
        values[i].store (paramList[i].def, std::memory_order_relaxed);
}

} // namespace bgvl
