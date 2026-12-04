#pragma once

#include "SunStudy/SunStudyClimateElements.hpp"
#include <memory>
#include <functional>

namespace evp::sunstudy {
struct ClimatePaperData {
    static constexpr int width = 260, height = 150;
    std::vector<int> pixels; // sample index, -1 background, -2 unmeasured geometry
    std::function<std::vector<int> (double bearing, double tilt, double zoom)> project;
    std::vector<double> skyView, areas;
    std::array<std::vector<double>, 4> noonUtci;
    std::array<double, 4> scenarioMeans;
    std::array<double, 372> dailyUtci; // month x 31 days; NaN for no estimate
    double diffuseFraction = 0;
    rust::Monthly validHours {}, missingHours {};
};
struct PlantingClimate {
    std::shared_ptr<const ClimatePaperData> paper;
    enum class State : uint8_t { Idle, Capturing, Tracing, Ready, Failed };
    State state = State::Idle;
    std::string studyId;
    uint64_t studyRevision = 0;
    std::string weatherSha256;
    int year = 0;
    double luxThreshold = 0.0;  // lux: part of what was asked
    size_t done = 0, total = 0; // intervals, while tracing
    std::string error;          // Failed
    // Ready.
    std::string station;
    double skyRotation = 0;
    std::shared_ptr<const std::vector<double>> skyExposure;
    double sunMeanDegrees = 0.0, sunMaxDegrees = 0.0; // the host check
    size_t samples = 0;
    std::array<double, 12> dli {};       // mol/m2/day, area-weighted mean; NaN without weather
    std::array<double, 12> energyKwh {}; // kWh/m2 a month, area-weighted mean (direct + diffuse + reflected)
    std::array<double, 12> coverage {};  // valid share of the month's weather hours; NaN without any
    double skyView = 0.0;                // geometric, area-weighted mean, 0-1
    double seconds = 0.0;
    // The file check (#155 P3): how far the file's DNI and DHI rebuild its own
    // GHI, (model - file) / file; NaN where a month does not compare. Shown,
    // never absorbed into a figure above.
    std::array<double, 12> closureMonthly {};
    double closureAnnual = 0.0, closureTolerance = 0.0;
    bool closureWithin = false;
    // Per sample of the layer, January first, mol/m2/day; NaN without weather.
    std::shared_ptr<const std::vector<std::array<double, 12>>> sampleDli;
    std::shared_ptr<const std::vector<std::array<double, 12>>> sampleDaylightKlx;
    std::shared_ptr<const std::map<std::string, evp::sunstudy::ElementClimate>> elements;
    std::array<double, 12> mrtC {}, utciC {}, comfortCoverage {}, clampedHours {};
    std::array<double, 10> stressHours {};
    // Exterior illuminance (#155 P4), area-weighted: the mean over daylight
    // hours, klx, and the hours a day at or above the threshold; NaN without
    // daylight. Weather lux, never a design sky's.
    std::array<double, 12> daylightKlx {}, hoursAboveDay {};
    double luxFileShare = 0.0;      // share of daylight hours from the file's illuminance fields
    double luxUnavailableHours = 0; // daylight hours without radiation or file illuminance
};
} // namespace evp::sunstudy
