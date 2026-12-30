#pragma once

#include "Common.h"

namespace bgvl
{

/// Normalised biquad: (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2).
struct BiquadCoeffs
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

    /// Magnitude at angular frequency `w`, in radians per sample.
    double magnitude (double w) const noexcept;
};

/// Filter designs whose magnitude follows the analogue curve up to Nyquist.
///
/// The usual bilinear transform squeezes everything towards Nyquist, which
/// makes a 10 kHz bell at 44.1 kHz several dB wrong in the top octave. Here the
/// poles come from the analogue prototype by impulse invariance and the zeros
/// are solved so that the magnitude matches at chosen frequencies. The approach
/// follows M. Vicanek, "Matched Second Order Digital Filters" (2016).
///
/// `w0` is the corner in radians per sample and is clamped to a safe range.
namespace design
{
    BiquadCoeffs lowPass   (double w0, double q) noexcept;
    BiquadCoeffs highPass  (double w0, double q) noexcept;
    BiquadCoeffs bandPass  (double w0, double q) noexcept; ///< Unity gain at the centre.
    BiquadCoeffs bell      (double w0, double q, double gainDb) noexcept;
    BiquadCoeffs lowShelf  (double w0, double q, double gainDb) noexcept;
    BiquadCoeffs highShelf (double w0, double q, double gainDb) noexcept;
    BiquadCoeffs notch     (double w0, double q) noexcept;
}

/// Coefficients of a trapezoidal state-variable filter. Any stable biquad can
/// be expressed this way, and the structure stays well behaved while its
/// coefficients move, which a direct-form biquad does not.
struct SvfCoeffs
{
    double a1 = 1.0, a2 = 0.0, a3 = 0.0; ///< Integrator network.
    double m0 = 1.0, m1 = 0.0, m2 = 0.0; ///< Output mix of input, band and low.

    static SvfCoeffs from (const BiquadCoeffs&) noexcept;
    static constexpr SvfCoeffs zero() noexcept { return { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 }; }

    SvfCoeffs operator+ (const SvfCoeffs& o) const noexcept
    {
        return { a1 + o.a1, a2 + o.a2, a3 + o.a3, m0 + o.m0, m1 + o.m1, m2 + o.m2 };
    }
    SvfCoeffs operator- (const SvfCoeffs& o) const noexcept
    {
        return { a1 - o.a1, a2 - o.a2, a3 - o.a3, m0 - o.m0, m1 - o.m1, m2 - o.m2 };
    }
    SvfCoeffs operator* (double s) const noexcept
    {
        return { a1 * s, a2 * s, a3 * s, m0 * s, m1 * s, m2 * s };
    }
};

/// One channel of filter state.
struct SvfState
{
    double ic1 = 0.0, ic2 = 0.0;

    void reset() noexcept { ic1 = ic2 = 0.0; }

    double process (double x, const SvfCoeffs& c) noexcept
    {
        const double v3 = x - ic2;
        const double v1 = c.a1 * ic1 + c.a2 * v3;
        const double v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        return c.m0 * x + c.m1 * v1 + c.m2 * v2;
    }
};

/// Stereo filter whose coefficients glide linearly across one control period.
class GlidingFilter
{
public:
    void reset() noexcept
    {
        for (auto& s : states) s.reset();
    }

    void snapTo (const SvfCoeffs& c) noexcept
    {
        current = target = c;
        step = SvfCoeffs::zero();
        gliding = false;
    }

    /// Call at a control tick. The glide ends exactly on the next tick.
    void glideTo (const SvfCoeffs& c) noexcept
    {
        current = target;
        target = c;
        step = (target - current) * (1.0 / kControlInterval);
        gliding = true;
    }

    /// Call at a control tick when nothing changed.
    void hold() noexcept
    {
        current = target;
        gliding = false;
    }

    /// Filters `block` into `output` (in-place safe).
    void process (const AudioBlock& block, const std::array<float*, kMaxChannels>& output) noexcept;

private:
    std::array<SvfState, kMaxChannels> states;
    SvfCoeffs current, target, step = SvfCoeffs::zero();
    bool gliding = false;
};

} // namespace bgvl
