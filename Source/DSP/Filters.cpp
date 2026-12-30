#include "Filters.h"

#include <complex>

namespace bgvl
{

double BiquadCoeffs::magnitude (double w) const noexcept
{
    const std::complex<double> z = std::polar (1.0, -w);
    return std::abs ((b0 + z * (b1 + z * b2)) / (1.0 + z * (a1 + z * a2)));
}

namespace design
{
namespace
{
    constexpr double pi = std::numbers::pi;

    double safeCorner (double w0) noexcept { return std::clamp (w0, 1.0e-5, 0.97 * pi); }
    double safeQ (double q) noexcept       { return std::clamp (q, 0.05, 60.0); }

    struct Poles { double a1, a2; };

    /// Impulse-invariant mapping of the analogue pole pair.
    Poles matchedPoles (double w0, double q) noexcept
    {
        const double zeta = 0.5 / q;
        const double radius = std::exp (-zeta * w0);
        const double angle = zeta <= 1.0 ? std::cos (std::sqrt (1.0 - zeta * zeta) * w0)
                                         : std::cosh (std::sqrt (zeta * zeta - 1.0) * w0);
        return { -2.0 * radius * angle, radius * radius };
    }

    /// Basis in which a biquad's squared magnitude is linear.
    struct Phi
    {
        double p0, p1, p2;
        explicit Phi (double w) noexcept
        {
            const double s = std::sin (0.5 * w);
            p1 = s * s;
            p0 = 1.0 - p1;
            p2 = 4.0 * p0 * p1;
        }
    };

    struct PowerCoeffs
    {
        double c0, c1, c2;
        double at (const Phi& p) const noexcept { return c0 * p.p0 + c1 * p.p1 + c2 * p.p2; }
    };

    PowerCoeffs denominatorPower (const Poles& p) noexcept
    {
        const double sum = 1.0 + p.a1 + p.a2, alt = 1.0 - p.a1 + p.a2;
        return { sum * sum, alt * alt, -4.0 * p.a2 };
    }

    /// Minimum-phase numerator with the given squared magnitude.
    BiquadCoeffs withNumerator (const PowerCoeffs& power, const Poles& p) noexcept
    {
        const double r0 = std::sqrt (std::max (power.c0, 0.0));
        const double r1 = std::sqrt (std::max (power.c1, 0.0));
        const double w = 0.5 * (r0 + r1);
        const double b0 = 0.5 * (w + std::sqrt (std::max (w * w + power.c2, 0.0)));
        return { b0, 0.5 * (r0 - r1), b0 > 0.0 ? -power.c2 / (4.0 * b0) : 0.0, p.a1, p.a2 };
    }

    /// 1/H. Valid because every numerator built here is minimum phase.
    BiquadCoeffs inverted (const BiquadCoeffs& c) noexcept
    {
        const double g = 1.0 / c.b0;
        return { g, c.a1 * g, c.a2 * g, c.b1 * g, c.b2 * g };
    }

    BiquadCoeffs scaled (BiquadCoeffs c, double g) noexcept
    {
        c.b0 *= g;  c.b1 *= g;  c.b2 *= g;
        return c;
    }

    BiquadCoeffs bellBoost (double w0, double q, double gainDb) noexcept
    {
        const double a = std::pow (10.0, gainDb / 40.0);
        const double peak = a * a;
        const Poles poles = matchedPoles (w0, a * q);
        const PowerCoeffs den = denominatorPower (poles);
        const Phi phi (w0);

        // Unity at DC, `peak` at the centre, and zero slope at the centre.
        const double r1 = den.at (phi) * peak * peak;
        const double r2 = (-den.c0 + den.c1 + 4.0 * (phi.p0 - phi.p1) * den.c2) * peak * peak;
        PowerCoeffs num {};
        num.c0 = den.c0;
        num.c2 = (r1 - r2 * phi.p1 - num.c0) / (4.0 * phi.p1 * phi.p1);
        num.c1 = r2 + num.c0 + 4.0 * (phi.p1 - phi.p0) * num.c2;
        return withNumerator (num, poles);
    }

    BiquadCoeffs highShelfCut (double w0, double q, double gainDb) noexcept
    {
        const double a = std::pow (10.0, gainDb / 40.0); // <= 1
        const double root = std::sqrt (a);

        const auto analoguePower = [=] (double w) noexcept
        {
            const double x = w / w0, x2 = x * x, damping = root * x / q;
            const double nr = 1.0 - a * x2, dr = a - x2;
            return a * a * (nr * nr + damping * damping) / (dr * dr + damping * damping);
        };

        const Poles poles = matchedPoles (w0 * root, q);
        const PowerCoeffs den = denominatorPower (poles);
        const double mid = std::min (w0, 0.7 * pi);
        const Phi phi (mid);

        PowerCoeffs num {};
        num.c0 = den.c0; // Unity at DC.
        num.c1 = den.c1 * analoguePower (pi);
        num.c2 = (den.at (phi) * analoguePower (mid) - num.c0 * phi.p0 - num.c1 * phi.p1) / phi.p2;
        return withNumerator (num, poles);
    }
} // namespace

BiquadCoeffs lowPass (double w0, double q) noexcept
{
    w0 = safeCorner (w0);  q = safeQ (q);

    const auto analoguePower = [=] (double w) noexcept
    {
        const double x = w / w0, a = 1.0 - x * x, b = x / q;
        return 1.0 / (a * a + b * b);
    };

    const Poles poles = matchedPoles (w0, q);
    const PowerCoeffs den = denominatorPower (poles);
    const double mid = std::min (w0, 0.7 * pi);
    const Phi phi (mid);

    PowerCoeffs num {};
    num.c0 = den.c0; // Unity at DC.
    num.c1 = den.c1 * analoguePower (pi);
    num.c2 = (den.at (phi) * analoguePower (mid) - num.c0 * phi.p0 - num.c1 * phi.p1) / phi.p2;
    return withNumerator (num, poles);
}

BiquadCoeffs highPass (double w0, double q) noexcept
{
    w0 = safeCorner (w0);  q = safeQ (q);
    const Poles poles = matchedPoles (w0, q);
    const PowerCoeffs den = denominatorPower (poles);
    const Phi phi (w0);
    const double b0 = q * std::sqrt (std::max (den.at (phi), 0.0)) / (4.0 * phi.p1);
    return { b0, -2.0 * b0, b0, poles.a1, poles.a2 };
}

BiquadCoeffs bandPass (double w0, double q) noexcept
{
    w0 = safeCorner (w0);  q = safeQ (q);
    const Poles poles = matchedPoles (w0, q);
    const PowerCoeffs den = denominatorPower (poles);
    const Phi phi (w0);
    const double r1 = den.at (phi);
    const double r2 = -den.c0 + den.c1 + 4.0 * (phi.p0 - phi.p1) * den.c2;
    const double n2 = (r1 - r2 * phi.p1) / (4.0 * phi.p1 * phi.p1);
    const double n1 = std::max (0.0, r2 + 4.0 * (phi.p1 - phi.p0) * n2);
    const double b1 = -0.5 * std::sqrt (n1);
    const double b0 = 0.5 * (std::sqrt (std::max (n2 + b1 * b1, 0.0)) - b1);
    return { b0, b1, -b0 - b1, poles.a1, poles.a2 };
}

BiquadCoeffs bell (double w0, double q, double gainDb) noexcept
{
    w0 = safeCorner (w0);  q = safeQ (q);
    // A cut is the exact mirror of the boost, which also keeps its error small.
    return gainDb >= 0.0 ? bellBoost (w0, q, gainDb) : inverted (bellBoost (w0, q, -gainDb));
}

BiquadCoeffs highShelf (double w0, double q, double gainDb) noexcept
{
    w0 = safeCorner (w0);  q = safeQ (q);
    return gainDb <= 0.0 ? highShelfCut (w0, q, gainDb) : inverted (highShelfCut (w0, q, -gainDb));
}

BiquadCoeffs lowShelf (double w0, double q, double gainDb) noexcept
{
    // Raising the lows by G equals lowering the highs by G and adding G overall.
    return scaled (highShelf (w0, q, -gainDb), std::pow (10.0, gainDb / 20.0));
}

BiquadCoeffs notch (double w0, double q) noexcept
{
    w0 = safeCorner (w0);  q = safeQ (q);
    const Poles poles = matchedPoles (w0, q);
    const double c = std::cos (w0);
    const double b0 = (1.0 + poles.a1 + poles.a2) / (2.0 - 2.0 * c);
    return { b0, -2.0 * c * b0, b0, poles.a1, poles.a2 };
}

} // namespace design

SvfCoeffs SvfCoeffs::from (const BiquadCoeffs& c) noexcept
{
    const double p = 1.0 + c.a1 + c.a2;
    const double q = 1.0 - c.a1 + c.a2;
    const double g = std::sqrt (p / q);
    const double d = 4.0 / q;
    const double k = (1.0 - c.a2) * d / (2.0 * g);

    const double low  = (c.b0 + c.b1 + c.b2) / p;
    const double high = (c.b0 - c.b1 + c.b2) / q;
    const double band = (c.b0 - c.b2) * d / (2.0 * g);

    SvfCoeffs s;
    s.a1 = 1.0 / d;
    s.a2 = g * s.a1;
    s.a3 = g * s.a2;
    s.m0 = high;
    s.m1 = band - k * high;
    s.m2 = low - high;
    return s;
}

void GlidingFilter::process (const AudioBlock& block, const std::array<float*, kMaxChannels>& output) noexcept
{
    SvfCoeffs c = current;

    for (int ch = 0; ch < block.numChannels; ++ch)
    {
        SvfState s = states[static_cast<std::size_t> (ch)];
        const float* const in = block.channels[static_cast<std::size_t> (ch)];
        float* const out = output[static_cast<std::size_t> (ch)];
        c = current;

        if (gliding)
        {
            for (int i = 0; i < block.numSamples; ++i)
            {
                out[i] = static_cast<float> (s.process (in[i], c));
                c = c + step;
            }
        }
        else
        {
            for (int i = 0; i < block.numSamples; ++i)
                out[i] = static_cast<float> (s.process (in[i], c));
        }

        states[static_cast<std::size_t> (ch)] = s;
    }

    current = c;
}

} // namespace bgvl
