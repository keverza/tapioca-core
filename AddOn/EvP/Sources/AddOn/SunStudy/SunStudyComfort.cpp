#include "SunStudy/SunStudyComfort.hpp"

#include <algorithm>
#include <cmath>

namespace evp::sunstudy {
namespace {
constexpr double kSigma = 5.670374419e-8;
constexpr double kPi = 3.141592653589793;
struct Term {
    double coefficient;
    int air, wind, delta, pressure;
};
constexpr Term kTerms[] = {
#include "SunStudy/UtciCoefficients.inc"
};
std::array<double, 7> Powers (double x)
{
    std::array<double, 7> powers { 1.0 };
    for (size_t i = 1; i < powers.size (); ++i)
        powers[i] = powers[i - 1] * x;
    return powers;
}

// Hardy (1998), saturation vapour pressure over water, Pa -> kPa.
double SaturationKpa (double airC)
{
    constexpr double g[] = { -2836.5744,   -6028.076559,  19.54263612,   -0.02737830188,
                             1.6261698e-5, 7.0229056e-10, -1.8680009e-13 };
    const double t = airC + 273.15;
    double logPressure = 2.7150305 * std::log (t);
    double power = 1.0 / (t * t);
    for (double coefficient : g) {
        logPressure += coefficient * power;
        power *= t;
    }
    return std::exp (logPressure) / 1000.0;
}
} // namespace

ComfortView StandingView (const std::vector<rust::SkyPatch>& patches, const uint8_t* open)
{
    ComfortView view;
    for (size_t p = 0; p < patches.size (); ++p) {
        const double share = double (open[p]) / rust::kShareFull;
        view.diffuseShare += share * patches[p].moment[2] / kPi;
        view.skyFraction += share * patches[p].solidAngle / (4.0 * kPi);
    }
    return view;
}

ComfortInterval::ComfortInterval (const ComfortWeather& w, const rust::ClimateInterval& light)
    : airC (w.airC), infrared (w.skyInfrared), surfaceFlux (kSigma * std::pow (airC + 273.15, 4)),
      direct (light.sun[2] > 0.0 ? light.dni : 0.0), diffuse (light.dhi),
      reflected ((light.albedo > 0.0 && light.albedo <= 1.0 ? light.albedo : 0.2) * (direct * light.sun[2] + diffuse)),
      hours (light.hours), month (size_t (light.month)),
      radiantValid (month < 12 && std::isfinite (airC) && std::isfinite (infrared) && infrared >= 0.0 &&
                    std::isfinite (light.dni) && light.dni >= 0.0 && std::isfinite (diffuse) && diffuse >= 0.0 &&
                    std::isfinite (hours) && hours > 0.0),
      utciValid (radiantValid && std::isfinite (w.humidityPct) && std::isfinite (w.wind10m)), clamped (false)
{
    if (!utciValid)
        return;
    const double air = std::clamp (airC, -50.0, 50.0);
    const double wind = std::clamp (w.wind10m, 0.5, 17.0);
    const double rh = std::clamp (w.humidityPct, 0.0, 100.0);
    const double vapour = rh * 0.01 * SaturationKpa (air);
    const double pressure = std::min (5.0, vapour);
    clamped = air != airC || wind != w.wind10m || rh != w.humidityPct || pressure != vapour;
    const auto t = Powers (air), v = Powers (wind), p = Powers (pressure);
    // At a given weather interval only the radiant difference varies by sample.
    for (const auto& term : kTerms)
        polynomial[term.delta] += term.coefficient * t[term.air] * v[term.wind] * p[term.pressure];
}

double ComfortInterval::Utci (double radiantC, bool& limited) const
{
    const double difference = radiantC - airC;
    const double d = std::clamp (difference, -30.0, 70.0);
    limited = clamped || d != difference;
    double value = 0.0;
    for (auto it = polynomial.rbegin (); it != polynomial.rend (); ++it)
        value = value * d + *it;
    return utciValid ? value : std::numeric_limits<double>::quiet_NaN ();
}

double ComfortInterval::RadiantTemperature (ComfortView view, bool sunlit) const
{
    if (!radiantValid)
        return std::nan ("");
    const double longwave = view.skyFraction * infrared + (1.0 - view.skyFraction) * surfaceFlux;
    const double shortwave = (sunlit ? 0.22 * direct : 0.0) + 0.5 * (view.diffuseShare * diffuse + reflected);
    return std::sqrt (std::sqrt ((longwave + 0.7 / 0.97 * shortwave) / kSigma)) - 273.15;
}

double ComfortInterval::Add (ComfortView view, bool sunlit, ComfortSample& sample) const
{
    const double radiantC = RadiantTemperature (view, sunlit);
    if (!std::isfinite (radiantC))
        return std::nan ("");
    sample.mrtSum[month] += radiantC * hours;
    sample.mrtHours[month] += hours;
    if (!utciValid)
        return std::nan ("");
    bool limited;
    const double utci = Utci (radiantC, limited);
    // Cold-side boundaries enter the warmer class; 26 C is still no stress.
    constexpr double cold[] = { -40, -27, -13, 0, 9 }, hot[] = { 26, 32, 38, 46 };
    const size_t band =
        size_t (std::upper_bound (cold, cold + 5, utci) - cold) + size_t (std::lower_bound (hot, hot + 4, utci) - hot);
    sample.utciSum[month] += utci * hours;
    sample.validHours[month] += hours;
    sample.stressHours[band] += hours;
    if (band == 5)
        sample.comfortableHours[month] += hours;
    if (limited)
        sample.clampedHours[month] += hours;
    return utci;
}
} // namespace evp::sunstudy
