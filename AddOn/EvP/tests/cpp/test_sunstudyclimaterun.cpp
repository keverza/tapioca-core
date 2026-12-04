// One sample set's climate run (#155 F3, #278 Stage 5) and the weather time
// base it is fed from (#155 P2), offline: a long overhang over a wall, an
// open sample in front of it, and one sample a planting layer cannot answer.

#include "SunStudy/CpuTraversal.hpp"
#include "SunStudy/SunStudyClimateRun.hpp"
#include "SunStudy/SunStudyClimateElements.hpp"
#include "SunStudy/SunStudyWeather.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <vector>

using namespace evp::sunstudy;
using evp::sunstudy::rust::ClimateInterval;
using evp::sunstudy::rust::ClimateSetup;
using evp::sunstudy::rust::ClimateTotals;
using evp::sunstudy::rust::CrossCheckSun;
using evp::sunstudy::rust::DiffuseSky;
using evp::sunstudy::rust::SkyPath;
using evp::sunstudy::rust::SunCrossCheck;
using evp::sunstudy::rust::WeatherInstant;
using evp::sunstudy::rust::WeatherInstants;
using evp::sunstudy::rust::WeatherPlacement;
using evp::sunstudy::rust::WeatherStamp;
using geomsrv::Mesh;
using geomsrv::QueryEngine;
using geomsrv::Snapshot;

namespace {

// A 400 m overhang 1 m above the origin, 2 m deep in front of a wall facing -y.
std::unique_ptr<CpuTraversal> OverhangScene ()
{
    auto snap = std::make_shared<Snapshot> ();
    snap->id = 21;
    Mesh mesh;
    mesh.guid = "overhang";
    mesh.vertices = { -200, -2, 1, 200, -2, 1, 200, 0, 1, -200, 0, 1 };
    mesh.triangles = { 0, 1, 2, 0, 2, 3 };
    snap->meshes.push_back (std::move (mesh));
    return std::make_unique<CpuTraversal> (std::make_shared<QueryEngine> (snap));
}

// Vilnius, June 21 to 23, hourly records on the station's own clock.
WeatherPlacement Vilnius ()
{
    WeatherPlacement p;
    p.year = 2026;
    p.stationOffsetHours = 2.0;
    p.projectOffsetHours = 2.0;
    p.latitude = 54.687;
    p.longitude = 25.28;
    return p;
}

std::vector<WeatherStamp> ThreeDays ()
{
    std::vector<WeatherStamp> stamps;
    for (int day = 21; day <= 23; ++day)
        for (int hour = 1; hour <= 24; ++hour)
            stamps.push_back ({ 6, day, hour, 60 });
    return stamps;
}

// Intervals with the independent sun (a preview, as the run is told) and a
// clear-sky shape: DNI and DHI follow the sun's height.
std::vector<ClimateInterval> Intervals (const std::vector<WeatherInstant>& instants)
{
    std::vector<ClimateInterval> out;
    for (const WeatherInstant& w : instants) {
        ClimateInterval i;
        i.sun = w.independentSun;
        i.hours = w.hours;
        const double up = std::max (0.0, w.independentSun[2]);
        i.dni = 800.0 * up;
        i.dhi = up > 0.0 ? 60.0 + 80.0 * up : 0.0;
        i.albedo = 0.2;
        i.dewPointC = 10.0;
        i.dayOfYear = w.dayOfYear;
        i.month = 5;
        out.push_back (i);
    }
    return out;
}

ClimateRunRequest Request (const std::vector<ClimateInterval>& intervals)
{
    ClimateRunRequest r;
    // 0: the wall under the overhang; 1: open ground 500 m out, where the
    // overhang is below every cell; 2: unavailable.
    r.positions = { 0, 0, 0, 0, -500, 0, 5, -10, 0 };
    r.normals = { 0, -1, 0, 0, 0, 1, 0, 0, 1 };
    r.available = { 1, 1, 0 };
    r.intervals = intervals;
    r.sunSource = SunSource::Independent;
    return r;
}

} // namespace

TEST (SunStudyClimateRun, ComfortReferenceAndClamping)
{
    ClimateInterval light;
    light.hours = 0.25;
    light.month = 4;
    light.sun = { 0, 0, 1 };
    light.dni = 600;
    light.dhi = 80;
    ComfortWeather weather { 25, 47.33, 1, 380 }; // 1.50 kPa at 25 C
    ComfortInterval interval (weather, light);
    bool clamped = true;
    EXPECT_NEAR (interval.Utci (26, clamped), 24.73, 0.01);
    EXPECT_FALSE (clamped);
    ComfortSample sun, shade;
    interval.Add ({ 1, .5 }, true, sun);
    interval.Add ({ 1, .5 }, false, shade);
    EXPECT_GT (sun.mrtSum[4], shade.mrtSum[4]);
    EXPECT_GT (sun.utciSum[4], shade.utciSum[4]);
    double sum = 0;
    for (double h : sun.stressHours)
        sum += h;
    EXPECT_DOUBLE_EQ (sum, 0.25);
    weather.wind10m = 0;
    ComfortInterval (weather, light).Add ({}, false, shade);
    EXPECT_DOUBLE_EQ (shade.clampedHours[4], .25);
    weather.skyInfrared = std::nan ("");
    ComfortInterval (weather, light).Add ({}, false, shade);
    EXPECT_DOUBLE_EQ (shade.validHours[4], .5);
    // At night in a uniform blackbody enclosure MRT equals surface temperature,
    // even when a missing wind observation makes UTCI unavailable.
    weather.wind10m = std::nan ("");
    weather.skyInfrared = 5.670374419e-8 * std::pow (weather.airC + 273.15, 4);
    light.dni = light.dhi = 0;
    ComfortSample night;
    ComfortInterval (weather, light).Add ({ 1, .5 }, false, night);
    EXPECT_NEAR (night.mrtSum[4] / night.mrtHours[4], 25.0, 1e-10);
    EXPECT_DOUBLE_EQ (night.validHours[4], 0);
}

TEST (SunStudyClimateRun, DaylightMapDistinguishesZeroLuxFromNoDaylightReading)
{
    std::vector<rust::Monthly> buffer { { 100000, 0 }, { 0, 0 } };
    rust::ClimateReport report;
    report.luxFileHours[0] = 1.5;
    report.luxEfficacyHours[0] = 0.5;
    report.luxUnavailableHours[0] = 2;
    ConvertToDaylightKlx (buffer, report);
    EXPECT_DOUBLE_EQ (buffer[0][0], 50.0);
    EXPECT_DOUBLE_EQ (buffer[1][0], 0.0);
    EXPECT_TRUE (std::isnan (buffer[0][1]));
}

TEST (SunStudyClimateRun, ElementRowsMergeMeshesByGuidAndWeightEachSampleByArea)
{
    ClimateRunResult result;
    result.report.validHours[0] = result.report.luxFileHours[0] = 2;
    result.direct = { { 1000 }, { 3000 } };
    result.diffuse.resize (2);
    result.reflected.resize (2);
    result.luxHours = { { 200 }, { 400 } };
    result.comfort.resize (2);
    result.comfort[1].validHours[0] = 2;
    result.comfort[1].comfortableHours[0] = 1;
    const auto rows = ClimateByElement (result, { 1, 3 }, { 0, 1 }, { "host", "host" });
    const auto& row = rows.at ("host");
    EXPECT_DOUBLE_EQ (row.energyKwh[0], 2.5);
    EXPECT_DOUBLE_EQ (row.luxHours[0], 350);
    EXPECT_DOUBLE_EQ (row.comfortableHours[0], 1);
    EXPECT_TRUE (std::isnan (row.energyKwh[1]));
}

TEST (SunStudyClimateRun, StandingComfortAtFacadeUsesTheUpperHemisphereAndKeepsMissingHoursOut)
{
    ClimateInterval interval;
    interval.sun = { 0, 0, 1 };
    interval.dni = 800;
    interval.dhi = 120;
    interval.hours = 0.5;
    auto request = Request ({ interval, interval });
    request.comfortWeather = { { 22, 50, 1, 360 }, { 22, 50, 1, std::nan ("") } };
    request.comfortAreas = { 1, 3, 5 };
    request.noonIntervals[1] = 0;
    request.noonIntervals[2] = 1;
    request.positions[1] = -1; // wall sample directly under the overhang
    ClimateRunResult result;
    std::string error;
    ASSERT_TRUE (RunClimate (*OverhangScene (), request, {}, {}, result, error)) << error;
    ASSERT_EQ (result.comfort.size (), 3u);
    EXPECT_DOUBLE_EQ (result.comfort[0].validHours[0], .5);
    EXPECT_DOUBLE_EQ (result.comfort[1].validHours[0], .5);
    EXPECT_DOUBLE_EQ (result.comfort[2].validHours[0], 0);
    EXPECT_GT (result.comfort[1].mrtSum[0], result.comfort[0].mrtSum[0]);
    EXPECT_GT (result.comfort[1].utciSum[0], result.comfort[0].utciSum[0]);
    ASSERT_EQ (result.noonUtci[1].size (), 3u);
    EXPECT_TRUE (result.noonUtci[0].empty ());
    EXPECT_TRUE (std::isnan (result.noonUtci[1][2]));
    EXPECT_TRUE (std::isnan (result.noonUtci[2][0]));
    EXPECT_NEAR (result.scenarioMeans[0], (result.noonUtci[1][0] + 3 * result.noonUtci[1][1]) / 4, 1e-10);
    EXPECT_LT (result.scenarioMeans[1], result.scenarioMeans[0]);
    EXPECT_LT (result.scenarioMeans[3], result.scenarioMeans[2]);
}

TEST (SunStudyClimateRun, WeatherRecordsLandOnTheProjectClock)
{
    std::vector<WeatherInstant> instants;
    std::string error;
    ASSERT_TRUE (WeatherInstants (ThreeDays (), Vilnius (), instants, error)) << error;
    ASSERT_EQ (instants.size (), 72u);
    // Hour 13 of June 21: 12:30 on the project's clock, day 172, sun up.
    const WeatherInstant& noon = instants[12];
    EXPECT_TRUE (noon.valid);
    EXPECT_EQ (noon.projectDay, 21);
    EXPECT_NEAR (noon.projectSeconds, 45000.0, 1e-3);
    EXPECT_EQ (noon.dayOfYear, 172u);
    EXPECT_GT (noon.independentSun[2], 0.8);
    std::vector<WeatherInstant> bad;
    ASSERT_TRUE (WeatherInstants ({ { 13, 1, 1, 0 } }, Vilnius (), bad, error)) << error;
    EXPECT_FALSE (bad[0].valid);
}

TEST (SunStudyClimateRun, WindowMonthlyFiguresMatchIndividuallyTracedFacadeSamples)
{
    const auto scene = OverhangScene ();
    ClimateRunRequest window;
    window.positions = { 0, 0, 0, 0, -4, 0 };
    window.normals = { 0, -1, 0, 0, -1, 0 };
    window.luxThreshold = 10000;
    ClimateInterval noon;
    noon.sun = { 0, -0.6, 0.8 };
    noon.dni = 800;
    noon.dhi = 100;
    noon.fileLux = { 80000, 80000, 14000 };
    noon.hours = .25;
    noon.month = 5;
    window.intervals = { noon, noon };
    window.intervals.back ().month = 6;
    window.comfortWeather = { { 20, 50, 1, 360 }, { 20, 50, std::nan (""), 360 } };
    std::string error;
    ClimateRunResult both;
    ASSERT_TRUE (RunClimate (*scene, window, {}, {}, both, error)) << error;
    const auto rows = ClimateByElement (both, { 1, 3 }, { 0, 1 }, { "window", "window" });
    ASSERT_EQ (rows.size (), 1u);
    const auto& row = rows.at ("window");

    std::array<ClimateRunResult, 2> point;
    for (size_t s = 0; s < point.size (); ++s) {
        auto one = window;
        one.positions.assign (window.positions.begin () + 3 * s, window.positions.begin () + 3 * s + 3);
        one.normals.resize (3);
        ASSERT_TRUE (RunClimate (*scene, one, {}, {}, point[s], error)) << error;
    }
    ASSERT_GT (point[1].luxHours[0][5], point[0].luxHours[0][5]);
    for (size_t m : { 5u, 6u }) {
        double wh = 0, luxHours = 0, comfortable = 0;
        for (size_t s = 0; s < point.size (); ++s) {
            const auto& p = point[s];
            const double fraction = s == 0 ? .25 : .75;
            wh += fraction * (p.direct[0][m] + p.diffuse[0][m] + p.reflected[0][m]);
            luxHours += fraction * p.luxHours[0][m];
            comfortable += fraction * p.comfort[0].comfortableHours[m];
        }
        EXPECT_NEAR (row.energyKwh[m], wh / 1000, 1e-10);
        EXPECT_NEAR (row.luxHours[m], luxHours, 1e-6);
        if (m == 5) {
            EXPECT_DOUBLE_EQ (row.comfortableHours[m], comfortable);
            EXPECT_DOUBLE_EQ (row.comfortValidHours[m], .25);
        }
        else {
            EXPECT_TRUE (std::isnan (row.comfortableHours[m]));
        }
    }
    EXPECT_TRUE (std::isnan (row.energyKwh[0]));
}

TEST (SunStudyClimateRun, TheCrossCheckRefusesASunAnHourOff)
{
    std::vector<WeatherInstant> instants;
    std::string error;
    ASSERT_TRUE (WeatherInstants (ThreeDays (), Vilnius (), instants, error)) << error;
    std::vector<double> same, shifted;
    for (size_t k = 0; k + 1 < instants.size (); ++k) {
        same.insert (same.end (), instants[k].independentSun.begin (), instants[k].independentSun.end ());
        shifted.insert (shifted.end (), instants[k + 1].independentSun.begin (), instants[k + 1].independentSun.end ());
    }
    SunCrossCheck check;
    ASSERT_TRUE (CrossCheckSun (same, same, check, error)) << error;
    EXPECT_TRUE (check.accepted);
    EXPECT_GT (check.compared, 40u);
    ASSERT_TRUE (CrossCheckSun (shifted, same, check, error)) << error;
    EXPECT_FALSE (check.accepted) << "a daylight-saving hour must not pass";
}

TEST (SunStudyClimateRun, AnOpenSampleGetsTheHorizontalTotalAndAnUnavailableOneGetsNothing)
{
    std::vector<WeatherInstant> instants;
    std::string error;
    ASSERT_TRUE (WeatherInstants (ThreeDays (), Vilnius (), instants, error)) << error;
    const auto scene = OverhangScene ();
    size_t calls = 0, last = 0;
    ClimateRunResult result;
    ASSERT_TRUE (RunClimate (
        *scene, Request (Intervals (instants)), {},
        [&] (size_t done, size_t) {
            ++calls;
            last = done;
        },
        result, error))
        << error;
    EXPECT_EQ (calls, 73u);
    EXPECT_EQ (last, 72u);
    EXPECT_EQ (result.sunSource, SunSource::Independent);
    EXPECT_EQ (result.traced, 2u);
    EXPECT_EQ (result.excluded, 1u);
    EXPECT_GT (result.beamPasses, 40u);

    // Open ground: everything the model's horizontal total holds.
    const double open = result.report.openHorizontal[5];
    const double ground = result.direct[1][5] + result.diffuse[1][5] + result.reflected[1][5];
    EXPECT_NEAR (ground, open, 1e-9 * open);
    EXPECT_NEAR (result.skyView[1], 1.0, 1e-12);
    // The wall under the overhang: no high summer beam, a fraction of the sky.
    EXPECT_LT (result.direct[0][5], 0.2 * result.direct[1][5]);
    EXPECT_NEAR (result.skyView[0], 0.2254, 0.02 * 0.2254);
    EXPECT_GT (result.reflected[0][5], 0.0);
    // Unavailable is not dark: NaN everywhere, never zero.
    EXPECT_TRUE (std::isnan (result.direct[2][5]) && std::isnan (result.dli[2][5]) && std::isnan (result.skyView[2]));
    // DLI: the open sample's June energy over the three days' hours.
    const double expected = open * 3600.0 * 0.45 * 4.57e-6 * 24.0 / result.report.validHours[5];
    EXPECT_NEAR (result.dli[1][5], expected, 1e-9 * expected);
    EXPECT_TRUE (std::isnan (result.dli[1][0])) << "no January weather: no January DLI";
}

TEST (SunStudyClimateRun, ACancelledRunLeavesThePreviousResult)
{
    std::vector<WeatherInstant> instants;
    std::string error;
    ASSERT_TRUE (WeatherInstants (ThreeDays (), Vilnius (), instants, error)) << error;
    const auto scene = OverhangScene ();
    ClimateRunResult result;
    result.traced = 99;
    size_t polls = 0;
    EXPECT_FALSE (RunClimate (*scene, Request (Intervals (instants)), [&] { return ++polls > 10; }, {}, result, error));
    EXPECT_EQ (error, "Cancelled");
    EXPECT_EQ (result.traced, 99u);
    ClimateRunRequest bad = Request ({});
    bad.available = { 1 };
    EXPECT_FALSE (RunClimate (*scene, bad, {}, {}, result, error));
}

TEST (SunStudyClimateRun, AreaWeightedMeansSkipExcludedSamples)
{
    rust::Monthly a {}, b {}, gone {};
    a[3] = 10.0;
    b[3] = 20.0;
    gone[3] = std::nan ("");
    EXPECT_DOUBLE_EQ (AreaWeightedMean ({ a, b, gone }, { 1.0, 3.0, 5.0 }, 3), 17.5);
    EXPECT_TRUE (std::isnan (AreaWeightedMean ({ gone }, { 1.0 }, 3)));
    EXPECT_TRUE (std::isnan (AreaWeightedMean ({ a }, { 1.0 }, 12)));
}

// The file check (#155 P3): an open horizontal sample's model total is
// Σ(DNI·sin α + DHI); a file whose GHI reads apart from it is reported, never
// absorbed. A consistent file closes; one with GHI 10 % high is flagged.
TEST (SunStudyClimateRun, TheHorizontalClosureReportsTheFilesOwnGhi)
{
    std::vector<WeatherInstant> instants;
    std::string error;
    ASSERT_TRUE (WeatherInstants (ThreeDays (), Vilnius (), instants, error)) << error;
    for (const double factor : { 1.0, 1.1 }) {
        std::vector<ClimateInterval> intervals = Intervals (instants);
        for (ClimateInterval& i : intervals)
            i.ghi = factor * (i.dni * std::max (0.0, i.sun[2]) + i.dhi);
        auto request = Request (intervals);
        ClimateRunResult result;
        auto scene = OverhangScene ();
        ASSERT_TRUE (RunClimate (*scene, request, {}, {}, result, error)) << error;
        const auto& r = result.report;
        EXPECT_NEAR (r.closureAnnual, 1.0 / factor - 1.0, 1e-9) << factor;
        EXPECT_EQ (r.closureWithin, factor == 1.0);
        EXPECT_EQ (r.closureWorstMonth, 5);
        EXPECT_DOUBLE_EQ (r.closureTolerance, 0.05);
        // The file's GHI never moves a total: the open sample is the model's.
        EXPECT_NEAR (result.direct[1][5] + result.diffuse[1][5], r.openHorizontal[5], 1e-6 * r.openHorizontal[5]);
    }
}

// Opt-in: TAPIOCA_EPW_DIR names a folder of the reference weather files
// (tapioca-ref\EPW, zipped or not; never committed). Each one's DNI and DHI,
// with the independent sun at the interval midpoint, rebuild its own GHI
// within the file-consistency tolerance over the year. The monthly shares are
// printed: the evidence for that tolerance.
// How far our Perez 1990 illuminance may sit from a file's own global
// illuminance over a year. Measured 2026-11-26: Kaunas IWEC +0.28 %, Vilnius
// TMYx -1.21 % (Perugia IGDG has no illuminance fields). Such fields are
// usually themselves derived from the radiation, so this checks the
// coefficients and the wiring, not the efficacy model against measurement.
constexpr double kEfficacyAgainstFile = 0.03;

TEST (SunStudyClimateRun, ReferenceWeatherFilesCloseOnTheirOwnGhi)
{
    const char* dir = std::getenv ("TAPIOCA_EPW_DIR");
    if (dir == nullptr || *dir == 0)
        GTEST_SKIP () << "set TAPIOCA_EPW_DIR to a folder of .epw files";
    int checked = 0;
    for (const auto& entry : std::filesystem::directory_iterator (std::filesystem::u8path (dir))) {
        if (entry.path ().extension () != ".epw" && !IsZipPath (entry.path ()))
            continue;
        WeatherData w;
        std::string error;
        ASSERT_TRUE (ReadWeatherFile (entry.path (), w, error)) << error;
        WeatherPlacement place;
        place.year = 2026;
        place.recordsPerHour = int (w.identity.recordsPerHour);
        place.stationOffsetHours = w.identity.timeZoneHours;
        place.projectOffsetHours = w.identity.timeZoneHours;
        place.latitude = w.identity.latitude;
        place.longitude = w.identity.longitude;
        std::vector<WeatherStamp> stamps;
        std::vector<const WeatherRecord*> kept;
        for (const WeatherRecord& r : w.records) {
            if (r.month == 2 && r.day == 29)
                continue;
            stamps.push_back ({ r.month, r.day, r.hour, r.minute });
            kept.push_back (&r);
        }
        std::vector<WeatherInstant> instants;
        ASSERT_TRUE (WeatherInstants (stamps, place, instants, error)) << error;
        ClimateSetup setup;
        setup.sky = DiffuseSky::Isotropic;
        setup.normals = { 0, 0, 1 };
        setup.open.assign (145, 255);
        setup.luxThreshold = 10000.0;
        setup.luxEfficacyOnly = true; // derived, to compare with the file's own field
        double fileLux = 0.0;
        auto climate = rust::RustClimate::Create (setup, error);
        ASSERT_NE (climate, nullptr) << error;
        for (size_t k = 0; k < kept.size (); ++k) {
            if (!instants[k].valid)
                continue;
            ClimateInterval i;
            i.sun = instants[k].independentSun;
            i.hours = instants[k].hours;
            i.dni = kept[k]->Get (WeatherField::DirectNormal);
            i.dhi = kept[k]->Get (WeatherField::DiffuseHorizontal);
            i.ghi = kept[k]->Get (WeatherField::GlobalHorizontal);
            i.albedo = 0.2;
            i.dewPointC = std::nan ("");
            i.dayOfYear = instants[k].dayOfYear;
            i.month = int (kept[k]->month) - 1;
            const std::vector<uint8_t> beam =
                i.NeedsBeam () ? std::vector<uint8_t> { uint8_t (SkyPath::Open) } : std::vector<uint8_t> {};
            ASSERT_TRUE (climate->Add (i, beam, error)) << error;
            const double g = kept[k]->Get (WeatherField::GlobalIlluminance);
            if (i.sun[2] > 0.0 && std::isfinite (g) && std::isfinite (i.dni) && std::isfinite (i.dhi) && i.dhi > 0.0)
                fileLux += g * i.hours;
        }
        ClimateTotals totals;
        ASSERT_TRUE (climate->Read (totals, error)) << error;
        const auto& r = totals.report;
        std::printf ("closure %s: year %+.2f %%, worst month %d,", entry.path ().filename ().string ().c_str (),
                     100.0 * r.closureAnnual, r.closureWorstMonth + 1);
        for (double m : r.closureMonthly)
            std::printf (" %+.1f", 100.0 * m);
        std::printf ("\n");
        EXPECT_TRUE (r.closureWithin) << entry.path ().filename ().string () << ": " << r.closureAnnual;
        // Illuminance: ours by luminous efficacy on the open horizontal sample,
        // against the file's own global horizontal illuminance, same hours.
        ASSERT_TRUE (r.luxKept);
        double ours = 0.0;
        for (double v : totals.luxHours[0])
            ours += v;
        if (fileLux > 0.0) {
            std::printf ("illuminance %s: efficacy %.1f Mlxh, file %.1f Mlxh, %+.2f %%\n",
                         entry.path ().filename ().string ().c_str (), ours / 1e6, fileLux / 1e6,
                         100.0 * (ours / fileLux - 1.0));
            EXPECT_LT (std::fabs (ours / fileLux - 1.0), kEfficacyAgainstFile) << entry.path ().filename ().string ();
        }
        ++checked;
    }
    if (checked == 0)
        GTEST_SKIP () << "no weather file in TAPIOCA_EPW_DIR";
}

// Opt-in, #155 P3 "a shaded vertical surface against an independent
// reference": TAPIOCA_RADIANCE_OVERHANG_DIR names a folder of pairs
// `<name>.wea` (Radiance's epw2wea) and `<name>.wall`, the hourly SKY
// irradiance on this file's wall sample under OverhangScene from Radiance:
//
//   rfluxmtx -I+ -ab 1 -ad 65536 -lw 1e-6 -c 1 < sensor.pts - sky_m1.rad overhang.rad > wall_m1.dc
//   (sensor 0 -0.02 0 facing 0 -1 0; the ground bin zeroed: sky only)
//   gendaymtx -m 1 -s -O1 <name>.wea | dctimestep wall_m1_sky.dc /dev/stdin > <name>.wall
//
// Ours: the same sample through the sky masks (4 x 4 cells a patch) and the
// Perez sky, with the independent sun. Radiance computes its own sun and its
// own Perez sky, so the sky models' difference (within 2.2 % of the year's
// DHI, sky::radiance_tests) is part of what is measured. Bound: 10 % over the
// year (P3); the months are printed. Measured 2026-11-26: Perugia IGDG -2.48 %,
// Kaunas IWEC -2.15 %, Vilnius TMYx -2.18 %, every month within -3.6 %; the
// same offset as gendaymtx's sky alone (its patches integrate to about 1.022 x
// DHI), so the shading adds almost nothing. Radiance's view factor for this
// sensor is 0.2256, the analytic 0.2254.
namespace {

struct Wea {
    double latitude = std::nan (""), longitudeEast = std::nan (""), offsetHours = std::nan ("");
    struct Step {
        int month = 0, day = 0;
        double hour = 0.0, dni = 0.0, dhi = 0.0;
    };
    std::vector<Step> steps;
};

bool ReadWea (const std::filesystem::path& path, Wea& wea)
{
    std::ifstream in (path);
    std::string line;
    while (std::getline (in, line)) {
        std::istringstream fields (line);
        std::string key;
        fields >> key;
        if (key == "latitude")
            fields >> wea.latitude;
        else if (key == "longitude") {
            fields >> wea.longitudeEast; // the file writes west positive
            wea.longitudeEast = -wea.longitudeEast;
        }
        else if (key == "time_zone") {
            fields >> wea.offsetHours; // the meridian, west positive
            wea.offsetHours = -wea.offsetHours / 15.0;
        }
        else if (!key.empty () && std::isdigit (static_cast<unsigned char> (key[0]))) {
            Wea::Step s;
            s.month = std::stoi (key);
            fields >> s.day >> s.hour >> s.dni >> s.dhi;
            wea.steps.push_back (s);
        }
    }
    return std::isfinite (wea.latitude) && std::isfinite (wea.longitudeEast) && std::isfinite (wea.offsetHours);
}

// dctimestep's one row: after the header's blank line, an RGB triple a step.
std::vector<double> ReadWall (const std::filesystem::path& path)
{
    std::ifstream in (path);
    std::string line;
    while (std::getline (in, line) && !line.empty () && line != "\r") {
    }
    std::vector<double> rgb, out;
    double v = 0.0;
    while (in >> v)
        rgb.push_back (v);
    for (size_t i = 0; i + 2 < rgb.size (); i += 3)
        out.push_back ((rgb[i] + rgb[i + 1] + rgb[i + 2]) / 3.0);
    return out;
}

} // namespace

TEST (SunStudyClimateRun, AShadedWallMatchesRadianceWhenFixturesAreProvided)
{
    const char* dir = std::getenv ("TAPIOCA_RADIANCE_OVERHANG_DIR");
    if (dir == nullptr || *dir == 0)
        GTEST_SKIP () << "set TAPIOCA_RADIANCE_OVERHANG_DIR to a folder of .wea and .wall pairs";
    int checked = 0;
    for (const auto& entry : std::filesystem::directory_iterator (std::filesystem::u8path (dir))) {
        if (entry.path ().extension () != ".wea")
            continue;
        auto wallPath = entry.path ();
        wallPath.replace_extension (".wall");
        Wea wea;
        ASSERT_TRUE (ReadWea (entry.path (), wea)) << entry.path ();
        const std::vector<double> wall = ReadWall (wallPath);
        ASSERT_EQ (wall.size (), wea.steps.size ()) << wallPath;

        WeatherPlacement place;
        place.year = 2026;
        place.stationOffsetHours = wea.offsetHours;
        place.projectOffsetHours = wea.offsetHours;
        place.latitude = wea.latitude;
        place.longitude = wea.longitudeEast;
        std::vector<WeatherStamp> stamps;
        for (const auto& s : wea.steps) // the .wea hour is the interval's midpoint
            stamps.push_back ({ s.month, s.day, int (std::floor (s.hour)) + 1, 0 });
        std::vector<WeatherInstant> instants;
        std::string error;
        ASSERT_TRUE (WeatherInstants (stamps, place, instants, error)) << error;

        ClimateRunRequest request;
        request.positions = { 0, 0, 0 };
        request.normals = { 0, -1, 0 };
        request.sunSource = SunSource::Independent;
        std::vector<size_t> kept; // the steps run, by index into the .wall
        for (size_t k = 0; k < wea.steps.size (); ++k) {
            if (!instants[k].valid)
                continue;
            ClimateInterval i;
            i.sun = instants[k].independentSun;
            i.hours = instants[k].hours;
            i.dni = wea.steps[k].dni;
            i.dhi = wea.steps[k].dhi;
            i.albedo = 0.2;
            i.dewPointC = std::nan ("");
            i.dayOfYear = instants[k].dayOfYear;
            i.month = wea.steps[k].month - 1;
            request.intervals.push_back (i);
            kept.push_back (k);
        }
        const auto scene = OverhangScene ();
        ClimateRunResult result;
        ASSERT_TRUE (RunClimate (*scene, request, {}, {}, result, error)) << error;

        // Optional per-interval ledger for diagnosing a monthly reference gap.
        // Re-run the same sensor with one interval; do not infer hourly sky
        // irradiation by apportioning the monthly sum.
        if (const char* output = std::getenv ("TAPIOCA_RADIANCE_INTERVAL_DIR")) {
            std::ofstream csv (std::filesystem::u8path (output) / (entry.path ().stem ().string () + ".csv"));
            ASSERT_TRUE (csv.is_open ());
            csv.precision (15);
            csv << "month,day,midpointHour,altitudeDeg,dni,dhi,tapiocaSkyWhM2,radianceSkyWhM2\n";
            ClimateRunRequest one = request;
            one.intervals.resize (1);
            std::array<double, 12> reconstructed {};
            for (size_t t = 0; t < kept.size (); ++t) {
                const auto k = kept[t];
                const auto& step = wea.steps[k];
                one.intervals[0] = request.intervals[t];
                double ours = 0.0;
                if (step.dhi > 0) {
                    ClimateRunResult hourly;
                    ASSERT_TRUE (RunClimate (*scene, one, {}, {}, hourly, error)) << error;
                    ours = hourly.diffuse[0][size_t (step.month - 1)];
                }
                reconstructed[size_t (step.month - 1)] += ours;
                csv << step.month << ',' << step.day << ',' << step.hour << ','
                    << std::asin (one.intervals[0].sun[2]) * 180.0 / std::acos (-1.0) << ',' << step.dni << ','
                    << step.dhi << ',' << ours << ',' << wall[k] << '\n';
            }
            csv.close ();
            ASSERT_TRUE (csv.good ());
            for (size_t m = 0; m < 12; ++m)
                EXPECT_NEAR (reconstructed[m], result.diffuse[0][m], 1e-6);
        }

        std::array<double, 12> theirs {};
        for (size_t k : kept)
            theirs[size_t (wea.steps[k].month - 1)] += wall[k]; // W/m2 over one hour: Wh/m2
        double oursYear = 0.0, theirsYear = 0.0;
        std::string months;
        for (size_t m = 0; m < 12; ++m) {
            const double ours = result.diffuse[0][m];
            oursYear += ours;
            theirsYear += theirs[m];
            char text[32];
            std::snprintf (text, sizeof text, " %+.1f", theirs[m] > 0.0 ? 100.0 * (ours / theirs[m] - 1.0) : 0.0);
            months += text;
        }
        const double share = oursYear / theirsYear - 1.0;
        std::printf ("shaded wall %s: sky %.1f kWh/m2 (Radiance %.1f), %+.2f %% over the year; months%s\n",
                     entry.path ().filename ().string ().c_str (), oursYear / 1000.0, theirsYear / 1000.0,
                     100.0 * share, months.c_str ());
        EXPECT_LT (std::fabs (share), 0.10) << entry.path ().filename ().string ();
        ++checked;
    }
    if (checked == 0)
        GTEST_SKIP () << "no .wea in TAPIOCA_RADIANCE_OVERHANG_DIR";
}

// Exterior illuminance through the run (#155 P4): kept only when asked, NaN
// for an excluded sample, and the shaded wall below the open ground; the
// hours above come from each interval's illuminance.
TEST (SunStudyClimateRun, IlluminanceIsKeptWhenAskedAndExcludedSamplesStayNaN)
{
    std::vector<WeatherInstant> instants;
    std::string error;
    ASSERT_TRUE (WeatherInstants (ThreeDays (), Vilnius (), instants, error)) << error;
    const auto scene = OverhangScene ();
    auto request = Request (Intervals (instants));
    ClimateRunResult off;
    ASSERT_TRUE (RunClimate (*scene, request, {}, {}, off, error)) << error;
    EXPECT_TRUE (off.luxHours.empty () && off.hoursAbove.empty ());
    EXPECT_FALSE (off.report.luxKept);

    request.luxThreshold = 20000.0;
    ClimateRunResult on;
    ASSERT_TRUE (RunClimate (*scene, request, {}, {}, on, error)) << error;
    ASSERT_EQ (on.luxHours.size (), 3u);
    EXPECT_TRUE (on.report.luxKept);
    EXPECT_DOUBLE_EQ (on.report.luxThreshold, 20000.0);
    // No illuminance in these intervals' file fields: all by efficacy.
    EXPECT_GT (on.report.luxEfficacyHours[5], 20.0);
    EXPECT_DOUBLE_EQ (on.report.luxFileHours[5], 0.0);
    // Open ground (1) sees more light and more bright hours than the wall
    // under the overhang (0); the unavailable sample (2) is NaN, never zero.
    EXPECT_GT (on.luxHours[1][5], on.luxHours[0][5]);
    EXPECT_GE (on.hoursAbove[1][5], on.hoursAbove[0][5]);
    EXPECT_GT (on.hoursAbove[1][5], 0.0);
    EXPECT_TRUE (std::isnan (on.luxHours[2][5]) && std::isnan (on.hoursAbove[2][5]));
    // The irradiation does not change with the illuminance kept.
    EXPECT_EQ (on.direct[1][5], off.direct[1][5]);
    EXPECT_EQ (on.diffuse[0][5], off.diffuse[0][5]);
}
