#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

#if defined(_M_X64) || defined(__x86_64__)
    #include <immintrin.h>
    #define BGVL_HAS_SSE 1
#else
    #define BGVL_HAS_SSE 0
#endif

namespace bgvl
{

inline constexpr int kMaxChannels = 2;

/// Control-rate period, in samples. Modules refresh their targets once per
/// period and interpolate in between. The engine keeps the periods aligned to
/// absolute stream time, so results do not depend on the host's block size.
inline constexpr int kControlInterval = 32;

/// Live: zero added latency, for recording through the plugin.
/// Mix: oversampling where it helps, for playback and rendering.
enum class Quality { live, mix };

/// A short run of audio, never longer than kControlInterval.
struct AudioBlock
{
    std::array<float*, kMaxChannels> channels {};
    int  numChannels = 0;
    int  numSamples  = 0;
    bool controlTick = false; ///< True when the first sample starts a control period.
};

inline constexpr float kSilenceDb = -180.0f;

inline float gainToDb (float gain) noexcept
{
    return gain > 1.0e-9f ? 20.0f * std::log10 (gain) : kSilenceDb;
}

inline float powerToDb (float power) noexcept
{
    return power > 1.0e-18f ? 10.0f * std::log10 (power) : kSilenceDb;
}

inline float dbToGain (float db) noexcept   { return std::exp (db * 0.11512925464970229f); }
inline double dbToGain (double db) noexcept { return std::exp (db * 0.11512925464970229); }

/// One-pole coefficient that covers 1 - 1/e of the remaining distance in `seconds`.
inline float onePoleCoeff (double seconds, double rate) noexcept
{
    return seconds <= 0.0 ? 1.0f : static_cast<float> (1.0 - std::exp (-1.0 / (seconds * rate)));
}

/// Quadratic soft knee. Returns how far `over` counts as being above the
/// threshold: 0 well below it, `over` well above it, smooth in between.
inline float softKnee (float over, float width) noexcept
{
    if (width <= 0.0f)            return std::max (0.0f, over);
    if (2.0f * over <= -width)    return 0.0f;
    if (2.0f * over >= width)     return over;
    const float x = over + 0.5f * width;
    return x * x / (2.0f * width);
}

/// Treats denormals as zero for the lifetime of the object.
class ScopedFlushDenormals
{
public:
#if BGVL_HAS_SSE
    ScopedFlushDenormals() noexcept : previous (_mm_getcsr()) { _mm_setcsr (previous | 0x8040u); }
    ~ScopedFlushDenormals() noexcept { _mm_setcsr (previous); }
private:
    unsigned int previous;
#elif defined(__aarch64__)
    ScopedFlushDenormals() noexcept
    {
        asm volatile ("mrs %0, fpcr" : "=r" (previous));
        const std::uint64_t flushed = previous | (std::uint64_t { 1 } << 24);
        asm volatile ("msr fpcr, %0" : : "r" (flushed));
    }
    ~ScopedFlushDenormals() noexcept { asm volatile ("msr fpcr, %0" : : "r" (previous)); }
private:
    std::uint64_t previous = 0;
#else
    ScopedFlushDenormals() noexcept = default;
#endif
public:
    ScopedFlushDenormals (const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator= (const ScopedFlushDenormals&) = delete;
};

} // namespace bgvl
