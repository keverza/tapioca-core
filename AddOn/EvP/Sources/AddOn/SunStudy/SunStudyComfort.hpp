#pragma once

#include "SunStudy/SunStudyRustClimate.hpp"

namespace evp::sunstudy {

struct ComfortWeather {
    double airC, humidityPct, wind10m, skyInfrared; // EPW, W/m2 for infrared
};

struct ComfortSample {
    rust::Monthly mrtSum {}, mrtHours {}, utciSum {}, validHours {}, comfortableHours {}, clampedHours {};
    std::array<double, 10> stressHours {}; // COST 730, extreme cold to extreme heat
};

// For up-facing receptors only. The mask must cover the entire upper hemisphere.
struct ComfortView {
    double diffuseShare = 0.0; // projected share for isotropic horizontal diffuse
    double skyFraction = 0.0;  // open sky solid angle / 4 pi
};

ComfortView StandingView (const std::vector<rust::SkyPatch>& patches, const uint8_t* open);

class ComfortInterval {
  public:
    ComfortInterval (const ComfortWeather& weather, const rust::ClimateInterval& light);
    double Add (ComfortView view, bool sunlit, ComfortSample& sample) const;
    double Utci (double radiantC, bool& limited) const;
    double RadiantTemperature (ComfortView view, bool sunlit) const;

  private:
    std::array<double, 7> polynomial {};
    double airC, infrared, surfaceFlux, direct, diffuse, reflected, hours;
    size_t month;
    bool radiantValid, utciValid, clamped;
};

} // namespace evp::sunstudy
